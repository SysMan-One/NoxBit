#define	__MODULE__	"STM-QINFO-SVC"
#define	__REVISION__	"X.54-01"


/*
*++
*
*  Environment: Unix, OpenVMS
*
*  Abstract: Streaming-System project
*
*  Description: This is a server side STM Query Info component of the Streaming System.
*	Listening for incominng connections requests, performs a processing of the QI-request.
*
*
*
*  Author: Ruslan R. Laishev
*
*  Environment: M$ Windoze and other *ix-ish ...
*
*  Creation date: 17-DEC-2015
*
*  Modification history:
*
*	29-DEC-2015	RRL	Improved diagnostic output. Some other non-principal changes.
*	15-MAR-2016	RRL	Redesigned server logic according latest changes of the Streaming System
*				infrastructure architecture, now QI is a central point of accumulation of the short
*				live information for TI and users' sessions contexts.
*	31-MAR-2016	RRL	Removed unused structures/objects definitions, some cosmetic code reorganazing.
*	 4-APR-2016	RRL	Recoding parallel access by using RW locks;
*				changed tiget() to performs localy maintained 'since';
*	30-MAY-2016	RRL	Changed listener() routine to start threads as DETACHED.;
*				added signal handler to correct shutdown the process;
*				fixed a logic bug in the chkparams() with the path validation.
*	21-JUN-2016	RRL	Adeed CLI option 'logsize', rename 'log' to 'logfile'.
*	23-JUN-2016	RRL	Added handling of the STMQR$ATTR_udata attribute.
*	27-JUN-2016	RRL	Added &sn=<ip:port> to StartCID & LinkUID requests.
*	29-JUN-2016	RRL	Improved communication error handling;
*				ulimit -n 512000!
*				sudo hping3 -c 10000 -d 120 -S -w 64 --flood 185.74.220.78 -p 3564
*	30-JUN-2016	RRL	Fixed error with getpeername()  on the closed TCP-connection.
*	 1-JUN-2016	RRL	Set idletmo to non-zero value to prevent infinity loooping in the processor().
*	14-JUL-2016	RRL	Changed TOKEN attribute to UDATA, added handling the UDATA into the startcid().
* *	14-JUL-2016	RRL	Fork STM-Qinfo2 project to try jump from session = thread processing model
*				to worker crew model (process N sessions by M threads, where N >>> M) to
*				reduce of resources consuming by huge number of threads. By other words: we try to reproduce
*				OpenVMS, The conjuction of the multistreaming I/O with multithreaded processors.
*	19-JUL-2016	RRL	Added configuration option /MAXWORKERS=<a maximum number of worker's threads>
*	20-JUL-2016	RRL	Changed form of the session-id for accounting, replaced pthread_self() by sctx.
*	21-JUL-2016	RRL	Fixed a bug in the stop_idle_session().
*	22-JUL-2016	RRL	Added shutdown_session () to close all session correctly with sending accounting.
*	25-JUL-2016	RRL	Fixed a logic bug in the stop_idle_session ().
*	28-JUL-2016	RRL	Implemented the failovering of the broadcaters feature: a two and more broadcater's sessions
*				can exist concurrently on the QI-node.
*	 4-AUG-2016	RRL	Correct a logic of failover publisher for stream/CID; some clearing of the diagnostic messages;
*				made 'events' area configurable & dinamicaly allocated at process startup time.
*	 9-AUG-2016	RRL	Correct diagnostic messages.
*	 6-SEP-2016	RRL	Fixed a bug in the shutdown_session ().
*	15-SEP-2016	RRL	Some code cleanuping, correct logic bug in the sig_handler () of switching TRACE mode
*	10-NOV-2016	RRL	Improved diagnostic message around of mutex lock/unlock.
*	14-NOV-2016	RRL	Added explicit initialization/destroing of sctx' mutexes in fight with EBUSY trouble.
*	15-NOV-2016	RRL	Disabled a generation of the SIGPIPE signal - all I/O errors has been handled bi implemented logic;
*				increased default 'maxstreams' from 512 to 1024;
*				added some code to performs more cleanuping actions at process' stopping time;
*	18-NOV-2016	RRL	Reduced a number of diagnostic messages.
*	24-NOV-2016	RRL	Improved diagnostic messages and troubleshooting.
*	25-NOV-2016	RRL	Increased default 'maxstreams' 1024 -> 4096, 'maxevents' 256 -> 512;
*				changes to maintain a number of stream consumers, see STMQR_STM.refcnt field.
*	26-NOV-2016	RRL	Changed mode from "w+" to "a" for T4 stat file.
*	29-NOV-2016	RRL	Changed _lock(sctxlist_mtx) to _timedlock in trying to find a STM-QInfo hung.
*	 1-DEC-2016	RRL	Changed logging format according to new Peer Id session's attribute.
*	 5-DEC-2016	RRL	Added a locking of sctx->lock in _t4_stat ().
*	 7-DEC-2016	RRL	Added __sessctx.flags field, removed .bcast. Now we don't process authorization requests for StartCID
*				with UAI$M_BYPASS bit set for the UID.
*	 8-DEC-2016	RRL	Allow use UID for ordinary user request by switching session from broadcaster to user by
*				clearing UAI$M_BCASTER bit in the __sessctx.flags.
*	13-DEC-2016	RRL	Switching to use _db_getstream3().
*	19-DEC-2016	RRL	Discovered and fixed problem with coordinating access to the session context ('sctx') in the worker() and idle session killer;
*				added a preallocation session contexts.
*	21-DEC-2016	RRL	Improved 'NoOnce' chalenge generation.
*	12-JAN-2017	RRL	Recoded contexts creation and maintenance; recoded _t4_stat ();
*
*	25-MAY-2017	RRL	Introduced an interoperation with the NETFITER/IPTABLES facility, prerequisites:
*				iptables -N NoxBit : create new chain is supposed to be used by QInfo
*				iptables -A INPUT -p TCP --dport 3564 --jump NoxBit : create a rule
*	13-JUL-2017	RRL	Disable NETFITER/IPTABLES,
*				X.54 : Added reading HTTP's formated answer from server to handling X-GoURL field.
*
*	19-JUL-2017	RRL	X.54-01 : Improved diagnostic messages;
*				replaced non-reenterant inet_ntoa() with inet_ntop();
*--
*/

#include	<stdlib.h>
#include	<string.h>

#if WIN32
#include	<WinSock2.h>
#else

#include	<stdio.h>
#include	<arpa/inet.h>
#include	<netinet/in.h>
#include	<sys/socket.h>
#include	<netdb.h>
#include	<errno.h>
#include	<fcntl.h>
#include	<dirent.h>
#include	<unistd.h>
#include	<openssl/sha.h>
#include	<openssl/rand.h>
#include	<sys/stat.h>
#include	<time.h>
#include	<poll.h>
#include	<pthread.h>
#include	<malloc.h>
#include	<signal.h>
#include	<sys/epoll.h>


#ifdef	__IPTABLES$ENABLE
#include	"libiptc/libiptc.h"
#include	<iptables/iptables.h>
#endif


#endif

#ifndef	WIN32
#pragma GCC diagnostic push
#pragma GCC diagnostic ignored  "-Wparentheses"
#pragma GCC diagnostic ignored  "-Wformat"
#pragma GCC diagnostic ignored  "-Wpointer-sign"
#pragma GCC diagnostic ignored  "-Wsign-compare"
#pragma GCC diagnostic ignored  "-Wimplicit-function-declaration"
#endif

#define		__FAC__	"STMQIS"	/* FAC prefix			*/
#define		__TFAC__ __FAC__ ": "	/* Special prefix for $TRACE	*/
#include	"StarLet.h"		/* Utilities stuff		*/
#include	"STM-QInfo.h"

static const int on	= 1,		/* Just ON option		*/
		tmo	= 13;		/* Timeout in seconds for I/O, poll, select */

volatile int	exit_flag = 0;

					/* A mutex to sync access to the cids/streams
					 * index area */
pthread_rwlock_t	cidsmtx = PTHREAD_RWLOCK_INITIALIZER;
STMQR_STM *	streams = NULL;		/* Area to keep streams' contexts		*/
STMQR_CID  *	cids;			/* Area to keep CID-stream sorted pairs		*/
volatile unsigned firstfreecid = 0;	/* A counter of current served streams		*/

char welcome []  = "StarLet-TV Query Info processor %x0DECBAD1 by StarLet Squad";

/*
 * A global configuration vector
*/
ASC	logfile = {$ASCINI("")},	/* Log file name				*/
	spool = {$ASCINI("/tmp/")},	/* A directory root to keep accumulated files	*/
	t4fspec = {0},			/* A file name to accamulate the statistic	*/
					/* in T4 format					*/
	dbuser,	dbpass, dbaddr, dbname;

unsigned	trace = 0,		/* Produce extensible diagnostic output		*/
	logsize = 0,			/* A limit log file size in octets		*/
	maxstreams = 4096,		/* A maximum served streams count		*/
	maxworkers = 3,			/* A maximum number of worker's threads		*/
	maxevents = 512,		/* A maximum I/O events to be returned by epoll_wait() */
	dbport = 0,
	dbthreads = 5,			/* A size of connections pool to DB Server	*/
	idletmo = 3,			/* A max Idle loops for the client context	*/
	blocked_delta = 67;		/* An interval of flushing block records from the
					  NETFILTER/IPTABLE NoxBit chain		*/

unsigned short	port = STMQR$K_PORT;	/* A TCP port number to listen on		*/

OPTS	optstbl [] = {
	{$ASCINI("config"),	NULL,	0,			OPTS$K_CONF},

	{$ASCINI("logfile"),	&logfile, sizeof(logfile.sts),	OPTS$K_STR},
	{$ASCINI("logsize"),	&logsize,	0,		OPTS$K_INT},
	{$ASCINI("trace"),	&trace,		0,		OPTS$K_OPT},
	{$ASCINI("t4"),		&t4fspec, sizeof(t4fspec.sts),	OPTS$K_STR},

	{$ASCINI("port"),	&port, 0,			OPTS$K_PORT},

	{$ASCINI("maxstreams"),	&maxstreams, 0,			OPTS$K_INT},
	{$ASCINI("maxworkers"),	&maxworkers, 0,			OPTS$K_INT},
	{$ASCINI("maxevents"),	&maxevents, 0,			OPTS$K_INT},

	{$ASCINI("idletmo"),	&idletmo, 0,			OPTS$K_INT},

	{$ASCINI("dbuser"),	&dbuser, sizeof(dbuser.sts),	OPTS$K_STR},
	{$ASCINI("dbpass"),	&dbpass, sizeof(dbpass.sts),	OPTS$K_STR},
	{$ASCINI("dbaddr"),	&dbaddr, sizeof(dbaddr.sts),	OPTS$K_STR},
	{$ASCINI("dbport"),	&dbport, sizeof(dbport),	OPTS$K_PORT},
	{$ASCINI("dbname"),	&dbname, sizeof(dbname.sts),	OPTS$K_STR},
	{$ASCINI("dbthreads"),	&dbthreads, 0,			OPTS$K_INT},

	OPTS_NULL
};

#define	IO_NOTUSED	0
#define	IO_IDLE		(1<<1)	/* Session context buffer: dont keep any data	*/
#define	IO_WRITE	(1<<2)	/* -- // -- contains outgoing data		*/
#define	IO_READ		(1<<3)	/* -- // -- contains a part of incoming data	*/
#define	IO_LENWORD	(1<<4)	/* Expect to read/send buffer length word	*/
#define	IO_CLOSED	(1<<5)	/* Context is supposed to be closed		*/

/* Definitions has been mapped from the noxbit.def$aflags table			*/
#define	UAI$M_BCASTER	(1<<0)
#define	UAI$M_AUDIT	(1<<1)
#define	UAI$M_BYPASS	(1<<2)
#define	UAI$M_NOACCNTG	(1<<3)
#define	UAI$M_AUTOLOGIN	(1<<4)


struct	__sessctx	{
	ENTRY		ioque;	/* Left & Right links in the queue		*/

	struct __sessctx *next;	/* A link to next session contect structure	*/


	unsigned int	iostate,/* See IO_* constants				*/
			events,	/* I/O events mask = copy from EPOLL		*/
			sd;	/* Socket descriptor				*/

	pthread_mutex_t	lock;	/* A lock to coordinate an access to the structure's fields */

	unsigned int	uid,
			flags;	/* See UAI$M_*					*/

	time_t		lastio,	/* A time stamp of the last I/O operation	*/
			since ;	/* A time stamp of the last requested TI	*/

	STMQR_STM *	pstm;	/* A pointer to stream context area linked to	*/
				/* the session					*/

	char	nonce[SHA_DIGEST_LENGTH];
	char	peer_id [ SHA_DIGEST_LENGTH ], peer_id_mbz;

	struct sockaddr_in rsock;/* Remote socket				*/
	unsigned short	boff,	/* An actual length of data in the <buf>	*/
			bcnt;	/* A size of data expected & to be read from socket */

	union	{
		STMQR_PDU	pdu;
		unsigned char buf[1];
		};

};
volatile struct __sessctx *sctxlist = NULL;		/* Global list of all session contexts		*/

QUEUE	iolist = QUEUE_INITIALIZER,	/* A list of ready to I/O session contexts	*/
	freectxlist = QUEUE_INITIALIZER;/* A list of free session contexts has been	*/
					/* releasedafter session close			*/

pthread_mutexattr_t mattr;


$ASCDECL(xgourl_asc, "X-GoURL:");	/* {tbs} */



#ifdef	__IPTABLES$ENABLE
struct xtc_handle *xtch;
const char xtc_tablename [] = "filter",	/* Default table name				*/
		xtc_chain[32] = "NoxBit",/* Special chanin for the our needs		*/
		xtc_target [32] = "DROP";/* We supposed to add only DROP rules		*/
pthread_mutex_t	xtc_mtx;



/*
 *  Description: add a new record into the NETFILETR to be blocked by source IP address.
 *
 *  Implicit input:
 *	src:	a source IP address
 *
 *  Output:
 *	NONE.
 *
 *  Return:
 *	condition code
 *
 */

static int __add_intruder (
		struct sockaddr_in *	src
			)
{
int	status;
struct	{
	struct ipt_entry fw;
	struct xt_standard_target target;
}	entry = {0};

	if ( !xtch )
		return	SS$_NORMAL;


	entry.fw.ip.src.s_addr = src->sin_addr.s_addr;
	entry.fw.ip.smsk.s_addr = inet_addr ("255.255.255.255");
	entry.fw.ip.proto = IPPROTO_TCP;

	/* target */
	entry.target.target.u.user.target_size = XT_ALIGN (sizeof (struct xt_standard_target));
	strncpy (entry.target.target.u.user.name, xtc_target, sizeof (entry.target.target.u.user.name));

	/* entry */
	entry.fw.target_offset = sizeof (struct ipt_entry);
	entry.fw.next_offset = entry.fw.target_offset + entry.target.target.u.user.target_size;

	pthread_mutex_lock (&xtc_mtx);

	if ( !iptc_append_entry(xtc_chain, &entry.fw, xtch) )
		status = $LOG(STS$K_ERROR, "iptc_append_entry(), errno = %d (%s)", errno, iptc_strerror (errno));

	else if ( !iptc_commit(xtch) )
		status = $LOG(STS$K_ERROR, "iptc_commit(), errno = %d (%s)", errno, iptc_strerror (errno));
	else	status = SS$_NORMAL;

	pthread_mutex_unlock (&xtc_mtx);

	return	status;
}

static int __flush_intruders (void)
{
time_t	now;
static time_t	lastflush = 0;

	now = time(&now);

	if ( !xtch || $ISINRANGE(now, lastflush, lastflush + blocked_delta) )
		return;

	lastflush = now;

	pthread_mutex_lock (&xtc_mtx);

	if ( xtch &&  !iptc_flush_entries (xtc_chain, xtch)  )
		$LOG(STS$K_ERROR, "iptc_flush_entries(), errno = %d (%s)", errno, iptc_strerror (errno));

	if ( !iptc_commit(xtch) )
		$LOG(STS$K_ERROR, "iptc_commit(), errno = %d (%s)", errno, iptc_strerror (errno));


	$IFTRACE(trace, __TFAC__ "Flushed locked IP list");

	pthread_mutex_unlock (&xtc_mtx);

}

#endif

/*
 * EPOLL stuff
 */
int	epollfd = 0, cntevents = 0;
struct epoll_event *events;
pthread_cond_t signevents = PTHREAD_COND_INITIALIZER;

/**
 * @brief __int_cmp	- compare two integer variable
 *
 * @param a	- a first one interger
 * @param b	- a second one interger
 *
 * @return	- 0 == two integer equivalence
 *		0 < - a < b
 *		0 > - a > b
 */
static	int	__int_cmp(
			int	*a,
			int	*b
			)
{
	return	*a - *b;
}

/*
 *  Description: check run-time parameters.
 *
 *  Implicit input:
 *	runp:	a parameters vector
 *
 *  Output:
 *	NONE.
 *
 *  Return:
 *	condition code
 *
 */
int	chkparams	(void)
{

	/*
	 * Check and add path separator at end of directory specification
	 */
	if ( spool.sts[spool.len - 1] != __PATH_SEPARATOR )
		{
		spool.sts[spool.len++]	= __PATH_SEPARATOR;
		spool.sts[spool.len]	= '\0';
		}

	dbthreads	= $RANGE(dbthreads, 1, 64);

	idletmo		= $RANGE(idletmo, 1, 120);

	maxstreams	= $RANGE(maxstreams, 8, 8192);
	maxworkers	= $RANGE(maxworkers, 1, 512);

	return	STS$K_SUCCESS;
}



/*
**  Description: Performs reading of the HTTP-formated header, return a buffer
**	with HTTP header w/o trailer CRLFCRLF terminator.
**
**  Input:
**	sd	- socket descriptor
**	buf	- a buffer to accept received request
**	bufsz	- a size of the buffer
**	retlen	- an actual length of the HTTP-heade

**
**  Output:
**	retlen	- a length of the HTTP request w/o termination CRLFCRLF sequence
**
**  Returns:
**	Condition code: SS$_NORMAL - on success
**
*/
int	read_http_hdr	(
			int	sd,
			char *	buf,
			int	bufsz,
			int *	retlen
			)
{
int	status, len, iotmo = 13;
char	*cp;
struct pollfd pfd = {sd, POLLIN, 0};
time_t	now, etime;

	$IFTRACE(trace, __TFAC__ "[#%d] Start waiting HTTP' status message (timeout = %d seconds) ...", sd, iotmo);

	/* Compute an end of I/O operation time	*/
	etime = iotmo + time(&now);

	for ( *retlen = len = 0, cp = buf;  len < bufsz; )
		{
		/*
		 * Wait for data or disconnection ...
		*/
		if( 0 >  (status = poll(&pfd, 1, iotmo * 1000)) )
			return	$LOG(STS$K_FATAL, "[#%d] poll() -> %d, errno = %d", sd, status, errno);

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

				//$IFTRACE(trace, __TFAC__ "Received from client buf[0:%u]\n'%.*s'", len, len, buf);

				return	STS$K_SUCCESS;
				}

			continue;
			}

		$IFTRACE(trace, __TFAC__ "[#%d] recv() -> %d, errno = %d", sd, status, errno);

		if ( status <= 0 )
			break;
		}

	return	$LOG(STS$K_ERROR, "[#%d] Did not get HTTP status  in %d seconds (got %d octets)", sd, iotmo, len);
}



/**
 * @brief iseol - Is the given char is End-Of-Line (CR, LF, NIL) ?
 *
 * @param c	- A character to be evaluated
 *
 * @return	- 0 No Match
 *		- 1 MATCH
 */
static inline int	iseol(int c)
{
	return	( (c == '\r') || (c == '\n') || (c == '\0') ) ? 1 : 0;
}




int	send_http_req(
		ASC *	req,
	unsigned	uid,
	unsigned	owner,
	unsigned	cid,
		ASC *	vtid,
		ASC *	auth,
		ASC *	udata,
struct sockaddr_in *	rsock,
		ASC *	gourl
		)

{
int	status, port = 80, chan = 0, len = 0;
char	proto[32] = {"http"}, host[255] = {0}, sport[32] ={0}, path[32] = "/", urlreq [ 1024 ], tmp[ 8192 ],
	tmp2[128], dig[128] = {0}, *cpsrc, *cpdst;
ASC	emptyudata = {0};

	if ( !udata )
		udata = &emptyudata;

	/*
	 * http://172.0.0.1/
	 * https://starlet.spb.ru:443/
	 * https://starlet.spb.ru/cgi-bin/chkacc
	 * https//starlet.spb.ru/cgi-bin/chkacc&stm=Starlet-TV
	 * http://login:password@starlet.spb.ru:3128/chkacc&stm=Starlet-TV
	 */

	/* <proto>://[<user>:<pass>@]<host[:port]> */
	if ( !(status = sscanf($ASCPTR(auth), "%31[^:\n]://%255[^/\n]/%255[^\n]", proto, tmp, path)) )
		return	$LOG(STS$K_ERROR, "Illformed URL, cannot extract proto and host parts from '%.*s'", $ASC(auth));

	if ( !(status = sscanf(tmp, "%255[^:\n]:%5[0-9^/\n]", host, sport)) )
		return $LOG(STS$K_ERROR, "Illformed URL, cannot extract host and port parts from %s", tmp);

	port = atoi(sport);
	port = port ? port : 80;

	if ( !(1 & (status = _stmqr$connect(&chan, host, port, 0))) )
		return	$LOG(STS$K_ERROR, "Cannot connect to %s:%d", host, port);

#if	0
	/*
	GET /chkacc&stm=Starlet-TV HTTP/1.1
	Host: 212.129.96.13
	User-Agent: Mozilla/5.0 (Windows NT 10.0; WOW64; rv:43.0) Gecko/20100101 Firefox/43.0 SeaMonkey/2.40
	Accept: text/html,application/xhtml+xml,application/xml;q=0.9,*/*;q=0.8
	Accept-Language: en-US,en;q=0.5
	Accept-Encoding: gzip, deflate
	Connection: keep-alive

	HTTP/1.1 302 Found (Moved Temporarily)
	Location: http://www.starlet.spb.ru/ad.htm
	Server: HTTPd-WASD/10.3.0 OpenVMS/IA64 SSL
	Date: Thu, 31 Mar 2016 16:37:13 GMT
	Content-Type: text/html
	Content-Length: 106

	Found (Moved Temporarily) <a href="http://www.starlet.spb.ru/ad.htm">http://www.starlet.spb.ru/ad.htm</a>




	GET /chkacc&stm=Starlet-TV&req='chkacc'&cid=716&uid=316&vtid='VT220'&hash='x00hashstring00x' HTTP/1.1
	Host: 212.129.96.13
	User-Agent: StarLet-TV/QI/X.01/Build at Apr  1 2016 11:44:59


	*/
#endif
	/*
	 * Sign request
	 */
	status = sprintf(tmp, "%.*s%d%d%.*s%.*s%s:%d", $ASC(req), cid, uid, $ASC(vtid), $ASC(udata),
		inet_ntop(AF_INET, &rsock->sin_addr, tmp2, (socklen_t) sizeof(tmp2)), ntohs(rsock->sin_port));
	$IFTRACE(trace, __TFAC__ "p_data[0:%u] = '%.*s'", status, status, tmp);
	len = sizeof(dig);
	status = __db_signreq(owner, tmp, status, dig, &len);

	//$IFTRACE(trace, __TFAC__ "digest [0:%u] = '%.*s'", diglen, diglen, dig);

	/*
	 * Form URL-encoded request ...
	 */
	{
	static const char	urlfmt [] = "GET /%s"
			"?req='%.*s'&cid=%d&uid=%d&vtid='%.*s'&udata='%.*s'&sn='%s:%d'&dig='%.*s' HTTP/1.1" CRLF
			"Host: %s" CRLF
			"User-Agent: QInfo " __REVISION__  CRLFCRLF;

	status = sprintf(urlreq, urlfmt, path, $ASC(req), cid, uid, $ASC(vtid), $ASC(udata),
		inet_ntop(AF_INET, &rsock->sin_addr, tmp2, (socklen_t) sizeof(tmp2)), ntohs(rsock->sin_port),
		len, dig, host);

	//$IFTRACE(trace, __TFAC__ "URL-encoded HTTP request[0:%u]='%*s'", status, status, urlreq);
	}

	/*
	 * Send URL request, read a part of  answer string
	 * "HTTP/1.1 200 OK\r\n" = 17 characters
	 */
	if ( status != send(chan, urlreq, status, 0) )
		status = $LOG(STS$K_ERROR, "Error send() to %s:%d, errno = %d", host, port, errno);
	else	if ( 1 & (status = read_http_hdr (chan, tmp, sizeof(tmp), &len )) )
		{
		//$IFTRACE(trace, __TFAC__ "HTTP status[0:%u]='%.*s'", len, len, tmp);

		if ( 2 != sscanf( tmp, "%s %d", proto,  &status) )
			status = $LOG(STS$K_ERROR, "Error parsing string '%.*s'", 15, tmp);
		else	{
			//$IFTRACE(trace, __TFAC__ "HTTP's status = %d, severity = %d", status, status/100);
			status = ((status/100) == 2) ? SS$_NORMAL : SS$_CANCEL;
			}
		}

	_stmqr$shut (chan);

	/*
	 * We got 200 OK status, extract X-GoURL attribute
	 */
	if ( gourl && (cpsrc = __starlet$strstr(tmp, len, $ASCPTR(&xgourl_asc), $ASCLEN(&xgourl_asc))) )
		{
		cpsrc += $ASCLEN(&xgourl_asc);
		cpsrc++;

		len = len - (cpsrc - tmp);	/* A length of the rest of data in the buffer	*/

		gourl->len = 0;		/* Initialize ... */
		cpdst = gourl->sts;

		//$IFTRACE(trace, __TFAC__ "GoURL [0:%d] = '%.*s'", len, len, cpsrc);

		for (; len; len--, gourl->len++, cpsrc++, cpdst++)
			if ( iseol(*cpdst = *cpsrc) )
				break;

		$IFTRACE(trace, __TFAC__ "GoURL [0:%d] = '%.*s'", $ASCLEN(gourl), $ASC(gourl));


		*cpdst = '\0';
		}



	return	status;
}


/**
 * @brief regcid - Register a stream, is supposed to be called by broadcaster to declare itself
 *	as stream originator with the given CID.
 *
 * @param chan	- Network I/O channel
 * @param pdu	- PDU
 * @param uid   - User ID
 * @param pstm	- A pointer to stream context to be created
 *
 * @return
 *	Condition code.
 *	STS$K_SUCCESS - authentication was successful
 */
int	regcid	(
	struct __sessctx *	sctx
		)
{
unsigned	status, cid = 0, bitrate = 0, duration = 0;
ASC		auth = {0};
short	cidlen = 0;
ILE3	in_items [] = { {STMQR$ATTR_CID, sizeof(cid), &cid, &cidlen},
			{STMQR$ATTR_BITRATE, sizeof(bitrate), &bitrate, NULL},
			{STMQR$ATTR_DURATION, sizeof(duration), &duration, NULL},

			$ILENULL };
STMQR_STM *	_pstm = NULL;
STMQR_CID *	pcid = NULL;

char	tmp[128];

	/*
	 * Read items from PDU and check mandatories attributes
	 */
	status = _stmqr$pdu2ile(&sctx->pdu, in_items);

	if ( !cidlen || !cid )
		return	$LOG(STS$K_FATAL, "[#%d] No CID in request", sctx->sd);

	cid	= ntohl(cid);
	bitrate = ntohl(bitrate);
	duration = ntohl(duration);

	/*
	 * Lock changes to the CID/Streams index area, lookup with CID in the index
	 */
	if ( status = pthread_rwlock_rdlock (&cidsmtx) )
		return	$LOG(STS$K_FATAL, "[#%d] pthread_rwlock_rdlock() -> %d, errno = %d", sctx->sd, status, errno);

	if ( pcid = bsearch(&cid, cids, firstfreecid, sizeof(STMQR_CID), __int_cmp) )
		_pstm = pcid->stm;

	if ( status = pthread_rwlock_unlock (&cidsmtx) )
		return	$LOG(STS$K_FATAL, "[#%d] pthread_rwlock_unlock() -> %d, errno = %d", sctx->sd, status, errno);

	if ( _pstm )
		{
		/*
		 * We found a stream context has been created before, so we simply connect this
		 * session context to the stream context.
		 */
		sctx->pdu.len = 0;
		sctx->pdu.code = $LOG(STS$K_SUCCESS, "[#%d] CID=%d, ReConnect UID=%d(%.20s@%s:%d), bitrate = %d, duration = %d",
			sctx->sd, _pstm->cid, sctx->uid,
			sctx->peer_id,
			inet_ntop(AF_INET, &sctx->rsock.sin_addr, tmp, (socklen_t) sizeof(tmp)), ntohs(sctx->rsock.sin_port),
			bitrate, duration);

		sctx->pstm = _pstm;
		sctx->pstm->bitrate	= bitrate;
		sctx->pstm->duration	= duration;

		if  ( !(1 & (status = _stmqr$send_pdu (sctx->sd, &sctx->pdu))) )
			$LOG(status, "[#%d] Error sending PDU, errno = %d", sctx->sd, errno);

		return	status;
		}

	/*
	 * It's a new stream, so we need to allocate and initalize new storage
	 */
	if ( firstfreecid >= maxstreams )
		return	$LOG(STS$K_ERROR, "[#%d] No free CID's slot", sctx->sd);

	if ( ! (_pstm = calloc(sizeof(STMQR_STM), 1)) )
		return	$LOG(STS$K_FATAL, "[#%d] No free memory for UID=%d, CID=%d, errno = %d", sctx->sd, sctx->uid, cid, errno);

	if ( status = pthread_rwlock_init (&_pstm->tilock, NULL) )
			$LOG(STS$K_FATAL, "[#%d] pthread_rwlock_init() -> %d, errno = %d", sctx->sd, status, errno);

	if ( status = pthread_cond_init(&_pstm->ticond, NULL) )
			$LOG(STS$K_FATAL, "[#%d] pthread_cond_init() -> %d, errno = %d", sctx->sd, status, errno);

	/*
	 * Get/Update from DB data for the stream
	 */
	if ( !(1 & __db_getstream3 (sctx->uid, cid, &auth)) )
		return	$LOG(STS$K_FATAL, "[#%d] Cannot get stream information for UID=%d, CID=%d", sctx->sd, sctx->uid, cid);

//	$IFTRACE(trace, __TFAC__ "[#%d] UID=%d, CID=%d, auth='%.*s'", chan, uid, _cid, $ASC(&auth));

	_pstm->auth	= auth;
	_pstm->owner	= sctx->uid;
	_pstm->cid	= cid;
	_pstm->bitrate	= bitrate;
	_pstm->duration = duration;

	_pstm->pubsess	= sctx;

	/*
	* New stream with CID=<_cid> ?
	* Lock mutex, and set 'semaphore' to prevent access to the CIDss/Streams tables,
	* add new CID-stream pair into the table,
	* sort the table for index access.
	*/
	if ( status = pthread_rwlock_wrlock (&cidsmtx) )
		{
		sctx->pdu.len = 0;
		sctx->pdu.code = $LOG(STS$K_FATAL, "[#%d] pthread_rwlock_wrlock(&cidsmtx) -> %d, errno = %d", sctx->sd, status, errno);

		if  ( !(1 & (status = _stmqr$send_pdu (sctx->sd, &sctx->pdu))) )
			$LOG(status, "[#%d] Error sending PDU, errno = %d", sctx->sd, errno);

		return	STS$K_FATAL;
		}
	else	{
		cids[firstfreecid].cid = cid;
		sctx->pstm = cids[firstfreecid].stm = _pstm;

		firstfreecid++;

		qsort(cids, firstfreecid, sizeof(STMQR_CID), __int_cmp);

		if ( status = pthread_rwlock_unlock (&cidsmtx) )
			status = $LOG(STS$K_FATAL, "[#%d] pthread_rwlock_unlock(&cidsmtx) -> %d, errno = %d", sctx->sd, status, errno);
		}

	/*
	 * Send SUCCESS
	 */
	sctx->pdu.len = 0;
	sctx->pdu.code = $LOG(STS$K_SUCCESS, "[#%d] Registered publisher for CID=%d, UID=%d(%.20s@%s:%d), auth='%.*s', bitrate = %d, duration = %d",
		sctx->sd, cid, sctx->uid,
		sctx->peer_id,
		inet_ntop(AF_INET, &sctx->rsock.sin_addr, tmp, (socklen_t) sizeof(tmp)), ntohs(sctx->rsock.sin_port),
		$ASC(&auth), sctx->pstm->bitrate, sctx->pstm->duration);

	if  ( !(1 & (status = _stmqr$send_pdu (sctx->sd, &sctx->pdu))) )
		$LOG(status, "[#%d] Error sending PDU, errno = %d", sctx->sd, errno);

	return	accntng_start (sctx);
}
/**
 * @brief tiput - Put/Update TI into the local storage for the UID/CID.
 * @param chan
 * @param pdu
 * @param pstm
 * @return
 */
int	tiput	(
	struct __sessctx *	sctx
		)
{
unsigned status, __bitrate = 0;
char	ti[STMQR$ATTR_TILEN], tmp[128];
short	tilen = 0;
ILE3	in_items [] = { {STMQR$ATTR_TINFO, sizeof(ti), ti, &tilen},
			{STMQR$ATTR_BITRATE, sizeof(__bitrate), &__bitrate},

			$ILENULL };


	/*
	 * Is current context own the CID/Stream context ?
	 */
	if ( (sctx->pstm->pubsess != sctx) )
		{
		/*
		 * Is there an active publisher for the stream ?
		 * If - no, set set session with the sctx - as active publisher
		 */
		if ( $CMP_STORE_LONG(&sctx->pstm->pubsess, 0, sctx) )
			$LOG(STS$K_SUCCESS, "[#%d] Set active publisher for CID=%d, UID=%d(%.20s@%s:%d)",
					sctx->sd, sctx->pstm->cid, sctx->uid,
					sctx->peer_id,
					inet_ntop(AF_INET, &sctx->rsock.sin_addr, tmp, (socklen_t) sizeof(tmp)),
					ntohs(sctx->rsock.sin_port));
		else	{
			/*
			 * There is active publisher for the stream, we need do nothing
			 * just skip rest of processing
			 */
			sctx->pdu.len = 0;
			sctx->pdu.code = SS$_NORMAL;

			if  ( !(1 & (status = _stmqr$send_pdu (sctx->sd, &sctx->pdu))) )
				$LOG(status, "[#%d] Error sending PDU, errno = %d", sctx->sd, errno);

			return	status;
			}
		}


	/* Extract attributes for processing request */
	status = _stmqr$pdu2ile(&sctx->pdu, in_items);

	if ( !tilen )
		return	$LOG(STS$K_FATAL, "[#%d] No Torrent Info in request", sctx->sd);

	if ( status = pthread_rwlock_wrlock (&sctx->pstm->tilock) )
		status = $LOG(STS$K_FATAL, "[#%d] pthread_rwlock_wrlock(&pstm->tilock) -> %d, errno = %d", sctx->sd, status, errno);

	memcpy(sctx->pstm->ti, ti, sctx->pstm->tilen = $MIN(tilen, STMQR$ATTR_TILEN) );
	time(&sctx->pstm->since);
	sctx->pstm->bitrate = ntohl(__bitrate);


	if ( status = pthread_rwlock_unlock (&sctx->pstm->tilock) )
		status = $LOG(STS$K_FATAL, "[#%d] pthread_rwlock_unlock(&pstm->tilock) -> %d, errno = %d", sctx->sd, status, errno);

//	$IFTRACE(trace, __TFAC__ "[#%d] %08x CID=%d <- PutTI[0:%u]='%.*s', since = %d", chan, pstm, pstm->cid, tilen, $MIN(32, tilen), ti, pstm->since);

	/*
	 * Send SUCCESS
	 */
	sctx->pdu.len = 0;
	sctx->pdu.code = SS$_NORMAL;

	if  ( !(1 & (status = _stmqr$send_pdu (sctx->sd, &sctx->pdu))) )
		$LOG(status, "[#%d] Error sending PDU, errno = %d", sctx->sd, errno);

	return	status;
}


/**
 * @brief initauth - Initialize security context and send credentials to remote site
 *	at connection established phase.
 *
 * @param ctx	- Network I/O channel
 * @param nonce	- No Once to be generated
 * @param nonlen- No Once's length
 *
 * @return
 *	Condition code.
 */
int	initauth(
	struct __sessctx *	sctx
		)
{
int	status;
ILE2	out_items [] = {
		{STMQR$ATTR_WELCOME, sizeof(welcome), welcome},
		{STMQR$ATTR_NONCE, sizeof(sctx->nonce), sctx->nonce},

		$ILENULL};

	/*
	 * Generate a random 'No Once' udata
	 */
	for (status = 1024; status && !RAND_bytes(sctx->nonce, sizeof(sctx->nonce)); status--);

	/*
	 * Encapsulate attributes list into the PDU
	 */
	if ( !(1 & (status = _stmqr$ile2pdu(&sctx->pdu, out_items, sizeof(STMQR_PDU)))) )
		return	$LOG(status, "[#%d] Error during encapsulation, errno = %d", sctx->sd, errno);

	if  ( !(1 & (status = _stmqr$send_pdu (sctx->sd, &sctx->pdu))) )
		$LOG(status, "[#%d] Error sending PDU, errno = %d", sctx->sd, errno);

	return	status;
}


/**
 * @brief chkauth - Perform authentication checks of the remote user with has been received
 *	credentials, set the __sessctx.flags field by data from the UAI.
 *
 * @param chan	- Network I/O channel
 * @param nonce	- No Once has been generated at 'iniauth'
 * @param nonlen- No Once's length
 * @param pdu	- PDU
 * @param uid	- An UserId
 *
 * @return
 *	Condition code.
 *	STS$K_SUCCESS - authentication was successful
 */
int	chkauth	(
	struct __sessctx *	sctx
		)
{
unsigned	status, _uid = 0;
char	digest[SHA_DIGEST_LENGTH], peer_id[SHA_DIGEST_LENGTH], tmp[128];
short	ulen = 0, diglen = 0, pidlen = 0;
ILE3	in_items [] = { {STMQR$ATTR_UID, sizeof(int), &_uid, &ulen},
		{STMQR$ATTR_DIGEST, sizeof(digest), digest, &diglen},
		{STMQR$ATTR_PID, sizeof(peer_id), peer_id, &pidlen},

		$ILENULL };

	status = _stmqr$pdu2ile(&sctx->pdu, in_items);

	_uid = ntohl(_uid);
	peer_id[pidlen] = '\0';

	if ( sctx->uid == _uid )
		return	$LOG(STS$K_SUCCESS, "[#%d] UID=%d already has been authenticated", sctx->sd, _uid);

	if ( !_uid || !diglen || !ulen || (diglen != SHA_DIGEST_LENGTH) )
		return	$LOG(STS$K_FATAL, "[#%d] Zero length-credentials is detected (%s:%d)", sctx->sd,
			inet_ntop(AF_INET, &sctx->rsock.sin_addr, tmp, (socklen_t) sizeof(tmp)), ntohs(sctx->rsock.sin_port));

	if ( !(1 & __db_chkauth2 (_uid, sctx->nonce, sizeof(sctx->nonce), digest, diglen, &sctx->flags)) )
		return	$LOG(STS$K_FATAL, "[#%d] Invalid login information for UID=%d(%.20s@%s:%d)", sctx->sd, _uid,
			peer_id,
			inet_ntop(AF_INET, &sctx->rsock.sin_addr, tmp, (socklen_t) sizeof(tmp)), ntohs(sctx->rsock.sin_port));

	sctx->uid = _uid;
	if ( pidlen )
	memcpy(sctx->peer_id, peer_id, $MIN(sizeof(sctx->peer_id), pidlen));

	sctx->pdu.len = 0;
	sctx->pdu.code = STS$K_SUCCESS;

	if  ( !(1 & (status = _stmqr$send_pdu (sctx->sd, &sctx->pdu))) )
		$LOG(status, "[#%d] Error sending PDU, errno = %d", sctx->sd, errno);

	return	status;
}



int	tiget	(
	struct __sessctx *	sctx
		)
{
unsigned status, stv = 0;
time_t	s = sctx->since;

	sctx->pdu.len = sctx->pdu.code = 0;


	if ( !sctx->pstm )
		return	$LOG(STS$K_ERROR, "[#%d] No CID has been established", sctx->sd);

	if ( (s >= sctx->pstm->since) || !sctx->pstm->tilen )
		{
		if  ( !(1 & (status = _stmqr$send_pdu (sctx->sd, &sctx->pdu))) )
			return $LOG(status, "[#%d] Error sending PDU, errno = %d", sctx->sd, errno);

		return	SS$_NORMAL;
		}

	/*
	 * Encapsulate attributes list into the PDU
	 */
	if ( status = pthread_rwlock_tryrdlock (&sctx->pstm->tilock) )
		sctx->pdu.code = $LOG(STS$K_WARN, "[#%d] pthread_rwlock_tryrdlock(&pstm->tilock) -> %d, errno = %d", sctx->sd, status, errno);
	else	{
		int	__bitrate = htonl(sctx->pstm->bitrate);
		ILE2	out []={{STMQR$ATTR_TINFO, sctx->pstm->tilen, sctx->pstm->ti},
				{STMQR$ATTR_BITRATE, sizeof(__bitrate), &__bitrate},
				$ILENULL};

		$IFTRACE(trace, __TFAC__ "[#%d] UID=%d, CID=%d, since = %d, TI %d octets, bitrate = %d",
			sctx->sd, sctx->uid, sctx->pstm->cid, sctx->pstm->since, sctx->pstm->tilen, sctx->pstm->bitrate);

		status = _stmqr$ile2pdu(&sctx->pdu, &out, sizeof(STMQR_PDU));

		/* Store last updated TI for the future processing */
		sctx->since = sctx->pstm->since;

		if ( stv = pthread_rwlock_unlock (&sctx->pstm->tilock) )
			stv = $LOG(STS$K_FATAL, "[#%d] pthread_rwlock_unlock(&pstm->tilock) -> %d, errno = %d", sctx->sd, stv, errno);

		if ( !(1 & status) )
			$LOG(status, "[#%d] Error during encapsulation, errno = %d", sctx->sd, errno);

		sctx->pdu.code = SS$_NORMAL;
		}

	if  ( !(1 & (status = _stmqr$send_pdu (sctx->sd, &sctx->pdu))) )
		$LOG(status, "[#%d] Error sending PDU, errno = %d", sctx->sd, errno);

	return	status;
}


int	startcid	(
	struct __sessctx *	sctx
		)
{
unsigned status, cid = 0;
short	cidlen = 0, vtidlen = 0, sidlen = 0, udatalen = 0;
char	sid [ 64 + 1], tmp[128];
ASC	vtid = {0}, udata = {0}, gourl = {0};
ILE3	in_items [] = { {STMQR$ATTR_CID, sizeof(cid), &cid, &cidlen},
			{STMQR$ATTR_VTID, sizeof(vtid.sts), vtid.sts, &vtidlen},
			{STMQR$ATTR_UDATA, sizeof(udata.sts), udata.sts, &udatalen},
			$ILENULL };

STMQR_CID * pcid = NULL;
STMQR_STM * _pstm = sctx->pstm = NULL;

	/* Extract attributes for processing request */
	status = _stmqr$pdu2ile(&sctx->pdu, in_items);

	if ( !cidlen || !cid )
		return	$LOG(STS$K_FATAL, "[#%d] No CID in request", sctx->sd);

	cid = ntohl(cid);

	$ASCLEN(&vtid) = (unsigned char) vtidlen;
	$ASCLEN(&udata) = (unsigned char) udatalen;

	/*
	 * Lock changes to the CID/Streams index area , lookup with CID in the index
	 **/
	if ( status = pthread_rwlock_rdlock (&cidsmtx) )
		return	$LOG(STS$K_FATAL, "[#%d] pthread_rwlock_rdlock() -> %d, errno = %d", sctx->sd, status, errno);

	if ( pcid = bsearch(&cid, cids, firstfreecid, sizeof(STMQR_CID), __int_cmp) )
		_pstm = pcid->stm;

	if ( status = pthread_rwlock_unlock (&cidsmtx) )
		return	$LOG(STS$K_FATAL, "[#%d] pthread_rwlock_unlock() -> %d, errno = %d", sctx->sd, status, errno);

	if ( !pcid )
		{
		sctx->pdu.len = 0;
		sctx->pdu.code = $LOG(STS$K_FATAL, "[#%d] UID=%d request unknown CID=%d", sctx->sd, sctx->uid, cid);

		if  ( !(1 & (status = _stmqr$send_pdu (sctx->sd, &sctx->pdu))) )
			$LOG(status, "[#%d] Error sending PDU, errno = %d", sctx->sd, errno);

		return	status;
		}


	if ( sctx->flags & UAI$M_BYPASS )
		$LOG(STS$K_SUCCESS, "[#%d] Bypassing authorization of CID=%d for UID=%d", sctx->sd, cid, sctx->uid);
	/*
	 * Is there an Authorization URL has been defined for the stream?
	 */
	else if ( $ASCLEN(&_pstm->auth) )
		{
		const ASC	r = {$ASCINI("StartCID")};

		if ( !(1 & (status = send_http_req (&r, sctx->uid, _pstm->owner, cid, &vtid, &_pstm->auth, &udata, &sctx->rsock, &gourl))) )
			{
			sctx->pdu.len = 0;
			sctx->pdu.code = $LOG(STS$K_FATAL, "[#%d] CID=%d has not authorized for UID=%d", sctx->sd, cid, sctx->uid);

			if  ( !(1 & (status = _stmqr$send_pdu (sctx->sd, &sctx->pdu))) )
				$LOG(status, "[#%d] Error sending PDU, errno = %d", sctx->sd, errno);


			return	status;
			}
		}

	{
	int	bitrate = htonl(_pstm->bitrate), duration = htonl(_pstm->duration);
	ILE2	out_items [] = { {STMQR$ATTR_BITRATE, sizeof(bitrate), &bitrate},
				{STMQR$ATTR_DURATION, sizeof(duration), &duration},
				{STMQR$ATTR_GOURL, $ASC(&gourl)},
				$ILENULL };

	/*
	 * From PDU and send to network ...
	 */
	status = _stmqr$ile2pdu (&sctx->pdu, out_items, sizeof(sctx->pdu));

	sctx->pdu.code = SS$_NORMAL;

	$IFTRACE(trace, __TFAC__ "[#%d] UID=%d, CID=%d, Auth='%.*s', bitrate = %d, duration = %d, GoURL = '%.*s'",
			sctx->sd, sctx->uid, cid, $ASC( &_pstm->auth), _pstm->bitrate, _pstm->duration, $ASC(&gourl));

	if  ( !(1 & (status = _stmqr$send_pdu (sctx->sd, &sctx->pdu))) )
		$LOG(status, "[#%d] Error sending PDU, errno = %d", sctx->sd, errno);
	}

	/*
	 * Form record : Acccounting=startcid
	 */
	sidlen = sprintf(sid, "%d:%.20s@%s:%d", sctx->sd, sctx->peer_id,
		inet_ntop(AF_INET, &sctx->rsock.sin_addr, tmp, (socklen_t) sizeof(tmp)),
		ntohs(sctx->rsock.sin_port) );

	if ( !(1 & __db_accntg (sctx->uid, cid, sidlen, sid, STMQR$ACCT_START)) )
		return	$LOG(STS$K_FATAL, "[#%d] Accounting(%d)=Start error for UID=%d, CID=%d, SID[0:%u] = '%.*s'",
				sctx->sd, STMQR$ACCT_BSTART, sctx->uid, cid, sidlen, sidlen, sid);

	/*
	 * Is this user's contexts has been attached to any stream ?
	 * if so - decrement reference count in the stream structure
	 */
	if ( sctx->pstm && sctx->pstm->refcnt )
		$ATOMIC_DEC(sctx->pstm->refcnt);

	/*
	 * Attach to user's context new stream context,
	 * increment the reference count
	 */
	sctx->pstm = _pstm;
	$ATOMIC_INC(sctx->pstm->refcnt);

	return	STS$K_SUCCESS;
}

int	linkuid	(
	struct __sessctx *	sctx
		)
{
unsigned status, cid = 0;
short	cidlen = 0, vtidlen = 0, udatalen = 0;
ASC	vtid = {0}, udata = {0};
ILE3	in_items [] = { {STMQR$ATTR_CID, sizeof(cid), &cid, &cidlen},
			{STMQR$ATTR_VTID, sizeof(vtid.sts), vtid.sts, &vtidlen},
			{STMQR$ATTR_UDATA, sizeof(udata.sts), udata.sts, &udatalen},
			$ILENULL };
STMQR_CID * pcid = NULL;
STMQR_STM * pstm = NULL;

	/* Extract attributes for processing request */
	status = _stmqr$pdu2ile(&sctx->pdu, in_items);
	cid = ntohl(cid);
	$ASCLEN(&vtid) = (unsigned char) vtidlen;
	$ASCLEN(&udata) = (unsigned char) udatalen;

	if ( !cidlen || !cid )
		return	$LOG(STS$K_FATAL, "[#%d] No CID in request", sctx->sd);

	/*
	 * Lock changes to the CID/Streams index area , lookup with CID in the index
	 */
	if ( status = pthread_rwlock_rdlock (&cidsmtx) )
		return	$LOG(STS$K_FATAL, "[#%d] pthread_rwlock_rdlock() -> %d, errno = %d", sctx->sd, status, errno);

	if ( pcid = bsearch(&cid, cids, firstfreecid, sizeof(STMQR_CID), __int_cmp) )
		pstm = pcid->stm;

	if ( status = pthread_rwlock_unlock (&cidsmtx) )
		return	$LOG(STS$K_FATAL, "[#%d] pthread_rwlock_unlock() -> %d, errno = %d", sctx->sd, status, errno);


	if ( !pcid )
		{
		sctx->pdu.len = 0;
		sctx->pdu.code = $LOG(STS$K_FATAL, "[#%d] UID=%d request unknown CID=%d", sctx->sd, sctx->uid, cid);

		if  ( !(1 & (status = _stmqr$send_pdu (sctx->sd, &sctx->pdu))) )
			$LOG(status, "[#%d] Error sending PDU, errno = %d", sctx->sd, errno);

		return	status;
		}

	/*
	 * Is there an Authorization URL has been defined for the stream?
	 */
	if ( $ASCLEN(&pstm->auth) )
		{
		ASC	r = {$ASCINI("LinkUID")};
		status = send_http_req (&r, sctx->uid, pstm->owner, cid, &vtid, &pstm->auth, &udata, &sctx->rsock, NULL);
		}

	sctx->pdu.len = 0;
	sctx->pdu.code = SS$_NORMAL;

	$IFTRACE(trace, __TFAC__ "UID=%d, CID=%d, udata='%.*s, Auth='%.*s'", sctx->uid, cid, $ASC(&udata), $ASC( &pstm->auth) );

	if  ( !(1 & (status = _stmqr$send_pdu (sctx->sd, &sctx->pdu))) )
		$LOG(status, "[#%d] Error sending PDU, errno = %d", sctx->sd, errno);

	return	status;
}

int	accntng_start	(
	struct __sessctx *sctx
			)
{
int	status = SS$_NORMAL;

	/*
	 * Form Acccounting=Start
	 */
	if ( sctx && sctx->pstm )
		{
		char sid [ 64 + 1 ], tmp[128];

		status  = sprintf(sid, "%d:%.20s@%s:%d", sctx->sd, sctx->peer_id,
			inet_ntop(AF_INET, &sctx->rsock.sin_addr, tmp, (socklen_t) sizeof(tmp)),
			ntohs(sctx->rsock.sin_port) );

		if ( !(1 & __db_accntg (sctx->uid, sctx->pstm->cid, status, sid, STMQR$ACCT_BSTART)) )
			status = $LOG(STS$K_FATAL, "[#%d] Accounting(%d)=Start error for UID=%d, CID=%d, SID[0:%u] = '%.*s'",
				sctx->sd, STMQR$ACCT_BSTART, sctx->uid, sctx->pstm->cid, status, status, sid);
		else	status = STS$K_SUCCESS;
		}

	return	status;
}


int	accntng_stop	(
	struct __sessctx *sctx
			)
{
int	status = SS$_NORMAL;

	/*
	 * Form Acccounting=Stop
	 */
	if ( sctx && sctx->pstm )
		{
		char sid [ 64 + 1 ], tmp[128];

		status = sprintf(sid, "%d:%s@%s:%d", sctx->sd, sctx->peer_id,
			inet_ntop(AF_INET, &sctx->rsock.sin_addr, tmp, (socklen_t) sizeof(tmp)),
			ntohs(sctx->rsock.sin_port) );

		if ( !(1 & __db_accntg (sctx->uid, sctx->pstm->cid, status, sid, !(sctx->flags & UAI$M_BCASTER) ? STMQR$ACCT_STOP : STMQR$ACCT_BSTOP)) )
			status = $LOG(STS$K_FATAL, "[#%d] Accounting(%d)=Stop error for UID=%d, CID=%d, SID[0:%u] = '%.*s'",
				sctx->sd, !(sctx->flags & UAI$M_BCASTER) ? STMQR$ACCT_STOP : STMQR$ACCT_BSTOP,
				sctx->uid, sctx->pstm->cid, status, status, sid);
		else	status = STS$K_SUCCESS;
		}

	return	status;
}

/**
 * @brief session_close - send accounting stop event,
 *	close I/O channels has been associated with the session context, release session context area.
 *
 * @param sctx - a session context to be released
 *
 * @return - condition status:
 *	SS$_NORMAL
 */

int	session_close	(
	struct __sessctx *sctx
			)
{
int	status, count = 0;
char	tmp[128];

	/* Sanity check: don't try to do anything with the has been closed contexts */
	if ( !sctx->iostate )
		return	SS$_NORMAL;

	/*
	 *  Mark the Stream context as "no publisher"
	 */
	if  ( sctx->pstm && (sctx->flags & UAI$M_BCASTER) && (sctx->pstm->pubsess == sctx) )
		{
		if ( !(status = $CMP_STORE_LONG(&sctx->pstm->pubsess, sctx, 0)) )
			$LOG(STS$K_WARN, "[#%d] Error releasing of the CID=%d, sctx = %08x, .pstm = %08x, .pubsess = %08x, status = %d ",
				sctx->sd, sctx->pstm->cid, sctx, sctx->pstm, sctx->pstm->pubsess, status);
		else	$LOG(STS$K_SUCCESS, "[#%d] Unregistered active publisher for CID=%d, UID=%d (%.20s@%s:%d)",
				sctx->sd, sctx->pstm->cid, sctx->uid, sctx->peer_id,
				inet_ntop(AF_INET, &sctx->rsock.sin_addr, tmp, (socklen_t) sizeof(tmp)),
				ntohs(sctx->rsock.sin_port) );
		}

	if ( epoll_ctl( epollfd,  EPOLL_CTL_DEL, sctx->sd, NULL) )
		$LOG(STS$K_FATAL, "[#%d] epoll_ctl(%d, EPOLL_CTL_DEL, %d, ... ), errno = %d", sctx->sd, epollfd, sctx->sd, errno);

	/* Send accounting only for opened UID <> 0 session cotext	*/
	if ( sctx->uid )
		{
		status = accntng_stop (sctx);

		$LOG(STS$K_SUCCESS, "[#%d] Stop accounting for UID=%d (%.20s@%s:%d)", sctx->sd, sctx->uid, sctx->peer_id,
				inet_ntop(AF_INET, &sctx->rsock.sin_addr, tmp, (socklen_t) sizeof(tmp)),
				ntohs(sctx->rsock.sin_port));
		}

	/*
	 * Is this user's contexts has been attached to any stream ?
	 * if so - decrement reference count in the stream structure
	 */
	if ( !(sctx->flags & UAI$M_BCASTER) && sctx->pstm && sctx->pstm->refcnt )
		$ATOMIC_DEC(sctx->pstm->refcnt);

	_stmqr$shut(sctx->sd);

	sctx->iostate = IO_NOTUSED;
	if ( !(1 & (status = $INSQTAIL(&freectxlist, sctx, &count))) )
		$LOG(STS$K_FATAL, "Cannot insert has been realeased context entry, %08x -> %08x", sctx, status);


	$IFTRACE(trace, "[#%d] Context closed", sctx->sd);

	return	SS$_NORMAL;
}

/**
 * @brief io_proc - process I/O event for the selected session context.
 *	.state = IO_WRITE, buffer contains data to be send
 *	.state = IO_READ, buffer contains partialy has been received data
 *
 * @param sctx	- a session contect structure, by reference
 * @param events- an event mask (POOLIN, POLLOUT ...)
 *
 * @return - condition status:
 *	STS$K_SUCCESS - all data has been received/sent
 *	STS$K_WARN - data is partialy sent/received, it need a next iteration
 *	STS$K_ERROR+ - a communication error is occured, session should be closed.
 */
int	io_proc		(
		struct __sessctx * sctx
			)
{
int	status;

	/*
	 * Dispatch an I/O processing depending on the current I/O state
	 * of the session context.
	 */
	if ( (sctx->events & (EPOLLERR | EPOLLHUP)) )
		return	$LOG(STS$K_FATAL, "[#%d] I/O error detected, sctx = %08x, events = %08x", sctx->sd, sctx, sctx->events);

	if ( sctx->events & EPOLLIN)
		{
		/*
		** We got the incomming data & the context in the read state,
		** read the data from socket into the session context buffer.
		*/
		if ( !sctx->bcnt )
			{
			sctx->bcnt =  sizeof(sctx->pdu.len);	/* pdu.len */
			sctx->iostate |= IO_LENWORD;
			sctx->boff = 0;
			time(&sctx->lastio);
			}

		if ( 0 > (status = recv(sctx->sd, sctx->buf + sctx->boff, sctx->bcnt, 0)) )
			return	$LOG(STS$K_FATAL, "[#%d] recv(%d octets) -> %d, errno = %d", sctx->sd, sctx->bcnt, status, errno);
		else if ( !status ) /* The return value will be 0 when the peer has performed an orderly shutdown. */
			return	STS$K_ERROR;

		sctx->boff += status;

		if ( status == sctx->bcnt )
			{
			/* Is ordinary data or length prefix word ? */
			if ( sctx->iostate & IO_LENWORD )
				{ /* We got a word length prefix of buffer */
				sctx->iostate &= (~IO_LENWORD);
				sctx->bcnt = sctx->pdu.len = ntohs( sctx->pdu.len );
				sctx->bcnt += STMQR$K_PDU_HDRSZ - sizeof(sctx->pdu.len);

				if ( sctx->bcnt > sizeof(sctx->pdu) )
					return	$LOG(STS$K_FATAL, "[#%d] The payload size (%u octets) more then buffer space (%u octets)",
						sctx->sd, sctx->bcnt, sizeof(sctx->buf));

				return	status = io_proc(sctx);
				}
			else	if ( !(sctx->bcnt -= status) )
				{
				/* We got a last portion of payload, so whole payload is ready to processing */
				sctx->iostate = IO_IDLE;	/* We don't need any data to be read from the network */

				return	SS$_NORMAL;
				}
			}

		/* Return: Warning it need to get a rest of PDU  at next I/O events ... */
		return	STS$K_WARN;
		}

	return $LOG(STS$K_FATAL, "[#%d] I/O incosistent state, sctx = %08x, .events = %08x, .iostate = %08x", sctx->sd, sctx, sctx->events, sctx->iostate);
}


int	req_proc	(
		struct __sessctx * sctx
			)
{
int	status;
char	tmp[128];

	sctx->pdu.code = ntohl(sctx->pdu.code);

	/*
	 * State is Zero ?! Only Authentication request is allowed!
	 */
	if ( !sctx->uid && (sctx->pdu.code != STMQR$REQ_AUTH) )
		return	$LOG(STS$K_ERROR, "[#%d] Got PDU with unauthorized request code = %d", sctx->sd, sctx->pdu.code);

	/*
	 * Main request dispatcher
	 */
	switch (sctx->pdu.code)
		{
		case	STMQR$REQ_AUTH:
			/*
			 * Perform authentication of the remote user and set 'state = OK'  in success state
			 */
			if ( !sctx->uid )
				{
				if ( 1 & (status = chkauth(sctx)) )
					$LOG(STS$K_SUCCESS, "[#%d] Open session for UID=%d(%.20s@%s:%d)", sctx->sd,
									sctx->uid, sctx->peer_id,
									inet_ntop(AF_INET, &sctx->rsock.sin_addr, tmp, (socklen_t) sizeof(tmp)),
									ntohs(sctx->rsock.sin_port));
#if	__IPTABLES$ENABLE
				else if ( xtch )
					{
					__add_intruder (&sctx->rsock);
					$LOG(STS$K_WARN, "[#%d] Logins from %s:%d is locked for %d seconds",
								sctx->sd,
								inet_ntoa(sctx->rsock.sin_addr), ntohs(sctx->rsock.sin_port), blocked_delta);
					}
#endif
				}
			else	{
				sctx->pdu.len = 0;
				sctx->pdu.code = $LOG(STS$K_INFO, "[#%d] Auth: Ignore ReAuthentication request for UID=%d", sctx->sd, sctx->uid);

				if  ( !(1 & (status = _stmqr$send_pdu (sctx->sd, &sctx->pdu))) )
					$LOG(status, "[#%d] Error sending PDU, errno = %d", sctx->sd, errno);
				}

			break;

		/* Broadcaster related requests	*/
		case	STMQR$REQ_REGCID:
			/*
			 * Registering stream with ContentId by UID
			 */
			if ( (sctx->flags & UAI$M_BCASTER) && !sctx->pstm )
				{
				if ( 1 & (status = regcid(sctx)) )
					status =  $LOG(STS$K_SUCCESS, "[#%d] RegCID: CID=%d by UID=%d(%.20s@%s:%d)",
						sctx->sd, sctx->pstm->cid, sctx->uid,
						sctx->peer_id,
						inet_ntop(AF_INET, &sctx->rsock.sin_addr, tmp, (socklen_t) sizeof(tmp)),
						ntohs(sctx->rsock.sin_port) );
				else	sctx->pstm = NULL;
				}
			else	{
				sctx->pdu.len = 0;
				sctx->pdu.code = $LOG(STS$K_WARN, "[#%d] RegCID: Ignored request, CID=%d by  UID=%d, sctx = %08x",
					sctx->sd, sctx->pstm->cid, sctx->uid, sctx);

				if  ( !(1 & (status = _stmqr$send_pdu (sctx->sd, &sctx->pdu))) )
					$LOG(status, "[#%d] Error sending PDU, errno = %d", sctx->sd, errno);
				}

			break;

		case	STMQR$REQ_PUTI:
			/*
			 * Publishing Torrent Info
			 */
			if ( (sctx->flags & UAI$M_BCASTER) && sctx->pstm )
				status = tiput(sctx);
			else	{
				sctx->pdu.len	= 0;
				sctx->pdu.code = $LOG(STS$K_ERROR, "[#%d] PutTI: No stream has bound to UID=%d, sctx = %08x", sctx->sd, sctx->uid, sctx);

				if  ( !(1 & (status = _stmqr$send_pdu (sctx->sd, &sctx->pdu))) )
					return	$LOG(status, "[#%d] Error sending PDU, errno = %d", sctx->sd, errno);
				}

			break;

		/* Client related requests	*/
		case	STMQR$REQ_LINKUID:
			if  ( !(1 & (status = linkuid(sctx))) )
				$LOG(status, "[#%d] Error processing LinkID for UID=%d, errno = %d", sctx->sd, sctx->uid, errno);

			break;

		case	STMQR$REQ_STARTCID:
			/*
			 * If this is a first request of the StartCID (sctx->pstm == NULL) we allow to use this session context
			 * to ordinary user by clearing 'Broadcaster bit' in the session's flags
			 */
			if ( !sctx->pstm && (sctx->flags & UAI$M_BCASTER) )
				{
				sctx->flags &= ~UAI$M_BCASTER;
				$LOG(STS$K_WARN, "[#%d] Broadcaster flag has been cleared for the UID=%d", sctx->sd, sctx->uid);
				}


			if ( !(sctx->flags & UAI$M_BCASTER) )
				{
				if  ( !(1 & (status = startcid(sctx))) )
					$LOG(status, "[#%d] Error processing StartCID for UID=%d, errno = %d", sctx->sd, sctx->uid, errno);
				}
			else	{
				sctx->pdu.len = 0;
				sctx->pdu.code = $LOG(STS$K_WARN, "[#%d] Ignored illegal StartCID request for UID=%d", sctx->sd, sctx->uid);

				if  ( !(1 & (status = _stmqr$send_pdu (sctx->sd, &sctx->pdu))) )
					$LOG(status, "[#%d] Error sending PDU, errno = %d", sctx->sd, errno);
				}

			sctx->since = 0;

			break;

		case	STMQR$REQ_GETI:
			if ( sctx->flags & UAI$M_BCASTER )
				{
				sctx->pdu.len = 0;
				sctx->pdu.code = $LOG(STS$K_WARN, "[#%d] Ignored illegal GetTI request for UID=%d", sctx->sd, sctx->uid);

				if  ( !(1 & (status = _stmqr$send_pdu (sctx->sd, &sctx->pdu))) )
					$LOG(status, "[#%d] Error sending PDU, errno = %d", sctx->sd, errno);
				}
			else if ( sctx->pstm )
				status = tiget(sctx);
			else	{
				sctx->pdu.len = 0;
				sctx->pdu.code = $LOG(STS$K_ERROR, "[#%d] GetTI: No stream has bound to UID=%d", sctx->sd, sctx->uid);

				if  ( !(1 & (status = _stmqr$send_pdu (sctx->sd, &sctx->pdu))) )
					$LOG(status, "[#%d] Error sending PDU, errno = %d", sctx->sd, errno);
				}

			break;

		case	STMQR$REQ_QUIT:
			sctx->iostate = IO_CLOSED;
			status = STS$K_FATAL;

			break;

		default:
			status = sctx->pdu.code = $LOG(STS$K_FATAL, "[#%d] Got PDU with unrecognized .code = %d, .len = %d", sctx->sd, sctx->pdu.code, sctx->pdu.len);
			sctx->pdu.len = 0;

			if  ( !(1 & (status = _stmqr$send_pdu (sctx->sd, &sctx->pdu))) )
				$LOG(status, "[#%d] Error sending PDU, errno = %d", sctx->sd, errno);

			break;
		}

	return	status;
}

int	worker4ctx	(
		struct __sessctx * sctx
			)
{
int	status;
struct	timespec stime = {0, 0}, etime = {0, 0}, delta = {tmo, 0};

	/*
	 * Try to get an exclusive access to the session context
	 */
	if ( status = clock_gettime(CLOCK_REALTIME, &stime) )
	       return	$LOG(STS$K_ERROR, "[#%d] clock_gettime -> %d", sctx->sd, status);

	__starlet$add_time (&stime, &delta, &etime);

	if ( status = pthread_mutex_timedlock(&sctx->lock, &etime) )
		return	$LOG(STS$K_ERROR, "[#%d] pthread_mutex_timedlock() -> %d, errno = %d", sctx->sd, status, errno);

	if ( !(1 & (status = io_proc(sctx))) )
		{
		if ( status != STS$K_WARN )
			session_close(sctx);

		if ( pthread_mutex_unlock(&sctx->lock) )
			$LOG(STS$K_FATAL,"[#%d] pthread_mutex_unlock(%08x) sctx = %08x -> %d, errno = %d", sctx->sd, &sctx->lock, sctx, status, errno);

		return	status == STS$K_WARN ? SS$_NORMAL : status;
		}

	/*
	 * So, we epect that io_proc() has returned a whole PDU, so process it.
	 */
	status = req_proc(sctx);

	memset(&sctx->pdu, 0, STMQR$K_PDU_HDRSZ);
	sctx->bcnt = sctx->boff = 0;

	if ( pthread_mutex_unlock(&sctx->lock) )
		$LOG(STS$K_FATAL,"[#%d] pthread_mutex_unlock(%08x) sctx = %08x -> %d, errno = %d", sctx->sd, &sctx->lock, sctx, status, errno);

	return	status;
}

void *	worker(int i)
{
int	status;
struct	timespec stime = {0, 0}, etime = {0, 0}, delta = {tmo, 0};
pthread_mutex_t	__mtx = PTHREAD_MUTEX_INITIALIZER;
struct __sessctx * sctx = NULL;

	$LOG(STS$K_INFO, "Starting worker #%d ..", i);

	while ( !exit_flag )
		{
		/*
		 * Waiting for a new I/O events ...
		 **/
		if ( status = clock_gettime(CLOCK_REALTIME, &stime) )
			$LOG(STS$K_ERROR, "clock_gettime -> %d", status);

		__starlet$add_time (&stime, &delta, &etime);

		if ( status = pthread_mutex_lock(&__mtx) )
			$LOG(STS$K_FATAL, "pthread_mutex_lock() -> %d, errno = %d", status, errno);

		status = pthread_cond_timedwait(&signevents, &__mtx, &etime);

		if ( pthread_mutex_unlock(&__mtx) )
			$LOG(STS$K_FATAL, "pthread_mutex_unlock(), errno = %d", errno);

		if ( status && (status != ETIMEDOUT) )
			{
			status = $LOG( STS$K_ERROR, "pthread_cond_timedwait() -> %d", status);
			continue;
			}

		/*
		 * Has got events, try to get an Session Context from a queue
		 */
		while ( !exit_flag && (1 & $REMQHEAD(&iolist, &sctx, &status)) )
			{
			//$IFTRACE(trace, "sctx = %08x, .events = %08x", sctx, sctx->events);

			status = worker4ctx (sctx);

			if ( !$STATUS_ERROR (status) )
				sctx->iostate = IO_READ;
			}
		}

	 $LOG(STS$K_INFO, "Stop worker, exit_flag = %d", exit_flag);
	 pthread_exit(NULL);
}

/**
 * @brief listener - performs listening on main socket descriptor for incomming connection reqtests,
 *	accept, allocate new QR-context from pool, send signal to the 'request processor workers crew'.
 *
 * @param ctx	-	A network context of the main socket
 */
void	listener	(int * chan)
{
int	status, sd, count;
struct pollfd pfd = {*chan, POLLIN, 0};
struct sockaddr_in rsock;
struct epoll_event ev = {EPOLLRDHUP | EPOLLERR | EPOLLIN | EPOLLHUP | EPOLLET, {0}};
struct __sessctx *sctx;
char	tmp[128];


	$LOG(STS$K_INFO, "Starting listener on sd = %d ..", pfd.fd);

	while ( !exit_flag )
		{
		/* Wait for incoming connection requests ... */
		if( 0 >  (status = poll(&pfd, 1, tmo * 1000)) )
			{
			exit_flag = $LOG(STS$K_ERROR, "poll() -> %d", errno);
			return;
			}
		else if ( !pfd.revents )
			continue;
		else if( !(pfd.revents & POLLIN) )
			{
			$LOG(STS$K_ERROR, "pool() -> .revents = %08x", pfd.revents);
			continue;
			}

		memset ( &rsock, 0, sizeof(rsock));
		/*
		 * Accept incoming connections requests
		 */
		status = sizeof(rsock);
		if ( ( sd = accept(pfd.fd, (struct sockaddr*)&rsock, &status) ) == -1 )
			exit_flag = $LOG(STS$K_FATAL, "accept (%d) -> %d", pfd.fd, errno);

		if ( setsockopt(sd, SOL_SOCKET, SO_KEEPALIVE, &on, sizeof(on)) == -1 )
			$LOG(STS$K_ERROR, "setsockopt(%d, SO_KEEPALIVE) -> %d", sd, errno);

		/*
		 * Reduce socket's I/O buffers usage
		 */
		status = 2 * STMQR$ATTR_TILEN;

		if ( setsockopt(sd, SOL_SOCKET, SO_RCVBUF, &status, sizeof(status)) == -1 )
			$LOG(STS$K_ERROR, "setsockopt(%d, SOL_SOCKET, SO_RCVBUF, %d), errno = %d", sd, errno);

		if ( setsockopt(sd, SOL_SOCKET, SO_SNDBUF, &status, sizeof(status)) == -1 )
			$LOG(STS$K_ERROR, "setsockopt(%d, SOL_SOCKET, SO_SNDBUF, %d), errno = %d", sd, errno);

		$IFTRACE(trace, __TFAC__ "[#%d] Accept connection from %s:%d", sd,
			inet_ntop(AF_INET, &rsock.sin_addr, tmp, (socklen_t) sizeof(tmp)),
			ntohs(rsock.sin_port));

		/* Is there a has been allocated area for context ?	*/
		if ( (1 & $REMQHEAD(&freectxlist, &sctx, &status)) )
			{
			struct __sessctx *next = sctx->next;

			memset (sctx, 0, sizeof(struct __sessctx));
			sctx->next = next;
			}
		/* Allocate a memory for a new session context		*/
		else if ( !(sctx = calloc(1, sizeof(struct __sessctx))) )
			{
			$LOG(STS$K_FATAL, "Cannot allocate a memory (%u octets) , errno = %d", sizeof(struct __sessctx), errno);
			$LOG(STS$K_ERROR, "Cannot start session for %s:%d, sd = %d",
				inet_ntop(AF_INET, &rsock.sin_addr, tmp, (socklen_t) sizeof(tmp)),
				ntohs(rsock.sin_port), sd);

			close(sd);

			continue;
			}
		else	{
			/* Add has been allocated context in the common list */
			sctx->next = sctxlist;
			sctxlist = sctx;
			}

		/*
		 * Prepare new session for EPOLL-ing
		 */
		if ( status = pthread_mutex_init (&sctx->lock, &mattr) )
			{
			$LOG(STS$K_FATAL, "[#%d] pthread_mutex_init() -> %d, errno = %d", sd, status, errno);

			sctx->iostate = IO_NOTUSED;
			if ( !(1 & (status = $INSQTAIL(&freectxlist, sctx, &count))) )
				$LOG(STS$K_FATAL, "[#%d] Cannot insert has been realeased context entry, %08x -> %08x",sd, sctx, status);

			close (sd);

			continue;
			}


		sctx->rsock = rsock;
		ev.data.ptr = sctx;
		sctx->sd = sd;
		sctx->iostate = IO_READ;
		time(&sctx->lastio);

		if ( 0 > epoll_ctl(epollfd, EPOLL_CTL_ADD, sd, &ev) )
			{
			$LOG(STS$K_FATAL, "[#%d] epoll_ctl(%d, EPOLL_CTL_ADD, %d, ... ), errno = %d", sd, epollfd, sd, errno);
			$LOG(STS$K_ERROR, "[#%d] Cannot start session for %s:%d, sd = %d", sd,
				inet_ntop(AF_INET, &rsock.sin_addr, tmp, (socklen_t) sizeof(tmp)),
				ntohs(rsock.sin_port), sd);

			sctx->iostate = IO_NOTUSED;
			if ( !(1 & (status = $INSQTAIL(&freectxlist, sctx, &count))) )
				$LOG(STS$K_FATAL, "[#%d] Cannot insert has been realeased context entry, %08x -> %08x",sd, sctx, status);

			close(sd);

			continue;
			}


		status = initauth(sctx);
		//$IFTRACE(trace, __TFAC__ "[#%d] Starting session sctx = %08x. Sent initial attributes for authentication ..", sctx->sd, sctx);
		}

	$LOG(STS$K_INFO, "Stop listener on sd = %d, exit_flag = %d", pfd.fd, exit_flag);
}


/*
 * Emulate client for debuging purpose
 */
int	_simpleclient		(int chan)
{
int	status, i, uid = 3163222, cid = 716;
STMQR_PDU pdu;
char	nonce [ 128 ], welcome [1024], ti[ STMQR$ATTR_TILEN ], pass [] = "sharmanka135";
short	tilen = 0, lenwel = 0, nonlen = 0;
ILE3	in_items [] = {
		{STMQR$ATTR_WELCOME, sizeof(welcome), welcome, &lenwel},
		{STMQR$ATTR_NONCE, sizeof(nonce), nonce, &nonlen},  $ILENULL};

	/*
	 * I. Authentication phase
	 *
	 * After of connection we expect a set of attributes from server as an initation of the authentication phase
	 * We expect:
	 *	Welcome message - its a just welcome message , no more
	 *	NoNonce - it's has been randomly generated sequence of octets
	 */
	if ( !(1 & (status = _stmqr$read_pdu (chan, &pdu, sizeof(pdu)))) )
		return	status;

	if ( !(1 & (status = _stmqr$pdu2ile (&pdu, in_items))) )
		return	status;



	//$IFTRACE(trace, __TFAC__ "Welcome[0:%u] = '%.*s'", lenwel, lenwel, welcome);
	//$IFTRACE(trace, __TFAC__ "NoOnce %u octets", nonlen);
	//$DUMPHEX(nonce, nonlen);

	{ /* I.1 Generate a SHA1 digest = f(user, nonce, password) */
	unsigned	_uid = htonl(uid);
	char	buf[128], user[32],
		digest[SHA_DIGEST_LENGTH], snonce[SHA_DIGEST_LENGTH*2];

	SHA_CTX	sha;
	ILE2	out [] = {
		{STMQR$ATTR_UID, sizeof(_uid), &_uid},
		{STMQR$ATTR_DIGEST, sizeof(digest), digest}, $ILENULL };

	/* UID + pwd */
	SHA1_Init(&sha);
	SHA1_Update (&sha, user, sprintf(user, "%d%.*s", uid, sizeof(pass) - 1, pass) );
	SHA1_Final (digest, &sha);
	$BIN2HEX(digest, buf, SHA_DIGEST_LENGTH);

	/* SHA1 (SHA1(UID + pwd) + NoOnce)	*/
	SHA1_Init(&sha);
	SHA1_Update (&sha, buf, SHA_DIGEST_LENGTH * 2);

	$BIN2HEX(nonce, snonce, nonlen);

	SHA1_Update (&sha, snonce, nonlen * 2);
	SHA1_Final (digest, &sha);


	//$IFTRACE(trace, __TFAC__ "Digest %u octets", sizeof(digest));
	//$DUMPHEX(digest, sizeof(digest));

	/*
	 * From PDU and send to network ...
	 */
	status = _stmqr$ile2pdu (&pdu, out, sizeof(pdu));

	pdu.code = STMQR$REQ_AUTH;
	if ( !(1 & (status = _stmqr$send_pdu (chan, &pdu))) )
		return	status;

	/*
	 * Wait and read an answer , check Authentication condition status
	 */
	if ( !(1 & (status = _stmqr$read_pdu (chan, &pdu, sizeof(pdu)))) )
		return	$LOG(status," Error reading answer, errno = %d", errno);

	$IFTRACE(trace, __TFAC__ "[#%d] <-Answer: code = %08x", chan,  pdu.code);
	}

	/*
	 * So, at this point we expect that authentication is OK,
	 * in any other case communication problem is will be take place
	 */

	/*
	 * StartCID
	 */
	while (1)
		{
		unsigned _cid = htonl(cid);
		ILE2	out [] ={{STMQR$ATTR_CID, sizeof(_cid), &_cid}, $ILENULL};

		$IFTRACE(trace, __TFAC__ "[#%d] ->StartCID, CID=%d", chan, cid);

		status = _stmqr$ile2pdu (&pdu, out, sizeof(pdu));
		pdu.code = STMQR$REQ_STARTCID;
		if ( !(1 & (status = _stmqr$send_pdu (chan, &pdu))) )
			return	status;

		if ( !(1 & (status = _stmqr$read_pdu (chan, &pdu, sizeof(pdu)))) )
			$LOG(STS$K_FATAL,"[#%d] Error reading answer, status = %d, errno = %d", chan, status, errno);

		$IFTRACE(trace, __TFAC__ "[#%d] <-Answer: code = %08x", chan, status = pdu.code);

		if ( 1 & status )
			break;

		for (status = 3; status = sleep(status); );
		}

	/*
	 * Get Torrent Info in loop ...
	 */
	for ( i = 0 ;  (!exit_flag) && (i < 33) ; i++ )
		{
		ILE3	in [] ={ {STMQR$ATTR_TINFO, sizeof(ti), ti, &tilen},
				$ILENULL};

		for (status = 3; status = sleep(status); );


//		$IFTRACE(trace, __TFAC__ "[#%d] ->GetTI, CID=%d", chan, cid);

		pdu.len = tilen = 0;
		pdu.code = STMQR$REQ_GETI;
		status = _stmqr$send_pdu (chan, &pdu);

		if ( 1 & (status = _stmqr$read_pdu (chan, &pdu, sizeof(pdu))) )
			{
			status = _stmqr$pdu2ile (&pdu, in);

			$IFTRACE(trace && tilen, __TFAC__ "[#%d] <-Answer: code = %08x, ti [0:%u] = '%.*s'",
				chan, pdu.code, tilen , $MIN(tilen, 32), ti);
			}
		else	break;
		}
}


/*
 * Emulate bcaster for debuging purpose
 */
void	simpleclient		(void)
{
int	status, chan, port;
char	qilist [] = "192.168.2.36, 127.0.0.1:3564", *qi, *ctx, addr[256], sport[32];


	sleep(1);


	while ( !exit_flag )
		{
		/*
		 * Connect to remote server
		 */
		for ( status = STS$K_FATAL, ctx = NULL; ; status = STS$K_FATAL )
			{
			if ( !( qi = strtok_r(ctx ? NULL : qilist, ", ", &ctx)) )
				{
				$LOG(STS$K_ERROR, ctx ? "No more QI" : "Illformed QI List");
				break;
				}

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
			if ( 1 & (status = _stmqr$connect(&chan, addr, port, 0)) )
				break;

			/* Special checking for C RTL on Android */
			if ( !ctx )
				break;
			}

		if ( !(1 & status) )
			{
			$LOG(status, "Cannot connect to '%s:%d', retry in %d seconds", addr, port, 7);
			for (status = 7; status = sleep(status); );

			continue;
			}


		_simpleclient(chan);
		status = _stmqr$shut(chan);
		}
}


/*
 * Emulate bcaster for debuging purpose
 */
int	_simplestreamer		(int chan)
{
int	status, i, cid = 4828, uid = 246011190;
short	lenwel = 0, nonlen = 0;
STMQR_PDU pdu;
char	nonce [ 128 ], welcome [1024], 	ti[1024], pass [] ="Animales7";

ILE3	in_items [] = {
		{STMQR$ATTR_WELCOME, sizeof(welcome), welcome, &lenwel},
		{STMQR$ATTR_NONCE, sizeof(nonce), nonce, &nonlen},  $ILENULL};

	/*
	 * I. Authentication phase
	 *
	 * After of connection we expect a set of attributes from server as an initation of the authentication phase
	 * We expect:
	 *	Welcome message - its a just welcome message , no more
	 *	NoNonce - it's has been randomly generated sequence of octets
	 */
	status = _stmqr$read_pdu (chan, &pdu, sizeof(pdu));
	status = _stmqr$pdu2ile (&pdu, in_items);

	//$IFTRACE(trace, __TFAC__ "Welcome[0:%u] = '%.*s'", lenwel, lenwel, welcome);
	//$IFTRACE(trace, __TFAC__ "NoOnce %u octets", nonlen);
	//$DUMPHEX(nonce, nonlen);

	{ /* I.1 Generate a SHA1 digest = f(user, nonce, password) */
	unsigned	_uid = htonl(uid);
	char	buf[128], user[32],
		digest[SHA_DIGEST_LENGTH], snonce[SHA_DIGEST_LENGTH*2];

	SHA_CTX	sha;
	ILE2	out [] = {
		{STMQR$ATTR_UID, sizeof(_uid), &_uid},
		{STMQR$ATTR_DIGEST, sizeof(digest), digest}, $ILENULL };

	/* UID + pwd */
	SHA1_Init(&sha);
	SHA1_Update (&sha, user, sprintf(user, "%d%.*s", uid, sizeof(pass) - 1, pass) );
	SHA1_Final (digest, &sha);
	$BIN2HEX(digest, buf, SHA_DIGEST_LENGTH);

	/* SHA1 (SHA1(UID + pwd) + NoOnce)	*/
	SHA1_Init(&sha);
	SHA1_Update (&sha, buf, SHA_DIGEST_LENGTH * 2);

	$BIN2HEX(nonce, snonce, nonlen);

	SHA1_Update (&sha, snonce, nonlen * 2);
	SHA1_Final (digest, &sha);

	/*
	 * From PDU and send to network ...
	 */
	status = _stmqr$ile2pdu (&pdu, out, sizeof(pdu));
	pdu.code = STMQR$REQ_AUTH;
	status = _stmqr$send_pdu (chan, &pdu);

	/*
	 * Wait and read an answer , check Authentication condition status
	 */
	if ( !(1 & (status = _stmqr$read_pdu (chan, &pdu, sizeof(pdu)))) )
		return	$LOG(STS$K_FATAL," Error reading answer, status = %d, errno = %d", status, errno);

	$IFTRACE(trace, __TFAC__ "  <-Answer: code = %08x", pdu.code);
	}



	{ /* Registering itself as a stream broadcaster	*/
	unsigned _cid = ntohl(cid);
	ILE2	out [] = { {STMQR$ATTR_CID, sizeof(_cid), &_cid}, $ILENULL};

	$IFTRACE(trace, __TFAC__ "->RegCID, CID=%d", cid);

	status = _stmqr$ile2pdu (&pdu, out, sizeof(pdu));
	pdu.code = STMQR$REQ_REGCID;
	status = _stmqr$send_pdu (chan, &pdu);

	/*
	 * Wait and read an answer , check Authentication condition status
	 */
	if ( !(1 & (status = _stmqr$read_pdu (chan, &pdu, sizeof(pdu)))) )
		return	$LOG(STS$K_FATAL," Error reading answer, status = %d, errno = %d", status, errno);

	$IFTRACE(trace, __TFAC__ " <-Answer: code = %08x", pdu.code);
	}

	/*
	 * So, at this point we expect that authentication is OK,
	 * in any other case communication problem is will be take place
	 */

	/*
	 * Put some string as Torrent Info in loop ...
	 */
	for ( i = 0 ;  !exit_flag; i++ )
		{
		ILE2	out [] = { {STMQR$ATTR_TINFO, 0, ti}, $ILENULL};

		for (status = 15; status = sleep(status); );

		out[0].len = sprintf(ti, "#%d CID=%d, UID=%d", i, cid, uid);

		$IFTRACE(trace, __TFAC__ " ->PutTI, CID=%d, TI[0:%u] = '%.*s'", cid, out[0].len, out[0].len, ti);

		status = _stmqr$ile2pdu (&pdu, out, sizeof(pdu));
		pdu.code = STMQR$REQ_PUTI;
		status = _stmqr$send_pdu (chan, &pdu);

		if ( ! (1 & (status = _stmqr$read_pdu (chan, &pdu, sizeof(pdu)))) )
			break;

		$IFTRACE(trace, __TFAC__ " <-Answer: code = %08x", pdu.code);
		}

	return	status;
}

/*
 * Emulate bcaster for debuging purpose
 */
void	simplestreamer		(void)
{
int	status, chan;

	while ( !exit_flag  )
		{
		/*
		 * Connect to remote server
		 */
		status = _stmqr$connect(&chan, "127.0.0.1", STMQR$K_PORT, STMQR$K_PORT + 13);
		_simplestreamer(chan);
		status = _stmqr$shut(chan);
		}
}


void	sig_handler (int signo)
{
static	unsigned signalcounts = 0;

	if ( signo == SIGUSR1 )
		{
		$LOG(STS$K_INFO, "Set /TRACE=%s", (trace = !trace) ? "ON" : "OFF");
		return;
		}
	else if ( (signo == SIGTERM) || (signo == SIGINT) || (signo == SIGSEGV) )
		{
//		if ( signo == SIGSEGV )
//			__starlet$traceback();

		exit_flag = $LOG(STS$K_INFO, "Get the %d/%x (%s) signal, set exit_flag!", signo, signo, strsignal(signo));
		}
	else	$LOG(STS$K_INFO, "Get the %d/%x (%s) signal", signo, signo, strsignal(signo));

	if ( ++signalcounts > 13 )
		_exit(0);
}


void	stop_idle_session	(void)
{
int	status, allcount, purgedcount, lockedcount, ucount, bcount, _tmo = 77;
struct __sessctx *sctx;
time_t	curtime;

	$LOG(STS$K_INFO, "Starting idle session context monitor, rescan in %d seconds ..", _tmo);

	while ( !exit_flag )
		{
		for (status = _tmo; status = sleep(status); );

		time(&curtime);
		curtime -= _tmo;

		$IFTRACE(trace, __TFAC__ "Start idle context scanner loop, sctxlist = %08x for last I/O time stamp < %d", sctxlist, curtime);

		for ( allcount = purgedcount = lockedcount = ucount = bcount = 0, sctx = sctxlist; !exit_flag && sctx; sctx = sctx->next )
			{
			if ( !sctx->iostate )
				continue;

			allcount++;
			ucount += !(sctx->flags & UAI$M_BCASTER);
			bcount += (sctx->flags & UAI$M_BCASTER);

			if ( (sctx->lastio > curtime)
				|| (sctx->flags & UAI$M_BCASTER) )
				continue;


			/*
			 * Try to lock context
			 */
			if ( status = pthread_mutex_trylock(&sctx->lock) )
				{
				$IFTRACE(trace, __TFAC__ "[#%d] pthread_mutex_trylock(%08x) -> %d, sctx = %08x, errno = %d",
					sctx->sd, &sctx->lock, status, sctx, errno);

				lockedcount++;
				continue;
				}

			status = session_close(sctx);

			if ( status = pthread_mutex_unlock(&sctx->lock) )
				$LOG(STS$K_FATAL,"[#%d] pthread_mutex_unlock(%08x) sctx = %08x -> %d, errno = %d", sctx->sd, &sctx->lock, sctx, status, errno);

			purgedcount++;
			}

		$LOG(STS$K_INFO, "Sessions: %d (u:%d, b:%d), purged = %d, locked = %d", allcount, ucount, bcount, purgedcount, lockedcount);
		}

	$LOG(STS$K_INFO, "idle session context monitor, exit_flag = %d", exit_flag);
}


void	shutdown_session	(void)
{
int	status, allcount, stopcount;
struct __sessctx *sctx = sctxlist;
struct	timespec stime = {0, 0}, etime = {0, 0}, delta = {tmo, 0};

	$LOG(STS$K_INFO, "Start shutting down sessions ..");

	for ( allcount = stopcount = 0, sctx = sctxlist; sctx; sctx = sctx->next )
		{
		if ( !sctx->iostate )
			continue;

		allcount++;

		if ( status = clock_gettime(CLOCK_REALTIME, &stime) )
			$LOG(STS$K_ERROR, "clock_gettime -> %d", status);

		__starlet$add_time (&stime, &delta, &etime);

		/*
		 * Try to lock context
		 */
		if ( status = pthread_mutex_timedlock(&sctx->lock, &etime) )
			{
			$LOG(STS$K_FATAL, "[#%d] pthread_mutex_timedlock() -> %d, errno = %d", sctx->sd, status, errno);
			continue;
			}

		/*
		 * Try to close I/O channel, it will generate a EPOLL's event ...
		 */
		session_close(sctx);

		stopcount++;
		}


	$LOG(STS$K_INFO, "Stop sessions shutting down, total = %d, stopped = %d", allcount, stopcount);
}


const char t4hdr [] =	"STM-QInfo - Stream statistics," CRLF \
			"%02d-%02d-%04d," CRLF \
			"%02d:%02d:%02d," CRLF ,
	t4rechdr [] =	"$$$ START COLUMN HEADERS $$$" CRLF \
			"Sample Date" CRLF \
			"Sample Time" CRLF \
			"Owner (UID)" CRLF \
			"Content Id (CID)" CRLF \
			"Consumers (count)" CRLF \
			"Last update (Date)" CRLF \
			"Last update (Time)" CRLF \
			"$$$ END COLUMN HEADERS $$$" CRLF ,
	t4rec []  =	"%02d-%02d-%04d, %02d:%02d:%02d, %d, %d, %d, %02d-%02d-%04d, %02d:%02d:%02d" CRLF;

/*
 *
 */
int	_t4_stat	(void)
{
static	FILE	*t4fout = NULL;
struct tm _tm, _utm;
int	status, i;
struct	timespec stime = {0, 0};
STMQR_CID *pcid;

	if ( status = clock_gettime(CLOCK_REALTIME, &stime) )
		$LOG(STS$K_ERROR, "clock_gettime -> %d", status);

	localtime_r((time_t *)&stime, &_tm);

	if ( !t4fout )
		{
		if ( !(t4fout = fopen($ASCPTR(&t4fspec), "a")) )
			return $LOG(STS$K_ERROR, "Error open T4 file '%.*s', errno = %d.", $ASC(&t4fspec), errno);

		/* Skip writting of the file header for existen file */
		if ( !ftell(t4fout) )
			{
			fprintf(t4fout, t4hdr,
					_tm.tm_mday, _tm.tm_mon + 1, 1900 +_tm.tm_year,
					_tm.tm_hour, _tm.tm_min, _tm.tm_sec);


			fprintf(t4fout, t4rechdr);

			fflush(t4fout);
			}
		}

	for ( pcid = cids, i = firstfreecid; i; i--, pcid++)
		{
		if ( !pcid->stm )
			continue;

		if ( !pcid->stm->owner || !pcid->stm->cid || !pcid->stm->refcnt )
			continue;

		localtime_r((time_t *)&pcid->stm->since, &_utm);

		fprintf(t4fout, t4rec,
				_tm.tm_mday, _tm.tm_mon + 1, 1900 +_tm.tm_year,
				_tm.tm_hour, _tm.tm_min, _tm.tm_sec,
				pcid->stm->owner, pcid->stm->cid, pcid->stm->refcnt,
				_utm.tm_mday, _utm.tm_mon + 1, 1900 +_utm.tm_year,
				_utm.tm_hour, _utm.tm_min, _utm.tm_sec);
		}


	fflush(t4fout);

	return	SS$_NORMAL;
}



#if	0
int	__zz__		(void)
{
int	status, flags, uid = 316;
short	nonlen = 0;
char	nonce [] = "NoOnce$xDECx" ,pass [] ="kukkiwon", buf[512],
	digest[SHA_DIGEST_LENGTH], snonce[SHA_DIGEST_LENGTH*2 + 1];
SHA_CTX	sha;

	nonlen = sizeof(nonce)  -1;

	/* UID + pwd */
	SHA1_Init(&sha);
	SHA1_Update (&sha, buf, sprintf(buf, "%d%s", uid, pass) );
	SHA1_Final (digest, &sha);
	status = $BIN2HEX(digest, buf, SHA_DIGEST_LENGTH);

	$IFTRACE(trace, "hash = %.*s", status, buf);

	/* SHA1 (SHA1(UID + pwd) + NoOnce)	*/
	SHA1_Init(&sha);
	SHA1_Update (&sha, buf, SHA_DIGEST_LENGTH * 2);

	status = $BIN2HEX(nonce, snonce, nonlen);

	SHA1_Update (&sha, snonce, status);
	SHA1_Final (digest, &sha);

	status = __db_chkauth2(uid, nonce, nonlen, digest, SHA_DIGEST_LENGTH, &flags);

	$IFTRACE(trace, "UID=%d, pass = %s, status = %d, flags = %08x", uid, pass, status, flags);
}
#endif


int	main (int argc, char **argv)
{
int	status, lsd = 0, i;
struct sockaddr_in	lsock;
pthread_t ltid = {0}, ctid, stid;
struct __sessctx * sctx = NULL;
pthread_mutex_t __mtx = PTHREAD_MUTEX_INITIALIZER;
pthread_attr_t tattr;
struct epoll_event *eventp;
time_t	now = 0, last = 0;

	$LOG(STS$K_INFO, "Starting ... (built  at "__DATE__ " " __TIME__ " with CC " __VERSION__ ")");

	/*
	 * Process configuration options from stdin or from given file
	*/
	if ( !(1 & (status = __starlet$getparams(argc, argv, optstbl))) )
		return	status;

	if ( ! (1 & (status = chkparams ())) )
		return	status;

	if ( $ASCLEN(&logfile) )
		__starlet$setlogfile($ASCPTR(&logfile));

	__starlet$showparams(optstbl);

	/*
	 * Establishing signals handlers
	 */
	signal(SIGPIPE, SIG_IGN);	/* We don't want to crash the server due fucking unix shit */

	if ( (status = signal(SIGTERM, sig_handler)) == SIG_ERR )
		$LOG(STS$K_ERROR, "Error establishing singal's handler, error = %d", errno);
	if ( (status = signal(SIGINT, sig_handler)) == SIG_ERR )
		$LOG(STS$K_ERROR, "Error establishing singal's handler, error = %d", errno);
	if ( (status = signal(SIGSEGV, sig_handler)) == SIG_ERR )
		$LOG(STS$K_ERROR, "Error establishing singal's handler, error = %d", errno);
	if ( (status = signal(SIGUSR1, sig_handler)) == SIG_ERR )
		$LOG(STS$K_ERROR, "Error establishing singal's handler, error = %d", errno);

#if	0
	/* Initalize NETFILETR/IPTABLES stuff ...	*/
	if ( !(xtch = iptc_init(xtc_tablename)) )
		$LOG(STS$K_ERROR, "iptc_init(), errno = %d (%s)", errno, iptc_strerror (errno));
	else if ( !iptc_flush_entries (xtc_chain, xtch)  )
		{
		$LOG(STS$K_ERROR, "iptc_flush_entries(), errno = %d (%s)", errno, iptc_strerror (errno));
		xtch = NULL;
		}
	else $LOG(STS$K_SUCCESS, "NETFILTER/IPTABLES stuff has been initialized.");
#endif

	/*
	 *  Initialize DB-connections pool
	 */
	if ( !(1 & (status = __db_init($ASCPTR(&dbuser), $ASCPTR(&dbpass), $ASCPTR(&dbaddr), dbport, $ASCPTR(&dbname), dbthreads))) )
		return	status;

	/* Some pthread's stuff initialization ...	*/
	if ( status = pthread_attr_init (&tattr) )
		return	$LOG(STS$K_FATAL, "pthread_attr_init() -> %d, errno = %d", status, errno);

	if ( status = pthread_attr_setdetachstate (&tattr, PTHREAD_CREATE_DETACHED) )
		return	$LOG(STS$K_FATAL, "pthread_attr_setdetachedstate() -> %d, errno = %d", status, errno);

	/* Preacllocate some number of session contexts	*/
	i = maxevents + maxstreams;

	if ( !(sctxlist = calloc(i, sizeof(struct __sessctx))) )
		return	$LOG(STS$K_ERROR, "Cannot allocate a memory (%u octets), errno = %d", i * sizeof(struct __sessctx), errno);

	$LOG(STS$K_SUCCESS, "Preinitialize session %d contexts area (%u octets)", i, i * sizeof(struct __sessctx));

	for (sctx = sctxlist; i; i--, sctx++)
		{
		/* Link contexts, exclude last	*/
		if ( i != 1 )
			sctx->next = sctx + 1;

		if ( !(1 & $INSQTAIL(&freectxlist, sctx, &status)) )
			return	$LOG(STS$K_FATAL, "Cannot insert new entry into free session contexts queue");
		}

	/*
	** Initialize EPOLL stuff ...
	 */
	if ( !(events = calloc(sizeof(struct epoll_event), maxevents)) )
		return	$LOG(STS$K_FATAL, "Cannot allocate %u bytes for area for %d I/O events, errno = %d",
			sizeof(struct epoll_event) * maxevents, maxevents, errno);
	else	$IFTRACE(trace, __TFAC__ "Allocated %u bytes for %d I/O events", sizeof(struct epoll_event) * maxevents, maxevents);

	if ( 0 > (epollfd = epoll_create(maxevents)) )
		return $LOG(STS$K_FATAL, "epoll_create(%d), errno = %d", maxevents, errno);

	/*
	 * Start I/O workers/request processors ...
	 */
	for (i = 0; i < maxworkers; i++)
		if ( status = pthread_create(&ltid, 0, worker, i))
			return	$LOG(STS$K_FATAL, "pthread_create() -> %d", status);

	/*
	 * Allocate a memory for CID----Stream pair area
	 */
	if ( !(cids = calloc(sizeof(STMQR_CID), maxstreams)) )
		return	$LOG(STS$K_FATAL, "Cannot allocate %u bytes for index area for %d streams, errno = %d", sizeof(STMQR_CID) * maxstreams, maxstreams, errno);
	else	$IFTRACE(trace, __TFAC__ "Allocated %u bytes for index area for %d streams", sizeof(STMQR_CID) * maxstreams, maxstreams);

	/* Start incomming connection listener ...	*/
	memset ( &lsock, 0, sizeof (struct sockaddr_in));

	lsock.sin_family = AF_INET;
	lsock.sin_addr.s_addr = INADDR_ANY;
	lsock.sin_port = htons(port);

	if ( !(1 & (status = _stmqr$init_svc(&lsd, &lsock))) )
		return	$LOG(STS$K_FATAL, "Error initialization");

	if ( status = pthread_create(&ltid, 0, listener, &lsd))
		return	$LOG(STS$K_FATAL, "pthread_create() -> %d", status);

	 /*
	  * Start idle session context scanner ...
	  */
	if ( status = pthread_create(&ltid, 0, stop_idle_session, NULL))
		return	$LOG(STS$K_FATAL, "pthread_create() -> %d", status);


#if	_DEBUG
#if	0
	 /*
	  * Start 'simple client' thread for debuging purpose ...
	  */

	for (i = 0; i < 1 ; i++)
		if ( status = pthread_create(&ctid, 0, simpleclient, 0))
			return	$LOG(STS$K_FATAL, "pthread_create() -> %d", status);
#endif

#if	0
	  /*
	   * Start 'simple broadcaster' thread for debuging purpose ...
	   */
	for (i = 0; i < 1; i++)
		if ( status = pthread_create(&stid, 0, simplestreamer, 0))
			return	$LOG(STS$K_FATAL, "pthread_create() -> %d", status);
#endif
#endif	/* _DEBUG	*/


	 /*
	  */
	 while ( !exit_flag )
		{
		if ( 0 > (status = cntevents = epoll_wait(epollfd, events, maxevents, tmo * 1000)) )
			{
			if ( errno != EINTR )
				$LOG(STS$K_FATAL, "epoll_wait(%d, ...), errno = %d", epollfd, errno);
			}
		else	{
			//$LOG(STS$K_FATAL, "epoll_wait(%d, ...) -> %d", epollfd, status);

			if ( cntevents >= (maxevents - 1) )
				$LOG(STS$K_WARN, "A count of I/O events (%d) is near to maximum (%d)", cntevents, maxevents);

			for ( eventp = events; cntevents; eventp++, cntevents--)
				{
				sctx = eventp->data.ptr;
				sctx->events = eventp->events;

				//$IFTRACE(trace, "#%d, sctx = %08x, events = %08x", i, sctx, sctx->events);

				if ( !(1 & $INSQTAIL(&iolist, sctx, &status)) )
					$LOG(STS$K_FATAL, "Cannot insert new entry into session queue");
				}

			/*
			 * Signaling to workers that new I/O events has took place !!!!
			 */
			if ( status = pthread_mutex_lock (&__mtx) )
				$LOG(STS$K_FATAL, "pthread_mutex_lock() -> %d, errno = %d", status, errno);
			else	{
				if ( status = pthread_cond_broadcast (&signevents) )
					$LOG(STS$K_FATAL, "pthread_cond_broadcast() -> %d, errno = %d", status, errno);

				if ( status = pthread_mutex_unlock(&__mtx) )
					$LOG(STS$K_FATAL, "pthread_mutex_unlock() -> %d, errno = %d", status, errno);
				}

			/*
			 * Generate some statictics
			 **/
			if ( !$ASCLEN(&t4fspec) )
				continue;

			if ( last && ((last + 60) > time(&now)) )
				continue;

			time(&last);

			_t4_stat ();

#if	__IPTABLES$ENABLE
			__flush_intruders ();
#endif
			}


		/* Rewind logfile ... */
		__starlet$rewindlogfile(logsize);
		}

	$LOG(STS$K_INFO, "exit_flag = %d, stopping..", exit_flag);

	/* Stop accepting new sessions ...			*/
	_stmqr$shut(lsd);

	/* Signaling to workers that exit (by exit_flag set)	*/
	if ( status = pthread_mutex_lock (&__mtx) )
		$LOG(STS$K_FATAL, "pthread_mutex_lock() -> %d, errno = %d", status, errno);
	else	{
		if ( status = pthread_cond_broadcast (&signevents) )
			$LOG(STS$K_FATAL, "pthread_cond_broadcast() -> %d, errno = %d", status, errno);

		if ( status = pthread_mutex_unlock(&__mtx) )
			$LOG(STS$K_FATAL, "pthread_mutex_unlock() -> %d, errno = %d", status, errno);
		}

	shutdown_session ();

	close(epollfd);
	free(events);

	for (i = 0; i < firstfreecid; i++)
		free(cids[i].stm);
	free(cids);

	__db_shut();

	return	$LOG(STS$K_INFO, "Program stop");
}
