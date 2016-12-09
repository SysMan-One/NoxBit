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
#include <jni.h>
#include <stdio.h>
#include <string.h>
#include <stdlib.h>
#include <errno.h>
#include <fcntl.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <arpa/inet.h>
#include <pthread.h>
#include <openssl/sha.h>

#include <list>

/*
 * Defines and includes for enable extend trace and logging
 */
#define		__TRACE__				/* Enable $TRACE facility macro			*/
#define		__FAC__	"HPVIS"			/* Faclitity prefix for the $LOG stuff	*/
#define		__TFAC__ __FAC__ ": "	/* Special prefix for $TRACE			*/
#include	"StarLet.h"				/* Trace and logging utils				*/
#include	"STM-QInfo.h"			/* Query TI module						*/

#define		MAXCONNQLEN	135

struct _req
{
	int	req_type,
		cid,
		start_pos;
	ASC	qi_ip,
		udata,
		vtid;
	// Add here future params;
} req;

/*
 * Names of HTTP request params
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

/*
 * Names of URL params
 */
#define PARAMS_COUNT	3
OPTS params[PARAMS_COUNT] = 
{
	{$ASCINI("cid"),	&req.cid,	0,						OPTS$K_INT},
	{$ASCINI("qi"),		&req.qi_ip,	sizeof(req.qi_ip.sts),	OPTS$K_STR},	
	{$ASCINI("udata"),	&req.udata,	sizeof(req.udata.sts),	OPTS$K_STR}
};

/*
 * HTTP responses
 */
#define HTTP_200        0
#define HTTP_400		1
#define HTTP_401		2
#define HTTP_401_AUTH	3
#define HTTP_403		4
#define HTTP_408		5
#define HTTP_500		6
#define HTTP_CRSDMN		7
const char http_ans [8][512] = {
{"HTTP/1.1 200 OK\r\n"
"Version: HTTP/1.1\r\n"
"Access-Control-Allow-Origin: *\r\n"
"\r\n"},

{"HTTP/1.1 400 Bad Request\r\n"
"Version: HTTP/1.1\r\n"
"Access-Control-Allow-Origin: *\r\n"
"\r\n"},

{"HTTP/1.1 401 Unauthorized\r\n"
"Version: HTTP/1.1\r\n"
"Access-Control-Allow-Origin: *\r\n"
"\r\n"},

{"HTTP/1.1 401 Unauthorized\r\n"
"Version: HTTP/1.1\r\n"
"Access-Control-Allow-Origin: *\r\n"
"WWW-Authenticate: Digest realm=\"StarLet-TV/Peer-Agent/X.01/Build at " __DATE__ " " __TIME__ "\", nonce=\"8b84a3b789283a8bea8da7fa7d41f08b\"\r\n"
"\r\n"},

{"HTTP/1.1 403 Forbidden\r\n"
"Version: HTTP/1.1\r\n"
"Access-Control-Allow-Origin: *\r\n"
"\r\n"},

{"HTTP/1.1 408 Request Timeout\r\n"
"Version: HTTP/1.1\r\n"
"Access-Control-Allow-Origin: *\r\n"
"\r\n"},

{"HTTP/1.1 500 Internal PeerAgent Error\r\n"
"Version: HTTP/1.1\r\n"
"Access-Control-Allow-Origin: *\r\n"
"\r\n"},

{"HTTP/1.1 200 OK\r\n"
"Version: HTTP/1.1\r\n"
"Access-Control-Allow-Origin: *\r\n"
"Cache-Control: max-age=1209600\r\n"
"Connection: keep-alive\r\n"
"Content-Type: text/xml\r\n"
"Server: StarLet-TV/Peer-Agent/X.01/Build at " __DATE__ " " __TIME__ "\r\n"
"\r\n"
"<?xml version=\"1.0\"?>\r\n"
"<!DOCTYPE cross-domain-policy SYSTEM \"http://www.adobe.com/xml/dtds/cross-domain-policy.dtd\">\r\n"
"<cross-domain-policy>\r\n"
"<allow-access-from domain=\"*\"/>\r\n"
"</cross-domain-policy>"}};

const size_t http_ans_sz = $ARRSZ(http_ans);
char m3u8_ans[1024], path[FILENAME_MAX];
int m3u8_len;

#define RSTCOUNT        13		/* Count of trying of restarting Downloader		*/

/*
 * Global configuration parameters
 */
static int		port = 6689,				/* Port for accept local connections			*/
				uid = 92998965;				/* Default anonymous UID for authentication		*/
		/* A host address for communication with QI		*/
static ASC		host = {$ASCINI("50.7.141.10,185.74.220.78")},
		/* A directory root to keep accumulated files	*/
				dir = {$ASCINI("/storage/emulated/0/Download/vcache")},
		/* Default password for anonymous UID			*/
				pwd = {$ASCINI("sharmanka135")},
		/* Path to config file							*/
				config = {0};

static time_t			keep = 120;			/* A time to keep torrent/*.dat files in seconds		*/
static unsigned int	trace = 0,				/* Produce extensible diagnostic output					*/
				port_min = 6881,			/* Bottom border of rang listen ports for libTorrent	*/
				port_max = 6889,			/* Top border of rang listen ports for libTorrent		*/
				time_update = 7,			/* Interval for update torrent files on RPC				*/
				delay = 3;					/* Delay in seconds before start streaming				*/
static OPTS optstbl [] =
{
		{$ASCINI("config"),		&config,		sizeof(config.sts),	OPTS$K_CONF},
		{$ASCINI("uid"),		&uid,			0,					OPTS$K_INT},
		{$ASCINI("pwd"),		&pwd,			sizeof(pwd.sts),	OPTS$K_STR},
		{$ASCINI("port"),		&port,			0,					OPTS$K_INT},
		{$ASCINI("host"),		&host,			sizeof(host.sts),	OPTS$K_STR},
		{$ASCINI("dir"),		&dir,			sizeof(dir.sts),	OPTS$K_STR},
		{$ASCINI("keep"),		&keep,			0,					OPTS$K_INT},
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
	int	cid,						/* Content_id									*/
		chan,						/* QI socket descriptor							*/
		state;						/* 1 - CID is active							*/
	ASC	qi_ip;						/* List of QI ip addresses						*/

	std::list<pthread_t> agents;	/* Count of associated STM-Agent threads		*/
} CID;
#pragma	pack(pop)

static const int cid_sz = offsetof(CID, agents);	/* A length of the data to be send over pipe to Downloader	*/

static std::list<CID> cids;				/* Contains list of content_ids and associated Agents processes	*/
pthread_mutex_t cids_lock = PTHREAD_MUTEX_INITIALIZER;

/*
 * Contains information about STM-Downloader process
 */
struct __downloader
{
	pthread_t tid;					/* Pid of process							*/
	int	hPipe;						/* Named Pipe Handle						*/
} downloader;

pthread_cond_t rest_dloader_sign = PTHREAD_COND_INITIALIZER;
pthread_mutex_t rest_mutex = PTHREAD_MUTEX_INITIALIZER;

static int exit_flag = 0;				/* Global working flag						*/

extern int start_downloader(int argc, char* argv[]);

#ifdef __cplusplus
extern "C"
{
#endif
extern int start_agent(int argc, char* argv[]);
#ifdef __cplusplus
}
#endif


void* downloader_thread(void *arg)
{
int	i, status, pipe_fd = *(int*)arg;
char args[16][FILENAME_MAX], *argv[16];

	free(arg);

	/* Prepare arguments for STM-Downloader */
	sprintf(args[i = 0], "STM-Downloader");
	sprintf(args[++i], "-dir=%.*s", $ASC(&dir));
	sprintf(args[++i], "-pipe_fd=%d", pipe_fd);
	sprintf(args[++i], "-keep=%d", keep);
	sprintf(args[++i], "-time_update=%d", time_update);
	sprintf(args[++i], "-uid=%d", uid);
	sprintf(args[++i], "-pwd=%.*s", $ASC(&pwd));

	if ( trace )
		sprintf(args[++i], "-trace");

	/* Initialize the argv[] */
	for (status = 0; status <= i; status++)
		argv[status] = args[status];

	/* EOL */
	argv[++i] = NULL;

	start_downloader(i, argv);
	pthread_cond_signal(&rest_dloader_sign);
	pthread_exit(NULL);
}


void* agent_thread(void *arg)
{
int	i, status, chan, cid, tid;
char args[16][FILENAME_MAX], *argv[16], *tmp = (char*)arg;

	tid = pthread_self();
	memcpy(&chan, tmp, sizeof(int));
	memcpy(&cid, &tmp[sizeof(int)], sizeof(int));
	free(arg);

	$LOG(STS$K_INFO, "Agent thread started, TID = %d, chan = %d, cid = %d", tid, chan, cid);

	/* Prepare arguments for STM-Downloader */
	sprintf(args[i = 0], "STM-Agent");
	sprintf(args[++i], "-chan=%d", chan);
	sprintf(args[++i], "-cid=%d", cid);
	sprintf(args[++i], "-dir=%.*s", $ASC(&dir));
	sprintf(args[++i], "-delay=%d", delay);

	if ( trace )
		sprintf(args[++i], "-trace");

	/* Initialize the argv[] */
	for(status = 0; status <= i; status++)
		argv[status] = args[status];

	/* EOL */
	argv[++i] = NULL;

	start_agent(i, argv);

	close(chan);

	pthread_mutex_lock(&cids_lock);
	/*
	 * Find process with specific Handle in list of cids and delete
	 */
	for (std::list<CID>::iterator pcid = cids.begin(); pcid != cids.end(); ++pcid)
	{
		for (std::list<pthread_t>::iterator ptid = pcid->agents.begin(); ptid != pcid->agents.end(); ++ptid)
		{
			if ( status = (tid == *ptid) )
			{
				pcid->agents.erase(ptid);
				break;
			}
		}

		/*
         * If no more agents associated with cid, sent it to Downloader and stop
         */
		if ( status && pcid->agents.empty() )
		{
			$IFTRACE(trace, __TFAC__ "QI chan = %d closed", pcid->chan);
			close(pcid->chan);
			pcid->state = 0;
			$LOG(STS$K_INFO, "[#%d] Send 'stop downloading' CID %d (%d bytes)", pcid->chan, pcid->cid, cid_sz);
			if ( (status = send(downloader.hPipe, &(*pcid), cid_sz, 0)) != cid_sz )
			{
				exit_flag = $LOG(STS$K_FATAL, "send(%d, %d octets) -> %d", downloader.hPipe, cid_sz, status, errno);
				break;
			}

			cids.erase(pcid);
			break;
		}
			/*
			 * It means that we delete stopped process handle from associated CID
			 * but exist another processes
			 */
		else if ( status )
			break;
	}
	pthread_mutex_unlock(&cids_lock);
	$LOG(STS$K_INFO, "Agent thread stopped, TID = %d, chan = %d, cid = %d", tid, chan, cid);
	pthread_exit(NULL);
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
		return $LOG(STS$K_FATAL, "socket() -> ", errno);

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
char *pipe_fd = NULL;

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

	/* Allocate memory for second SD */
	if ( (pipe_fd = (char*)malloc(sizeof(int))) != NULL )
		memcpy(pipe_fd, &lsd[1], sizeof(int));
	else return $LOG(STS$K_FATAL, "malloc(pipe_fd) failure -> %d", errno);

	/* Launch STM-Downloader module thread */
	if ( pthread_create(&downloader.tid, NULL, downloader_thread, pipe_fd) )
	{
		free(pipe_fd);
		return $LOG(STS$K_FATAL, "pthread_create(STM-Downloader) failure -> %d", errno);
	}

	return STS$K_SUCCESS;
}


/*
 *++
 *
 *  DESCRIPTION:
 *		Monitor for Downloader process - restart Downloader if it was broken/stopped
 *		(processed in separate thread)
 *
 *  INPUT:
 *      NONE
 *
 *  OUTPUT:
 *		NONE
 *
 *  RETURN VALUE:
 *		always NULL
 *
 *--
 */
void* downloader_monitor(void *arg)
{
int status, dwld_rest_count = 0;
struct timespec stime = {0, 0}, etime = {0, 0}, delta = {2, 0};

	$LOG(STS$K_SUCCESS, "STM-Downloader monitor was started");

	/*
	 * Set condition attributes
	 */
#ifndef HAVE_PTHREAD_COND_TIMEDWAIT_MONOTONIC
	pthread_condattr_t condattr;	/* Attributes for monitor condition */
	if ( status = pthread_condattr_init(&condattr) )
		exit_flag = $LOG(STS$K_ERROR, "Monitor pthread_condattr_init() -> %d", status);
	else if ( status = pthread_condattr_setclock(&condattr, CLOCK_MONOTONIC) )
		exit_flag = $LOG(STS$K_ERROR, "Monitor pthread_condattr_setclock() -> %d", status);
	else if ( status = pthread_cond_init(&rest_dloader_sign, &condattr) )
		exit_flag = $LOG(STS$K_ERROR, "Monitor pthread_cond_init() -> %d", status);
	else $IFTRACE(trace, __TFAC__ "Monitor condition attributes were set");
#endif

	while ( !exit_flag )
	{
		if ( status = clock_gettime(CLOCK_MONOTONIC, &stime) )
			$LOG(STS$K_ERROR, "clock_gettime() -> %d", status);

		__starlet$add_time(&stime, &delta, &etime);

		pthread_mutex_lock(&rest_mutex);
#ifdef  HAVE_PTHREAD_COND_TIMEDWAIT_MONOTONIC
		status = pthread_cond_timedwait_monotonic(&rest_dloader_sign, &rest_mutex, &etime);
#else
		status = pthread_cond_timedwait(&rest_dloader_sign, &rest_mutex, &etime);
#endif
		pthread_mutex_unlock(&rest_mutex);

		if ( status && (status != ETIMEDOUT) )
		{
			exit_flag = $LOG(STS$K_ERROR, "pthread_cond_timedwait() -> %d", status);
			break;
		}
		else if ( status == ETIMEDOUT )
			continue;

		$LOG(STS$K_ERROR, "STM-Downloader was stopped, trying to restart...");

		/*
		 * Downloader was stopped, trying to restart
		 */
		pthread_mutex_lock(&rest_mutex);
		for (dwld_rest_count++; dwld_rest_count <= RSTCOUNT; dwld_rest_count++)
		{
			if ( start_downloader_thread() == STS$K_SUCCESS )
			{
				dwld_rest_count = 0;
				break;
			}

			$LOG(STS$K_ERROR, "Failed to restart STM-Downloader, retry in 1 seconds (%d/13)", dwld_rest_count);
			sleep(1);
		}
		pthread_mutex_unlock(&rest_mutex);

		if ( dwld_rest_count > RSTCOUNT )
		{
			exit_flag = $LOG(STS$K_ERROR, "Failed to restart STM-Downloader %d times, aborting...", dwld_rest_count-1);
			continue;
		}

		/*
		 * Send all cids via Unix Domain Sockets
		 */
		pthread_mutex_lock(&cids_lock);
		for (std::list<CID>::iterator pcid = cids.begin(); pcid != cids.end(); ++pcid)
		{
			$LOG(STS$K_INFO, "[#%d] Send 'start downloading' CID %d (%d bytes)", pcid->chan, pcid->cid, cid_sz);
			if ( (status = send(downloader.hPipe, &(*pcid), cid_sz, 0)) != cid_sz )
			{
				exit_flag = $LOG(STS$K_FATAL, "send(%d, %d bytes) CID %d failure (%d bytes) -> %d, errno = %d", pcid->cid, cid_sz, status, errno);
				break;
			}
		}
		pthread_mutex_unlock(&cids_lock);
	}

	$LOG(exit_flag, "STM-Downloader monitor was stopped");
}


/*
 *++
 *
 *  DESCRIPTION:
 *      Start STM-Agent module for requested cid
 *
 *  INPUT:
 *  	tid[out]		- 	Thread id of created STM-Agent thread
 *      client_sock[in] -	Vt session socket descriptor
 *      cid[in]			-	Requested cid
 *      agent_type[in] 	-	STM-Agent or STM-Movie
 *      start_pos[in]	- 	Starting position of stream
 *
 *  OUTPUT:
 *		Fill tid variable
 *
 *  RETURN VALUE:
 *		Status code (See StarLet.h -> Logging facility (STS$K codes)
 *
 *--
 */
int start_agent_thread(pthread_t *tid, int client_sock, int cid, int agent_type, int start_pos)
{
char *args;

	/* Allocate memory for socket descriptor and cid */
	args = (char*)malloc(2*sizeof(int));
	memcpy(args, &client_sock, sizeof(int));
	memcpy(&args[sizeof(int)], &cid, sizeof(int));

	/* Launch STM-Agent module thread */
	if ( pthread_create(tid, NULL, agent_thread, args) )
	{
		free(args);
		return $LOG(STS$K_FATAL, "pthread_create(STM-Agent) failure -> %d", errno);
	}

	return $LOG(STS$K_SUCCESS, "%s was started with tid = %d, sd = %d, cid = %d",
		 ((agent_type == REQ$K_STREAM) ? "STM-Agent" : "STM-Movie"), *tid, client_sock, cid);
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
int parse_request(int client_sock, char* buf)
{
int i;
char tmp[255], *ptr, param[255];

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

	/*
	 * Get request type and check it
	 */
	if ( !sscanf(buf, "GET /%16[^? \n]", tmp) )
	{
		send_ans(client_sock, HTTP_400);
		return STS$K_ERROR;
	}

	for (i = 0; i < REQ$K_MAX; i++)
		if ( !strncmp(tmp, $ASCPTR(&reqs[i]), $ASCLEN(&reqs[i])) )
			break;

	$LOG(STS$K_INFO, "Request = %.*s", $ASC(&reqs[req.req_type = i]));

	/*
	 * BAD Request
	 */
	if ( i >= REQ$K_MAX )
	{
		send_ans(client_sock, HTTP_400);
		return STS$K_ERROR;
	}	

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

	switch ( req.req_type )
	{
		case REQ$K_VERIFY:
			send_ans(client_sock, HTTP_200);
			return STS$K_WARN;

		case REQ$K_CROSSDOMAIN:
			send_ans(client_sock, HTTP_CRSDMN);
			return STS$K_WARN;

		case REQ$K_LINK: case REQ$K_STREAM: case REQ$K_MOVIE:
			if ( !req.cid )
			{
				send_ans(client_sock, HTTP_400);
				return STS$K_ERROR;
			}

			/*
			 * Add additional QI ip`s
			 */ 
			if ( $ASCLEN(&req.qi_ip) )
				$ASCPTR(&req.qi_ip)[$ASCLEN(&req.qi_ip)++] = ',';

			$ASCLEN(&req.qi_ip) += sprintf(&$ASCPTR(&req.qi_ip)[$ASCLEN(&req.qi_ip)], "%.*s", $ASC(&host));			

			$LOG(STS$K_INFO, "Requested CID = %d", req.cid);
			return STS$K_SUCCESS;

		case REQ$K_PLAYLIST:
			//Send_playlist(client_sock, tmp);
			send_ans(client_sock, HTTP_200);
			return STS$K_WARN;
	}	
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
int qi_auth (int *pchan, ASC *qi_ip)
{
int  status = 0, chan = 0, port = 0;
struct sockaddr_in  lsock;
STMQR_PDU pdu;
char  nonce[128], welcome[1024], *qi, *ctx, qilist[256] = {0}, addr[128], sport[32] = {0};
unsigned short lenwel = 0, nonlen = 0;
ILE3  in_items [] = {	{STMQR$ATTR_WELCOME, sizeof(welcome), welcome, &lenwel},
			{STMQR$ATTR_NONCE, sizeof(nonce), nonce, &nonlen},  $ILENULL};

	$IFTRACE(trace, __TFAC__ "qi_ip[0:%u] = '%.*s'", $ASCLEN(qi_ip), $ASC(qi_ip) );
	strncpy(qilist, $ASCPTR(qi_ip), $ASCLEN(qi_ip));

	/*
	 * Connect to remote server
	 */
	*pchan = 0;

	for ( status = STS$K_FATAL, ctx = NULL; ; status = STS$K_FATAL )
	{
		if ( !( qi = strtok_r(ctx ? NULL : qilist, ",", &ctx)) )
			return	STS$K_ERROR;

		$IFTRACE(trace, __TFAC__ "qi:%s", qi);

		if ( ! (status = sscanf(qi, "%127[^:\n]:%5[0-9^\n]", addr, sport)) )
			continue;
		if ( !addr[0] )
			continue;

		port = atoi(sport);
		port = port ? port : STMQR$K_PORT;

		$IFTRACE(trace, __TFAC__ "%s:%d, status = %d", addr, port, status);

		if ( (status = _stmqr$connect(&chan, &lsock, addr, port, port)) == STS$K_SUCCESS )
			break;
	}

	if ( status != STS$K_SUCCESS )
		return status;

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
		{STMQR$ATTR_DIGEST, sizeof(digest), digest}, $ILENULL };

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
 *		req_type[in]	-	type of sending request (LINK/START etc)
 *		vtid[in]	-	video player ID
 *		udata[in]	-	specific parameter
 *
 *  OUTPUT:
 *		NONE
 *
 *  RETURN VALUE:
 *		Status code (See StarLet.h -> Logging facility (STS$K codes)
 *
 *--
 */
int qi_req (int chan, int cid, unsigned req_type, ASC vtid, ASC udata)
{
int status = 0;
STMQR_PDU pdu;
unsigned _cid = htonl(cid);
ILE2  out [] ={ {STMQR$ATTR_CID, sizeof(_cid), (char*)&_cid},
		{STMQR$ATTR_VTID, $ASCLEN(&vtid), $ASCPTR(&vtid)},
		{STMQR$ATTR_UDATA, $ASCLEN(&udata), $ASCPTR(&udata)},
		$ILENULL};

	/*
	 * StartCID / LinkUID
	 * So, at this point we expect that authentication is OK,
	 * in any other case communication problem is will be take place
	 */
	status = _stmqr$ile2pdu(&pdu, out, sizeof(pdu));
	pdu.code = req_type;
	if ( (status = _stmqr$send_pdu(chan, &pdu)) != STS$K_SUCCESS )
		return $LOG(STS$K_FATAL," Error sending request, status = %d, errno = %d", status, errno);

	if ( !(1 & (status = _stmqr$read_pdu(chan, &pdu, sizeof(pdu)))) )
		return $LOG(STS$K_FATAL," Error reading answer, status = %d, errno = %d", status, errno);

	status = pdu.code;

	$LOG(STS$K_INFO, "<-Answer: code = %08x", status);

	return status;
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
int sock, client_sock = 0, i, status = 0, chan;
struct sockaddr_in remote;						/* client socket address structure      */
socklen_t len;									/* length of address structure          */
char buf[1024], *tmp, user_agent[255];
pthread_t dwnldr_tid, agent_tid;				/* Monitor of Downloader process		*/

	$LOG(STS$K_SUCCESS, "STM-Hypervisor started");

	/*
	 * Process command line arguments
	 */
	__starlet$getparams(argc, argv, optstbl);
	__starlet$showparams(optstbl+1);

	exit_flag = 0;

	/*
	 * Get path of modules
	 */
	if ( readlink("/proc/self/exe", path, sizeof(path)) != -1 )
	{
		tmp = strrchr(path, __PATH_SEPARATOR);
		*tmp = '\0';
		$IFTRACE(trace, __TFAC__, "Path to module : %s", path);
	}
	else
	{
		$LOG(STS$K_ERROR, "readlink(\"/proc/self/exe\") -> %d", errno);
		sprintf(path, "./");
	}

	/*
	 * Construct a path for directory
	 */
	if ( !$ASCLEN(&dir) )
		$ASCLEN(&dir) = sprintf($ASCPTR(&dir), "%s/vcache", path);

	$LOG(STS$K_INFO, "Cache dir path : %.*s", $ASC(&dir));

	/*
	 * Create torrent folder
	 */
	status = mkdir($ASCPTR(&dir), 0777);
	if ( status && (errno != EEXIST) )
		return $LOG(STS$K_FATAL, "Create directory '%s' failure -> %d", $ASCPTR(&dir), errno);
	else $LOG(STS$K_SUCCESS, "Directory '%.*s' was created", $ASC(&dir));

	/*
	 * Start downloader process
	 */
	if ( start_downloader_thread() != STS$K_SUCCESS )
		return $LOG(STS$K_FATAL, "Failed to start STM-Downloader");

	/*
	 * Start downloader monitor
	 */
	if ( pthread_create(&dwnldr_tid, NULL, downloader_monitor, NULL) )
		return $LOG(STS$K_FATAL, "Starting downloader monitor failure -> %d", errno);

	/*
	 * Create a passive TCP-socket
	 */
	if ( create_and_listen(&sock, port) != STS$K_SUCCESS )
		return $LOG(STS$K_FATAL, "Error creation passive socket on port %d", port);

	/*
	 * Main cycle of waiting incoming connection and send answer
	 */
	for (len = sizeof(remote) ; !exit_flag ; len = sizeof(remote))
	{
		CID cid_info;
		memset(&req, 0, sizeof(req));

		/*
		 * Wait and accept incoming connections requests
		 */
		if ( ( client_sock = accept(sock, (sockaddr*)&remote, &len) ) == -1 )
			return $LOG(STS$K_FATAL, "Accepting connection failure -> %d", errno);

		$LOG(STS$K_INFO, "Accepted new connection on port %d (sd = %d) from %s:%d", port, client_sock,
				inet_ntoa(remote.sin_addr), ntohs(remote.sin_port));

		/*
		 * Reading byte-by-byte HTTP's header up to termination sequence: <CR><LF><CR><LF>
		 */
		for (i = 0; i < sizeof(buf); i++ )
		{
			if ( (status = recv(client_sock, &buf[i], 1, 0)) != 1 )
			{
				status = $LOG(STS$K_ERROR, "Receiving header from client %s:%d failure -> %d",
					    inet_ntoa(remote.sin_addr), ntohs(remote.sin_port), errno);
				close(client_sock);
				$IFTRACE(trace, __TFAC__ "sd = %d closed", client_sock);
				break;
			}

			if ( ( i >= 4 ) && ( buf[i-3] == '\r' ) && ( buf[i-2] == '\n' )
					&& ( buf[i-1] == '\r' ) && ( buf[i] == '\n' ) )
			{
				buf[i] = '\0';
				break;
			}
		}

		/*
		 * Any error while reading header - it is not fatal, skip request
		 */
		if ( status == STS$K_ERROR )
		{
			close(client_sock);
			$IFTRACE(trace, __TFAC__ "sd = %d closed", client_sock);
			continue;
		}

		$IFTRACE(trace, __TFAC__ "[#%d] Received from client buf[0:%u]\n%.*s", client_sock, i, i, buf);

		/*
		 * Parse URL request
		 */
		if ( parse_request(client_sock, buf) != STS$K_SUCCESS )
			continue;

		/*
		 * Get VT User-Agent and form VTID - <ip:port,"User-Agent">
		 */
		if ( (tmp = strstr(buf, "User-Agent:")) && sscanf(tmp, "User-Agent: %s[^\n]",  user_agent) )
			$ASCLEN(&req.vtid) = sprintf($ASCPTR(&req.vtid), "%s:%d,\"%s\"", inet_ntoa(remote.sin_addr), ntohs(remote.sin_port), user_agent);

		/*
		 * LINK UID request
		 */
		if ( req.req_type == REQ$K_LINK )
		{
			if ( qi_auth(&chan, &req.qi_ip) != STS$K_SUCCESS )
			{
				$LOG(STS$K_ERROR, "Authentication to QI failed");
				send_ans(client_sock, HTTP_401);
				continue;
			}

			if ( qi_req(chan, req.cid, STMQR$REQ_LINKUID, req.vtid, req.udata) != STS$K_SUCCESS )
			{
				$LOG(STS$K_INFO, "[#%d] Error Link UID %d", chan, req.cid);
				send_ans(client_sock, HTTP_500);
				close(chan);
				continue;
			}

			$LOG(STS$K_SUCCESS, "Link UID %d SUCCESS", req.cid);
			send_ans(client_sock, HTTP_200);
			continue;
		}

		/* LOGIN request already processed in parse_request function */

		/*
		 * STREAM request
		 */
		if ( (req.req_type != REQ$K_STREAM) && (req.req_type != REQ$K_MOVIE) )
			continue;

		/*
		 * Start STM-Agent process
		 */
		if ( (status = start_agent_thread(&agent_tid, client_sock, req.cid, REQ$K_STREAM, req.start_pos)) != STS$K_SUCCESS )
		{
			exit_flag = $LOG(STS$K_FATAL, "Start STM-Agent failure");
			close(client_sock);
			$IFTRACE(trace, __TFAC__ "sd = %d closed", client_sock);
			continue;
		}

		/*
		 * Add started agent to associated cid and continue listening or connect to QI and start downloading new cid
		 */
		status = 0;
		pthread_mutex_lock(&cids_lock);
		for (std::list<CID>::iterator pcid = cids.begin(); pcid != cids.end(); ++pcid)
		{
			if ( status = (pcid->cid == req.cid) )
			{
				/*
				 * If requested cid is already exist in list, just add Agent`s thread id to cids list
				 */
				pcid->state = 1;
				pcid->agents.push_back(agent_tid);
				break;
			}
		}
		pthread_mutex_unlock(&cids_lock);

		if ( status )
			continue;

		/*
		 * Opening QI session
		 */
		if ( qi_auth(&chan, &req.qi_ip) != STS$K_SUCCESS )
		{
			$LOG(STS$K_ERROR, "Authentication to QI failed");
			send_ans(client_sock, HTTP_401);
			pthread_kill(agent_tid, 0);
			continue;
		}

		/*
		 * Sent START_CID request to QI
		 */
		if ( qi_req(chan, req.cid, STMQR$REQ_STARTCID, req.vtid, req.udata) != STS$K_SUCCESS )
		{
			$LOG(STS$K_INFO, "[#%d] Error Start CID %d", chan, req.cid);
			close(chan);
			send_ans(client_sock, HTTP_403);
			pthread_kill(agent_tid, 0);
			continue;
		}

		/*
		 * Prepare CID information for adding to list of cids
		 */
		cid_info.state	= 1;
		cid_info.cid	= req.cid;
		cid_info.chan	= chan;
		cid_info.qi_ip	= req.qi_ip;
		cid_info.agents.push_back(agent_tid);

		/*
		 * Add new CID to list and register Agent handle process in process monitor
		 */
		$LOG(STS$K_INFO, "[#%d] Send 'start downloading' CID %d (%d bytes)", cid_info.chan, cid_info.cid, cid_sz);
		pthread_mutex_lock(&cids_lock);
		cids.push_back(cid_info);
		status = send(downloader.hPipe, &cid_info, cid_sz, 0);
		pthread_mutex_unlock(&cids_lock);

		 if ( status != cid_sz )
			 exit_flag = $LOG(STS$K_FATAL, "send(%d, %d octets) -> %d", downloader.hPipe, cid_sz, status, errno);
	}

	pthread_join(dwnldr_tid, NULL);
	close(sock);
	return $LOG(exit_flag, "STM-Hypervisor stopped, socket = %d closed", sock);
}



/*
 * Interface between Java and C layers
 */
jint Java_com_noxbit_noxbitengine_MainActivity_startHypervisor(JNIEnv *env, jobject instance, jstring path)
{
int  status, argc = 0;
char params[6][FILENAME_MAX], *argv[6];
const char* config = env->GetStringUTFChars(path, NULL);

	sprintf(argv[argc] = params[0], "STM-Hypervisor");
	sprintf(argv[++argc] = params[1], "-config=%s", config);
	argv[++argc] = NULL;

	env->ReleaseStringUTFChars(path, config);

	status = main(argc, argv);

	return status;
}