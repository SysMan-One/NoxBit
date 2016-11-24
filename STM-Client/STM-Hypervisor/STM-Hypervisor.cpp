#define	__MODULE__	"STM-HYPERVISOR"

/*
 * ++
 *
 * ENVIRONMENT: Linux
 *
 * ABSTRACT: Main Hypervisor module, which accept TCP-connections on specific port and
 *		launch components:
 *			STM-Downloader  - download TV stream using bittorrent protocol
 *			STM-Agent       - send TV stream to any terminals in LAN
 *
 * AUTHOR: Artem R. Laishev
 *
 * CREATION DATE: 31-AUG-2015
 *
 * MODIFICATION HISTORY:
 *	27-OCT-2015	RRL	Some cosmetic changes.
 *	30-OCT-2015	RRL	Added kee-alive checking for VT-client TCP-connection.
 *	18-NOV-2015	ARL	Added closing client socket after receiving signal form STM-agent
 *	 9-NOV-2015	RRL	Removed unused checking of number of input arguments.
 *	17-NOV-2015	RRL	Added closing socket descriptor of the STM-Agent in the signal handler.
 *	25-NOV-2015	RRL	Added -log=<logfile> option.
 *	12-OCT-2016	ARL	Back port from Win32, Named Pipe changed to Unix Domain Sockets
 *
 * --
 */
#include	<stdio.h>
#include	<string.h>
#include	<dirent.h>
#include	<stddef.h>
#include	<stdlib.h>
#include	<errno.h>
#include	<fcntl.h>
#include	<sys/wait.h>
#include	<sys/stat.h>
#include	<sys/prctl.h>
#include	<unistd.h>
#include	<arpa/inet.h>
#include	<pthread.h>
#include	<openssl/sha.h>
#include	<poll.h>
#include	<spawn.h>

#include	<list>


/*
 * Defines and includes for enable extend trace and logging
 */
#define		__TRACE__			/* Enable $TRACE facility macro		*/
#define		_DEBUG
#define		__FAC__	"VISOR"			/* Faclitity prefix for the $LOG stuff	*/
#define		__TFAC__ "VISOR : "		/* Special prefix for $TRACE		*/
#include	"StarLet.h"			/* Trace and logging utils		*/
#include	"STM-QInfo.h"			/* Query TI module			*/

#define		MAXCONNQLEN	135

/*
 * Names of HTTP request params
 */
#define REQ$K_VERIFY		0	/* Check available of PeerAgent			*/
#define REQ$K_CROSSDOMAIN	1	/* Flash Player request crossdomain before start*/
#define REQ$K_LINK		2	/* Link user NoxBit UID with user Broadcaster UID*/
#define REQ$K_STREAM		3	/* Request content as TV stream			*/
#define REQ$K_MOVIE		4	/* Request content as movie or TV archive	*/
#define REQ$K_PLAYLIST		5	/* Request playlist				*/
#define REQ$K_MAX		6

struct __req
{
	int	req_type,		/* REQ$K_* constants				*/
		cid,			/* CID - Content Id				*/
		start_pos;		/* A stream start position			*/
	ASC	qi_ip,			/* QI-servers IPs list				*/
		udata,			/* User data					*/
		vtid;			/* VideoTerminal Id string: UA and so on ...	*/
	// Add here future params;
} req;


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
#define REQ$K_UID		0
#define REQ$K_PWD		1
#define REQ$K_QI		2
#define REQ$K_UDATA		3

#define PARAMS_COUNT	2
OPTS params[PARAMS_COUNT] =
{
	{$ASCINI("qi"),		&req.qi_ip, sizeof(req.qi_ip.sts),	OPTS$K_STR},
	{$ASCINI("udata"),	&req.udata, sizeof(req.udata.sts),	OPTS$K_STR}
};

/*
 * HTTP responses
 */
#define HTTP_200        0
#define HTTP_400	1
#define HTTP_401	2
#define HTTP_401_AUTH	3
#define HTTP_403	4
#define HTTP_408	5
#define HTTP_500	6
#define HTTP_CRSDMN	7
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
char	m3u8_ans[1024];
int	m3u8_len;

#define RSTCOUNT        13		/* Count of trying of restarting Downloader		*/
#define BUFSIZE		1024		/* Size of buffer in Named Pipe				*/

/*
 * Global configuration parameters
 */
int		port = 6689,		/* Port for accept local connections			*/
		iotmo = 3;		/* An I/O timout of network operations			*/

					/* A host address for RPC communication			*/
ASC		qiaddrs = {$ASCINI("50.7.141.10,185.74.220.78")},
		dir = {0},		/* A directory root to keep accumulated files		*/
		pass = {$ASCINI("KuC1w0n")};
					/* A host address for RPC communication			*/
//		pipe_name = {$ASCINI("/tmp/dwnldr-pipe")};
time_t		keep = 120;		/* A time to keep torrent/*.dat files in seconds	*/
unsigned int	trace = 0,		/* Produce extensible diagnostic output			*/
		port_min = 6881,	/* Bottom border of rang listen ports for libTorrent	*/
		port_max = 6900,	/* Top border of rang listen ports for libTorrent	*/
		time_update = 7,	/* Interval for update torrent files on RPC		*/
		delay = 3,		/* Delay in seconds before start streaming		*/
		uid = 999;

OPTS optstbl [] =
{
		{$ASCINI("config"),	NULL,	0,				OPTS$K_CONF},
		{$ASCINI("uid"),	&uid, 0,				OPTS$K_INT},
		{$ASCINI("pass"),	&pass, sizeof(pass.sts),		OPTS$K_STR},


		{$ASCINI("port"),	&port, 0,				OPTS$K_INT},
		{$ASCINI("host"),	&qiaddrs, sizeof(qiaddrs.sts),		OPTS$K_STR},
		{$ASCINI("dir"),	&dir, sizeof(dir.sts),			OPTS$K_STR},
//		{$ASCINI("pipe_name"),	&pipe_name, sizeof(pipe_name.sts),	OPTS$K_STR},
		{$ASCINI("keep"),	&keep, 0,				OPTS$K_INT},
		{$ASCINI("trace"),	&trace, 0,				OPTS$K_OPT},
		{$ASCINI("port_min"),	&port_min, 0,				OPTS$K_INT},
		{$ASCINI("port_max"),	&port_max, 0,				OPTS$K_INT},
		{$ASCINI("time_update"),&time_update, 0,			OPTS$K_INT},
		{$ASCINI("delay"),	&delay, 0,				OPTS$K_INT},

		OPTS_NULL		/* Options list terminator				*/
};

/*
 * Array for send params to child processes
 */
const char	stm_agnt [] = "STM-Agent",
		stm_dldr [] = "STM-Downloader";
char	args[NAME_MAX],			/* Arguments list string				*/
	exe_path[NAME_MAX] = "./";	/* A path to executables STM-*.exe			*/


#pragma	pack(push)
#pragma	pack(1)

typedef struct _cid
{
	int	cid,				/* Content_id							*/
		chan,				/* QI socket descriptor						*/
		state;				/* 1 - CID is active						*/
	ASC	qi_ip;				/* List of QI ip addresses					*/

	std::list<pid_t> agents;		/* Contains handles of associated Agent processes		*/
} CID;

#pragma	pack(pop)

const int cid_sz = offsetof(CID, agents);	/* A length of the data to be send over pipe to Downloader	*/


std::list<CID> cids;				/* Contains list of content_ids and associated Agents processes	*/

/*
 * Contains information about STM-Downloader process
 */
struct __downloader
{
	pid_t	pid;				/* Pid of process						*/
	int	hPipe;				/* Named Pipe Handle						*/
} downloader;

pthread_cond_t	rest_dloader_sign = PTHREAD_COND_INITIALIZER;
pthread_mutex_t	rest_mutex = PTHREAD_MUTEX_INITIALIZER;

int exit_flag = 0;				/* Global exit flag						*/


/*
 * Signal handler for catching finish signal from childs
 */
void signal_handler(int sig, siginfo_t *siginfo, void *context)
{
int status = 0;

	$LOG(STS$K_INFO, "Processing signal %d from  PID=%d, si_code = %d, si_errno = %d, si_signo = %d",
			sig, siginfo->si_pid, siginfo->si_code, siginfo->si_errno, siginfo->si_signo);

	/*
	 * Check which child process finished
	 */
	if ( siginfo->si_pid == downloader.pid )
	{
		/*
		 * Destroy zombi Downloader process and wait until it will be stopped
		 */
		downloader.pid = 0;
		waitpid(siginfo->si_pid, &status, 0);

		/*
		 * Send signal to downloader monitor
		 */
		pthread_cond_signal(&rest_dloader_sign);

	}
	else /* One of STM-Agents processes finished */
	{
		$LOG(STS$K_INFO, "STM-Agent/STM-Movie has stopped with PID = %d", siginfo->si_pid);

		/*
		 * Destroy zombi process
		 */
		waitpid(siginfo->si_pid, &status, WNOHANG);

		/*
		 * Find process with specific Handle in list of cids and delete
		 */
		for (std::list<CID>::iterator itc = cids.begin(); itc != cids.end(); ++itc)
		{
			for (std::list<pid_t>::iterator ita = itc->agents.begin(); ita != itc->agents.end(); ++ita)
			{
				if ( status = (siginfo->si_pid == *ita) )
				{
					itc->agents.erase(ita);
					break;
				}
			}

			/*
			 * If no more agents associated with cid, sent it to Downloader and stop
			 */
			if ( status && itc->agents.empty() )
			{
				$IFTRACE(trace, __TFAC__ "chan = %d closed", itc->chan);

				close(itc->chan);
				itc->chan = itc->state = 0;

				$LOG(STS$K_INFO, "Sent 'stop downloading' CID %d (%d bytes)", itc->cid, cid_sz);

				if ( (status = write(downloader.hPipe, &(*itc), cid_sz)) != cid_sz )
				{
					exit_flag = $LOG(STS$K_FATAL, "Writing CID %d to Named pipe failure (%d bytes) : %d", itc->cid, status, errno);
					break;
				}

				cids.erase(itc);
				break;
			}
			/*
			 * It means that we delete stopped process handle from associated CID
			 * but exist another processes
			 */
			else if ( status )
				break;
		}
	}

	$LOG(STS$K_INFO, "Signal from PID = %d processing finished.", siginfo->si_pid);
}


/*
 *++
 *
 *  DESCRIPTION:
 *	Create a TCP server socket, bind it to specific port number
 *      and start listening for incoming TCP-connection request.
 *
 *  INPUT:
 *      port[in]	-	number of local port to which bind socket
 *
 *  OUTPUT:
 *      sock[out]	-	pointer to variable, which store socket descriptor
 *
 *  RETURN VALUE:
 *	Status code (See StarLet.h -> Logging facility (STS$K codes)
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

	if ( setsockopt(*sock, SOL_SOCKET, SO_REUSEADDR, &on, sizeof(on)) == -1 )
		$LOG(STS$K_WARN, "setsockopt(%d, SO_REUSEADDR) -> %d", *sock, errno);

#ifdef SO_REUSEPORT
	if ( setsockopt(*sock, SOL_SOCKET, SO_REUSEPORT, &on, sizeof(on)) == -1 )
		$LOG(STS$K_WARN, "setsockopt(%d, SO_REUSEPORT) -> %d", *sock, errno);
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
		return $LOG(STS$K_FATAL,"bind(%d, port = %d) -> %d", *sock, port , errno);
		}

	/*
	 * Switching socket to listening mode
	 */
	if( listen(*sock, MAXCONNQLEN) == -1 )
		{
		close(*sock);
		return $LOG(STS$K_FATAL, "listen(%d, %d) -> %d", *sock, MAXCONNQLEN, errno);
		}

	return $LOG(STS$K_SUCCESS, "Start listening sd = %d, port %d", *sock, port);
}


/*
 *++
 *
 *  DESCRIPTION:
 *	Send one of http statuses
 *
 *  INPUT:
 *      client_sock[in]	-	socket descriptor of connected client
 *	code[in]	-	code type
 *
 *  OUTPUT:
 *
 *  RETURN VALUE:
 *	Status code (See StarLet.h -> Logging facility (STS$K codes)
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
	else {$IFTRACE(trace, __TFAC__ "Answer[0:%d] = \n'%.*s'", len, len, http_ans[code]);}

	shutdown(sd, SHUT_RDWR);
	close(sd);

	return status;
}

/*
 *++
 *
 *  DESCRIPTION:
 *	Check if STM-Downloader process is stared and add new content_id to queue (using Named Pipe)
 *      otherwise lauch child process STM-Downloader (using fork())
 *
 *  INPUT:
 *      NONE
 *
 *  OUTPUT:
 *	NONE
 *
 *  RETURN VALUE:
 *	Status code (See StarLet.h -> Logging facility (STS$K codes)
 *
 *--
 */
int	start_downloader_process	(void)
{
int	lsd[2], i, status;
char	args[16][NAME_MAX], *argv[16];
extern char **environ;
pid_t	pid;

	/* Sanity check : STM-Downloader process has been started ?	*/
	if ( downloader.pid )
		return STS$K_SUCCESS;

	/*
	 * [re] Create sockets pair to performs a communication between Hypervisor and Downloader
	 * Hipervisor sd[0] -> Downloader sd[1]
	 */
	if ( downloader.hPipe )
		close(downloader.hPipe);

	if ( status = socketpair(AF_UNIX, SOCK_SEQPACKET, 0, lsd) )
		return $LOG(STS$K_FATAL, "socketpair(AF_UNIX, SOCK_SEQPACKET) failure -> %d, errno = %d", status, errno);

	/* Prepare arguments for STM-Downloader */
//	sprintf(buf, "%s" __PATH_SEPARATOR_S "%s", exe_path, stm_dldr);
	sprintf(args[i = 0], "%s" __PATH_SEPARATOR_S "%s", "/opt/noxbit", stm_dldr);
	sprintf(args[++i], "-dir=%.*s", $ASC(&dir));
	sprintf(args[++i], "-pipe_fd=%d", lsd[1]);
	sprintf(args[++i], "-keep=%d", keep);
	sprintf(args[++i], "-trace");
	sprintf(args[++i], "-time_update=%d", time_update);
	sprintf(args[++i], "-uid=%d", uid);
	sprintf(args[++i], "-pass=%.*s", $ASC(&pass));

	/* Initialize the argv[]		*/
	for ( status = 0; status < i; status++)
		argv[status] = args[status];

	/* EOL					*/
	argv[++i] = NULL;

	if ( status = posix_spawn(&pid, args[0], NULL, NULL, argv, environ) )
		{
		close(lsd[0]);
		return $LOG(STS$K_FATAL, "posix_spawn(%s) -> %d, errno = %d", args, status, errno);
		}

	/* first SD is our , the second - Downloader's			*/
	downloader.hPipe = lsd[0];
	downloader.pid = pid;

	return	$LOG(STS$K_SUCCESS, "STM-Downloader has been started, PID = %d, sd = %d", downloader.pid, downloader.hPipe);
}

/*
 *++
 *
 *  DESCRIPTION:
 *	Monitor for Downloader process - restart Downloader if it was broken/stopped
 *	(processed in separate thread)
 *
 *  INPUT:
 *      NONE
 *
 *  OUTPUT:
 *	NONE
 *
 *  RETURN VALUE:
 *	always NULL
 *
 *--
 */
void*	downloader_monitor	(void *arg)
{
int status = STS$K_SUCCESS;
time_t	stime = 0, etime;

	$LOG(STS$K_SUCCESS, "Downloader monitor was started ...");

	time(&stime);

	while ( !exit_flag )
		{
		/* Sleep for some seconds ...	*/
		for ( status = 3; status = sleep(status); );

		/* Check status of the STM-Downloader process	*/
		if ( (0 > waitpid(downloader.pid, &status, WNOHANG)) || errno )
			$LOG(STS$K_INFO, "waitpid(%d) -> %d, errno = %d", downloader.pid, status, errno);

		//$IFTRACE(trace, __TFAC__ "STM-Downloader (pid=%d) status = %d", downloader.pid, status);

		/*
		 * If status is not = 'good' or STM-Downlooader live is too long
		 * just send a SIGKILL to the process
		 */
		if ( status || errno )
			{
			if ( status = kill(downloader.pid, SIGKILL) )
				$LOG(STS$K_INFO, "kill(%d, SIGKILL) -> %d, errno = %d", downloader.pid, status, errno);
			}
		else if ( stime && ((stime + 7200) < time(&etime)))
			{
			$LOG(STS$K_INFO, "STM-Downloader run time is expired, killing.");
			if ( status = kill(downloader.pid, SIGKILL) )
				$LOG(STS$K_INFO, "kill(%d, SIGKILL) -> %d, errno = %d", downloader.pid, status, errno);
			}
		else	continue;


		/* Try to restart the STM-Downloader		*/
		downloader.pid = 0;
		if ( !(1 & start_downloader_process()) )
			$LOG(STS$K_ERROR, "Failed to start STM-Downloader, retry in 3 seconds ...");
		else	time(&stime);

		/*
		 * Send all content_ids via Named Pipe
		 */
		for (std::list<CID>::iterator it = cids.begin(); it != cids.end(); ++it)
			{
			$LOG(STS$K_INFO, "Sent 'start downloading' CID %d (%d bytes)", it->cid, cid_sz);

			if ( (status = write(downloader.hPipe, &(*it), cid_sz)) != cid_sz )
				{
				exit_flag = $LOG(STS$K_FATAL, "Writing CID %d to Named pipe failure (%d bytes) -> %d, errno = %d",
					it->cid, cid_sz, status, errno);
				break;
				}
			}
		}

	$LOG(STS$K_INFO, "Downloader monitor was stopped, exit_flag = %d", exit_flag);
	return NULL;
}

/*
 *++
 *
 *  DESCRIPTION:
 *      Check if STM-Agent process with specific content_id is stared and add new content_id to queue (using Named Pipe)
 *      otherwise lauch child process STM-Agent with specific content_id (channel id) (using fork())
 *
 *  INPUT:
 *      content_id[in]  -	pointer to string contains content_id (channel id)
 *      client_sock[in]	-	socket descriptor of new connected client
 *
 *  OUTPUT:
 *	NONE
 *
 *  RETURN VALUE:
 *	Status code (See StarLet.h -> Logging facility (STS$K codes)
 *
 *--
 */
int start_streamer_process(pid_t *pid, int client_sock, int cid, struct sockaddr_in remote, int agent_type, int start_pos)
{
int	status, i;

	/*
	 *  Is downloader started successfully?
	 */
	if ( !downloader.pid )
		return $LOG(STS$K_FATAL, "Abort start of STM-Agent because STM-Downloader has not started");

	/*
	 * Create new child process "STM-agent" with 'content_id' or add new client socket descriptor to it
	 */
	switch ( *pid = fork() )
		{
		/* On any error */
		case -1:
			return $LOG(STS$K_FATAL, "Forking Agent failure -> %d", errno);

		/* STM-agent branch (entry point) */
		case 0:
			{
			char args[7][255]; /* "../../build/build-STM-Agent-Desktop-Debug/./STM-Agent"; */

			prctl(PR_SET_NAME, stm_agnt);

			/*
			 * Form params for STM-Agent
			 */
			//sprintf(args[i = 0], "%s" __PATH_SEPARATOR_S "%s", exe_path, stm_agnt);
			sprintf(args[i = 0], "%s" __PATH_SEPARATOR_S "%s", "/opt/noxbit", stm_agnt);

			sprintf(args[++i], "-chan=%d", client_sock);
			sprintf(args[++i], "-cid=%d", cid);
			sprintf(args[++i], "-dir=%.*s", $ASC(&dir));
			sprintf(args[++i], "-trace");

			if ( status = execl(args[0], args[0], args[1], args[2], args[3], args[4],  NULL) )
				return $LOG(STS$K_FATAL, "execl(%s,...)-> %d, errno = %d", args[0], status, errno);
			}
			/* Main branch */
		default:
			$LOG(STS$K_SUCCESS, "%s was started with PID = %d, sd = %d, remote address %s:%d",
				((agent_type == REQ$K_STREAM) ? "STM-Agent" : "STM-Movie"), *pid, client_sock, inet_ntoa(remote.sin_addr), ntohs(remote.sin_port));
		}

	return STS$K_SUCCESS;
}


/*
 *++
 *
 *  DESCRIPTION:
 *      Check if STM-Agent process with specific content_id is stared and add new content_id to queue (using Named Pipe)
 *      otherwise launch child process STM-Agent with specific content_id (channel id)
 *
 *  INPUT:
 *      hProc[out]	 -	Here will be stored Handle of started Agent process
 *      client_sock[in]	-	socket descriptor of new connected client
 *	remote		-	contains IP and port of connected VT
 *	agent_type	-	STM-Agent for TV streams, STM-Movie - for archive/movie stream
 *	start_pos	-	start file reading position
 *
 *  OUTPUT:
 *	hProc[out]	 -	Here will be stored Handle of started Agent process
 *
 *  RETURN VALUE:
 *	Status code (See StarLet.h -> Logging facility (STS$K codes)
 *
 *--
 */
int parse_request(int client_sock, char* buf, int len)
{
int	i;
char	tmp[255], *ptr, lbuf[64];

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

	$IFTRACE(trace, __TFAC__ "Request = %.*s", $ASC(&reqs[req.req_type = i]));

	switch ( req.req_type )
	{
		case REQ$K_VERIFY:
			send_ans(client_sock, HTTP_200);
			return STS$K_WARN;

		case REQ$K_CROSSDOMAIN:
			send_ans(client_sock, HTTP_CRSDMN);
			return STS$K_WARN;

		case REQ$K_LINK: case REQ$K_STREAM: case REQ$K_MOVIE:
			if ( !(sscanf(buf, "GET /%*16[^?\n]?cid=%[^& \n]&%255[^\n ]", &lbuf, &tmp)) || !(req.cid = atoi(lbuf)) )
				{
				send_ans(client_sock, HTTP_400);
				return STS$K_ERROR;
				}
			else $IFTRACE(trace, __TFAC__ "Requested CID = %d", req.cid);
			break;

		case REQ$K_PLAYLIST:
			//Send_playlist(client_sock, tmp);
			send_ans(client_sock, HTTP_200);
			return STS$K_WARN;

		default:
			send_ans(client_sock, HTTP_400);
			return STS$K_ERROR;
	}

	/*
	 * Start parsing params
	 * We expect to see params in form:
	 *	...<param_name>="<options_value>"...
	 */
	for (i = 0; i < PARAMS_COUNT; i++)
	{
		if ( !(ptr = strstr(tmp, $ASCPTR(&params[i].name))) )
			continue;

		ptr += $ASCLEN(&params[i].name);

		if ( sscanf(ptr, "=\"%255[^\n\"]", $ASCPTR(params[i].ptr)) )
		{
			$ASCLEN(params[i].ptr) = strlen($ASCPTR(params[i].ptr));
			$LOG(STS$K_INFO, "qi=%.*s", $ASC(&req.qi_ip));
		}
		else	$LOG(STS$K_INFO, "Invalid syntax of \"qi\" parameter");
	}

	/*
	 * Add additional QI ip`s
	 */
	if ( !$ASCLEN(&req.qi_ip) )
		req.qi_ip = qiaddrs;

	return STS$K_SUCCESS;
}


/*
 *++
 *
 *  DESCRIPTION:
 *	Perform connection and authentications to QI
 *
 *  INPUT:
 *	pchan[out]	-	pointer where will be store QI session channel
 *
 *  OUTPUT:
 *	Save session channel
 *
 *  RETURN VALUE:
 *	Status code (See StarLet.h -> Logging facility (STS$K codes)
 *
 *--
 */
int qi_auth (int *pchan, ASC *qi_ip)
{
int  status = 0, i, chan = 0, port = 0;
struct sockaddr_in  lsock;
STMQR_PDU pdu;
char  nonce[128], welcome[1024], *qi, *ctx, qilist[256] = {0}, addr[128];
unsigned short  lenwel = 0, nonlen = 0;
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

		if ( ! (status = sscanf(qi, "%s:%d", addr, &port)) )
			continue;
		if ( !addr[0] )
			continue;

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


	{ /* I.1 Generate a SHA1 digest = f(user, password) */
	int	_uid = htonl(uid);
	char	buf[128], digest[SHA_DIGEST_LENGTH], snonce[SHA_DIGEST_LENGTH*2];
	SHA_CTX  sha;
	ILE2  out [] = {
		{STMQR$ATTR_UID, sizeof(_uid), (char*)&_uid},
		{STMQR$ATTR_DIGEST, sizeof(digest), digest}, $ILENULL };

	/* UID + pwd */
	SHA1_Init(&sha);
	SHA1_Update(&sha, buf, sprintf(buf, "%d%.*s", uid, $ASC(&pass)) );
	SHA1_Final((unsigned char *) digest, &sha);

	__starlet$bin2hex(digest, buf, SHA_DIGEST_LENGTH);

	/* SHA1 (SHA1(UID + pwd) + NoOnce)  */
	SHA1_Init(&sha);
	SHA1_Update(&sha, buf, SHA_DIGEST_LENGTH * 2);

	__starlet$bin2hex(nonce, snonce, nonlen);

	SHA1_Update(&sha, snonce, nonlen * 2);
	SHA1_Final((unsigned char*)digest, &sha);

	/*
	 * From PDU and send to network ...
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

	return pdu.code;

}


/*
 *++
 *
 *  DESCRIPTION:
 *
 *  INPUT:
 *
 *  OUTPUT:
 *
 *  RETURN VALUE:
 *	Status code (See StarLet.h -> Logging facility (STS$K codes)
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

	$LOG(STS$K_INFO, " <-Answer: code = %08x", pdu.code);

	return pdu.code;
}


static	inline int	__setsockflag	(
		int	sd,
		int	flag
			)
{
int	status;

	if ( 0 > (status = fcntl(sd, F_GETFL, 0)) )
		return	$LOG(STS$K_FATAL, "fcntl(%d, F_GETFL) -> %d", sd, errno);

	if ( !(status & flag) )
		if ( 0 > (status = fcntl(sd, F_SETFL, status | flag)) )
			return	$LOG(STS$K_FATAL, "fcntl(%d, F_SETFL, 0x%08x) -> %d", sd, errno, status | flag);

	return	STS$K_SUCCESS;
}


static	inline int	__clrsockflag	(
		int	sd,
		int	flag
			)
{
int	status;

	if ( 0 > (status = fcntl(sd, F_GETFL, 0)) )
		return	$LOG(STS$K_FATAL, "fcntl(%d, F_GETFL) -> %d", sd, errno);

	if ( (status & flag) )
		if ( 0 > (status = fcntl(sd, F_SETFL, status  & (~flag))) )
			return	$LOG(STS$K_FATAL, "fcntl(%d, F_SETFL, 0x%08x) -> %d", sd, errno, status  & (~flag) );

	return	STS$K_SUCCESS;
}
/*
 *++
 *  Description: read an HTTP's fromed request from the given network socket.
 *
 * Inputs:
 *	sd	-	network socket descriptor
 *	buf	-	a buffer to accept received data
 *	bufsz	-	a buffer space size
 *	retlen	-	an actual data length to be returned (is not include CRLFCRLF termination sequence)
 *
 * Return:
 *	Status code (See StarLet.h -> Logging facility (STS$K codes)
 *--
 */
int	read_request	(
		int		sd,
		char *		buf,
		size_t		bufsz,
		size_t *	retlen
			)
{
int	bcnt, status = SS$_CANCEL;
struct pollfd pfd = {sd, POLLIN, 0};
time_t	stime, etime;

	/*
	 * Store start time of the routine, set socket to NONBLOCK mode
	 * to performs timeoute watching
	 */
	time(&stime);
	__setsockflag(sd, O_NONBLOCK);

	/*
	 * Reading byte-by-byte HTTP's header up to termination sequence: <CR><LF><CR><LF>
	 */
	for ( *retlen = bcnt = 0; !exit_flag && bufsz; )
		{
		if ( 0 < (status = recv(pfd.fd, buf, bufsz, 0)) )
			{
			buf	+= status;
			bufsz	-= status;
			bcnt	+= status;

			/*
			 * Do we accumulated is enough bytes to check termination sequence ?
			 */
			if ( ( bcnt >= 4 ) && *((int *)  (buf - 4)) == CRLFCRLF )
				{
				*(buf - 4)  = '\0';
				*retlen = bcnt - 4;
				status = STS$K_SUCCESS;
				break;
				}
			}
		else if ( errno != EAGAIN )
			{
			status = $LOG(STS$K_ERROR, "recv(%d) -> %d, errno = %d", sd, status, errno);
			break;
			}

		/*
		 * We don't read a requested number of byte, so we need to wait ...
		*/
		if( 0 >  (status = poll(&pfd, 1, iotmo * 1000)) )
			{
			status = $LOG(STS$K_ERROR, "poll(%d)-> %d, errno = %d", sd, status, errno);
			break;
			}
		else if ( (stime + iotmo) < time(&etime) )
			{
			status = SS$_CANCEL;
			break;
			}
		}


	__setsockflag(sd, O_NONBLOCK);

	return	status;
}

/*
 *++
 *
 *  DESCRIPTION:
 *      Main function, start hypervisor and accept TCP connections
 *
 *  INPUT:
 *      Command line arguments
 *
 *  OUTPUT:
 *	NONE
 *
 *  RETURN VALUE:
 *	Status code (not from StarLet.h)
 *
 *--
 */
int main(int argc, char* argv[])
{
int sock, client_sock = 0, i, status = 0, chan;
struct sigaction act;			/* struct for redefine signal handler   */
struct sockaddr_in remote;		/* client socket address structure      */
socklen_t len;				/* length of address structure           */
char	buf[1024], *tmp, user_agent[255];
pid_t	pid;
pthread_t dwnldr_tid;			/* Monitor of Downloader process	*/

	/*
	 * Process command line arguments
	 */
	__starlet$getparams(argc, argv, optstbl);
	__starlet$showparams(optstbl);

	/*
	 * Register own signal handler for receiving SIGCHLD signal form STM-Downloader and STM-Agents
	 *  Use the sa_sigaction field because the handles has two additional parameters
	 *  The SA_SIGINFO flag tells sigaction() to use the sa_sigaction field, not sa_handler
	 *  The SA_RESTART flag tells sigaction() to recall interrupted system call after process signal
	 */
	memset (&act, 0, sizeof(act));
	act.sa_sigaction = &signal_handler;
	act.sa_flags = SA_SIGINFO | SA_RESTART;
	if ( sigaction(SIGCHLD, &act, NULL) == -1 )
		return $LOG(STS$K_FATAL, "Registering signal handler failure -> %s", errno);

	if ( tmp  = strrchr(argv[0], __PATH_SEPARATOR) )
		{
		memcpy(exe_path, argv[0], i = tmp - argv[0]);
		exe_path[i] = '\0';
		}

	/*
	 * Construct a path for cache directory
	 */
	if ( !$ASCLEN(&dir) )
		$ASCLEN(&dir) = sprintf($ASCPTR(&dir), "/tmp/vcache");

	$LOG(STS$K_INFO, "Cache dir path : %.*s", $ASC(&dir));

	/*
	 * Create torrent folder
	 */
	status = mkdir($ASCPTR(&dir), 0777);
	if ( status && (errno != EEXIST) )
		return $LOG(STS$K_FATAL, "Cannot create directory '%s' -> %d", $ASCPTR(&dir), errno);
	else	$LOG(STS$K_SUCCESS, "Directory '%.*s' was created", $ASC(&dir));

	/*
	 * Start downloader process
	 */
	if ( start_downloader_process() != STS$K_SUCCESS )
		return $LOG(STS$K_FATAL, "Failed to start STM-Downloader");

	/*
	 * Start downloader monitor
	 */
	if ( status = pthread_create(&dwnldr_tid, NULL, downloader_monitor, NULL) )
		return $LOG(STS$K_FATAL, "Starting downloader monitor failure -> %d, errno = %d", status, errno);

	/*
	 * Create a passive TCP-socket
	 */
	if ( !(1 & create_and_listen(&sock, port)) )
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
		if ( 0 > (client_sock = accept(sock, (sockaddr*)&remote, &len)) )
			return $LOG(STS$K_FATAL, "accept(%d) -> %d, errno = %d", sock, client_sock, errno);

		$IFTRACE(trace, __TFAC__ "Accepted new connection on port %d from %s:%d", port,
				inet_ntoa(remote.sin_addr), ntohs(remote.sin_port));

		if ( !(1 & read_request (client_sock, buf, sizeof(buf), (size_t *) &i)) )
			{
			close(client_sock);
			continue;
			}

		$IFTRACE(trace, __TFAC__ "Received from client buf[0:%u]\n%.*s", i, i, buf);

		/*
		 * Parse URL request
		 */
		if ( !(1 & (parse_request(client_sock, buf, i))) )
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
			if ( !(1 & qi_auth(&chan, &req.qi_ip) ) )
			{
				$LOG(STS$K_ERROR, "Authentication to QI failed");
				send_ans(client_sock, HTTP_401);
				continue;
			}

			if ( !(1 & qi_req(chan, req.cid, STMQR$REQ_LINKUID, req.vtid, req.udata)) )
			{
				$LOG(STS$K_INFO, "Error Link UID %d", req.cid);
				send_ans(client_sock, HTTP_500);
				close(chan);
				continue;
			}

			$LOG(STS$K_SUCCESS, "Link UID %d SUCCESS", req.cid);
			send_ans(client_sock, HTTP_200);
			continue;
		}


		/*
		 * STREAM request
		 */
		if ( (req.req_type != REQ$K_STREAM) && (req.req_type != REQ$K_MOVIE) )
			continue;

		/*
		 * Start STM-Agent process
		 */
		if ( !(1 & (status = start_streamer_process(&pid, client_sock, req.cid, remote, REQ$K_STREAM, req.start_pos))) )
			{
			exit_flag = $LOG(STS$K_FATAL, "Start Agent process failure");

			close(client_sock);
			continue;
			}

		/*
		 * Add started agent to associated cid and continue listening or connect to QI and start downloading new cid
		 */
		status = 0;
		for (std::list<CID>::iterator it = cids.begin(); it != cids.end(); ++it)
		{
			if ( status = (it->cid == req.cid) )
			{
				/*
				 * If requested cid is already exist in list, just add Agent`s process handle to cid and register handle in child process monitor
				 */
				it->state = 1;
				it->agents.push_back(pid);
				break;
			}
		}

		if ( status )
		{
			close(client_sock);
			continue;
		}

		/*
		 * Opening QI session
		 */
		if ( !(1 & qi_auth(&chan, &req.qi_ip)) )
		{
			$LOG(STS$K_ERROR, "Authentication to QI failed");
			send_ans(client_sock, HTTP_401);
			kill(pid, SIGTERM);
			continue;
		}

		/*
		 * Sent START_CID request to QI
		 */
		if ( !(1 & qi_req(chan, req.cid, STMQR$REQ_STARTCID, req.vtid, req.udata)) )
		{
			$LOG(STS$K_ERROR, "Error Start CID %d", req.cid);
			close(chan);
			send_ans(client_sock, HTTP_403);
			kill(pid, SIGTERM);
			continue;
		}

		/*
		 * Prepare CID information for adding to list of cids
		 */
		cid_info.state	= 1;
		cid_info.cid	= req.cid;
		cid_info.chan	= chan;
		cid_info.qi_ip	= req.qi_ip;

		cid_info.agents.push_back(pid);

		/*
		 * Add new CID to list and register Agent handle process in process monitor
		 */
		cids.push_back(cid_info);

		$LOG(STS$K_INFO, "Sent 'start downloading' CID %d (%d bytes)", req.cid, cid_sz);

		if ( cid_sz !=  (status = send(downloader.hPipe, &cid_info, cid_sz, 0)) )
			exit_flag = $LOG(STS$K_FATAL, "send (%d, %d octets) -> %d", downloader.hPipe, cid_sz, status, errno);

		close(client_sock);
	}

	pthread_join(dwnldr_tid, NULL);
	close(sock);
	close(downloader.hPipe);

	status = $LOG(STS$K_INFO, "Stop programm, exit_flag = %d", exit_flag);
	return	exit_flag ? exit_flag : status;
}
