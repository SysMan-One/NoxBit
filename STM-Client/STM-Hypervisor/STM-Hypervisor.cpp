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
#include <stdio.h>
#include <string.h>
#include <dirent.h>
#include <stddef.h>
#include <stdlib.h>
#include <errno.h>
#include <fcntl.h>
#include <sys/wait.h>
#include <sys/stat.h>
#include <sys/prctl.h>
#include <unistd.h>
#include <arpa/inet.h>
#include <pthread.h>
#include <openssl/sha.h>

#include <list>


/*
 * Defines and includes for enable extend trace and logging
 */
#define		__TRACE__			/* Enable $TRACE facility macro		*/
#define		__FAC__	"VISOR"			/* Faclitity prefix for the $LOG stuff	*/
#define		__TFAC__ "VISOR : "		/* Special prefix for $TRACE		*/
#include	"StarLet.h"			/* Trace and logging utils		*/
#include	"STM-QInfo.h"			/* Query TI module			*/

struct _REQ_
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
#define VERIFY		0			/* Check available of PeerAgent				*/
#define CROSSDOMAIN	1			/* Flash Player request crossdomain before start	*/
#define LOGIN		2			/* Update user account data				*/
#define LINK		3			/* Link user NoxBit UID with user Broadcaster UID	*/
#define STREAM		4			/* Request content as TV stream		 		*/
#define MOVIE		5			/* Request content as movie or TV archive		*/
#define PLAYLIST	6			/* Request playlist					*/
#define BAD		7			/* Bad request						*/
#define REQS_COUNT	8
const ASC reqs[REQS_COUNT] =
{
	$ASCINI("verify"),
	$ASCINI("crossdomain.xml"),
	$ASCINI("login"),
	$ASCINI("link"),
	$ASCINI("stream"),
	$ASCINI("movie"),
	$ASCINI("playlist"),
	$ASCINI("bad")
};

/*
 * Names of URL params
 */
#define UID		0
#define PWD		1
#define QI_HOST		2
#define UDATA		3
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
char m3u8_ans[1024];
int m3u8_len;

#define RSTCOUNT        13		/* Count of trying of restarting Downloader		*/
#define BUFSIZE		1024		/* Size of buffer in Named Pipe				*/

/*
 * Global configuration parameters
 */
int		port = 6689;		/* Port for accept local connections			*/
					/* A host address for RPC communication			*/
ASC		host = {$ASCINI("50.7.141.10,185.74.220.78")},
		dir = {0};		/* A directory root to keep accumulated files		*/
					/* A host address for RPC communication			*/
//		pipe_name = {$ASCINI("/tmp/dwnldr-pipe")};
time_t		keep = 120;		/* A time to keep torrent/*.dat files in seconds	*/
unsigned int	trace = 1,		/* Produce extensible diagnostic output			*/
		port_min = 6881,	/* Bottom border of rang listen ports for libTorrent	*/
		port_max = 16881,	/* Top border of rang listen ports for libTorrent	*/
		time_update = 5,	/* Interval for update torrent files on RPC		*/
		delay = 3;		/* Delay in seconds before start streaming		*/

OPTS optstbl [] =
{
		{$ASCINI("port"),	&port, 0,				OPTS$K_INT},
		{$ASCINI("host"),	&host, sizeof(host.sts),		OPTS$K_STR},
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
char	args[NAME_MAX],
	path[NAME_MAX];

const char _usage [] =
{
	"STM-Hypervisor	<options list>\n"
	"  options:	-port		- local port for accept connections\n"
	"		-host		- address of host for update stream-files\n"
	"		-dir		- where were store temp files\n"
//	"		-pipe_name	- for internal use\n"
	"		-keep		- time to keep files before delete\n"
	"		-trace		- additional tracing\n"
//	"		-port_min	- bottom border of range ports for download-engine\n"
//	"		-port_max	- top border of range ports for download-engine\n"
//	"		-time_update	- interval in seconds for update stream-files\n\n"
	"example:	-port=6689\n"
	"		-keep=60 -port=6689 -trace=1\n"
};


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
struct DWNLD
{
	pid_t	pid;				/* Pid of process						*/
	int	hPipe;				/* Named Pipe Handle						*/
} downloader;

pthread_cond_t rest_dloader_sign;
pthread_mutex_t rest_mutex = PTHREAD_MUTEX_INITIALIZER;

int exit_flag = 0;				/* Global working flag						*/


/*
 * Output usage syntax
 */
int usage ()
{
	puts(_usage);
	return STS$K_WARN;
}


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
		return $LOG(STS$K_FATAL,"bind(%d, port = %d) -> %d", *sock, port , errno);

	$IFTRACE(trace, __TFAC__ "Socket %d was bound to port %d, start listening ...", *sock, port);

	/*
	 * Switching socket to listening mode
	 */
	if( listen(*sock, 1) == -1 )
		return $LOG(STS$K_FATAL, "listen(%d, 1) -> %d", *sock, errno);

	return $LOG(STS$K_SUCCESS, "Passive socket %d has been initialized on port %d", *sock, port);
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
int send_ans(int client_sock, int code)
{
int status = STS$K_SUCCESS, len;

	if ( code > $ARRSZ(http_ans) )
		return $LOG(STS$K_ERROR, "code = %d is out of range (%d)", code, $ARRSZ(http_ans));

	len = strnlen(http_ans[code], sizeof(http_ans[0]) - 1);

	if ( send(client_sock, http_ans[code], len, 0) != len )
		status = $LOG(STS$K_ERROR, "Send (%d, %d octets) answer (code = %d) failure -> %d", client_sock, len, code, errno);
	else {$IFTRACE(trace, __TFAC__ "Answer[0:%d] = \n%.*s", len, len, http_ans[code]);}

	$IFTRACE(trace, __TFAC__ "chan = %d closed", client_sock);
	close(client_sock);
	return status;
}


int write_cid(CID *cid_info)
{
int status = STS$K_SUCCESS;
struct iovec vector;        /* some data to pass with the fd */
struct msghdr msg;          /* the complete message */
struct cmsghdr * cmsg;      /* the control message, which will include the fd */

	/*
	 * Send the full CID information
	 */
	vector.iov_base = cid_info;
	vector.iov_len = cid_sz;

	/*
	 * Put together the first part of the message.
	 */
	msg.msg_name = NULL;
	msg.msg_namelen = 0;
	msg.msg_iov = &vector;
	msg.msg_iovlen = 1;

	/*
	 * Now for the control message. We have to allocate mem for the file descriptor.
	 */
	cmsg = (struct cmsghdr*) malloc(sizeof(struct cmsghdr) + sizeof(cid_info->chan));
	cmsg->cmsg_len = sizeof(struct cmsghdr) + sizeof(cid_info->chan);
	cmsg->cmsg_level = SOL_SOCKET;
	cmsg->cmsg_type = SCM_RIGHTS;

	/*
	 * Copy the file descriptor onto the end of the control message
	 */
	memcpy(CMSG_DATA(cmsg), &cid_info->chan, sizeof(cid_info->chan));

	msg.msg_control = cmsg;
	msg.msg_controllen = cmsg->cmsg_len;

	if ( sendmsg(downloader.hPipe, &msg, 0) != vector.iov_len )
		status = $LOG(STS$K_FATAL, "sendmsg(%d, %d) failure -> %d", downloader.hPipe, vector.iov_len, errno);

	free(cmsg);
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
int start_downloader_process()
{
int status, socks[2];

	/*
	 * Start STM-Downloader process if not exist and send content_id to it
	 */
	if ( downloader.pid )
		return STS$K_SUCCESS;

	/* Create the sockets. The first is for the parent and the
	 * second is for the child
	 */
	if ( socketpair(PF_UNIX, SOCK_STREAM, 0, socks) )
		return $LOG(STS$K_FATAL, "socketpair() failure -> %d", errno);

	/*
	 * Create named pipe for sending content_id`s to STM-Downloader
	 */
	close(downloader.hPipe);
	//remove($ASCPTR(&pipe_name));
	//$IFTRACE(trace, __TFAC__ "Named pipe '%.*s' removing status -> %d", $ASC(&pipe_name), errno);

	//if ( (status = mkfifo($ASCPTR(&pipe_name), 0777)) && status != EEXIST )
	//	return $LOG(STS$K_FATAL, "Named pipe '%.*s' creation failed -> %d", $ASC(&pipe_name), errno);

	//$IFTRACE(trace, __TFAC__ "Named pipe '%.*s' is created", $ASC(&pipe_name));

	/*
	 * Create child STM-Downloader process
	 */
	switch ( downloader.pid = fork() )
	{
		/* On any error */
		case -1:
			return $LOG(STS$K_FATAL, "Forking Downloader failure -> %d", errno);

		/* Child process branch (entry point) */
		case 0:
		{
			//"../../build/build-STM-Downloader-Desktop-Debug/./STM-Downloader"
			char args[8][255], prog[] = {"../../build/build-STM-Downloader-Desktop-Debug/./STM-Downloader"};

			//sprintf(prog, "%s/./STM-Downloader", path);
			close(socks[0]);

			/*  Change current name of process gottent from parrent */
			prctl(PR_SET_NAME, "STM-Downloader");

			/* Prepare arguments for STM-Downloader */
			sprintf(args[0], "-dir=%.*s", $ASC(&dir));
			sprintf(args[1], "-pipe_fd=%d", socks[1]);
			sprintf(args[2], "-keep=%d", keep);
			sprintf(args[3], "-trace=%d", trace);
			sprintf(args[4], "-time_update=%d", time_update);

			if ( execl(prog, prog, args[0], args[1], args[2], args[3], args[4], NULL) == -1 )
				return $LOG(STS$K_FATAL, "Starting %s failure -> %d", prog, errno);
		}
		/* Parent (continue after switch) branch */
		default:
			/*
			 * Open Named Pipe for sending content_id
			 */
			//if ( (downloader.hPipe = open($ASCPTR(&pipe_name), O_WRONLY)) == -1 )
			//	return $LOG(STS$K_FATAL, "open('%.*s') -> %d", $ASC(&pipe_name), errno);
			close(socks[1]);
			downloader.hPipe = socks[0];

			$LOG(STS$K_SUCCESS, "STM-Downloader has been started, PID = %d, fd = %d", downloader.pid, downloader.hPipe);
	}

	return STS$K_SUCCESS;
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
void* downloader_monitor(void *arg)
{
int status = STS$K_SUCCESS, DloaderKillTime = 0, dwld_rest_count = 0;
pthread_condattr_t condattr;	/* Attributes for monitor condition */
struct	timespec stime = {0, 0}, etime = {0, 0}, delta = {2, 0};

	$LOG(STS$K_SUCCESS, "Downloader monitor was started");

	/*
	 * Set condition attributes
	 */
	if ( status = pthread_condattr_init(&condattr) )
		exit_flag = $LOG(STS$K_ERROR, "Monitor pthread_condattr_init() -> %d", status);
	else if ( status = pthread_condattr_setclock(&condattr, CLOCK_MONOTONIC) )
		exit_flag = $LOG(STS$K_ERROR, "Monitor pthread_condattr_setclock() -> %d", status);
	else if ( status = pthread_cond_init(&rest_dloader_sign, &condattr) )
		exit_flag = $LOG(STS$K_ERROR, "Monitor pthread_cond_init() -> %d", status);
	else $TRACE(__TFAC__ "Monitor condition attributes were set");

	while ( !exit_flag )
	{
		if ( status = clock_gettime(CLOCK_MONOTONIC, &stime) )
			$LOG(STS$K_ERROR, "clock_gettime() -> %d", status);

		__starlet$add_time(&stime, &delta, &etime);

		pthread_mutex_lock(&rest_mutex);
		status = pthread_cond_timedwait(&rest_dloader_sign, &rest_mutex, &etime);
		pthread_mutex_unlock(&rest_mutex);

		if ( status && (status != ETIMEDOUT) )
		{
			exit_flag = $LOG(STS$K_ERROR, "pthread_cond_timedwait() -> %d", status);
			break;
		}
		else if ( status == ETIMEDOUT )
		{
			/*
			 * Kill Downloader for prevent memory leak
			 */
			if ( DloaderKillTime >= 7200 )
			{
				$LOG(STS$K_INFO, "Kill Downloader on timeout (%d > 7200)", DloaderKillTime);
				kill(downloader.pid, STS$K_SUCCESS);
				DloaderKillTime = 0;
			}
			else	DloaderKillTime++;

			continue;
		}

		$LOG(STS$K_ERROR, "Downloader was stopped, trying to restart...");

		/*
		 * Downloader was stopped, trying to restart
		 */
		pthread_mutex_lock(&rest_mutex);
		downloader.pid = 0;
		close(downloader.hPipe);

		for (dwld_rest_count++; dwld_rest_count <= 13; dwld_rest_count++)
		{
			if ( start_downloader_process() == STS$K_SUCCESS )
			{
				dwld_rest_count = 0;
				break;
			}

			$LOG(STS$K_ERROR, "Failed to restart STM-Downloader, retry in 1 seconds (%d/13)", dwld_rest_count);
			sleep(1);
		}
		pthread_mutex_unlock(&rest_mutex);

		if ( dwld_rest_count > 13 )
		{
			exit_flag = $LOG(STS$K_ERROR, "Failed to restart STM-Downloader %d times, aborting...", dwld_rest_count-1);
			continue;
		}

		/*
		 * Send all content_ids via Named Pipe
		 */
		pthread_mutex_lock(&rest_mutex);
		for (std::list<CID>::iterator it = cids.begin(); it != cids.end(); ++it)
		{
			$LOG(STS$K_INFO, "Sent 'start downloading' CID %d (%d bytes)", it->cid, cid_sz);
			//if ( (status = write(downloader.hPipe, &(*it), cid_sz)) != cid_sz )
			if ( write_cid(&(*it)) != STS$K_SUCCESS )
			{
				exit_flag = $LOG(STS$K_FATAL, "Writing CID %d to Named pipe failure (%d bytes) -> %d", it->cid, status, errno);
				break;
			}
		}
		pthread_mutex_unlock(&rest_mutex);
	}

	$LOG(exit_flag, "Downloader monitor was stopped");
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
			//"../../build/build-STM-Agent-Desktop-Debug/./STM-Agent"
			char args[7][255], prog [] = "../../build/build-STM-Agent-Desktop-Debug/./STM-Agent";

			prctl(PR_SET_NAME, "STM-Agent");

			/*
			 * Form params for STM-Agent
			 */
			sprintf(args[0], "-chan=%d", client_sock);
			sprintf(args[1], "-cid=%d", cid);
			sprintf(args[2], "-dir=%.*s", $ASC(&dir));
			sprintf(args[3], "-trace=%d", trace);

			if ( execl(prog, prog, args[0], args[1], args[2], args[3], NULL) == -1 )
				return $LOG(STS$K_FATAL, "Starting %s failure -> %d", prog, errno);
		}
			/* Main branch */
		default:
			$LOG(STS$K_SUCCESS, "%s was started with PID = %d, sd = %d, remote address %s:%d", ((agent_type == STREAM) ? "STM-Agent" : "STM-Movie"),
				*pid, client_sock, inet_ntoa(remote.sin_addr), ntohs(remote.sin_port));
	}

	return STS$K_SUCCESS;
}


/*
 *++
 *
 *  DESCRIPTION:
 *      Update Account information in Registry
 *
 *  INPUT:
 *      uid[in]	- UID of user
 *	pwd[in] - SHA1(uid + password)
 *
 *  OUTPUT:
 *	NONE
 *
 *  RETURN VALUE:
 *	Status code (See StarLet.h -> Logging facility (STS$K codes)
 *
 *--
 */
int update_acc_info(int uid, char* pwd)
{
//HKEY stms_key;
int	status = 0;
char	tmp[255];
//DWORD key_len;

	$TRACE(__TFAC__ "LOGIN request uid=%d, pwd=\"%s\"", uid, pwd);

	/*
	 * Open Registry key for set UID and password
	 *
	if ( ERROR_SUCCESS != (status = RegOpenKeyEx(HKEY_LOCAL_MACHINE, REG_KEY, 0, KEY_SET_VALUE, &stms_key)) )
		return	$LOG(STS$K_ERROR, "Registry key 'HKLM\\" REG_KEY "' -> %d", GetLastError());

	/*
	 * Set UID
	 *
	key_len = sizeof(uid);
	if ( (status = RegSetValueEx(stms_key, REG_UID, 0, REG_DWORD, (LPBYTE)&uid, key_len)) != ERROR_SUCCESS )
		{
		RegCloseKey(stms_key);
		return	$LOG(STS$K_ERROR, "Registry key 'HKLM\\" REG_KEY "\\" REG_UID "' -> %d", GetLastError());
		}

	/*
	 * Set PWD
	 *
	key_len = SHA_DIGEST_LENGTH+1;
	if ( (status = RegSetValueEx(stms_key, REG_PWD, 0, REG_SZ, (LPBYTE)&pwd, key_len)) != ERROR_SUCCESS )
		{
		RegCloseKey(stms_key);
		return	$LOG(STS$K_ERROR, "Registry key 'HKLM\\" REG_KEY "\\" REG_UID "' -> %d", GetLastError());
		}

	RegCloseKey(stms_key);
	*/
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
int	uid = 0, i;
char	tmp[255], pwd[SHA_DIGEST_LENGTH*2+1], *ptr, suid[64];

	/*
	 * PARSING HTTP HEADER OF 'GET' REQUEST
	 * Possible variants
	 *	GET /verify HTTP/1.1 ...
	 *	GET /crossdomain.xml HTTP/1.1 ...
	 *	GET /login?<uid>&<pwd>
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

	for (i = 0; i < REQS_COUNT; i++)
		if ( !strncmp(tmp, $ASCPTR(&reqs[i]), $ASCLEN(&reqs[i])) )
			break;

	$LOG(STS$K_INFO, "Request = %.*s", $ASC(&reqs[req.req_type = i]));

	switch ( req.req_type )
	{
		case VERIFY:
			send_ans(client_sock, HTTP_200);
			return STS$K_WARN;
		case CROSSDOMAIN:
			send_ans(client_sock, HTTP_CRSDMN);
			return STS$K_WARN;
		case LOGIN:
			if ( (sscanf(buf, "GET /login?uid=%[^&\n]&pwd=%40[^&\n ]", &suid, &pwd) == 2) && (uid = atoi(suid)) )
			{
				if ( update_acc_info(uid, pwd) == STS$K_SUCCESS )
				{
					$LOG(STS$K_SUCCESS, "Account info updated");
					send_ans(client_sock, HTTP_200);
				}
				else
				{
					$LOG(STS$K_FATAL, "Updating account info failure");
					send_ans(client_sock, HTTP_500);
				}
			}
			else send_ans(client_sock, HTTP_400);
			return STS$K_WARN;
		case LINK: case STREAM: case MOVIE:
			if ( !(sscanf(buf, "GET /%*16[^?]?cid=%[^& \n]&%255[^\n ]", &suid, &tmp)) || !(req.cid = atoi(suid)) )
			{
				send_ans(client_sock, HTTP_400);
				return STS$K_ERROR;
			}
			else $LOG(STS$K_INFO, "Requested CID = %d", req.cid);
			break;
		case PLAYLIST:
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

		if ( sscanf(ptr, "=\"%255[^\"]", $ASCPTR(params[i].ptr)) )
		{
			$ASCLEN(params[i].ptr) = strlen($ASCPTR(params[i].ptr));
			$LOG(STS$K_INFO, "qi=%.*s", $ASC(&req.qi_ip));
		}
		else	$LOG(STS$K_INFO, "Invalid syntax of \"qi\" parameter");
	}

	/*
	 * Add additional QI ip`s
	 */
	if ( $ASCLEN(&req.qi_ip) )
		$ASCPTR(&req.qi_ip)[$ASCLEN(&req.qi_ip)++] = ',';

	memcpy(&($ASCPTR(&req.qi_ip)[$ASCLEN(&req.qi_ip)]), $ASCPTR(&host), $ASCLEN(&host));

	$ASCLEN(&req.qi_ip) += $ASCLEN(&host);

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
unsigned short  tilen = 0, lenwel = 0, nonlen = 0;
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

#if 0
	$IFTRACE(trace, __TFAC__ "Welcome[0:%u] = '%.*s'", lenwel, lenwel, welcome);
	$IFTRACE(trace, __TFAC__ "NoOnce %u octets", nonlen);

	$DUMPHEX(nonce, nonlen);
#endif

	{ /* I.1 Generate a SHA1 digest = f(user, nonce, password) */
//	HKEY stms_key;
	int type, len;
	int uid;
	char  buf[128],
	digest[SHA_DIGEST_LENGTH], snonce[SHA_DIGEST_LENGTH*2];

	/*
	 * Open Registry key for getting UID and password
	 *
	if ( ERROR_SUCCESS != (status = RegOpenKeyEx(HKEY_LOCAL_MACHINE, REG_KEY, 0, KEY_READ, &stms_key)) )
		return	$LOG(STS$K_ERROR, "Registry key 'HKLM\\" REG_KEY "' not found, status = %d", status);

	/*
	 * Get UID
	 *
	len = sizeof(uid);
	if ( (status = RegQueryValueEx(stms_key, REG_UID, NULL, &type, (LPBYTE)&uid, &len)) != ERROR_SUCCESS || type != REG_DWORD )
	{
		RegCloseKey(stms_key);
		return	$LOG(STS$K_ERROR, "Registry key 'HKLM\\" REG_KEY "\\" REG_UID "' not found, status = %d", status);
	}

	/*
	 * Get password SHA1 digest
	 *
	len = sizeof(buf);
	if ( (status = RegQueryValueEx(stms_key, REG_PWD, NULL, &type, (LPBYTE)buf, &len)) != ERROR_SUCCESS || type != REG_SZ )
	{
		RegCloseKey(stms_key);
		return	$LOG(STS$K_ERROR, "Registry key 'HKLM\\" REG_KEY "\\" REG_PWD "' not found, status = %d", status);
	}

	RegCloseKey(stms_key);
	*/
	uid = 316;
	sprintf(buf, "%s", "c5f2509ca1006789b7f12b47e4db81bb3c1a5dbe");

	unsigned  _uid = htonl(uid);
	SHA_CTX  sha;
	ILE2  out [] = {
		{STMQR$ATTR_UID, sizeof(_uid), (char*)&_uid},
		{STMQR$ATTR_DIGEST, sizeof(digest), digest}, $ILENULL };

	/* UID + pwd */
/*	SHA1_Init(&sha);
	SHA1_Update(&sha, user, sprintf(user, "%d%.*s", uid, sizeof(pass) - 1, pass) );
	SHA1_Final((unsigned char*)&digest[0], &sha);

	//$BIN2HEX(digest, buf, SHA_DIGEST_LENGTH);
	__starlet$bin2hex(digest, buf, SHA_DIGEST_LENGTH);

*/	/* SHA1 (SHA1(UID + pwd) + NoOnce)  */
	SHA1_Init(&sha);
	SHA1_Update(&sha, buf, SHA_DIGEST_LENGTH * 2);

	//$BIN2HEX(nonce, snonce, nonlen);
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

	return status;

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

	status = pdu.code;

	$LOG(STS$K_INFO, " <-Answer: code = %08x", status);

	return status;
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
char buf[1024], *tmp, user_agent[255];
pid_t pid;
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

	// TODO Get time_update param from file

	// TODO Get path of modules
	if ( (status = readlink("/proc/self/exe", path, sizeof(path))) != -1 )
	{
		tmp = strrchr(path, __PATH_SEPARATOR);
		*tmp = '\0';
		$LOG(STS$K_INFO, "Path to module : %s", path);
	}
	else
	{
		$LOG(STS$K_ERROR, "readlink(\"/proc/self/exe\") failure -> %d", errno);
		sprintf(path, "./");
	}


	/*
	 * Construct a path for directory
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

		$LOG(STS$K_INFO, "Accepted new connection on port %d from %s:%d", port,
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
				$IFTRACE(trace, __TFAC__ "chan = %d closed", client_sock);
				close(client_sock);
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
			continue;
		}

		$TRACE(__TFAC__ "Received from client buf[0:%u]\n%.*s", i, i, buf);

		/*
		 * Parse URL request
		 */
		if ( parse_request(client_sock, buf, i) != STS$K_SUCCESS )
			continue;

		/*
		 * Get VT User-Agent and form VTID - <ip:port,"User-Agent">
		 */
		if ( (tmp = strstr(buf, "User-Agent:")) && sscanf(tmp, "User-Agent: %s[^\n]",  user_agent) )
			$ASCLEN(&req.vtid) = sprintf($ASCPTR(&req.vtid), "%s:%d,\"%s\"", inet_ntoa(remote.sin_addr), ntohs(remote.sin_port), user_agent);

		/*
		 * LINK UID request
		 */
		if ( req.req_type == LINK )
		{
			if ( qi_auth(&chan, &req.qi_ip) != STS$K_SUCCESS )
			{
				$LOG(STS$K_ERROR, "Authentication to QI failed");
				send_ans(client_sock, HTTP_401);
				continue;
			}

			if ( qi_req(chan, req.cid, STMQR$REQ_LINKUID, req.vtid, req.udata) != STS$K_SUCCESS )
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

		/* LOGIN request already processed in parse_request function */

		/*
		 * STREAM request
		 */
		if ( (req.req_type != STREAM) && (req.req_type != MOVIE) )
			continue;

		/*
		 * Start STM-Agent process
		 */
		if ( (status = start_streamer_process(&pid, client_sock, req.cid, remote, STREAM, req.start_pos)) != STS$K_SUCCESS )
			exit_flag = $LOG(STS$K_FATAL, "Start Agent process failure");

		/*
		 * Check status of starting Agent
		 */
		if ( status != STS$K_SUCCESS )
		{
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
		if ( qi_auth(&chan, &req.qi_ip) != STS$K_SUCCESS )
		{
			$LOG(STS$K_ERROR, "Authentication to QI failed");
			send_ans(client_sock, HTTP_401);
			kill(pid, STS$K_SUCCESS);
			continue;
		}

		/*
		 * Sent START_CID request to QI
		 */
		if ( qi_req(chan, req.cid, STMQR$REQ_STARTCID, req.vtid, req.udata) != STS$K_SUCCESS )
		{
			$LOG(STS$K_INFO, "Error Start CID %d", req.cid);
			close(chan);
			send_ans(client_sock, HTTP_403);
			kill(pid, STS$K_SUCCESS);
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
		pthread_mutex_lock(&rest_mutex);
		//status = write(downloader.hPipe, &cid_info, cid_sz);
		status = write_cid(&cid_info);
		pthread_mutex_unlock(&rest_mutex);

		//if ( status != cid_sz )
		if ( status != STS$K_SUCCESS )
			exit_flag = $LOG(STS$K_FATAL, "Writing CID %d to Named pipe failure (%d bytes) -> %d", req.cid, status, errno);

		close(client_sock);
	}

	pthread_join(dwnldr_tid, NULL);
	close(sock);
	close(downloader.hPipe);

	return exit_flag;
}
