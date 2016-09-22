/*
*++
*
*  Environment: Unix, OpenVMS, Windows
*
*  Abstract: Streaming-System project
*
*  Description: A UDP Torrent Tracker
*
*
*  Author: Ruslan R. Laishev
*
*  Environment: M$ Windoze and other *ix-ish ...
*
*  Creation date: 10-NOV-2015
*
*  Usage:
*	$STM-TTracker <options list>
*	$STM-TTracker	[/tport=<DUP port number>]
*
*  Modification history:
*	 5-JUL-2016	RRL	Some code redesigning.
*
*--
*/

#include	<stdio.h>
#include	<stdlib.h>
#include	<time.h>
#include	<string.h>


#if WIN32
	#include	<windows.h>
	#include	<WinSock.h>
#else
	#include	<arpa/inet.h>
	#include	<netinet/in.h>
	#include	<sys/socket.h>
	#include	<netdb.h>
	#include	<pthread.h>
	#include	<errno.h>
	#include	<fcntl.h>
	#include	<dirent.h>
	#include	<unistd.h>
	#include	<openssl/sha.h>
	#include	<sys/stat.h>
	#include	<time.h>
	#include	<poll.h>
#endif

#define		_DEBUG		/* Turn ON additional debuging output of the $LOG	*/
#define		__TRACE__	/* Enable $TRACE facility macro				*/
#define		__FAC__	"STMRCV"
#define		__TFAC__	__FAC__ ": "

#include	"StarLet.h"	/* StarLet$Utils ...					*/

#pragma	pack	(push)		/* A special frame for the OpenVMS includes		*/
#pragma	pack	(1)

#include	"ipdef.h"
#include	"tordef.h"	/* BitTorrent protocol definitions and declarations	*/

#pragma	pack	(pop)

struct	_peer {
	int	seq;		/* An order number of the record	*/
	char	tth [20];	/* Info Hash of torrent		*/
	char	peerid[20];	/* Peer Id			*/
	struct in_addr	ip;	/* Peer's IP v4 address		*/
	unsigned short port;	/* TCP port of the peer		*/
	int	state;		/* Comming from event		*/
} *peers;
int	peeridx = 0, peerseq = 0, peersmvsz = 0, peersfree = 0;


/*
 * Globals
 */
int	exit_flag = 0;		/* Global flag supposed to set when need to stop process correctly*/


unsigned short	tport = TOR$K_PORT;	/* Torrent tracker UDP port	*/
struct in_addr	taddr = {0};		/* Torrent tracker IPv4 address	*/
time_t		interval = 13;		/* A time inverval of announce	*/


ASC		logfile = {0};		/* STDOUT is the default output device		*/
					/* Log file name				*/
unsigned	maxpeers = 1024,
		trace = 0,		/* Produce extensible diagnostic output		*/
		logsize = 0;		/* A limit log file size in octets		*/


OPTS	optstbl [] = {
	{$ASCINI("config"),	NULL,		0,			OPTS$K_CONF},

	{$ASCINI("maxpeers"),	&maxpeers,	0,			OPTS$K_INT},


	{$ASCINI("trace"),	&trace,		0,			OPTS$K_OPT},
	{$ASCINI("logfile"),	&logfile,	sizeof(logfile.sts),	OPTS$K_STR},
	{$ASCINI("logsize"),	&logsize,	0,			OPTS$K_INT},

	{$ASCINI("tport"),	&tport,		0,			OPTS$K_PORT},
	{$ASCINI("taddr"),	&taddr,		0,			OPTS$K_IP4},

	OPTS_NULL
};

struct timeval	tmo = {13, 0}; /* Global network I/O timeout	*/

const char _usage [] ={
	"$STM-TTracker <options list>\n"
};

int	usage	(void)
{
	puts(_usage);
	return	-1;
}



int	rq_connect	(
			int	sd,
	struct socaddr_in	*remhost,
			char	*buf,
			int	 bufl
			)
{
int	status, slen = sizeof(struct sockaddr_in);
struct tor$_creq *req = (struct tor$_creq *) buf;
struct tor$_cans  ans;

	/*
	 * Form a  answer part
	 */
	ans.cans$l_act = req->creq$l_act;
	memcpy(&ans.cans$q_cid, &req->creq$q_cid, sizeof(ans.cans$q_cid));
	ans.cans$l_tid = req->creq$l_tid;

	status = sendto(sd, &ans, sizeof(ans), 0, remhost, sizeof(struct sockaddr_in));

	return status == sizeof(ans) ? STS$K_SUCCESS : STS$K_ERROR;
}

struct _peer * __lookup	(
	struct tor$_areq * req
			)
{
struct	_peer *p = peers;
int	i;

	$IFTRACE(trace, __TFAC__ "Looking for pid: '%20s' ...", req->areq$b_peer_id);

	for (i = 0; i < peeridx; i++, p++)
		{
/*
		if ( !memcmp(&p->ip, &req->areq$r_ip4, sizeof(struct in_addr))
			&& (p->port == req->areq$w_port)
			&& !memcmp(&p->peerid, req->areq$b_peer_id, sizeof(p->peerid))
			&& !memcmp(p->tth, req->areq$b_info_hash, sizeof(p->tth)) )
*/
		if ( !memcmp(&p->peerid, req->areq$b_peer_id, sizeof(p->peerid))
			&& !memcmp(p->tth, req->areq$b_info_hash, sizeof(p->tth)) )
			break;
		}

	if ( i >= peeridx )
		return	NULL;

	$IFTRACE(trace, __TFAC__ "Found at pos #%u, seq #%u", i, p->seq);

	return	p;
}

struct _peer * __insert	(
	struct tor$_areq *	req
			)
{
struct _peer *p = NULL;

	/*
	 * Is there free slots ?
	 */
	if ( peeridx < maxpeers )
		p = &peers[peeridx++];
	else	{
		/* Shift records up to one position; */
		$IFTRACE(trace, __TFAC__ "Remove oldest record seq #%u", peers[0].seq);

		memmove(peers, &peers[peersfree], peersmvsz);
		peeridx -= peersfree;
		p = &peers[peeridx++];
		}

	p->seq = peerseq++;

	p->state = ntohl(req->areq$l_event);

	memcpy(&p->ip, &req->areq$r_ip4, sizeof(struct in_addr) );
	p->port = req->areq$w_port;
	memcpy(p->tth, req->areq$b_info_hash, sizeof(p->tth) );
	memcpy(p->peerid, req->areq$b_peer_id, sizeof(p->peerid) );

	$IFTRACE(trace, __TFAC__ "New record has been inserted at pos #%u with seq #%u", peeridx, p->seq);

	return	p;
}


int	rq_announce	(
			int	sd,
	struct sockaddr_in	*remhost,
			char	*buf,
			int	 bufl
			)
{
int	status, i, outlen = 0, j;
char	out[1400];
struct tor$_areq *req = (struct tor$_creq *) buf;
struct tor$_aans *ans = (struct tor$_aans *) out;
struct _peer *p;

	$IFTRACE(trace, __TFAC__ "Processing request cid = %x:%08x, act = %08x, tid = %08x",
		htonl(req->areq$q_cid[0]), htonl(req->areq$q_cid[1]), req->areq$l_act, req->areq$l_tid);

//	$TRACE("Peer ID:'%20.20s', event:%08x, key:%08x, want:%d, port:%d",
//		req->areq$b_peer_id, ntohl(req->areq$l_event), req->areq$l_key, req->areq$l_num_want, ntohs(req->areq$w_port));
//	$TRACE("rcvd:%lu, left:%lu, sent:%lu", ntohl(req->areq$q_downloaded[1]), ntohl(req->areq$q_left[1]), ntohl(req->areq$q_uploaded[1]));


	memcpy(&req->areq$r_ip4, &remhost->sin_addr, sizeof(struct in_addr) );

	/*
	 * Looking for existen records
	 */
	if ( !(p = __lookup (req)) )
		if ( req->areq$l_event )	/* Don't do anything with zero state */
			__insert (req);

	/*
	 * Run over Peers table and form a list ...
	 */
	ans->aans$l_act = req->areq$l_act;
	ans->aans$l_tid = req->areq$l_tid;
	ans->aans$l_leechers = ans->aans$l_seeders = 0;
	outlen = AANS$K_SZ;

	for ( i = j = 0, p = peers; (i < peeridx) && (j < 64); i++, p++ )
		{
		if ( memcmp(p->tth, req->areq$b_info_hash, sizeof(p->tth)) )
			continue;

		ans->aans$l_leechers += p->state != EVT$TOR$_COMPLETED;
		ans->aans$l_seeders += p->state == EVT$TOR$_COMPLETED;

		$IFTRACE (trace, __TFAC__ "#%d : %s:%u", j, inet_ntoa (p->ip), ntohs(p->port));

		memcpy(&ans->aans$r__s[j].aans$r_addr, &p->ip, sizeof(p->ip) );
		ans->aans$r__s[j].aans$w_port = p->port;

		j++;
		outlen += 6;

		}

	ans->aans$l_leechers = htonl(ans->aans$l_leechers);
	ans->aans$l_seeders = htonl(ans->aans$l_seeders);

	status = sendto(sd, out, outlen, 0, remhost, sizeof(struct sockaddr_in));

	$IFTRACE(trace, __TFAC__ "Sent %u octets to %s:%d", status, inet_ntoa(remhost->sin_addr), ntohs(remhost->sin_port));

	//$DUMPHEX(out, outlen);

	return status == outlen ? STS$K_SUCCESS : STS$K_ERROR;
}


/*
 * Description: a main thread performs receiving multimedia stream over HTTP, create a pool of files
 *		basing on chunk size parameter. We allway align a file size to chunk's size boundary.
 *
 * Imlicit input:
 *
 *	runparams:	configuration vector
 *
 */
void *	receiver	(void * argp)
{
int	status, slen = (sizeof( struct sockaddr_in));
char	buf[8192];
struct pollfd pfd = {*((int *) argp), POLLIN, 0};
struct sockaddr_in	remhost;
struct tor$_rqh *rqh = (struct tor$_rqh *) &buf;

	while ( !exit_flag )
		{
		/*
		 * Wait for incoming data ...
		 */
		if( 0 >  (status = poll(&pfd, 1, tmo.tv_sec * 1000)) )
			{
			$LOG(STS$K_ERROR, "poll() -> %d", errno);
			break;
			}
		else if ( !pfd.revents )
			continue;
		else if( !(pfd.revents & POLLIN) )
			{
			$LOG(STS$K_ERROR, "pool() -> revents = %08x", pfd.revents);
			continue;
			}

		/*
		 * Get a next portion of the media stream from the socket network buffer
		 */
		if ( 0 > (status = recvfrom(pfd.fd, buf, sizeof(buf), 0, &remhost, &slen)) )
			{
			$LOG(STS$K_ERROR, "recvfrom() -> %d", errno);
			break;
			}
		else if ( !status )
			continue;

		$IFTRACE(trace, __TFAC__ "Received %u octets from %s:%d", status, inet_ntoa(remhost.sin_addr), ntohs(remhost.sin_port));

		//$DUMPHEX(buf, status);

		$IFTRACE(trace, __TFAC__ "Request cid = %x:%08x, act = %08x, tid = %08x",
			htonl(rqh->rqh$q_cid[0]), htonl(rqh->rqh$q_cid[1]), rqh->rqh$l_act, rqh->rqh$l_tid);



		switch ( ntohl(rqh->rqh$l_act) )
			{
			case	ACT$TOR$_CONNECT:
				status = rq_connect (pfd.fd, &remhost, buf, status);
				break;

			case	ACT$TOR$_ANNOUNCE:
				status = rq_announce (pfd.fd, &remhost, buf, status);
				break;
			}


		if ( !(1 & status) )
			$LOG(status, "Error processing request %u from %s:%d", rqh->rqh$l_act,
							inet_ntoa(remhost.sin_addr), ntohs(remhost.sin_port));

		} /* while ( !exit_flag ) */

	return	NULL;
}


int	main	(int argc, char *argv[])
{
int	status, sd;
pthread_t rtid, ptid;
struct sockaddr_in local;       /* server socket address structure  */
int on = 1;

	$LOG(STS$K_INFO, "Starting ... (built  at "__DATE__ " " __TIME__ " with CC " __VERSION__ ")");

	/*
	 * Process configuration options from stdin or from given file
	*/
	if ( !(1 & (status = __starlet$getparams(argc, argv, optstbl))) )
		return	status;

	if ( $ASCLEN(&logfile) )
		__starlet$setlogfile($ASCPTR(&logfile));


	/*
	 * Create an TCP socket and checking that creation is success,
	 *	otherwise return bad status and save error code
	 */
	if ( ( sd = socket(AF_INET, SOCK_DGRAM, 0) ) == -1 )
		return $LOG(STS$K_FATAL, "socket() :  %s", strerror(errno));

	if ( setsockopt(sd, SOL_SOCKET, SO_REUSEADDR, &on, sizeof(on)) == -1 )
		$LOG(STS$K_WARN, "setsockopt(%d, SO_REUSEADDR) : %s", sd, strerror(errno));
	else $IFTRACE(trace, __TFAC__ "setsockopt(%d, SO_REUSEADDR) :  SUCCESS", sd);

#ifdef SO_REUSEPORT
	if ( setsockopt(sd, SOL_SOCKET, SO_REUSEPORT, &on, sizeof(on)) == -1 )
		$LOG(STS$K_WARN, "setsockopt(%d, SO_REUSEPORT) : %s", sd, strerror(errno));
	else $IFTRACE(trace, __TFAC__ "setsockopt(%d, SO_REUSEPORT) :  SUCCESS", sd);
#endif

	/*
	 * Filling local address structure and binding
	 */
	memset(&local, 0, sizeof(local));
	local.sin_family = AF_INET;
	local.sin_addr.s_addr = INADDR_ANY;
	local.sin_port = htons(tport);

	if ( bind(sd, (struct sockaddr*)&local, sizeof(local)) == -1 )
		return $LOG(STS$K_FATAL,"bind(%d, port = %d) : %s", sd, tport , strerror(errno));

	$IFTRACE(trace, __TFAC__ "Socket %d was bound to port %d, start listening ...", sd, tport);

	/*
	 * Allocate a memory for peers
	 */
	if ( !(peers = calloc(maxpeers, sizeof(struct _peer))) )
		return $LOG(STS$K_FATAL, "Cannot allocate a memory (%u octets) for %u peers, errno = %d", sizeof(struct _peer), maxpeers, errno);

	peersfree = maxpeers/20;
	peersmvsz = sizeof(struct _peer) * (maxpeers - peersfree);

	/*
	 * Start UDP receiver
	 */
	 if ( status = pthread_create(&rtid, 0, receiver, &sd ))
		return	$LOG(STS$K_FATAL, "pthread_create() -> %d", status);


	while ( !exit_flag )
		{
		/*
		 * Do something ...
		 */
		for ( status = 5; status = sleep(status); status = 5);
		}


	$LOG(STS$K_INFO, " Stopping ..., exit_flag = %d", exit_flag);


	/*
	 * Wait for exiting threads ...
	 */
	if ( status = pthread_join (rtid, NULL ))
		$LOG(STS$K_ERROR, "pthread_join() -> %d", status);

	if ( status = pthread_join (ptid, NULL ))
		$LOG(STS$K_ERROR, "pthread_join() -> %d", status);

	return	STS$K_SUCCESS;
}
