#define	__MODULE__	"STM-HYPER"
#define	__REVISION__	"X.54-04"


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
 *
 *	27-OCT-2015	RRL	Some cosmetic changes.
 *	30-OCT-2015	RRL	Added keep-alive checking for VT-client TCP-connection.
 *	18-NOV-2015	ARL	Added closing client socket after receiving signal form STM-agent
 *	 9-NOV-2015	RRL	Removed unused checking of number of input arguments.
 *	17-NOV-2015	RRL	Added closing socket descriptor of the STM-Agent in the signal handler.
 *	25-NOV-2015	RRL	Added -log=<logfile> option.
 *	12-OCT-2016	ARL	Back port from Win32, Named Pipe changed to Unix Domain Sockets
 *	 7-FEB-2017	RRL	Made changes according to actual Win32 version.
 *
 *	14-FEB-2017	RRL	Improved readability of the code by replacing 'struct downloader' standalone
 *				variables, also dramaticaly reduced CPU usage by excluding address computing during
 *				access to the downloader's fields;
 *				fixed trouble has been introduced by usage SCM_RIGHTS;
 *				removed some unused stuff, improved of comments formats.
 *
 *	16-FEB-2017	RRL	Correct handling 'VERIFY' request.
 *
 *	17-FEB-2017	RRL	Redesigned read_request () in part of handling of I/O timeout;
 *				fixed a connection bug has been introduced uninitialized addr/sport variables in the qi_auth();
 *				fixed incorrect computing number of active agents for the CID in the signal_handler ();
 *
 *	20-FEB-2017	RRL	Removed unused stuff; fixed incorrect piece of code ith the qi_auth(), now we working with local
 *				copy of the 'qilist';
 *				changed cast of configuration params;
 *
 *	23-FEB-2017	RRL	Fixed a bug in the qi_auth(), added a logic to prevent bumping the Hypervisor by request and transiting it to the QI.
 *
 *				added functionality to support options: /LOGFILE, /LOGSIZE, /BIND, /CONFIG;
 *				added peerid code to designate MIPS32 platform;
 *				added routine to purge semaphores in the /dev/shm/;
 *
 *	12-APR-2017	RRL	Added special error handling in the _stmqr$connect ().
 *
 *	25-APR-2017	RRL	Replaced exel() with execv();
 *				added experimental feature : multicast retranslation;
 *
 *	23-MAY-2017	RRL	X.54-01 : Added support of STMQR$ATTR_DURATION.
 *
 *	25-MAY-2017	RRL	Resolved incorrect binding.
 *
 *	 3-JUL-2017	RRL	Reorganazing an order of STM-Agent arguments.
 *
 *	 4-FEB-2018	RRL	X.54-02 : Fixed a bug with termination sequence detection in the read_request();
 *
 *	11-FEB-2018	RRL	X.54-03 : Fixed killing itself by kill(stm_dldr_pid = 0) in the downloader_monitor();
 *
 *	 3-MAR-2018	RRL	X.54-04 : Added URL decoding in the read_request().
 *
 * --
 */

#include	<stdio.h>
#include	<string.h>
#include	<dirent.h>
#include	<stddef.h>
#include	<stdlib.h>
#include	<sys/socket.h>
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


/*
 * Defines and includes for enable extend trace and logging
 */
#define		__TRACE__			/* Enable $TRACE facility macro		*/
#define		__FAC__	"HYPER"			/* Faclitity prefix for the $LOG stuff	*/
#define		__TFAC__ __FAC__ ": "		/* Special prefix for $TRACE		*/
#include	"StarLet.h"			/* Trace and logging utils		*/
#include	"STM-QInfo.h"			/* Query TI module			*/

#define		MAXCONNQLEN	135

struct __req__
{
	int	req_type,		/* REQ$K_* constants				*/
		cid,			/* CID - Content Id				*/
		start_pos,		/* A stream start position			*/
		chunk;			/* A chunk number in HLS mode			*/

	ASC	qi_ip,			/* QI-servers IPs list				*/
		udata,			/* User data					*/
		vtid,			/* VideoTerminal Id string: UA and so on ...	*/
		sid,			/* A sequence id in HLS mode			*/
		mcast;			/* A list of parameters to perfroms retranslation*/
} req;

/*
 * Names of HTTP request params
 */
enum	{
	REQ$K_VERIFY = 0,		/* Check available of PeerAgent			*/
	REQ$K_CROSSDOMAIN,		/* Flash Player request crossdomain before start*/
	REQ$K_LINK,			/* Link user NoxBit UID with user Broadcaster UID*/
	REQ$K_STREAM,			/* Request content as TV stream			*/
	REQ$K_MOVIE,			/* Request content as movie or TV archive	*/
	REQ$K_HLS,			/* Request playlist				*/

	REQ$K_MAX
};

const ASC reqs[REQ$K_MAX] =
{
	$ASCINI("verify"),
	$ASCINI("crossdomain.xml"),
	$ASCINI("link"),
	$ASCINI("stream"),
	$ASCINI("movie"),
	$ASCINI("hls")
};

/*
 * Names of URL params
 */

OPTS params[] =
{
	{$ASCINI("cid"),	&req.cid,	0,			OPTS$K_INT},
	{$ASCINI("qi"),		&req.qi_ip,	sizeof(req.qi_ip.sts),	OPTS$K_STR},
	{$ASCINI("udata"),	&req.udata,	sizeof(req.udata.sts),	OPTS$K_STR},
	{$ASCINI("sid"),	&req.sid,	sizeof(req.sid.sts),	OPTS$K_STR},
	{$ASCINI("chunk"),	&req.chunk,	0,			OPTS$K_INT},
	{$ASCINI("mcast"),	&req.mcast,	sizeof(req.mcast.sts),	OPTS$K_STR}
};
#define PARAMS_COUNT	$ARRSZ(params)

/*
 * HTTP responses
 */
enum	{
	HTTP_200 = 0,
	HTTP_400,
	HTTP_401,
	HTTP_401_AUTH,
	HTTP_403,
	HTTP_408,
	HTTP_500,
	HTTP_CRSDMN
};


const char http_ans [][512] = {
{"HTTP/1.1 200 OK" CRLF "Version: HTTP/1.1" CRLF "Access-Control-Allow-Origin: *" CRLF CRLF},
{"HTTP/1.1 400 Bad Request" CRLF "Access-Control-Allow-Origin: *" CRLF "Version: HTTP/1.1" CRLF CRLF},
{"HTTP/1.1 401 Unauthorized" CRLF "Access-Control-Allow-Origin: *" CRLF "Version: HTTP/1.1" CRLF CRLF},
{"HTTP/1.1 403 Forbidden" CRLF "Version: HTTP/1.1" CRLF "Access-Control-Allow-Origin: *" CRLF CRLF},
{"HTTP/1.1 408 Request Timeout" CRLF "Version: HTTP/1.1" CRLF "Access-Control-Allow-Origin: *" CRLF CRLF},
{"HTTP/1.1 500 Internal PeerAgent Error" CRLF "Version: HTTP/1.1" CRLF "Access-Control-Allow-Origin: *" CRLF CRLF},
{"HTTP/1.1 200 OK" CRLF "Version: HTTP/1.1" CRLF "Access-Control-Allow-Origin: *" CRLF
	"Cache-Control: max-age=1209600" CRLF
	"Connection: close" CRLF
	"Content-Type: text/xml"  CRLF
	"Server: StarLet-TV PA/" __REVISION__ "/" __ARCH__NAME__ "/Build at " __DATE__ " " __TIME__ CRLF CRLF

	"<?xml version=\"1.0\"?>" CRLF
	"<!DOCTYPE cross-domain-policy SYSTEM \"http://www.adobe.com/xml/dtds/cross-domain-policy.dtd\">" CRLF
	"<cross-domain-policy>" CRLF
	"<allow-access-from domain=\"*\"/>" CRLF
	"</cross-domain-policy>"}
};

const size_t http_ans_sz = $ARRSZ(http_ans);

#define RSTCOUNT        13		/* Count of trying of restarting Downloader		*/
#define MAXCIDS		256		/* Maximum of served CID				*/

/*
 * Global configuration parameters
 */
int		port = 6689,		/* Main port to accept request to PeerAgent		*/
		iotmo = 5;		/* An I/O timeout of network operations			*/

					/* A host address for RPC communication			*/
ASC		qiaddrs = {$ASCINI("50.7.141.10,185.74.223.182,185.74.223.183")},
		vcache = {0},		/* A directory root to keep accumulated files		*/
		pass = {$ASCINI("KuC1w0n")},
		speer_id = {0},		/* Bit Torrent's Peer Id				*/
		cfgfile = {0},		/* A name of the config file				*/
		logfile = {$ASCINI("")},/* Log file name					*/
					/* A default local socket name				*/
		bindto = {$ASCINI("0.0.0.0:6689")};

int		keep = 67,		/* A time to keep torrent / *.dat files in seconds	*/
		trace = 0,		/* Produce extensible diagnostic output			*/
		port_min = 6881,	/* Bottom border of range listen ports for libTorrent	*/
		port_max = 6889,	/* Top border of rang listen ports for libTorrent	*/
		time_update = 7,	/* Interval for update torrent files on RPC		*/
		delay = 5,		/* Delay in seconds before start streaming		*/
		uid = 999,
		logsize = 0,
		duration = 55;

OPTS optstbl [] =
{
		{$ASCINI("config"),	&cfgfile,sizeof(cfgfile.sts),		OPTS$K_CONF},
		{$ASCINI("uid"),	&uid, 0,				OPTS$K_INT},
		{$ASCINI("pass"),	&pass, sizeof(pass.sts),		OPTS$K_PWD},

		{$ASCINI("bind"),	&bindto, sizeof(bindto.sts),		OPTS$K_STR},
		{$ASCINI("qi"),		&qiaddrs, sizeof(qiaddrs.sts),		OPTS$K_STR},
		{$ASCINI("dir"),	&vcache, sizeof(vcache.sts),		OPTS$K_STR},
		{$ASCINI("keep"),	&keep, 0,				OPTS$K_INT},
		{$ASCINI("trace"),	&trace, 0,				OPTS$K_OPT},
		{$ASCINI("port_min"),	&port_min, 0,				OPTS$K_INT},
		{$ASCINI("port_max"),	&port_max, 0,				OPTS$K_INT},
		{$ASCINI("time_update"),&time_update, 0,			OPTS$K_INT},
		{$ASCINI("delay"),	&delay, 0,				OPTS$K_INT},

		{$ASCINI("logfile"),	&logfile, sizeof(logfile.sts),		OPTS$K_STR},
		{$ASCINI("logsize"),	&logsize,	0,			OPTS$K_INT},

		OPTS_NULL		/* Options list terminator		*/
};

/*
 * Array for send params to child processes
 */
const char	stm_agnt [] = "STM-Agent",
		stm_dldr [] = "STM-Downloader";
char	args[NAME_MAX],			/* Arguments list string		*/
	exe_path[NAME_MAX] = "./";	/* A path to executables STM-*.exe	*/


#pragma	pack(push)
#pragma	pack(1)

typedef struct __cid__
{
	int	cid,			/* Content_id				*/
		qi_sd,			/* QI socket descriptor			*/
		state;			/* 1 - CID is active			*/
	ASC	qi_ip;			/* List of QI ip addresses		*/

	/* --- Variable part of the structure follows --- */
	struct sockaddr_in	rsock;	/* A QI remote socket			*/
	pid_t	stm_agnt_pid;		/* PID of STM-Agent served the CID	*/
	struct sockaddr_in	maddr;	/* A socket with the multicast group	*/

} CID;

#pragma	pack(pop)

const int cid_sz = offsetof(CID, rsock);/* A length of the data to be got over pipe to Downloader*/


					/* Array to keep all server CIDs	*/
CID			cids_tbl[MAXCIDS];
int			cids_cnt = 0;

pthread_mutex_t	proc_handles_lock = PTHREAD_MUTEX_INITIALIZER;

/*
 * Contains information about STM-Downloader process
 */
pid_t	stm_dldr_pid;			/* Pid of process			*/
int	stm_dldr_ctl;			/* Named Pipe Handle			*/

int	exit_flag = 0;			/* Global exit flag			*/


int	write_cid	(CID *cid_info)
{
int status;
struct iovec vector;
struct msghdr msg;	/* the complete message */
union	{		/* This is a control message to pass only one socket descriptor */
	struct cmsghdr cmh;
	char   cmdata[CMSG_SPACE(sizeof(int))];
} __pdu;
struct cmsghdr *cmsg = (struct cmsghdr *) &__pdu ;

	memset(&msg, 0, sizeof(msg));
	memset(&__pdu, 0, sizeof(__pdu));

	/* Set up the iovec and msg ...	*/
	vector.iov_base	= cid_info;
	vector.iov_len	= cid_sz;

	msg.msg_name	= NULL;
	msg.msg_namelen	= 0;
	msg.msg_iov	= &vector;
	msg.msg_iovlen	= 1;

	msg.msg_controllen = cmsg->cmsg_len = sizeof(__pdu);
	msg.msg_control	= cmsg;

	/* We use follows attributes to correct transfer socket descriptor
	 * to chlid process
	 */
	if ( cid_info->qi_sd != -1 )
		{
		cmsg->cmsg_level= SOL_SOCKET;
		cmsg->cmsg_type	= SCM_RIGHTS;

		memcpy(CMSG_DATA(cmsg), &cid_info->qi_sd, sizeof(cid_info->qi_sd));
		}

	if ( (status = sendmsg( stm_dldr_ctl, &msg, 0)) != vector.iov_len )
		return	$LOG(STS$K_FATAL, "sendmsg(%d, %d octets) -> %d, errno = %d", stm_dldr_ctl, vector.iov_len, status, errno);

	return	SS$_NORMAL;
}

/*
 * Signal handler for catching finish signal from childs
 */
void signal_handler(int sig, siginfo_t *siginfo, void *context)
{
int status = 0, pind, cid, i;
CID	*cidp, oldcid;

	$LOG(STS$K_INFO, "Processing signal %d from  PID=%d, si_code = %d, si_errno = %d, si_signo = %d",
			sig, siginfo->si_pid, siginfo->si_code, siginfo->si_errno, siginfo->si_signo);

	/*
	 * Check which child process finished
	 */
	if ( siginfo->si_pid == stm_dldr_pid )
		{
		/* Wait death of the Downloader process ...	*/
		$LOG(STS$K_INFO, "Wait for end of the STM-Downloader, PID = %d", siginfo->si_pid);

		stm_dldr_pid = 0;
		waitpid(siginfo->si_pid, &status, 0);

		$LOG(STS$K_SUCCESS, "STM-Downloader has stopped (status=%#x) and will be restarted", status);
		}
	else /* One of STM-Agents processes finished */
		{
		$LOG(STS$K_INFO, "STM-Agent/STM-Movie has stopped with PID = %d", siginfo->si_pid);

		/* Destroy zombi process STM-Agent */
		waitpid(siginfo->si_pid, &status, WNOHANG);

		pthread_mutex_lock(&proc_handles_lock);

		/* Find process with specific PID in list of cids and delete	*/
		for ( cidp = cids_tbl, pind = 0; pind < cids_cnt; pind++, cidp++)
			if ( cidp->stm_agnt_pid == siginfo->si_pid )
				break;

		if ( pind >= cids_cnt )
			{
			$LOG(STS$K_ERROR, "Unknow PID=%d", siginfo->si_pid);
			pthread_mutex_lock(&proc_handles_lock);

			return;
			}

		oldcid = *cidp;

		cid = cidp->cid;

		if ( pind < (--cids_cnt) )
			cids_tbl[pind] = cids_tbl[cids_cnt];

		pthread_mutex_unlock(&proc_handles_lock);

		/*
		* If no more agents associated with CID - send 'stop downloading'
		*/
		for ( i = 0, status = 1, cidp = cids_tbl; (i < cids_cnt) && (status = (cid - cidp->cid)); i++, cidp++);

		if ( status )
			{
			$IFTRACE(trace, __TFAC__ "No Agents served CID=%d", oldcid.cid);
			oldcid.state = 0;

			$LOG(STS$K_INFO, "Send 'stop downloading' CID=%d (%d octets)", oldcid.cid, cid_sz);

			if ( !(1 & (status = write_cid(&oldcid))) )
				exit_flag = $LOG(STS$K_FATAL, "Sent 'stop downloading' CID=%d, errno = %d",
						oldcid.cid, errno);

			close(oldcid.qi_sd);
			}
		}

	$LOG(STS$K_INFO, "Signal %d from PID = %d processing finished.", sig, siginfo->si_pid);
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
int	create_and_listen	(
			int	*sd,
			int	port
				)
{
struct sockaddr_in local;       /* server socket address structure  */
int on = 1;
char	lia[512] = {0}, lpn[32] = {0};

	/*
	 * Create an TCP socket and checking that creation is success,
	 *	otherwise return bad status and save error code
	 */	if ( ( *sd = socket(AF_INET, SOCK_STREAM, 0) ) == -1 )
		return $LOG(STS$K_FATAL, "socket() -> %d, errno = %d", *sd, errno);

	if ( setsockopt(*sd, SOL_SOCKET, SO_REUSEADDR, &on, sizeof(on)) == -1 )
		$LOG(STS$K_WARN, "setsockopt(%d, SO_REUSEADDR), errno = %d", *sd, errno);

#ifdef SO_REUSEPORT
	if ( setsockopt(*sd, SOL_SOCKET, SO_REUSEPORT, &on, sizeof(on)) == -1 )
		$LOG(STS$K_WARN, "setsockopt(%d, SO_REUSEPORT), errno = %d", *sd, errno);
#endif

	/*
	 * Filling local address structure
	 */
	memset(&local, 0, sizeof(local));
	local.sin_family = AF_INET;
	local.sin_addr.s_addr = INADDR_ANY;
	local.sin_port = htons(port);

	if ( sscanf($ASCPTR(&bindto), "%256[^:\n]:%8[0-9]", lia, lpn) )
		{
		if (  (port = atoi(lpn)) )
			local.sin_port = htons(port);

		inet_aton(lia, &local.sin_addr.s_addr);
		}


	$LOG(STS$K_INFO, "[#%d] Init listener on  %s:%d ...", *sd, inet_ntoa(local.sin_addr), ntohs(local.sin_port));

	/*
	 * Trying to bind created TCP socket to specific port
	 *	if bind fails - save error code and return bad status
	 */
	if ( bind(*sd, (struct sockaddr*)&local, sizeof(local)) == -1 )
		{
		close(*sd);
		return $LOG(STS$K_FATAL,"bind(%d, port = %d) -> %d", *sd, port , errno);
		}

	/*
	 * Switching socket to listening mode
	 */
	if( listen(*sd, MAXCONNQLEN) == -1 )
		{
		close(*sd);
		return $LOG(STS$K_FATAL, "listen(%d, %d) -> %d", *sd, MAXCONNQLEN, errno);
		}

	return $LOG(STS$K_SUCCESS, "[#%d] Start listening on %s:%d", *sd, inet_ntoa(local.sin_addr), ntohs(local.sin_port));
}


/*
**  Description:
**	Read from network socket HTTP URL-encoded formed request with timeout
**
**  Input:
**	sd	- socket descriptor
**	buf	- a buffer to accept received request
**	bufsz	- a size of the buffer
**
**  Output:
**	retlen	- a length of the HTTP request w/o termination CRLFCRLF sequence
**
**  Returns:
**	Condition code: SS$_NORMAL - on success
**
*/
int	read_request	(
			int	sd,
			char *	buf,
			int	bufsz,
			int *	retlen
			)
{
int	status, len;
char	*cp;
struct pollfd pfd = {sd, POLLIN, 0};
time_t	now, etime;

	$IFTRACE(trace, __TFAC__ "[#%d] Start waiting HTTP URL-Encoded request (timeout = %d seconds) ...", sd, iotmo);

	/* Compute an end of I/O operation time	*/
	etime = iotmo + time(&now);

	for ( *retlen = len = 0, cp = buf;  len < bufsz; )
		{
		/*
		 * Wait for data or disconnection ...
		*/
		if( 0 >  (status = poll(&pfd, 1, iotmo * 1000)) )
			return	$LOG(STS$K_FATAL, "[#%d] poll() -> %d, errno = %d", sd, status, errno);

//		$IFTRACE(trace, __TFAC__ "[#%d] poll() -> %d, .revents = %08x(%08x), errno = %d",
//			sd, status,  pfd.revents, POLLIN, (status < 0) ? errno : 0);

		/* Do we reach an end of I/O time ?	*/
		if ( etime < time(&now) )
			break;

		if ( !(pfd.revents & POLLIN) )
			continue;

		if ( 0 < (status = recv(sd, cp, bufsz - len, 0)) )
			{
			cp	+= status;
			len	+= status;

			/* <CR><LF><CR><LF> ? */
			if ( (len >= sizeof(CRLFCRLF_LW))
				&& (status = ((*((int *) (cp - sizeof(CRLFCRLF_LW)))) == CRLFCRLF_LW)) )
				{
				*retlen = (len - sizeof(CRLFCRLF_LW));
				buf[*retlen] = '\0';

				$IFTRACE(trace, __TFAC__ "[#%d] Received from client buf[0:%u]\n%.*s", sd, *retlen, retlen, buf);

				__starlet$url_decode (buf, len, buf, *retlen, retlen);

				$IFTRACE(trace, __TFAC__ "[#%d] Decoded buf[0:%u]\n%.*s", sd, *retlen, retlen, buf);

				return	STS$K_SUCCESS;
				}

			continue;
			}

		$IFTRACE(trace, __TFAC__ "[#%d] recv() -> %d, errno = %d", sd, status, errno);

		if ( status <= 0 )
			break;
		}

	return	$LOG(STS$K_ERROR, "[#%d] Did not get HTTP URL-encoded request in %d seconds (got %d octets)", sd, iotmo, len);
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
int	send_ans	(int sd, int code)
{
int status = STS$K_SUCCESS, len;

	if ( code > $ARRSZ(http_ans) )
		return $LOG(STS$K_ERROR, "[#%d] code = %d is out of range (%d)", sd, code, $ARRSZ(http_ans));

	len = strnlen(http_ans[code], sizeof(http_ans[0]) - 1);

	if ( send(sd, http_ans[code], len, 0) != len )
		status = $LOG(STS$K_ERROR, "[#%d] Send (%d octets) answer (code = %d) failure -> %d", sd, len, code, errno);
	else	$IFTRACE(trace, __TFAC__ "[#%d] Answer[0:%d] = \n'%.*s'", sd, len, len, http_ans[code]);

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
int	lsd[2], i, argc, status;
pid_t	pid;

	/* Sanity check : STM-Downloader process has been started ?	*/
	if ( stm_dldr_pid )
		return STS$K_SUCCESS;

	/*
	 * [re] Create sockets pair to performs a communication between Hypervisor and Downloader
	 * Hipervisor sd[0] -> Downloader sd[1]
	 */
	if ( stm_dldr_ctl )
		close(stm_dldr_ctl);

	if ( status = socketpair(AF_UNIX, SOCK_SEQPACKET, 0, lsd) )
		return $LOG(STS$K_FATAL, "socketpair(AF_UNIX, SOCK_SEQPACKET) failure -> %d, errno = %d", status, errno);

	$IFTRACE(trace, "lsd = [%d, %d]", lsd[0], lsd[1]);

	/*
	 * Create new child process "STM-Downloader"
	 */
	switch ( pid = fork() )
		{
		case -1:
			return $LOG(STS$K_FATAL, "Forking Downloader, errno = %d", errno);

		case 0:
			{
			char	args[16][NAME_MAX], *argv[$ARRSZ(args)];

			prctl(PR_SET_NAME, stm_dldr);

			memset(args, 0, sizeof(args));
			memset(argv, 0, sizeof(argv));
			argc = 0;

			sprintf(args[argc++], "%s" __PATH_SEPARATOR_S "%s", exe_path, stm_dldr);
			sprintf(args[argc++], "-pipe_fd=%d", lsd[1]);

			$ASCLEN(&cfgfile) ? sprintf(args[argc++], "-config=%.*s", $ASC(&cfgfile)) : 1;
			$ASCLEN(&vcache) ? sprintf(args[argc++], "-dir=%.*s", $ASC(&vcache)) : 1;
			keep ? sprintf(args[argc++], "-keep=%d", keep) : 1;
			trace ? strcpy(args[argc++], "-trace") : 1;
			time_update ? sprintf(args[argc++], "-time_update=%d", time_update) : 1;
			$ASCLEN(&speer_id) ? sprintf(args[argc++], "-peer_id=%.*s", $ASC(&speer_id)) : 1;

			for (i = 0; i < argc; i++ )
				{
				argv[i] = &args[i];
				//$IFTRACE(trace, "argv[%02d] = %s", i, argv[i]);
				}

			if ( status = execv(argv[0], argv) )
				return $LOG(STS$K_FATAL, "execv(%s,...)-> %d, errno = %d", args[0], status, errno);
			}

			break;

			/* Main branch */
		default:
			$LOG(STS$K_SUCCESS, "%s" __PATH_SEPARATOR_S "%s was started with PID = %d, pipe_fd = %d -> %d",
				exe_path, stm_dldr, pid, lsd[0], lsd[1]);
		}


	/* first SD is our , the second - Downloader's			*/
	stm_dldr_ctl = lsd[0];
	stm_dldr_pid = pid;

	return	STS$K_SUCCESS;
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
void *	downloader_monitor	(void *arg)
{
int status = STS$K_SUCCESS, cid, i;
time_t	stime = 0, etime;
CID	*cidp;

	$LOG(STS$K_SUCCESS, "Downloader monitor was started ...");

	time(&stime);

	while ( !exit_flag )
		{
		/* Sleep for some seconds ...	*/
		for ( status = 3; status = sleep(status); );


		/* Check status of the STM-Downloader process	*/
		if ( (0 > waitpid(stm_dldr_pid, &status, WNOHANG)) || errno )
			$LOG(STS$K_INFO, "waitpid(%d) -> %d, errno = %d", stm_dldr_pid, status, errno);

		/*
		 * If status is not = 'good' or STM-Downlooader live is too long
		 * just send a SIGKILL to the process.
		 */
		if ( status || errno )
			{
			if ( stm_dldr_pid && (status = kill(stm_dldr_pid, SIGKILL)) )
				$LOG(STS$K_INFO, "kill(%d, SIGKILL) -> %d, errno = %d", stm_dldr_pid, status, errno);
			}
		else	continue;


		/* Try to restart the STM-Downloader		*/
		stm_dldr_pid = 0;
		if ( !(1 & start_downloader_process()) )
			{
			$LOG(STS$K_ERROR, "Failed to start STM-Downloader, retry in 3 seconds ...");
			continue;
			}
		else	time(&stime);

		/*
		 * Send all active CIDs via Named Pipe to Downloader
		 */
		for (cid = i = 0, cidp = cids_tbl; i < cids_cnt; i++, cidp++)
			{
			if ( cid == cidp->cid )
				continue;

			$LOG(STS$K_INFO, "Sent 'start downloading' CID %d (%d octets)", cidp->cid, cid_sz);

			if ( !(1 & (status = write_cid(cidp))) )
				{
				exit_flag = $LOG(STS$K_FATAL, "Writing CID %d to Named pipe failure (%d octets) -> %d, errno = %d",
					cidp->cid, cid_sz, status, errno);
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
int	 start_agent	(pid_t *pid, int client_sock, int cid, struct sockaddr_in remote, int agent_type, int start_pos)
{
int	status, i, argc;

	/*
	 *  Is downloader started successfully?
	 */
	if ( !stm_dldr_pid )
		return $LOG(STS$K_FATAL, "Abort start of STM-Agent because STM-Downloader has not started");

	/*
	 * Create new child process "STM-Agent"
	 */
	switch ( *pid = fork() )
		{
		/* On any error */
		case -1:
			return $LOG(STS$K_FATAL, "Forking Agent failure -> %d", errno);

		/* STM-agent branch (entry point) */
		case 0:
			{
			char args[16][NAME_MAX], *argv[$ARRSZ(args)];

			prctl(PR_SET_NAME, stm_agnt);

			/*
			 * Form params for STM-Agent
			 */
			memset(args, 0, sizeof(args));
			memset(argv, 0, sizeof(argv));
			argc = 0;

			sprintf(args[argc++], "%s" __PATH_SEPARATOR_S "%s", exe_path, stm_agnt);
			$ASCLEN(&cfgfile) ? sprintf(args[argc++], "-config=%.*s", $ASC(&cfgfile)) : 1;

			sprintf(args[argc++], "-chan=%d", client_sock);
			sprintf(args[argc++], "-cid=%d", cid);
			sprintf(args[argc++], "-duration=%d", duration);

			$ASCLEN(&vcache) ? sprintf(args[argc++], "-dir=%.*s", $ASC(&vcache)) : 1;
			trace ? strcpy(args[argc++], "-trace") : 1;
			delay ? sprintf(args[argc++], "-delay=%d", delay) : 1;
			agent_type == REQ$K_HLS ? strcpy(args[argc++], "-hls") : 1;
			$ASCLEN(&req.cid) ? sprintf(args[argc++], "-sid=%.*s", $ASC(&req.sid)) : 1;
			req.chunk ? sprintf(args[argc++], "-chunk=%d", req.chunk) : 1;
			$ASCLEN(&req.mcast) ? sprintf(args[argc++], "-mcast=%.*s", $ASC(&req.mcast)) : 1;

			for (i = 0; i < argc; i++ )
				{
				argv[i] = &args[i];
				$IFTRACE(trace, "argv[%02d] = %s", i, argv[i]);
				}

			if ( status = execv(argv[0], argv) )
				return $LOG(STS$K_FATAL, "execv(%s,...)-> %d, errno = %d", argv[0], status, errno);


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
 *      Parse received HTTP Get request from VT, process a some set of the request internaly.
 *
 *  INPUT:
 *      clnt_sd	- VT network socket descriptor
 *      buf	- HTTP request body to be parsed
 *	len	- HTTP's reqiest body len
 *	rsock	- A remote socket structure
 *
 *  OUTPUT:
 *	NONE
 *
 *  RETURN VALUE:
 *	Status code (See StarLet.h -> Logging facility (STS$K codes)
 *	SS$_SKIP_CHECKS - the request has been processed in the routine and
 *			future processing should be skipped.
 *
 *--
 */
int	parse_request	(
		int	clnt_sd,
		char*	buf,
		int	len,
	struct sockaddr_in * rsock
			)
{
int	i, status;
char tmp[255], *ptr, param[255];

	/*
	 * PARSING HTTP HEADER OF 'GET' REQUEST
	 * Possible variants
	 *	GET /verify HTTP/1.1 ...
	 *	GET /crossdomain.xml HTTP/1.1 ...
	 *	GET /<req>?<cid=value>[&qi=<ip1,ip2,ip3,...,ipn>&<udata=value>]
	 *	GET /hls?<cid_type>&<cid=value>[&qi=<ip1,ip2,ip3,...,ipn>&<udata=value>]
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
		send_ans(clnt_sd, HTTP_400);
		return $LOG(STS$K_ERROR, "[#%d] Illformed request '%.*s'", clnt_sd, len, buf);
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
	sscanf(buf, "GET /%*16[^?\n]?%255[^\n ]", &tmp);
	for (i = 0; i < PARAMS_COUNT; i++)
		{
		if ( !(ptr = strstr(tmp, $ASCPTR(&params[i].name))) )
			continue;

		ptr += $ASCLEN(&params[i].name);

		if ( sscanf(ptr, "=%%22%255[^%%]%%22", param) ||
		     sscanf(ptr, "=\"%255[^\"]", param) ||
		     sscanf(ptr, "=%255[^& \n]", param)  )
			{
			$IFTRACE(trace, "%.*s[0:%d]='%s'", $ASC(&params[i].name), status = strlen(param), param);

			if ( params[i].type == OPTS$K_INT )
				*((int*)params[i].ptr) = atoi(param);
			else /* OPTS$K_STR */
				$ASCLEN(params[i].ptr) = sprintf($ASCPTR(params[i].ptr), "%s", param);
			}
		}

	/*
	 * Get VT User-Agent and form VTID - <[cids]ip:port,"User-Agent">
	 */
	for ( i = 1, status = 0; req.cid && (i < cids_cnt); i++)
		status += (req.cid == cids_tbl[i].cid);

	if ( (ptr = strstr(buf, "User-Agent:")) && sscanf(ptr, "User-Agent: %s[^\n]",  tmp) )
		$ASCLEN(&req.vtid) = sprintf($ASCPTR(&req.vtid), "[%d]%s:%d,\"%s\"",
			status, inet_ntoa(rsock->sin_addr), ntohs(rsock->sin_port), tmp);
	else	$ASCLEN(&req.vtid) = sprintf($ASCPTR(&req.vtid), "[%d]%s:%d",
			status, inet_ntoa(rsock->sin_addr), ntohs(rsock->sin_port) );

	$IFTRACE(trace, __TFAC__ "[#%d] VTID[0:%u] = ('%.*s')",clnt_sd, $ASCLEN(&req.vtid), $ASC(&req.vtid) );

	switch ( req.req_type )
	{
		case REQ$K_VERIFY:
			send_ans(clnt_sd, HTTP_200);
			return SS$_SKIP_CHECKS;

		case REQ$K_CROSSDOMAIN:
			send_ans(clnt_sd, HTTP_CRSDMN);
			return SS$_SKIP_CHECKS;

		case REQ$K_HLS:
		case REQ$K_LINK:
		case REQ$K_STREAM:
		case REQ$K_MOVIE:
			if ( !req.cid )
				{
				send_ans(clnt_sd, HTTP_400);
				return $LOG(STS$K_ERROR, "[#%d] No CID in request '%.*s'",clnt_sd, len, buf);
				}

			/* */
			if ( !$ASCLEN(&req.qi_ip) )
				$ASCLEN(&req.qi_ip) = sprintf(&$ASCPTR(&req.qi_ip)[$ASCLEN(&req.qi_ip)], "%.*s", $ASC(&qiaddrs));

			return STS$K_SUCCESS;

		default:
			$LOG(STS$K_ERROR,"[#%d] Illegal/unrecognized request code = %d",clnt_sd, req.req_type);
	}

	return STS$K_ERROR;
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
int  status = 0, chan = 0, port = 0;
STMQR_PDU pdu;
char  nonce[128], welcome[1024], *qi, *ctx, qilist[256] = {0}, addr[128], sport[32];
unsigned short  lenwel = 0, nonlen = 0;
ILE3  in_items [] = {	{STMQR$ATTR_WELCOME, sizeof(welcome), welcome, &lenwel},
			{STMQR$ATTR_NONCE, sizeof(nonce), nonce, &nonlen},  $ILENULL};

	$IFTRACE(trace, __TFAC__ "qi_ip[0:%u] = '%.*s', peer id [0:%u] = '%.*s'",
		$ASCLEN(qi_ip), $ASC(qi_ip),
		$ASCLEN(&speer_id), $ASC(&speer_id));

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
		return $LOG(STS$K_FATAL, "[#%d] Error reading 'welcome', status = %d, errno = %d", chan, status, errno);

	status = _stmqr$pdu2ile(&pdu, in_items);


	{ /* I.1 Generate a SHA1 digest = f(user, password) */
	int	_uid = htonl(uid);
	char	buf[128], digest[SHA_DIGEST_LENGTH], snonce[SHA_DIGEST_LENGTH*2];
	SHA_CTX  sha;
	ILE2  out [] = {
		{STMQR$ATTR_UID, sizeof(_uid), (char*)&_uid},
		{STMQR$ATTR_DIGEST, sizeof(digest), digest},
		{STMQR$ATTR_PID, $ASCLEN(&speer_id), $ASCPTR(&speer_id)},
		$ILENULL };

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
	 * Form PDU and send to network ...
	 */
	$IFTRACE(trace, __TFAC__ "[#%d] ->Auth, UID=%d, Peer Id = '%.*s'", chan, uid, $ASC(&speer_id));

	status = _stmqr$ile2pdu(&pdu, out, sizeof(pdu));
	pdu.code = STMQR$REQ_AUTH;
	if ( !(1 & (status = _stmqr$send_pdu(chan, &pdu))) )
		return	$LOG(status, "[#%d] Sending authentication request", chan);

	/*
	 * Wait and read an answer, check Authentication condition status
	 */
	if ( !(1 & (status = _stmqr$read_pdu(chan, &pdu, sizeof(pdu)))) )
		return	$LOG(status, "[#%d] Reading an answer to authentication request", chan);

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
int	qi_req	(
	int	chan,
	int	cid,
	unsigned req_type,
	ASC *	vtid,
	ASC *	udata
		)
{
int status = 0, _duration = 0;
STMQR_PDU pdu;
unsigned _cid = htonl(cid);
unsigned short	retlen = 0;
ILE2  out [] ={ {STMQR$ATTR_CID, sizeof(_cid), (char*)&_cid},
		{STMQR$ATTR_VTID, $ASCLEN(vtid), $ASCPTR(vtid)},
		{STMQR$ATTR_UDATA, $ASCLEN(udata), $ASCPTR(udata)},
		$ILENULL};
ILE3  in [] ={ {STMQR$ATTR_DURATION, sizeof(_duration), (char*)&_duration,  &retlen},
		$ILENULL};

	/*
	 * StartCID / LinkUID
	 * So, at this point we expect that authentication is OK,
	 * in any other case communication problem is will be take place
	 */
	status = _stmqr$ile2pdu(&pdu, out, sizeof(pdu));
	pdu.code = req_type;
	if ( (status = _stmqr$send_pdu(chan, &pdu)) != STS$K_SUCCESS )
		return $LOG(STS$K_FATAL,"[#%d] Sending request, status = %d, errno = %d", chan, status, errno);

	if ( !(1 & (status = _stmqr$read_pdu(chan, &pdu, sizeof(pdu)))) )
		return $LOG(STS$K_FATAL,"[#%d] Reading answer, status = %d, errno = %d", chan, status, errno);

	status = _stmqr$pdu2ile(&pdu, in);
	duration = ntohl(_duration);

	$IFTRACE(trace, __TFAC__ "[#%d] <-Answer: code = %08x, duration = %d", chan, pdu.code, duration);

	return pdu.code;
}

/**
 * @brief sem_clenaup - scan and remove OS semaphores in the /dev/shm/ for *StarLet-TV-CID*.
 *
 * @return
 */
int	sem_clenaup	(void)
{
int	status;
DIR     *dir;
struct  dirent *dent;

	if ( !(dir = opendir("/dev/shm/")) )
		return	$LOG(STS$K_WARN, "opendir(%s), errno = %d", "/dev/shm/", errno);

	/* Looking for a latest stream file for the <CID> */
	while ( dent = readdir(dir) )
		{
		/*
		 * Skip unrelated files ...
		 */
		if ( !(1 & __starlet$pattern_match(dent->d_name, "*StarLet-TV-CID=*")) )
			continue;

		if ( status = sem_unlink(dent->d_name + strlen("sem.")) )
			$LOG(STS$K_FATAL, "sem_unlink(%s) -> %d, errno = %d", dent->d_name, status, errno);
		}

	closedir(dir);

	return	SS$_NORMAL;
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
int	main	(int argc, char* argv[])
{
int sock, clnt_sd = 0, i, status = 0, qi_sd, ___delay = 0;
struct sigaction act;			/* struct for redefine signal handler   */
struct sockaddr_in remote;		/* client socket address structure      */
socklen_t len;				/* length of address structure           */
char	buf[1024], *tmp;
pthread_t dwnldr_tid;			/* Monitor of Downloader process	*/
CID	cid_info;


#if	0
	{
	char	url[] = "http://192.168.1.20:6689/stream?cid=78&qi=\"185.74.223.182,185.74.223.183,50.7.141.10\"",
		out[1024];

	fprintf(stdout, "[%d]%s\n", sizeof(url) - 1, url);
	fflush(stdout);

	status = __starlet$url_encode (url, sizeof(url) - 1, buf, sizeof(buf), &i);

	fprintf(stdout, "[%d, %d]%s\n", i, strlen(buf), buf);
	fflush(stdout);


	status = __starlet$url_decode (buf, i, buf, sizeof(out), &i);

	fprintf(stdout, "[%d, %d]%s\n", i, strlen(buf), buf);
	fflush(stdout);



	return	0;


	}
#endif



	$LOG(STS$K_INFO, "Rev: " __REVISION__ "/"  __ARCH__NAME__   ", Starting ... (built  at "__DATE__ " " __TIME__ " with CC " __VERSION__ ")");

	/*
	 * Process command line arguments
	 */
	__starlet$getparams(argc, argv, optstbl);

	/*
	 * Log file name generation
	*/
	if ( $ASCLEN(&logfile) )
		{
		sprintf(buf, $ASCPTR(&logfile), __MODULE__, getpid ());

		__starlet$setlogfile(buf);
		}

	__starlet$showparams(optstbl);

	/* Remove has been created semaphores	*/
	sem_clenaup ();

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
		return $LOG(STS$K_FATAL, "Registering signal handler failure -> %d", errno);

	/* Path to executables ...	*/
	if ( tmp  = strrchr(argv[0], __PATH_SEPARATOR) )
		{
		memcpy(exe_path, argv[0], i = tmp - argv[0]);
		exe_path[i] = '\0';
		}

	$LOG(STS$K_INFO, "Executables : '%s'", exe_path);

	/*
	 * Construct a path for cache directory
	 */
	if ( !$ASCLEN(&vcache) )
		$ASCLEN(&vcache) = sprintf($ASCPTR(&vcache), "/tmp/vcache");

	$LOG(STS$K_INFO, "Cache dir path : '%.*s'", $ASC(&vcache));

	/*
	 * Create torrent folder
	 */
	status = mkdir($ASCPTR(&vcache), 0777);
	if ( status && (errno != EEXIST) )
		return $LOG(STS$K_FATAL, "Cannot create directory '%.*s' -> %d", $ASC(&vcache), errno);
	else	$LOG(STS$K_SUCCESS, "Directory '%.*s' was created", $ASC(&vcache));


	/* Generate Peer Id		*/
	{
	unsigned	r[2];
	for (i = 1024; i && !RAND_bytes((unsigned char *) &r, sizeof(r)); i--);

	$ASCLEN(&speer_id) = (unsigned char) sprintf($ASCPTR(&speer_id), "%X%X" __AGENT__CODE__ , r[0], r[1]);
	}

	/*
	 * Start downloader process
	 */
	if ( !(1 & start_downloader_process()) )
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
	for (len = sizeof(remote), ___delay = 0; !exit_flag ; len = sizeof(remote))
		{
		/* Rewind logfile ... */
		__starlet$rewindlogfile(logsize);

		memset(&req, 0, sizeof(req));
		qi_sd = -1;

		/*
		 * If last request was not processed successfully - delay for some time
		 * to prevent bumping the QI with requests
		 */
		if ( ___delay )
			for (status = ___delay; status = sleep(status););

		___delay = 3;

		/*
		 * Wait and accept incoming connections requests
		 */
		if ( 0 > (clnt_sd = accept(sock, (struct sockaddr*)&remote, &len)) )
			return $LOG(STS$K_FATAL, "accept(%d) -> %d, errno = %d", sock, clnt_sd, errno);

		$IFTRACE(trace, __TFAC__ "Accepted new connection on port %d from %s:%d", port,
				inet_ntoa(remote.sin_addr), ntohs(remote.sin_port));

		if ( !(1 & read_request (clnt_sd, buf, sizeof(buf), (size_t *) &i)) )
			{
			close(clnt_sd);
			continue;
			}

		/* Parse URL-encoded request, some request will be processed internaly in the parse_request */
		if ( !(1 & (status = parse_request(clnt_sd, buf, i, &remote)))  || (status == SS$_SKIP_CHECKS) )
			continue;

		/* LINK UID request		*/
		if ( req.req_type == REQ$K_LINK )
			{
			if ( !(1 & qi_auth(&qi_sd, &req.qi_ip)) )
				{
				$LOG(STS$K_ERROR, "Authentication to QI failed");
				send_ans(clnt_sd, HTTP_401);
				}
			else if ( !(1 & (qi_req(qi_sd, req.cid, STMQR$REQ_LINKUID, &req.vtid, &req.udata))) )
				{
				$LOG(STS$K_ERROR, "Error Link UID for CID=%d", req.cid);
				send_ans(clnt_sd, HTTP_500);
				}
			else	{
				$IFTRACE(trace, __TFAC__ "Link UID for CID=%d SUCCESS", req.cid);
				send_ans(clnt_sd, HTTP_200);
				}

			close(qi_sd);
			continue;
			}

		/* STREAM/MOVIE requests	*/
		if ( (req.req_type != REQ$K_STREAM) && (req.req_type != REQ$K_MOVIE)
			&& (req.req_type != REQ$K_HLS) )
			{
			$LOG(STS$K_ERROR, "Unhandled request, code = %d", req.req_type);

			send_ans(clnt_sd, HTTP_400);
			continue;
			}

		/*
		** We don't check anything in case of SID<>0, in other case:
		** check that access to CID is has been authorized for the consumer (UID)
		*/
		if (!$ASCLEN(&req.sid) && !(1 & qi_auth(&qi_sd, &req.qi_ip)) )
			{
			$LOG(STS$K_ERROR, "Authentication to QI failed");

			close(qi_sd);
			send_ans(clnt_sd, HTTP_401);
			continue;
			}
		else if (!$ASCLEN(&req.sid) &&  !(1 & qi_req(qi_sd, req.cid, STMQR$REQ_STARTCID, &req.vtid, &req.udata)) )
			{
			$LOG(STS$K_ERROR, "Start CID=%d", req.cid);

			close(qi_sd);
			send_ans(clnt_sd, HTTP_403);
			continue;
			}

		if ( cids_cnt > MAXCIDS )
			{
			$LOG(STS$K_ERROR, "Failed to start agent, process count limit %d", MAXCIDS);

			close(qi_sd);
			send_ans(clnt_sd, HTTP_403);
			continue;
			}

		/* So, at this point we has been approved to serve stream/movie request
		 * for the consumer.
		 * Prepare CID information for adding to list of cids
		 */
		memset(&cid_info, 0, sizeof(cid_info));
		cid_info.state	= 1;
		cid_info.cid	= req.cid;
		cid_info.qi_sd	= qi_sd;
		cid_info.qi_ip	= req.qi_ip;

		/*
		* Start STM-Agent process
		*/
		pthread_mutex_lock(&proc_handles_lock);
		if ( !(1 & (status = start_agent(&cid_info.stm_agnt_pid, clnt_sd, req.cid, remote, req.req_type, req.start_pos))) )
			{
			pthread_mutex_unlock(&proc_handles_lock);

			exit_flag = $LOG(STS$K_FATAL, "Start Agent process failure");

			close(qi_sd);
			send_ans(clnt_sd, HTTP_500);
			continue;
			}

		cids_tbl[cids_cnt] = cid_info;
		cids_cnt++;

		pthread_mutex_unlock(&proc_handles_lock);

		$IFTRACE(trace, __TFAC__ "Send 'start downloading' CID=%d (%d bytes)", req.cid, cid_sz);

		if ( !(1 & (status = write_cid(&cid_info))) )
			{
			exit_flag = $LOG(status, "Writing CID %d to Named pipe failure (%d octets) -> %d, errno = %d",
				cid_info.cid, cid_sz, status, errno);
			break;
			}

		/*
		** We reach this point in successfull processed request,
		** prevent bumping the Hypervisor by requests ...
		*/
		sleep(1);
		close(clnt_sd);
		___delay = 0;
		}


	pthread_join(dwnldr_tid, NULL);
	close(sock);
	close(stm_dldr_ctl);

	status = $LOG(STS$K_INFO, "Stop programm, exit_flag = %d", exit_flag);
	return	exit_flag ? exit_flag : status;
}
