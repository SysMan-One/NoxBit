#define	__MODULE__	"STM-HYPER"
/*
 * ++
 *
 * ENVIRONMENT: Google Android
 *
 * DESCRIPTION:	Main Hypervisor module, which accept TCP-connections on specific port and
 *				launch components:
 *				STM-Downloader  - download Stream via bittorrent protocol
 *				STM-Agent       - send Stream to any terminals in LAN
 *
 * AUTHOR: Artem R. Laishev
 *
 * CREATION DATE: 25-NOV-2016
 *
 * MODIFICATION HISTORY:
 * 			NONE
 *
 * --
 */
#include 	<stdio.h>
#include 	<string.h>
#include 	<stdlib.h>
#include 	<errno.h>
#include 	<fcntl.h>
#include	<sys/socket.h>
#include 	<sys/stat.h>
#include 	<arpa/inet.h>
#include	<poll.h>
#include 	<pthread.h>
#include 	<openssl/sha.h>
#include	<openssl/rand.h>
#include 	<list>
#include 	<queue>


/*
 * Defines and includes for enable extend trace and logging
 */
#define		__TRACE__				/* Enable $TRACE facility macro			*/
#define		__FAC__	"HPVIS"			/* Faclitity prefix for the $LOG stuff	*/
#define		__TFAC__ __FAC__ ": "	/* Special prefix for $TRACE			*/
#include	"StarLet.h"				/* Trace and logging utils				*/
#include	"STM-QInfo.h"			/* Query TI module						*/

#define		MAXCONNQLEN	135
#define 	BUFSIZE		1024		/* Size of buffer in Named Pipe				*/

struct _req
{
	int	req_type,
		cid,
		start_pos;
	ASC	qi_ip,
		udata,
		vtid,
		file,
		torrent;
	// Add here future params;
} req;

/* Names of HTTP request params
 */
#define REQ$K_VERIFY		0	/* Check available of PeerAgent						*/
#define REQ$K_CROSSDOMAIN	1	/* Flash Player request crossdomain before start	*/
#define REQ$K_LINK			2	/* Link user NoxBit UID with user Broadcaster UID	*/
#define REQ$K_STREAM		3	/* Request content as TV stream						*/
#define REQ$K_MOVIE			4	/* Request content as movie or TV archive			*/
#define REQ$K_PLAYLIST		5	/* Request playlist									*/
#define REQ$K_MAX			6
const ASC reqs[REQ$K_MAX] =
{
	$ASCINI("verify"),
	$ASCINI("crossdomain.xml"),
	$ASCINI("link"),
	$ASCINI("stream"),
	$ASCINI("movie"),
	$ASCINI("playlist"),
};

/* Names of URL params
 */
#define PARAMS_COUNT	5
OPTS params[PARAMS_COUNT] = 
{
	{$ASCINI("cid"),	&req.cid,		0,						OPTS$K_INT},
	{$ASCINI("qi"),		&req.qi_ip,		sizeof(req.qi_ip.sts),	OPTS$K_STR},
	{$ASCINI("udata"),	&req.udata,		sizeof(req.udata.sts),	OPTS$K_STR},
	{$ASCINI("file"),	&req.file,		sizeof(req.file.sts),	OPTS$K_STR},
	{$ASCINI("torrent"),&req.torrent,	sizeof(req.torrent.sts),OPTS$K_STR}
};

/* HTTP responses
 */
enum	{
	HTTP_200,
	HTTP_400,
	HTTP_401,
	HTTP_403,
	HTTP_408,
	HTTP_500,
	HTTP_CRSDMN
} HTTP_Responses;
static const char http_ans [][512] = {
{"HTTP/1.1 200 OK" CRLF "Version: HTTP/1.1" CRLF "Access-Control-Allow-Origin: *" CRLF CRLF},
{"HTTP/1.1 400 Bad Request" CRLF "Access-Control-Allow-Origin: *" CRLF "Version: HTTP/1.1" CRLF CRLF},
{"HTTP/1.1 401 Unauthorized" CRLF "Access-Control-Allow-Origin: *" CRLF "Version: HTTP/1.1" CRLF CRLF},
{"HTTP/1.1 403 Forbidden" CRLF "Version: HTTP/1.1" CRLF "Access-Control-Allow-Origin: *" CRLF CRLF},
{"HTTP/1.1 408 Request Timeout" CRLF "Version: HTTP/1.1" CRLF "Access-Control-Allow-Origin: *" CRLF CRLF},
{"HTTP/1.1 500 Internal PeerAgent Error" CRLF "Version: HTTP/1.1" CRLF "Access-Control-Allow-Origin: *" CRLF CRLF},
{"HTTP/1.1 200 OK" CRLF "Version: HTTP/1.1" CRLF "Access-Control-Allow-Origin: *" CRLF
		 "Cache-Control: max-age=1209600" CRLF "Connection: keep-alive" CRLF
		 "Content-Type: text/xml"  CRLF
		 "Server: StarLet-TV/Peer-Agent/X.35/Build at " __DATE__ " " __TIME__ CRLF CRLF

		 "<?xml version=\"1.0\"?>" CRLF
		 "<!DOCTYPE cross-domain-policy SYSTEM \"http://www.adobe.com/xml/dtds/cross-domain-policy.dtd\">" CRLF
		 "<cross-domain-policy>" CRLF
		 "<allow-access-from domain=\"*\"/>" CRLF
		 "</cross-domain-policy>"}};

const size_t http_ans_sz = $ARRSZ(http_ans);
char m3u8_ans[1024];
int m3u8_len;

#define RSTCOUNT        13		/* Count of trying of restarting Downloader		*/

/* Global configuration parameters
 */
static int			/* Port for accept local connections			*/
					port = 6689,
					/* Default anonymous UID for authentication		*/
					uid = 999;
					/* A host address for communication with QI		*/
static ASC			host = {$ASCINI("185.74.223.182,185.74.223.183,50.7.141.10,185.74.220.78")},
					/* A directory root to keep accumulated files	*/
					dir = {$ASCINI("./cache")},
					/* Default password for anonymous UID			*/
					pwd = {$ASCINI("KuC1w0n")},
					/* Path to config file							*/
					config = {0},
					/* Path to log file								*/
					log = {$ASCINI("NoxBit.log")},
					/* Bit Torrent's Peer Id						*/
					speer_id = {0},
					/* Version of Application */
					version = {0};

static time_t		keep = 120,				/* A time to keep torrent *.dat files in seconds		*/
					mkeep = 14400;			/* Time to keep movie files in seconds					*/
static unsigned int	trace = 0,				/* Produce extensible diagnostic output					*/
					port_min = 6881,		/* Bottom border of rang listen ports for libTorrent	*/
					port_max = 6889,		/* Top border of rang listen ports for libTorrent		*/
					time_update = 5,		/* Interval for update torrent files on RPC				*/
					delay = 3;				/* Delay in seconds before start streaming				*/
static OPTS optstbl [] =
{
		{$ASCINI("pwd"),		&pwd,			sizeof(pwd.sts),	OPTS$K_STR},
		{$ASCINI("log"),		&log,			sizeof(log.sts),	OPTS$K_STR},
		{$ASCINI("version"),	&version,		sizeof(version.sts),OPTS$K_STR},
		{$ASCINI("config"),		&config,		sizeof(config.sts),	OPTS$K_CONF},
		{$ASCINI("uid"),		&uid,			0,					OPTS$K_INT},
		{$ASCINI("port"),		&port,			0,					OPTS$K_INT},
		{$ASCINI("host"),		&host,			sizeof(host.sts),	OPTS$K_STR},
		{$ASCINI("dir"),		&dir,			sizeof(dir.sts),	OPTS$K_STR},
		{$ASCINI("keep"),		&keep,			0,					OPTS$K_INT},
//		{$ASCINI("mkeep"),		&mkeep,			0,					OPTS$K_INT},
		{$ASCINI("trace"),		&trace,			0,					OPTS$K_OPT},
		{$ASCINI("min_port"),	&port_min,		0,					OPTS$K_INT},
		{$ASCINI("max_port"),	&port_max,		0,					OPTS$K_INT},
		{$ASCINI("time_update"),&time_update,	0,					OPTS$K_INT},
		{$ASCINI("delay"),		&delay,			0,					OPTS$K_INT},

		OPTS_NULL		/* Options list terminator				*/
};

#pragma	pack(push)
#pragma	pack(1)
typedef struct hcid
{
	int	type,
		cid,						/* Content_id											*/
		state,						/* 1 - CID is active									*/
		start_pos,					/* Position in bytes from begin of file (only for Movie)*/
		qi_sd;						/* QI socket descriptor									*/
	ASC	qi_ip,						/* List of QI ip addresses								*/
		file,						/* Target file name in torrent (only for Movie)			*/
		torrent;					/* Path to torrent file (only for Movie)				*/

	int clnt_sd;				/* socket descriptor of connected VT					*/
} CID;
#pragma	pack(pop)

static const int cid_sz = offsetof(CID, clnt_sd);	/* A length of the data to be send over pipe to Downloader	*/

static CID cid_info;
static int exit_flag;						/* Global working flag	*/

/*
 * Contains information about STM-Downloader process
 */
struct __downloader
{
	pthread_t tid;					/* Pid of process							*/
	int	hPipe,						/* Named Pipe Handle						*/
		pipe_fd;
} downloader;


/* Queue for messages which need to be displayed as notifications
 */
pthread_mutex_t log_mtx = PTHREAD_MUTEX_INITIALIZER;
std::queue<ASC> log_queue;


/*
 *++
 *  Description: format a message string and send it over name pipe to the STM-Tray process.
 *
 * Input:
 *		fmt:	A format string
 *		...		Format string arguments
 * Output:
 *		NONE
 * Return:
 *		NONE
 *--
 */
int	log2tray (const char *fmt, ...)
{
	va_list arglist;
	ASC	out = {0};
	unsigned status = STS$K_SUCCESS;

	/* Format variable part of string line	*/
	va_start (arglist, fmt);
	$ASCLEN(&out) += vsnprintf($ASCPTR(&out), sizeof($ASCPTR(&out)), fmt, arglist);
	va_end (arglist);

	/* Add NUL-char at end of record	*/
	$ASCPTR(&out)[$ASCLEN(&out)++] = '\0';

	//$LOG(STS$K_INFO, "%.*s", $ASC(&out));

	pthread_mutex_lock(&log_mtx);
	log_queue.push(out);
	pthread_mutex_unlock(&log_mtx);

	return	status;
}


extern int start_downloader(int argc, char* argv[]);
extern void stop_downloader(int code);

#ifdef __cplusplus
extern "C" {
#endif
	extern int start_agent(int argc, char* argv[]);
	extern void stop_agent(int code);

	extern int start_movie(int argc, char* argv[]);
	extern void stop_movie(int code);
#ifdef __cplusplus
}
#endif

void* downloader_thread(void *arg)
{
int	i, status;
char args[16][FILENAME_MAX], *argv[16];

	/* Prepare arguments for STM-Downloader */
	sprintf(args[i = 0], "STM-Downloader");
	sprintf(args[++i], "-dir=%.*s", $ASC(&dir));
	sprintf(args[++i], "-pipe_fd=%d", downloader.pipe_fd);
	sprintf(args[++i], "-keep=%d", keep);
	//sprintf(args[++i], "-mkeep=%d", mkeep);
	sprintf(args[++i], "-time_update=%d", time_update);
	sprintf(args[++i], "-uid=%d", uid);
	sprintf(args[++i], "-pwd=%.*s", $ASC(&pwd));
	sprintf(args[++i], "-peer_id=%.*s", $ASC(&speer_id));

	if ( trace )
		sprintf(args[++i], "-trace");

	/* Initialize the argv[] */
	for (status = 0; status <= i; status++)
		argv[status] = args[status];

	/* EOL */
	argv[++i] = NULL;

	exit_flag = start_downloader(i, argv);
	pthread_exit(0);
}

void* agent_thread(void *arg)
{
int	i, status;
char args[16][FILENAME_MAX], *argv[16];

	$LOG(STS$K_INFO, "[#%d] Send 'start downloading' CID %d (%d bytes)", cid_info.qi_sd, cid_info.cid, cid_sz);
	if ( (status = send(downloader.hPipe, &cid_info, cid_sz, 0)) != cid_sz )
		exit_flag = $LOG(STS$K_FATAL, "send(%d, %d octets) -> %d", downloader.hPipe, cid_sz, status, errno);

	/* Prepare arguments for STM-Downloader */
	sprintf(args[i = 0], "STM-Agent");
	sprintf(args[++i], "-chan=%d", cid_info.clnt_sd);
	sprintf(args[++i], "-cid=%d", cid_info.cid);
	sprintf(args[++i], "-dir=%.*s", $ASC(&dir));
	sprintf(args[++i], "-delay=%d", delay);

	if ( trace )
		sprintf(args[++i], "-trace");

	/* Initialize the argv[] */
	for ( status = 0; status <= i; status++ )
		argv[status] = args[status];

	/* EOL */
	argv[++i] = NULL;
	start_agent(i, argv);

	cid_info.state = 0;
	$LOG(STS$K_INFO, "[#%d] Send 'stop downloading' CID %d (%d bytes)", cid_info.qi_sd, cid_info.cid, cid_sz);
	if ( (status = send(downloader.hPipe, &cid_info, cid_sz, 0)) != cid_sz )
		exit_flag = $LOG(STS$K_FATAL, "send(%d, %d octets) -> %d", downloader.hPipe, cid_sz, status, errno);

	pthread_exit(0);
}

void* movie_thread(void *arg)
{
int	i, status;
char args[16][FILENAME_MAX], *argv[16];

//	$LOG(STS$K_INFO, "[#%d] Send 'start downloading' CID %d (%d bytes)", cid_info.qi_sd, cid_info.cid, cid_sz);
//	if ( (status = send(downloader.hPipe, &cid_info, cid_sz, 0)) != cid_sz )
//		exit_flag = $LOG(STS$K_FATAL, "send(%d, %d octets) -> %d", downloader.hPipe, cid_sz, status, errno);

	/* Prepare arguments for STM-Downloader */
	sprintf(args[i = 0], "STM-Movie");
	sprintf(args[++i], "-chan=%d", cid_info.clnt_sd);
	sprintf(args[++i], "-cid=%d", cid_info.cid);
	sprintf(args[++i], "-dir=%.*s", $ASC(&dir));
	//sprintf(args[++i], "-file=Terminator.2.Judgment.Day.DC.NLT.1991.HDRip(AVC)  by Vovan366(ExKinoRay).mkv", $ASC(&cid_info.file));
	sprintf(args[++i], "-file=test_mp4.mp4", $ASC(&cid_info.file));
	sprintf(args[++i], "-start_pos=%d", cid_info.start_pos);
	sprintf(args[++i], "-delay=%d", delay);

	if ( trace )
		sprintf(args[++i], "-trace");

	/* Initialize the argv[] */
	for ( status = 0; status <= i; status++ )
		argv[status] = args[status];

	/* EOL */
	argv[++i] = NULL;
	start_movie(i, argv);

	//cid_info.state = 0;
//	$LOG(STS$K_INFO, "[#%d] Send 'stop downloading' CID %d (%d bytes)", cid_info.qi_sd, cid_info.cid, cid_sz);
//	if ( (status = send(downloader.hPipe, &cid_info, cid_sz, 0)) != cid_sz )
//		exit_flag = $LOG(STS$K_FATAL, "send(%d, %d octets) -> %d", downloader.hPipe, cid_sz, status, errno);

	pthread_exit(0);
}


/*
 *++
 *
 *  DESCRIPTION:
 *		Create a TCP server socket, bind it to specific port number
 *      and start listening for incoming TCP-connection request.
 *
 *  INPUT:
 *  	sock[out]	-	pointer to variable, which store socket descriptor
 *      port[in]	-	number of local port to which bind socket
 *
 *  OUTPUT:
 *  	Store socket descriptor
 *
 *  RETURN VALUE:
 *		Status code (See StarLet.h -> Logging facility (STS$K codes)
 *
 *--
 */
int create_and_listen(int *sock, unsigned int port)
{
struct sockaddr_in local;       /* server socket address structure  */
int on = 1;

	/*
	 * Create an TCP socket and checking that creation is success,
	 *	otherwise return bad status and save error code
	 */
	if ( ( *sock = socket(AF_INET, SOCK_STREAM, 0) ) == -1 )
		return $LOG(STS$K_FATAL, "socket() -> %d", errno);

	$IFTRACE(trace, __TFAC__ "TCP Socket %d was created", *sock);

	if ( setsockopt(*sock, SOL_SOCKET, SO_REUSEADDR, &on, sizeof(on)) == -1 )
		$LOG(STS$K_WARN, "setsockopt(%d, SO_REUSEADDR) -> %d", *sock, errno);
	else $IFTRACE(trace, __TFAC__ "setsockopt(%d, SO_REUSEADDR) :  SUCCESS", *sock);

#ifdef SO_REUSEPORT
	if ( setsockopt(*sock, SOL_SOCKET, SO_REUSEPORT, &on, sizeof(on)) == -1 )
		$LOG(STS$K_WARN, "setsockopt(%d, SO_REUSEPORT) -> %d", *sock, errno);
	else $IFTRACE(trace, __TFAC__  "setsockopt(%d, SO_REUSEPORT) :  SUCCESS", *sock);
#endif

	/*
	 * Filling local address structure
	 */
	memset(&local, 0, sizeof(local));
	local.sin_family = AF_INET;
	local.sin_addr.s_addr = INADDR_ANY;
	local.sin_port = htons(port);

	/*
	 * Trying to bind created TCP socket to specific port
	 *	if bind fails - save error code and return bad status
	 */
	if ( bind(*sock, (sockaddr*)&local, sizeof(local)) == -1 )
	{
		close(*sock);
		return $LOG(STS$K_FATAL, "bind(%d, port = %d) -> %d", *sock, port, errno);
	}

	$IFTRACE(trace, __TFAC__ "Socket %d was bound to port %d, start listening ...", *sock, port);

	/*
	 * Switching socket to listening mode
	 */
	if( listen(*sock, MAXCONNQLEN) == -1 )
	{
		close(*sock);
		return $LOG(STS$K_FATAL, "listen(%d, %d) -> %d", *sock, MAXCONNQLEN, errno);
	}

	return $LOG(STS$K_SUCCESS, "Passive socket %d has been initialized on port %d", *sock, port);
}


/*
 *++
 *
 *  DESCRIPTION:
 *		Send one of http statuses
 *
 *  INPUT:
 *      client_sock[in]	-	socket descriptor of connected client
 *		code[in]		-	code type
 *
 *  OUTPUT:
 *		NONE
 *
 *  RETURN VALUE:
 *		Status code (See StarLet.h -> Logging facility (STS$K codes)
 *
 *--
 */
int send_ans(int sd, int code)
{
int status = STS$K_SUCCESS, len;

	if ( code > $ARRSZ(http_ans) )
		return $LOG(STS$K_ERROR, "code = %d is out of range (%d)", code, $ARRSZ(http_ans));

	len = strnlen(http_ans[code], sizeof(http_ans[0]) - 1);

	if ( send(sd, http_ans[code], len, 0) != len )
		status = $LOG(STS$K_ERROR, "Send (%d, %d octets) answer (code = %d) failure -> %d", sd, len, code, errno);
	else {$IFTRACE(trace, __TFAC__ "Answer[0:%d] = \n%.*s", len, len, http_ans[code]);}

	$IFTRACE(trace, __TFAC__ "chan = %d closed", sd);
	close(sd);
	return status;
}


/*
 *++
 *
 *  DESCRIPTION:
 *		Start STM-Downloader module
 *
 *  INPUT:
 *      NONE
 *
 *  OUTPUT:
 *		NONE
 *
 *  RETURN VALUE:
 *		Status code (See StarLet.h -> Logging facility (STS$K codes)
 *
 *--
 */
int start_downloader_thread()
{
int	lsd[2];

	if ( downloader.tid )
		return STS$K_SUCCESS;

	/*
	 * [re] Create sockets pair to performs a communication between STM-Hypervisor and STM-Downloader
	 * STM-Hipervisor sd[0] -> STM-Downloader sd[1]
	 */
	if ( downloader.hPipe )
		close(downloader.hPipe);

	if ( socketpair(AF_UNIX, SOCK_SEQPACKET, 0, lsd) )
		return $LOG(STS$K_FATAL, "socketpair(AF_UNIX, SOCK_SEQPACKET) failure -> %d", errno);

	/* First SD is our, the second - Downloader's */
	downloader.hPipe = lsd[0];
	downloader.pipe_fd = lsd[1];

	/* Launch STM-Downloader module thread */
	if ( pthread_create(&downloader.tid, NULL, downloader_thread, NULL) )
		return $LOG(STS$K_FATAL, "pthread_create(STM-Downloader) failure -> %d", errno);

	return STS$K_SUCCESS;
}


/*
 *++
 *
 *  DESCRIPTION:
 *      Start STM-Agent module for requested cid
 *
 *  INPUT:
 *  	tid[out]		- 	Thread id of created STM-Agent thread
 *
 *  OUTPUT:
 *		Fill tid variable
 *
 *  RETURN VALUE:
 *		Status code (See StarLet.h -> Logging facility (STS$K codes)
 *
 *--
 */
int start_agent_thread(pthread_t *tid)
{
	if ( cid_info.type == REQ$K_STREAM )
	{
		/* Launch STM-Agent module thread */
		if (pthread_create(tid, NULL, agent_thread, NULL))
			return $LOG(STS$K_FATAL, "pthread_create(STM-Agent) failure -> %d", errno);
	}
	else if ( cid_info.type == REQ$K_MOVIE )
	{
		/* Launch STM-Movie module thread */
		if (pthread_create(tid, NULL, movie_thread, NULL))
			return $LOG(STS$K_FATAL, "pthread_create(STM-Movie) failure -> %d", errno);
	}

	/*return $LOG(STS$K_SUCCESS, "%s was started with tid = %d, sd = %d, cid = %d",
		 ((cid_info.type == REQ$K_STREAM) ? "STM-Agent" : "STM-Movie"), *tid, cid_info.clnt_sd, cid_info.cid);*/
	return STS$K_SUCCESS;
}


/*
 *++
 *
 *  DESCRIPTION:
 *      Parse received HTTP Get request from any VT
 *
 *  INPUT:
 *      client_sock[in]	-	VT session socket descriptor
 *      buf[in]			-	HTTP request need to be parsed
 *
 *  OUTPUT:
 *		NONE
 *
 *  RETURN VALUE:
 *		Status code (See StarLet.h -> Logging facility (STS$K codes)
 *
 *--
 */
int	parse_request(int clnt_sd, char* buf, int len, struct sockaddr_in *rsock)
{
int	i;
char tmp[255], *ptr, param[255], user_agent[255];

	/*
	 * PARSING HTTP HEADER OF 'GET' REQUEST
	 * Possible variants
	 *	GET /verify HTTP/1.1 ...
	 *	GET /crossdomain.xml HTTP/1.1 ...
	 *	GET /<req>?<cid=value>[&qi=<ip1,ip2,ip3,...,ipn>&<udata=value>]
	 *	GET /playlist?<cid_type>&<cid=value>[&qi=<ip1,ip2,ip3,...,ipn>&<udata=value>]
	 *
	 *		- req - /link, /stream, /movie...
	 *		- cid - target content_id number
	 *		- qi  - list of QI ip addresses (unnecessary now)
	 *		- udata
	 */

	/* Get request type and check it */
	if ( !sscanf(buf, "GET /%16[^? \n]", tmp) )
	{
		send_ans(clnt_sd, HTTP_400);
		return $LOG(STS$K_ERROR, "[#%d] Illformed request\n'%.*s'", clnt_sd, len, buf);
	}

	for (i = 0; i < REQ$K_MAX; i++)
		if ( !strncmp(tmp, $ASCPTR(&reqs[i]), $ASCLEN(&reqs[i])) )
			break;

	if ( i >= REQ$K_MAX )
	{
		send_ans(clnt_sd, HTTP_400);
		return $LOG(STS$K_ERROR, "[#%d] Unrecognized request '%.*s'",clnt_sd, len, buf);
	}

	req.req_type = i;

	$IFTRACE(trace, __TFAC__ "[#%d] Got request code %d (%.*s)",clnt_sd, req.req_type, $ASC(&reqs[req.req_type]));

	/*
	 * Get start position Range: bytes=<start_position>-
	 * If field Range is not found - it is not error, its maybe Flash Player
	 */
	if ( ptr = strstr(buf, "Range: bytes=") )
		sscanf(ptr, "Range: bytes=%d[^-\n]", &req.start_pos);

	/*
	 * Start parsing params
	 * We expect to see params in one of these forms:
	 *	...<param_name>=<param_value>...
	 *	...<param_name>="<param_value>"...
	 *	...<param_name>=%22<param_value>%22...
	 */
	sscanf(buf, "GET /%*16[^?]?%255[^\n ]", &tmp);
	for (i = 0; i < PARAMS_COUNT; i++)
	{
		if ( !(ptr = strstr(tmp, $ASCPTR(&params[i].name))) )
			continue;

		ptr += $ASCLEN(&params[i].name);

		if ( sscanf(ptr, "=%%22%255[^%%]%%22", param) ||
			 sscanf(ptr, "=\"%255[^\"]", param) ||
			 sscanf(ptr, "=%255[^& \n]", param)  )
		{
			$IFTRACE(trace, "%.*s=%s", $ASC(&params[i].name), param);

			if ( params[i].type == OPTS$K_INT )
				*((int*)params[i].ptr) = atoi(param);
			else /* OPTS$K_STR */
				$ASCLEN(params[i].ptr) = sprintf($ASCPTR(params[i].ptr), "%s", param);
		}
	}

	/* Get VT User-Agent and form VTID - <ip:port,"User-Agent"> */
	if ( (ptr = strstr(buf, "User-Agent:")) && sscanf(ptr, "User-Agent: %s[^\n]",  user_agent) )
		$ASCLEN(&req.vtid) = sprintf($ASCPTR(&req.vtid), "[%d]%s:%d,\"%s\"", 1, inet_ntoa(rsock->sin_addr), ntohs(rsock->sin_port), user_agent);
	else
		$ASCLEN(&req.vtid) = sprintf($ASCPTR(&req.vtid), "[%d]%s:%d", 1, inet_ntoa(rsock->sin_addr), ntohs(rsock->sin_port) );

	$IFTRACE(trace, __TFAC__ "[#%d] VTID[0:%u] = ('%.*s')", clnt_sd, $ASCLEN(&req.vtid), $ASC(&req.vtid) );

	switch ( req.req_type )
	{
		case REQ$K_VERIFY:
			send_ans(clnt_sd, HTTP_200);
			return SS$_SKIP_CHECKS;

		case REQ$K_CROSSDOMAIN:
			send_ans(clnt_sd, HTTP_CRSDMN);
			return SS$_SKIP_CHECKS;

		case REQ$K_MOVIE:
			if ( !req.cid || !$ASCLEN(&req.file) || !$ASCLEN(&req.torrent) )
			{
				send_ans(clnt_sd, HTTP_400);
				return $LOG(STS$K_ERROR, "[#%d] No CID/file/torrent param in request '%.*s'",clnt_sd, len, buf);
			}
			return STS$K_SUCCESS;

		case REQ$K_LINK:
		case REQ$K_STREAM:
			if ( !req.cid )
			{
				send_ans(clnt_sd, HTTP_400);
				return $LOG(STS$K_ERROR, "[#%d] No CID in request '%.*s'",clnt_sd, len, buf);
			}

			/* */
			if ( !$ASCLEN(&req.qi_ip) )
				$ASCLEN(&req.qi_ip) = sprintf(&$ASCPTR(&req.qi_ip)[$ASCLEN(&req.qi_ip)], "%.*s", $ASC(&host));

			$IFTRACE(trace, "[#%d] Requested CID = %d",clnt_sd, req.cid);
			return STS$K_SUCCESS;

		case REQ$K_PLAYLIST:
			//Send_playlist(clnt_sd, tmp);
			send_ans(clnt_sd, HTTP_200);
			return SS$_SKIP_CHECKS;
		default:
			$LOG(STS$K_ERROR,"[#%d] Illegal/unrecognized request code = %d",clnt_sd, req.req_type);
	}

	return STS$K_ERROR;
}

/*
 *++
 *
 *  DESCRIPTION:
 *		Perform connection and authentications to QI
 *
 *  INPUT:
 *		pchan[out]	-	pointer where will be store QI session channel
 *		qi_ip[in]	-	list of QI-Info IP addresses
 *
 *  OUTPUT:
 *		Save session channel
 *
 *  RETURN VALUE:
 *		Status code (See StarLet.h -> Logging facility (STS$K codes)
 *
 *--
 */
int qi_auth(int *pchan, ASC *qi_ip)
{
int  status = 0, chan = 0, port = 0;
STMQR_PDU pdu;
char  nonce[128], welcome[1024], *qi, *ctx, qilist[256] = {0}, addr[128], sport[32] = {0};
unsigned short lenwel = 0, nonlen = 0;
ILE3  in_items [] = {	{STMQR$ATTR_WELCOME, sizeof(welcome), welcome, &lenwel},
			{STMQR$ATTR_NONCE, sizeof(nonce), nonce, &nonlen},  $ILENULL};

	$IFTRACE(trace, __TFAC__ "qi_ip[0:%u] = '%.*s', peer id[0:%u] = '%.*s'",
			 $ASCLEN(&qi_ip), $ASC(qi_ip), $ASCLEN(&speer_id), $ASC(&speer_id));
	strncpy(qilist, $ASCPTR(qi_ip), $ASCLEN(qi_ip));

	/*
	 * Connect to remote server
	 */
    *pchan = 0;

    for ( status = STS$K_FATAL, ctx = NULL; ; status = STS$K_FATAL )
    {
        if ( !( qi = strtok_r(ctx ? NULL : qilist, ",", &ctx)) )
            return	$LOG(STS$K_ERROR, ctx ? "No more QI" : "Illformed QI List");

        $IFTRACE(trace, __TFAC__ "qi:%s", qi);

        addr [0] = sport[0] = '\0';

        if ( ! (status = sscanf(qi, "%127[^:\n]:%5[0-9^\n]", addr, sport)) )
            continue;
        if ( !addr[0] )
            continue;

        port = atoi(sport);
        port = port ? port : STMQR$K_PORT;

        $IFTRACE(trace, __TFAC__ "%s:%d, status = %d", addr, port, status);

        /*
         * If connection is established break loop,
         * in other case get a next IP from list and try ...
         */
        if ( 1 & (status = _stmqr$connect(&chan, addr, port, port)) )
            break;

        /* Special checking for C RTL on Android */
        if ( !ctx )
            break;
    }

    if ( !(1 & status) )
        return $LOG(status, "Cannot connect to '%s:%d'", addr, port);

    *pchan = chan;

	/*
	* I. Authentication phase
	*
	* After of connection we expect a set of attributes from server as an initiation of the authentication phase
	* We expect:
	*  Welcome message - its a just welcome message , no more
	*  NoNonce - it's has been randomly generated sequence of octets
	*/
	if ( (status = _stmqr$read_pdu(chan, &pdu, sizeof(pdu))) != STS$K_SUCCESS )
		return $LOG(STS$K_FATAL, "Error reading 'welcome', status = %d, errno = %d", status, errno);

	status = _stmqr$pdu2ile(&pdu, in_items);

#if 0
	$IFTRACE(trace, __TFAC__ "Welcome[0:%u] = '%.*s'", lenwel, lenwel, welcome);
	$IFTRACE(trace, __TFAC__ "NoOnce %u octets", nonlen);

	$DUMPHEX(nonce, nonlen);
#endif

	{ /* I.1 Generate a SHA1 digest = f(user, nonce, password) */
	char  buf[128],
	digest[SHA_DIGEST_LENGTH], snonce[SHA_DIGEST_LENGTH*2];

	unsigned  _uid = htonl(uid);
	SHA_CTX  sha;
	ILE2  out [] = {
		{STMQR$ATTR_UID, sizeof(_uid), (char*)&_uid},
		{STMQR$ATTR_DIGEST, sizeof(digest), digest},
		{STMQR$ATTR_PID, $ASCLEN(&speer_id), $ASCPTR(&speer_id)},
		$ILENULL};

	/* SHA1(UID + pwd) */
	SHA1_Init(&sha);
	SHA1_Update(&sha, buf, sprintf(buf, "%d%.*s", uid, $ASC(&pwd)));
	SHA1_Final((unsigned char*)&digest[0], &sha);
      __starlet$bin2hex(digest, buf, SHA_DIGEST_LENGTH);

	/* SHA1 (SHA1(UID + pwd) + NoOnce)  */
	SHA1_Init(&sha);
	SHA1_Update(&sha, buf, SHA_DIGEST_LENGTH * 2);

	__starlet$bin2hex(nonce, snonce, nonlen);

	SHA1_Update(&sha, snonce, nonlen * 2);
	SHA1_Final((unsigned char*)digest, &sha);

	/*
	 * Form PDU and send to network ...
	 */
	status = _stmqr$ile2pdu(&pdu, out, sizeof(pdu));
	pdu.code = STMQR$REQ_AUTH;
	if ( !(1 & (status = _stmqr$send_pdu(chan, &pdu))) )
		return status;

	/*
	 * Wait and read an answer, check Authentication condition status
	 */
	if ( !(1 & (status = _stmqr$read_pdu(chan, &pdu, sizeof(pdu)))) )
		return status;

	$IFTRACE(trace, __TFAC__ "[#%d] <-Answer: code = %08x", chan, pdu.code);
	}

	return status;
}


/*
 *++
 *
 *  DESCRIPTION:
 *		Send specific request to QI info server
 *
 *  INPUT:
 *		chan[in]	-	QI socket descriptor
 *		cid[in]		-	target cid
 *		req_type[in]-	type of sending request (LINK/START etc)
 *		vtid[in]	-	video player ID
 *		udata[in]	-	specific parameter
 *		gourl[out]	- 	an URL to be gor with default browser
 *
 *  OUTPUT:
 *		NONE
 *
 *  RETURN VALUE:
 *		Status code (See StarLet.h -> Logging facility (STS$K codes)
 *
 *--
 */
int qi_req(int chan, int cid, unsigned req_type, ASC* vtid, ASC* udata, ASC* gourl)
{
int status = 0;
unsigned short len = 0;
STMQR_PDU pdu;
unsigned _cid = htonl(cid);
ILE2  out [] ={ {STMQR$ATTR_CID, sizeof(_cid), (char*)&_cid},
		{STMQR$ATTR_VTID, $ASCLEN(vtid), $ASCPTR(vtid)},
		{STMQR$ATTR_UDATA, $ASCLEN(udata), $ASCPTR(udata)},
		$ILENULL};

	/*
	 * StartCID / LinkUID
	 * So, at this point we expect that authentication is OK,
	 * in any other case communication problem is will be take place
	 */
	status = _stmqr$ile2pdu(&pdu, out, sizeof(pdu));
	pdu.code = req_type;
	if ( !(1 & (status = _stmqr$send_pdu(chan, &pdu))) )
		return $LOG(STS$K_FATAL,"[#%d] Error sending request, status = %d, errno = %d", chan, status, errno);

	if ( !(1 & (status = _stmqr$read_pdu(chan, &pdu, sizeof(pdu)))) )
		return $LOG(STS$K_FATAL,"[#%d] Error reading answer, status = %d, errno = %d",chan, status, errno);

	$IFTRACE(trace, __TFAC__ "[#%d] <-Answer: code = %08x", chan, pdu.code);

	/*
	 * Is there Go-URL attribute ?
	 */
	if ( gourl )
	{
		ILE3  in [] = {	{STMQR$ATTR_GOURL, ASC$K_SZ, $ASCPTR(gourl), &len}, $ILENULL};

		if ( !(1 & (status = _stmqr$pdu2ile(&pdu, in))) )
			$ASCLEN(gourl) = (unsigned char) len;
	}

	return pdu.code;
}


/*
 *++
 *
 *  DESCRIPTION:
 *      Main function, start Hypervisor and accept TCP connections
 *
 *  INPUT:
 *      Command line arguments
 *
 *  OUTPUT:
 *		NONE
 *
 *  RETURN VALUE:
 *		Status code (not from StarLet.h)
 *
 *--
 */
int main(int argc, char* argv[])
{
int sock, client_sock = 0, i, status = 0, chan, ___delay = 0;
struct sockaddr_in remote;						/* client socket address structure      */
socklen_t len;									/* length of address structure          */
char buf[1024];
struct pollfd pfd = {0};
pthread_t agent_tid = 0;
ASC	gourl = {0}; //{$ASCINI("www.Torrent-TV.ru")};

    $LOG(STS$K_INFO, "Starting ... (built  at " __DATE__ " " __TIME__ " with CC " __VERSION__ ")");

	/* Process command line arguments */
	__starlet$getparams(argc, argv, optstbl);
	__starlet$setlogfile($ASCPTR(&log));
	if ( trace )
		__starlet$showparams(optstbl+2);
	else $LOG(STS$K_INFO, "Version = %.*s", $ASC(&version));

	$LOG(STS$K_INFO, "Cache dir path : %.*s", $ASC(&dir));

	/* Create torrent folder */
	status = mkdir($ASCPTR(&dir), 0777);
	if ( status && (errno != EEXIST) )
    {
        log2tray("Cache directory problem detected!");
        return $LOG(STS$K_FATAL, "Create directory '%s' failure -> %d", $ASCPTR(&dir), errno);
    }
	else $LOG(STS$K_SUCCESS, "Directory '%.*s' was opened", $ASC(&dir));

	/* Generate Peer Id */
	{unsigned	r[2];
		for (i = 1024; i && !RAND_bytes((unsigned char *) &r, sizeof(r)); i--);
		$ASCLEN(&speer_id) = (unsigned char) sprintf($ASCPTR(&speer_id), "%X%XSTMA", r[0], r[1]);}

	/* Create a passive TCP-socket */
	if ( create_and_listen(&sock, port) != STS$K_SUCCESS )
		return $LOG(STS$K_FATAL, "Error creation passive socket on port %d", port);

	/* Start downloader thread */
	if ( start_downloader_thread() != STS$K_SUCCESS )
		return $LOG(STS$K_FATAL, "Failed to start STM-Downloader");

	pfd.fd = sock;
	pfd.events = POLLIN;

	/* Main cycle of waiting incoming connection and send answer */
	for ( len = sizeof(remote), ___delay = 0; !exit_flag; len = sizeof(remote) )
	{
		/* Wait for incoming connection requests... */
		if ( poll(&pfd, 1, 1000 ) < 0)
		{
			exit_flag = $LOG(STS$K_ERROR, "poll() -> %d", errno);
			break;
		}
		else if ( !pfd.revents )
			continue;
		else if ( !(pfd.revents & POLLIN) )
		{
			$LOG(STS$K_ERROR, "pool() -> .revents = %08x", pfd.revents);
			continue;
		}

		memset(&req, 0, sizeof(req));

		/*
		 * If last request was not processed successfully - delay for some time
		 * to prevent bumping the QI with requests
		 */
		if ( ___delay )
			for (status = ___delay; status = sleep(status););

		___delay = 3;

		if ( (client_sock = accept(sock, (sockaddr *) &remote, &len)) == -1 )
			return $LOG(STS$K_FATAL, "Accepting connection failure -> %d", errno);

		$LOG(STS$K_INFO, "Accepted new connection on port %d (sd = %d) from %s:%d", port,
			 client_sock, inet_ntoa(remote.sin_addr), ntohs(remote.sin_port));

		/* Reading byte-by-byte HTTP's header up to termination sequence: <CR><LF><CR><LF> */
		for ( i = 0; i < sizeof(buf); i++ )
		{
			if ( (status = recv(client_sock, &buf[i], 1, 0)) != 1 )
			{
				status = $LOG(STS$K_ERROR, "Receiving header from client %s:%d failure -> %d",
							  inet_ntoa(remote.sin_addr), ntohs(remote.sin_port), errno);
				close(client_sock);
				$IFTRACE(trace, __TFAC__ "sd = %d closed", client_sock);
				break;
			}

			if ( (i >= 4) && (buf[i - 3] == '\r') && (buf[i - 2] == '\n')
				&& (buf[i - 1] == '\r') && (buf[i] == '\n') )
			{
				buf[i] = '\0';
				status = STS$K_SUCCESS;
				break;
			}
		}

		/* Any error while reading header - it is not fatal, skip request */
		if ( status == STS$K_ERROR )
			continue;

		$IFTRACE(trace, __TFAC__ "[#%d] Received from client buf[0:%u]\n%.*s", client_sock, i, i, buf);

		/* Parse URL request */
		if ( ((status = parse_request(client_sock, buf, i, &remote)) != STS$K_SUCCESS) || (status == SS$_SKIP_CHECKS) )
			continue;

		/* LINK UID request */
		if ( req.req_type == REQ$K_LINK )
		{
			if ( qi_auth(&chan, &req.qi_ip) != STS$K_SUCCESS )
			{
                log2tray("Authentication error, check Login/Password or Network Connection");
				$LOG(STS$K_ERROR, "Authentication to QI failed");
				send_ans(client_sock, HTTP_401);
				continue;
			}

			if ( qi_req(chan, req.cid, STMQR$REQ_LINKUID, &req.vtid, &req.udata, NULL) != STS$K_SUCCESS )
			{
                log2tray("Error linking UID, contact support");
				$LOG(STS$K_INFO, "[#%d] Error Link UID %d", chan, req.cid);
				send_ans(client_sock, HTTP_500);
				close(chan);
				continue;
			}

            log2tray("UID has been linked successfully");
			$LOG(STS$K_SUCCESS, "Link UID %d SUCCESS", req.cid);
			send_ans(client_sock, HTTP_200);
            ___delay = 0;
			continue;
		}

		/* Stop previous agent thread */
		stop_agent(STS$K_SUCCESS);
		pthread_join(agent_tid, 0);

		/* MOVIE request */
		if ( req.req_type == REQ$K_MOVIE )
		{
			/* Save information about new requested cid */
			cid_info.type 		= req.req_type;
			cid_info.cid		= req.cid;
			cid_info.state		= 1;
			cid_info.start_pos 	= req.start_pos;
			cid_info.qi_sd		= -1;					// unused in Movie request
			cid_info.qi_ip 		= {0};					// unused in Movie request
			cid_info.file 		= req.file;
			cid_info.torrent 	= req.torrent;
			cid_info.clnt_sd 	= client_sock;

			$LOG(STS$K_INFO, "MOVIE request does not implemented yet");
			continue;
		}

		/* STREAM request */
		if ( req.req_type == REQ$K_STREAM )
		{
			/* Opening QI session */
			if ( qi_auth(&chan, &req.qi_ip) != STS$K_SUCCESS )
			{
                log2tray("Authentication error, check Login/Password or Network Connection");
				$LOG(STS$K_ERROR, "Authentication to QI failed");
				send_ans(client_sock, HTTP_401);
				continue;
			}

			/* Sent START_CID request to QI */
			if ( qi_req(chan, req.cid, STMQR$REQ_STARTCID, &req.vtid, &req.udata, &gourl) != STS$K_SUCCESS )
			{
                log2tray("CID=%d is not accessible, try later", req.cid );
				$LOG(STS$K_INFO, "[#%d] Error Start CID %d", chan, req.cid);
				close(chan);
				send_ans(client_sock, HTTP_403);
				continue;
			}

			/* Save information about new requested cid */
			cid_info.type 		= req.req_type;
			cid_info.cid		= req.cid;
			cid_info.state		= 1;
			cid_info.start_pos 	= -1;				// unused in Stream request
			cid_info.qi_sd		= chan;
			cid_info.qi_ip 		= req.qi_ip;
			cid_info.file 		= {0};				// unused in Stream request
			cid_info.torrent 	= {0};				// unused in Stream request
			cid_info.clnt_sd 	= client_sock;
		}

		if ( start_agent_thread(&agent_tid) != STS$K_SUCCESS )
		{
			exit_flag = $LOG(STS$K_FATAL, "Start STM-Agent failure");
			close(client_sock);
			$IFTRACE(trace, __TFAC__ "sd = %d closed", client_sock);
			continue;
		}

		if ($ASCLEN(&gourl))
			log2tray("Start streaming CID=%d (http://%.*s)", req.cid, $ASC(&gourl));
		else log2tray("Start streaming CID=%d", req.cid);

		/*
		 * We reach this point in successfull processed request,
		 * prevent bumping the Hypervisor by requests ...
		 */
		___delay = 0;
	}

	pthread_join(downloader.tid, 0);
	pthread_join(agent_tid, 0);
	close(sock);
	return $LOG(exit_flag, "STM-Hypervisor stopped, socket = %d closed", sock);
}


/*
 * Interface between Java and C layers
 */
#include <jni.h>
extern "C"
{
jint Java_com_noxbit_noxbitengine_NoxBitService_startHypervisor(JNIEnv *env, jobject instance, jstring path)
{
	int argc = 0;
	char params[16][FILENAME_MAX], *argv[16], *config = NULL;

	sprintf(argv[argc] = params[0], "STM-Hypervisor");

	config = (char *) env->GetStringUTFChars(path, NULL);
	if ( config != NULL )
	{
		sprintf(argv[++argc] = params[1], "-config=%s", config);
		$LOG(STS$K_INFO, "Config path: %s", config);
	}
	env->ReleaseStringUTFChars(path, config);

	argv[++argc] = NULL;

	return main(argc, argv);;
}


void Java_com_noxbit_noxbitengine_NoxBitService_stopHypervisor(JNIEnv *env, jobject instance)
{

	$IFTRACE(trace, __TFAC__ "Stopping Engine...");
	stop_downloader(STS$K_SUCCESS);
	stop_agent(STS$K_SUCCESS);
	stop_movie(STS$K_SUCCESS);
	exit_flag = STS$K_SUCCESS;
}


jstring Java_com_noxbit_noxbitengine_NoxBitService_getMessage(JNIEnv *env, jobject instance)
{
ASC msg = {0};
jstring result = NULL;

    pthread_mutex_lock(&log_mtx);
	if ( !log_queue.empty() )
    {
        msg = log_queue.front();
        log_queue.pop();
    }
	pthread_mutex_unlock(&log_mtx);

	if ( $ASCLEN(&msg) )
        result = env->NewStringUTF($ASCPTR(&msg));

	return result;
}

}
