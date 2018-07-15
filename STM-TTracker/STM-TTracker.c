#define	__MODULE__	"STM-TTRCK"
#define	__REVISION__	"X.54"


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
*	$STM-TTracker	[/tport=<UDP port number>]
*
*  Modification history:
*	 5-JUL-2016	RRL	Some code redesigning.
*	 3-NOV-2016	RRL	Fixed logic bugs in rq_announce (), trace's diagnocstic messages;
*	 7-NOV-2016	RRL	Changed rq_announce () : we don't send any peers in case of EVT$TOR$_STOPPED
*	29-NOV-2016	RRL	Added generation statistic in the T4 format, -t4=<filename>.
*	30-NOV-2016	RRL	Added generation statistics records before removing oldest peers ;
*	 2-DEC-2016	RRL	Happy Birthday!!!!! Added /INTERVAL=<seconds> option
*	 5-DEC-2016	RRL	Fixed incorrect condition checking in the _t4_stat ()
*	 7-DEC-2016	RRL	Added tth/peer record hits counters.
*	 8-DEC-2016	RRL	Recoded __lookup () to start lookuping from newest -> oldest entries order;
*				added /MAXWANT=<a_maximum_returned_peers_count>
*	 9-JAN-2017	RRL	Recoded by using pointers instead of array's index.
*	30-JAN-2017	RRL	Fixed SIGSEV due zero-pointer bug in the rq_announce ();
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

#define		__FAC__	"STMTRCK"
#define		__TFAC__	__FAC__ ": "

#include	"StarLet.h"	/* StarLet$Utils ...					*/

#pragma	pack	(push)		/* A special frame for the OpenVMS includes		*/
#pragma	pack	(1)

#include	"ipdef.h"
#include	"tordef.h"	/* BitTorrent protocol definitions and declarations	*/

#pragma	pack	(pop)

typedef struct	_peer {
	int	seq;		/* An order number of the record	*/
	char	tth [SHA_DIGEST_LENGTH],	/* Info Hash of torrent	*/
		tth_mbz;
	char	peerid[SHA_DIGEST_LENGTH],	/* Peer Id		*/
		peerid_mbz;

	struct in_addr	ip;	/* Peer's IP v4 address			*/
	unsigned short port;	/* TCP port of the peer			*/
	int	state,		/* Comming from event			*/
		tothits,	/* Total hits count for all time	*/
		lasthits;	/* Hits since last statistics flush	*/

	int	down[2],
		left[2],
		up[2];
} PEER;

PEER	*peers,		/* Peers table				*/
	*epeers,	/* End of peers table address		*/
	*ffpeer,	/* First Free peer			*/
	*mvpeer,	/* A start area to be moved up		*/
	*lfpeer;	/* A firts free peer after cleanuping	*/

int	peerseq = 0, mvpeersz = 0;


/*
 * Globals
 */
int	exit_flag = 0;		/* Global flag supposed to set when need to stop process correctly*/


unsigned short	tport = TOR$K_PORT;/* Torrent tracker UDP port		*/
struct in_addr	taddr = {0};	/* Torrent tracker IPv4 address		*/
time_t		interval = 5;	/* A time interval of announce		*/


ASC		logfile = {0},	/* STDOUT is the default output device	*/
				/* Log file name			*/
		t4fspec = {0};	/* A file name to accamulate the statistic
				  in T4 format				*/
unsigned	maxpeers = 8192,
		maxwant = 16,	/* A number of peers to be returned as	*/
				/* an answer to announce request	*/
		trace = 0,	/* Produce extensible diagnostic output	*/
		logsize = 0;	/* A limit log file size in octets	*/


OPTS	optstbl [] = {
	{$ASCINI("config"),	NULL,		0,			OPTS$K_CONF},

	{$ASCINI("maxpeers"),	&maxpeers,	0,			OPTS$K_INT},
	{$ASCINI("maxwant"),	&maxwant,	0,			OPTS$K_INT},

	{$ASCINI("trace"),	&trace,		0,			OPTS$K_OPT},

	{$ASCINI("logfile"),	&logfile,	sizeof(logfile.sts),	OPTS$K_STR},
	{$ASCINI("logsize"),	&logsize,	0,			OPTS$K_INT},

	{$ASCINI("tport"),	&tport,		0,			OPTS$K_PORT},
	{$ASCINI("taddr"),	&taddr,		0,			OPTS$K_IP4},
	{$ASCINI("interval"),	&interval,	0,			OPTS$K_INT},

	{$ASCINI("t4"),		&t4fspec, sizeof(t4fspec.sts),		OPTS$K_STR},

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
int	status;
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
struct	_peer *p;

	$IFTRACE(trace, __TFAC__ "Looking for pid: '%20s' ...", req->areq$b_peer_id);

	for (p = ffpeer; p > peers; p--)
		{
		if ( !memcmp(&p->ip, &req->areq$r_ip4, sizeof(struct in_addr))
			&& (p->port == req->areq$w_port)
			&& !memcmp(&p->peerid, req->areq$b_peer_id, sizeof(p->peerid))
			&& !memcmp(p->tth, req->areq$b_info_hash, sizeof(p->tth)) )
			{
			$IFTRACE(trace, __TFAC__ "Record has been found at %08x with seq #%u", p, p->seq);

			return	p;
			}
		}

	return	NULL;
}



struct _peer * __insert	(
	struct tor$_areq *	req
			)
{
struct _peer *p = NULL;

	/*
	 * Is there free slots ?
	 */
	if ( ffpeer >= epeers )
		{
		/* Flush statistics for records to be removed	*/
		_t4_stat(mvpeer);


		$IFTRACE(trace, __TFAC__ "Moving from %08x to %08x %d octets, ffpeer %08x -> %08x", mvpeer, peers, mvpeersz, ffpeer, lfpeer);

		memmove(peers, mvpeer, mvpeersz);
		ffpeer = lfpeer;

		}

	p = ffpeer++;

	memset(p, 0, sizeof(PEER));
	p->seq = peerseq++;

	p->state = ntohl(req->areq$l_event);

	memcpy(&p->ip, &req->areq$r_ip4, sizeof(struct in_addr) );
	p->port = req->areq$w_port;

	//$IFTRACE (trace, __TFAC__ "%s:%u", inet_ntoa (p->ip), ntohs(p->port));

	memcpy(p->tth, req->areq$b_info_hash, sizeof(p->tth) );
	memcpy(p->peerid, req->areq$b_peer_id, sizeof(p->peerid) );


	$IFTRACE(trace, __TFAC__ "New record has been inserted at %08x with seq #%u", p, p->seq);

	return	p;
}


int	rq_announce	(
			int	sd,
	struct sockaddr_in	*remhost,
			char	*buf,
			int	 bufl
			)
{
int	status, outlen = 0, j, nwant = 0;
char	out[1400];
struct tor$_areq *req = (struct tor$_creq *) buf;
struct tor$_aans *ans = (struct tor$_aans *) out;
struct _peer *p;

	$IFTRACE(trace, __TFAC__ "Peer ID:'%20.20s', event:%08x, key:%08x, want:%d, port:%d",
		req->areq$b_peer_id, ntohl(req->areq$l_event), req->areq$l_key, ntohl(req->areq$l_num_want), ntohs(req->areq$w_port));

	if ( !req->areq$l_event )
		return	STS$K_SUCCESS;


	memcpy(&req->areq$r_ip4, &remhost->sin_addr, sizeof(struct in_addr) );

	/*
	 * Looking for existen records
	 */
	if ( !(p = __lookup (req)) )
		{
		if ( req->areq$l_event )	/* Don't do anything with zero state */
			p  = __insert (req);
		}
	else	{
		p->state = ntohl(req->areq$l_event);

		/* Update hits counters	*/
		p->tothits++;
		p->lasthits++;
		}

	/* Update trafic counters ...	*/
	p->down[0]	= ntohl(req->areq$q_downloaded[0]);
	p->down[1]	= ntohl(req->areq$q_downloaded[1]);

	p->left[0]	= ntohl(req->areq$q_left[0]);
	p->left[1]	= ntohl(req->areq$q_left[1]);

	p->up[0]	= ntohl(req->areq$q_uploaded[0]);
	p->up[1]	= ntohl(req->areq$q_uploaded[1]);

	/*
	 * Run over Peers table and form a list ...
	 */
	ans->aans$l_act = req->areq$l_act;
	ans->aans$l_tid = req->areq$l_tid;
	ans->aans$l_leechers = ans->aans$l_seeders = 0;
	outlen = AANS$K_SZ;
	nwant = ntohl(req->areq$l_event) == EVT$TOR$_STOPPED ? 0 : $MIN(maxwant, ntohl(req->areq$l_num_want) );

	for ( j = 0, p = peers; (p < ffpeer) && (j < nwant); p++ )
		{
		if ( memcmp(p->tth, req->areq$b_info_hash, sizeof(p->tth)) )
			continue;

		ans->aans$l_leechers += (p->state == EVT$TOR$_STARTED);
		ans->aans$l_seeders += (p->state == EVT$TOR$_COMPLETED);

		//$IFTRACE (trace, __TFAC__ "#%d : %s:%u", j, inet_ntoa (p->ip), ntohs(p->port));

		memcpy(&ans->aans$r__s[j].aans$r_addr, &p->ip, sizeof(p->ip) );
		ans->aans$r__s[j].aans$w_port = p->port;

		j++;
		outlen += 6;
		}

	ans->aans$l_delta = htonl(interval);
	ans->aans$l_leechers = htonl(ans->aans$l_leechers);
	ans->aans$l_seeders = htonl(ans->aans$l_seeders);

	status = sendto(sd, out, outlen, 0, remhost, sizeof(struct sockaddr_in));

	$IFTRACE(trace, __TFAC__ " --> (%s:%d, %d octets) : act = %08x, tid = %08x, delta = %d, leechers = %d, seeders = %d",
		inet_ntoa(remhost->sin_addr), ntohs(remhost->sin_port), status,
		ntohl(ans->aans$l_act), ans->aans$l_tid, ntohl(ans->aans$l_delta), ntohl(ans->aans$l_leechers), ntohl(ans->aans$l_seeders));

	return status == outlen ? STS$K_SUCCESS : STS$K_ERROR;
}

const char t4hdr [] =	"STM-TTracker - TTH/Peers statistics," CRLF \
			"%02d-%02d-%04d," CRLF \
			"%02d:%02d:%02d," CRLF ,
	t4rechdr [] =	"$$$ START COLUMN HEADERS $$$" CRLF \
			"Sample Date" CRLF \
			"Sample Time" CRLF \
			"TTH" CRLF \
			"Peer(Id)" CRLF \
			"Peer(IP:Port)" CRLF \
			"Downloaded(octets)" CRLF \
			"Uploaded(octets)" CRLF \
			"Hits total(count)" CRLF \
			"Hits(count)" CRLF \
			"$$$ END COLUMN HEADERS $$$" CRLF,
	t4rec []  =	"%02d-%02d-%04d, %02d:%02d:%02d, %40.40s, %20.20s, %s:%d, %d, %d, %d, %d" CRLF;

/*
 *
 */
int	_t4_stat	(struct _peer *lastpeer)
{
int	i;
static	FILE	*t4fout = NULL;
struct tm _tm;
struct timespec now;
char	stth[2*SHA_DIGEST_LENGTH + 1];
PEER	*p = peers;

	if ( !$ASCLEN(&t4fspec) )
		return	SS$_NORMAL;

	clock_gettime(CLOCK_REALTIME, &now);
	localtime_r((time_t *)&now, &_tm);

	if ( !t4fout )
		{
		if ( !(t4fout = fopen($ASCPTR(&t4fspec), "a")) )
			return $LOG(STS$K_ERROR, "Error open T4 file '%.*s', errno = %d.", $ASC(&t4fspec), errno);

		/* Skip writting of the file header for existen file */
		if ( !ftell(t4fout) )
			{
			fprintf(t4fout, t4hdr,
					_tm.tm_mday, _tm.tm_mon + 1, 1900 + _tm.tm_year,
					_tm.tm_hour, _tm.tm_min, _tm.tm_sec);


			fprintf(t4fout, t4rechdr);
			}
		}

	for ( p = peers; p < lastpeer; p++ )
		{
		/* Skip records with zero counters	*/
		if ( !(p->down[1] | p->up[1]) )
			continue;

		if ( !p->tothits | !p->lasthits )
			continue;

		__starlet$bin2hex (p->tth, stth, SHA_DIGEST_LENGTH);

		fprintf(t4fout, t4rec,
				_tm.tm_mday, _tm.tm_mon + 1, 1900 + _tm.tm_year,
				_tm.tm_hour, _tm.tm_min, _tm.tm_sec,
				stth, p->peerid, inet_ntoa(p->ip), ntohs(p->port), p->down[1], p->up[1],
				p->tothits, p->lasthits);

		/* Zeroing hits counter since last statistics flush	*/
		p->lasthits = 0;
		}


	fflush(t4fout);

	return	SS$_NORMAL;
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
void *	receiver	(int sd)
{
int	status, slen = (sizeof( struct sockaddr_in));
char	buf[8192];
struct pollfd pfd = {sd, POLLIN, 0};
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

		/* Retreive a UDP's payload from socket buffer	*/
		if ( 0 > (status = recvfrom(pfd.fd, buf, sizeof(buf), 0, &remhost, &slen)) )
			{
			$LOG(STS$K_ERROR, "recvfrom() -> %d", errno);
			break;
			}
		else if ( !status )
			continue;

		/* Skip too short packets	*/
		if ( status < RQH$K_SZ )
			continue;

		$IFTRACE(trace, __TFAC__ "------------------------------------------------------------------");
		$IFTRACE(trace, __TFAC__ " <-- (%s:%d, %d octets) : cid = %x:%08x, act = %08x, tid = %08x",
			inet_ntoa(remhost.sin_addr), ntohs(remhost.sin_port), status,
			htonl(rqh->rqh$q_cid[0]), htonl(rqh->rqh$q_cid[1]), ntohl(rqh->rqh$l_act), rqh->rqh$l_tid);


		switch ( ntohl(rqh->rqh$l_act) )
			{
			case	ACT$TOR$_CONNECT:
				status = rq_connect (pfd.fd, &remhost, buf, status);
				break;

			case	ACT$TOR$_ANNOUNCE:
				status = rq_announce (pfd.fd, &remhost, buf, status);
				break;
			default:
				status = $LOG(STS$K_ERROR, "Unrecognized request code = %d", ntohl(rqh->rqh$l_act) );
			}


		if ( !(1 & status) )
			$LOG(status, "Error processing request %u from %s:%d", ntohl(rqh->rqh$l_act),
						inet_ntoa(remhost.sin_addr), ntohs(remhost.sin_port));

		} /* while ( !exit_flag ) */

	return	NULL;
}


int	main	(int argc, char *argv[])
{
int	status, sd, peersareasz = 0;
pthread_t rtid;
struct sockaddr_in local;       /* server socket address structure  */
int on = 1;
time_t	now = 0, last = 0;

	$LOG(STS$K_INFO, "Rev: " __REVISION__ "/"  __ARCH__NAME__   ", Starting ... (built  at "__DATE__ " " __TIME__ " with CC " __VERSION__ ")");

	/*
	 * Process configuration options from stdin or from given file
	*/
	if ( !(1 & (status = __starlet$getparams(argc, argv, optstbl))) )
		return	status;

	if ( $ASCLEN(&logfile) )
		__starlet$setlogfile($ASCPTR(&logfile));

	__starlet$showparams(optstbl);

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
	peersareasz = sizeof(struct _peer) * maxpeers;
	if ( !(ffpeer = peers = calloc(maxpeers, sizeof(struct _peer))) )
		return $LOG(STS$K_FATAL, "Cannot allocate a memory (%u octets) for %u peers, errno = %d", sizeof(struct _peer), maxpeers, errno);

	epeers	= peers  + maxpeers;	/* End of peers table address			*/

	$LOG(STS$K_SUCCESS, "Allocated area for %d peers %d octets", maxpeers,  peersareasz );

	status = $MAX(1, maxpeers/10);	/* A number of peers to be dropped at once upon filling table	*/
	mvpeer = peers + status;
	mvpeersz = (char *) epeers - (char *) mvpeer;

	lfpeer	= peers + (maxpeers - status);

	$IFTRACE(trace, "peers = %08x, ffpeer = %08x, lfpeer = %08x, mvpeer = %08x, mvpeersz = %d", peers, ffpeer, lfpeer, mvpeer, mvpeersz);

	/*
	 * Start UDP receiver
	 */
	 if ( status = pthread_create(&rtid, 0, receiver, sd ))
		return	$LOG(STS$K_FATAL, "pthread_create() -> %d", status);


	while ( !exit_flag )
		{
		/*
		 * Do something ...
		 */
		for ( status = 13; status = sleep(status); );

		/*
		 * Generate some statictics
		 **/
		if ( !$ASCLEN(&t4fspec) )
			continue;

		if ( last && ((last + 60) > time(&now)) )
			continue;

		time(&last);

		_t4_stat (ffpeer);
		}

	$LOG(STS$K_INFO, " Stopping ..., exit_flag = %d", exit_flag);

	/*
	 * Wait for exiting threads ...
	 */
	if ( status = pthread_join (rtid, NULL ))
		$LOG(STS$K_ERROR, "pthread_join() -> %d", status);


	return	STS$K_SUCCESS;
}
