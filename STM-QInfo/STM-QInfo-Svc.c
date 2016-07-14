#define	__MODULE__	"STM-QINFO-SVC"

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
*
*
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

#endif

#define		__FAC__	"STMQRSVC"	/* FAC prefix			*/
#define		__TFAC__	__FAC__ ": "	/* Special prefix for $TRACE	*/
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

char welcome []  = "StarLet-TV Query Info processor %x0DECBAD1 by StarLet Team";

/*
 * A global configuration vector
*/
ASC	logfile = {0},			/* Log file name				*/
	spool = {$ASCINI("/tmp/")},	/* A directory root to keep accumulated files	*/
	dbuser,	dbpass, dbaddr, dbname;

unsigned	trace = 0,		/* Produce extensible diagnostic output		*/
	logsize = 0,			/* A limit log file size in octets		*/
	maxstreams = 512,		/* A maximum served streams count		*/
	dbport = 0,
	dbthreads = 5,			/* A size of connections pool to DB Server	*/
	idletmo = 3;			/* A max Idle loops for the client context	*/
unsigned short	port = STMQR$K_PORT;	/* A TCP port number to listen on		*/


OPTS	optstbl [] = {
	{$ASCINI("config"),	NULL,	0,			OPTS$K_CONF},

	{$ASCINI("logfile"),	&logfile, sizeof(logfile.sts),	OPTS$K_STR},
	{$ASCINI("logsize"),	&logsize,	0,		OPTS$K_INT},
	{$ASCINI("trace"),	&trace,		0,		OPTS$K_OPT},

	{$ASCINI("port"),	&port, sizeof(port),		OPTS$K_PORT},

	{$ASCINI("maxstreams"),	&maxstreams, 0,			OPTS$K_INT},
	{$ASCINI("idletmo"),	&idletmo, 0,			OPTS$K_INT},

	{$ASCINI("dbuser"),	&dbuser, sizeof(dbuser.sts),	OPTS$K_STR},
	{$ASCINI("dbpass"),	&dbpass, sizeof(dbpass.sts),	OPTS$K_STR},
	{$ASCINI("dbaddr"),	&dbaddr, sizeof(dbaddr.sts),	OPTS$K_STR},
	{$ASCINI("dbport"),	&dbport, sizeof(dbport),	OPTS$K_PORT},
	{$ASCINI("dbname"),	&dbname, sizeof(dbname.sts),	OPTS$K_STR},
	{$ASCINI("dbthreads"),	&dbthreads, 0,			OPTS$K_INT},

	OPTS_NULL
};

struct __stats {
	unsigned	subscribers,
			publishers,
			reqs_tiput,
			reqs_tiget,
			reqs_startcid,
			reqs_regcid,
			reqs_auth;
} __stats;

static	int	icmp	(
		int	*a,
		int	*b
		)
{
	return	*a - *b;
}


#if 0

#pragma	pack	(push)
#pragma	pack	(1)



struct natpmp_request {
	u_int8_t		 version;
	u_int8_t		 opcode;
	/* The following only appears in mapping requests */
	u_int16_t		 reserved;
	u_int16_t		 port[2];
	u_int32_t		 lifetime;
};

struct natpmp_response {
	u_int8_t			 version;
	u_int8_t			 opcode;
	u_int16_t			 result;
	u_int32_t			 sssoe;
	/* The following only appears in response to valid requests */
	union {
		struct {
			u_int32_t	 address;
		} announce;
		struct {
			u_int16_t	 port[2];
			u_int32_t	 lifetime;
		} mapping;
	} data;
};

#pragma	pack	(pop)

int	__nat_pmp_addmap	(void)
{
int	status, fd;
unsigned short port = 5350;
unsigned char hostname [] = "224.0.0.1";
struct sockaddr_in maddr;
struct ip_mreq	mreq;
struct natpmp_request req = {0, 2, 0, htons(STMQR$K_PORT), htons(STMQR$K_PORT), htonl(7200) };

	/*
	 * Create handle of socket
	 */
	if ( 0 > (fd = socket(AF_INET, SOCK_DGRAM | SOCK_NONBLOCK, 0)) )
		return	$LOG(STS$K_ERROR, "socket(AF_INET, SOCK_DGRAM) -> %d", errno);

	if ( setsockopt(fd, SOL_SOCKET, SO_REUSEADDR, &on, sizeof(on)) )
		$LOG(STS$K_WARN, "setsockopt(%d, SO_REUSEADDR) -> %d", fd, errno);
	else $IFTRACE(trace, __TFAC__ "setsockopt(%d, SO_REUSEADDR) :  SUCCESS", fd);

#if	0
	/*
	 * Initialize socket structure
	 */
	memset( &maddr, 0, sizeof(maddr) );
	maddr.sin_family = AF_INET;
	maddr.sin_port   = htons(port);

	mreq.imr_interface.s_addr = mreq.imr_multiaddr.s_addr = maddr.sin_addr.s_addr = htonl(INADDR_ANY);

	if ( -1 !=  (status = inet_addr(hostname)) )
		maddr.sin_addr.s_addr = mreq.imr_multiaddr.s_addr = status;
	else	return  $LOG(STS$K_ERROR, "Cannot convert '%s' to internal representative", hostname);

	if ( bind(fd, (struct sockaddr *)&maddr, sizeof(maddr)) )
		return	$LOG(STS$K_ERROR, "bind(%s:%d) -> %d", inet_ntoa(maddr.sin_addr), port);

	/*
	 * Link to multicast group
	 */
	if ( -1 !=  (status = inet_addr(hostname)) )
		mreq.imr_multiaddr.s_addr = status;
	else	return  $LOG(STS$K_ERROR, "Cannot convert '%s' to internal representative", hostname);

	if ( setsockopt( fd, IPPROTO_IP, IP_ADD_MEMBERSHIP, &mreq, sizeof(mreq)) )
		return	$LOG(STS$K_ERROR, "setsockopt() -> %d", errno);
#endif

	memset( &maddr, 0, sizeof(maddr) );
	maddr.sin_family = AF_INET;
	maddr.sin_addr.s_addr = inet_addr("192.168.2.1");
	maddr.sin_port = htons(5351);

	status = sizeof(req);

	if ( status != sendto(fd, &req, status, 0, (struct sockaddr *)&maddr, sizeof(maddr)) )
		$LOG(STS$K_ERROR, "sendto() -> %d, errno = %d", status, errno);

	return	SS$_NORMAL;
}

#endif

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

	dbthreads	= $MAX(1, dbthreads);
	idletmo		- $MAX(1, idletmo);
	idletmo		= $RANGE(idletmo, 1, idletmo);

	return	STS$K_SUCCESS;
}


int	reqbyurl(
		ASC *	req,
	unsigned	uid,
	unsigned	owner,
	unsigned	cid,
		ASC *	vtid,
		ASC *	auth,
		ASC *	udata,
struct sockaddr_in *	rsock
		)

{
int	status, port = 80, chan = 0, diglen = 0;
char	proto[32] = {"http"}, host[255] = {0}, sport[32] ={0}, path[32] = "/", urlreq [ 1024 ], tmp[1024],
	dig[128] = {0};
struct sockaddr_in lsock;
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
		return	$LOG(STS$K_ERROR, "Illformed URL, cannot extract proto and host parts");

	if ( !(status = sscanf(tmp, "%255[^:\n]:%5[0-9^/\n]", host, sport)) )
		return $LOG(STS$K_ERROR, "Illformed URL, cannot extract host and port parts");

	port = atoi(sport);
	port = port ? port : 80;


	if ( !(1 & (status = _stmqr$connect(&chan, &lsock, host, port, 0))) )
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
	status = sprintf(tmp, "%.*s%d%d%.*s%.*s%s:%u", $ASC(req), cid, uid, $ASC(vtid), $ASC(udata),
		inet_ntoa(rsock->sin_addr), ntohs(rsock->sin_port) );
	$IFTRACE(trace, __TFAC__ "p_data[0:%u] = '%.*s'", status, status, tmp);
	diglen = sizeof(dig);
	status = __db_signreq(owner, tmp, status, dig, &diglen);

	//$IFTRACE(trace, __TFAC__ "digest [0:%u] = '%.*s'", diglen, diglen, dig);

	/*
	 * Form URL-encoded request ...
	 */
	{
	static const char	urlfmt [] = "GET /%s"
			"?req='%.*s'&cid=%d&uid=%d&vtid='%.*s'&udata='%.*s'&sn='%s:%u'&dig='%.*s' HTTP/1.1\r\n"
			"Host: %s\r\n"
			"User-Agent: QInfo X-01\r\n\r\n";

	status = sprintf(urlreq, urlfmt, path, $ASC(req), cid, uid, $ASC(vtid), $ASC(udata),
		inet_ntoa(rsock->sin_addr), ntohs(rsock->sin_port), diglen, dig, host);

	$IFTRACE(trace, __TFAC__ "URL-encoded HTTP request[0:%u]='%*s'", status, status, urlreq);
	}

	/*
	 * Send URL request, read a part of  answer string
	 * "HTTP/1.1 200 OK\r\n" = 17 characters
	 */
	if ( status != send(chan, urlreq, status, 0) )
		status = $LOG(STS$K_ERROR, "Error send() to %s:%d, errno = %d", host, port, errno);
	else	if ( 1 & (status = ___read_n_bytes (chan, 1533, tmp, 15)) )
		{
		$IFTRACE(trace, __TFAC__ "HTTP status[0:%u]='%.*s'", 15, 15, tmp);

		tmp[15] = '\0';

		if ( 2 != sscanf( tmp, "%s %d", proto,  &status) )
			status = $LOG(STS$K_ERROR, "Error parsing string '%.*s'", 15, tmp);
		else	status = status == 200 ? SS$_NORMAL : SS$_CANCEL;
		}

	_stmqr$shut (chan);

	return	status;
}


/**
 * @brief regcid - Register a stream, is supposed to be called by broadcaster to declare itself
 *	as stream originator with the given CID.
 *
 * @param chan	- NEtwork I/O channel
 * @param pdu	- PDU
 * @param uid   - User ID
 * @param pstm	- A pointer to stream context to be created
 *
 * @return
 *	Condition code.
 *	STS$K_SUCCESS - authentication was successful
 */
int	regcid	(
		int		chan,
		STMQR_PDU *	pdu,
		unsigned	uid,
		STMQR_STM **	pstm
		)
{
unsigned	status, cid = 0;
ASC		auth = {0};
short	cidlen = 0, sidlen = 0;
ILE3	in_items [] = { {STMQR$ATTR_CID, sizeof(cid), &cid, &cidlen}, $ILENULL };
STMQR_STM *	_pstm = NULL;
STMQR_CID *	pcid = NULL;
char	sid [ 64 ];

	/*
	 * Read items from PDU and check mandatories attributes
	 */
	status = _stmqr$pdu2ile(pdu, in_items);

	if ( !cidlen || !cid )
		return	$LOG(STS$K_FATAL, "[#%d] No CID in request", chan);

	cid = ntohl(cid);

	/*
	 * Lock changes to the CID/Streams index area , lookup with CID in the index
	 */
	if ( status = pthread_rwlock_rdlock (&cidsmtx) )
		return	$LOG(STS$K_FATAL, "[#%d] pthread_rwlock_rdlock() -> %d, errno = %d", chan, status, errno);

	if ( pcid = bsearch(&cid, cids, firstfreecid, sizeof(STMQR_CID), icmp) )
		_pstm = pcid->stm;

	if ( status = pthread_rwlock_unlock (&cidsmtx) )
		return	$LOG(STS$K_FATAL, "[#%d] pthread_rwlock_unlock() -> %d, errno = %d", chan, status, errno);

	if ( _pstm )
		{
		STMQR_PDU	ppdu = {0};

		ppdu.code = $LOG(STS$K_SUCCESS, "[#%d] %08x CID=%d, ReConnect UID=%d",
			chan, _pstm, _pstm->cid, uid);
		*pstm = _pstm;


		if  ( !(1 & (status = _stmqr$send_pdu (chan, &ppdu))) )
			$LOG(status, "[#%d] Error sending PDU, errno = %d", chan, errno);

		return	status;
		}

	/*
	 * It's a new stream, so we need to allocate and initalize new storage
	 */
	if ( firstfreecid >= maxstreams )
		return	$LOG(STS$K_ERROR, "[#%d] No free CID's slot.", chan);

	if ( ! (_pstm = calloc(sizeof(STMQR_STM), 1)) )
		return	$LOG(STS$K_FATAL, "[#%d] No free memory for UID=%d, CID=%d, errno = %d", chan, uid, cid, errno);

	if ( status = pthread_rwlock_init (&_pstm->tilock, NULL) )
			$LOG(STS$K_FATAL, "[#%d] pthread_rwlock_init() -> %d, errno = %d", chan, status, errno);

	if ( status = pthread_cond_init(&_pstm->ticond, NULL) )
			$LOG(STS$K_FATAL, "[#%d] pthread_cond_init() -> %d, errno = %d", chan, status, errno);

	/*
	 * Get/Update from DB data for the stream
	 */
	if ( !(1 & __db_getstream (uid, cid, &auth)) )
		return	$LOG(STS$K_FATAL, "[#%d] Cannot get stream information for UID=%d, CID=%d", chan, uid, cid);

//	$IFTRACE(trace, __TFAC__ "[#%d] UID=%d, CID=%d, auth='%.*s'", chan, uid, _cid, $ASC(&auth));

	_pstm->auth	= auth;
	_pstm->owner	= uid;
	_pstm->cid	= cid;

	/*
	* New stream with CID=<_cid> ?
	* Lock mutex, and set 'semaphore' to prevent access to the cids/streams tables,
	* add new CID-stream pair into the table,
	* sort the table for index access.
	*/
	if ( status = pthread_rwlock_wrlock (&cidsmtx) )
		status = $LOG(STS$K_FATAL, "[#%d] pthread_rwlock_wrlock(&cidsmtx) -> %d, errno = %d", chan, status, errno);
	else	{
		cids[firstfreecid].cid = cid;
		*pstm = cids[firstfreecid].stm = _pstm;

		firstfreecid++;

		qsort(cids, firstfreecid, sizeof(STMQR_CID), icmp);

		if ( status = pthread_rwlock_unlock (&cidsmtx) )
			status = $LOG(STS$K_FATAL, "[#%d] pthread_rwlock_unlock(&cidsmtx) -> %d, errno = %d", chan, status, errno);
		}

	/*
	 * Send SUCCESS
	 */
	{
	STMQR_PDU	ppdu = {0};
	ppdu.code = $LOG(STS$K_SUCCESS, "[#%d] %08x CID=%d, Registered for UID=%d, auth='%.*s'",
		chan, _pstm, cid, uid, $ASC(&auth));

	if  ( !(1 & (status = _stmqr$send_pdu (chan, &ppdu))) )
		$LOG(status, "[#%d] Error sending PDU, errno = %d", chan, errno);
	}


	/*
	 * Form Acccounting=Start
	 */
	{
	struct sockaddr_in saddr;
	socklen_t slen = sizeof(saddr);


	if ( status = getpeername(chan, &saddr, &slen ) )
		$LOG(status, "[#%d] getpeername(%d) -> %d, errno = %d", chan, chan, status, errno);

	sidlen = sprintf(sid, "%d:%x,%s:%d", chan, pthread_self(), inet_ntoa(saddr.sin_addr), ntohs(saddr.sin_port) );

	$IFTRACE(trace, __TFAC__ "UID=%d, CID=%d, SID[0:%u] = '%.*s'", uid, cid, sidlen, sidlen, sid);

	if ( !(1 & __db_accntg (uid, cid, sidlen, sid, STMQR$ACCT_BSTART)) )
		return	$LOG(STS$K_FATAL, "[#%d] Accounting=Start error for UID=%d, CID=%d, SID[0:%u] = '%.*s'",
			chan, uid, cid, sidlen, sidlen, sid);
	}

	return	SS$_NORMAL;
}
/**
 * @brief tiput - Put/Update TI into the local storage for the UID/CID.
 * @param chan
 * @param pdu
 * @param pstm
 * @return
 */
int	tiput	(
		int		chan,
		STMQR_PDU *	pdu,
		STMQR_STM *	pstm
		)
{
unsigned status;
char	ti[STMQR$ATTR_TILEN];
short	tilen = 0;
ILE3	in_items [] = { {STMQR$ATTR_TINFO, sizeof(ti), ti, &tilen},  $ILENULL };

	/* Extract attributes for processing request */
	status = _stmqr$pdu2ile(pdu, in_items);

	if ( !tilen )
		return	$LOG(STS$K_FATAL, "[#%d] No Torrent Info in request.", chan);

	if ( status = pthread_rwlock_wrlock (&pstm->tilock) )
		status = $LOG(STS$K_FATAL, "[#%d] pthread_rwlock_wrlock(&pstm->tilock) -> %d, errno = %d", chan, status, errno);

	memcpy(pstm->ti, ti, pstm->tilen = $MIN(tilen, STMQR$ATTR_TILEN) );
	time(&pstm->since);

	if ( status = pthread_rwlock_unlock (&pstm->tilock) )
		status = $LOG(STS$K_FATAL, "[#%d] pthread_rwlock_unlock(&pstm->tilock) -> %d, errno = %d", chan, status, errno);

//	$IFTRACE(trace, __TFAC__ "[#%d] %08x CID=%d <- PutTI[0:%u]='%.*s', since = %d", chan, pstm, pstm->cid, tilen, $MIN(32, tilen), ti, pstm->since);

	/*
	 * Send SUCCESS
	 */
	{
	STMQR_PDU	ppdu = {.code = SS$_NORMAL};

	if  ( !(1 & (status = _stmqr$send_pdu (chan, &ppdu))) )
		$LOG(status, "[#%d] Error sending PDU, errno = %d", chan, errno);
	}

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
		int		chan,
		char	*	nonce,
		unsigned short	nonlen
		)
{
int	status;
ILE2	out_items [] = {
		{STMQR$ATTR_WELCOME, sizeof(welcome), welcome},
		{STMQR$ATTR_NONCE, nonlen, nonce},  $ILENULL};

STMQR_PDU	pdu;

	/*
	 * Generate a random 'No Once' udata
	 */
	RAND_pseudo_bytes(nonce, nonlen);

	/*
	 * Encapsulate attributes list into the PDU
	 */
	if ( !(1 & (status = _stmqr$ile2pdu(&pdu, out_items, sizeof(pdu)))) )
		return	$LOG(status, "[#%d] Error during encapsulation, errno = %d", errno);

	if  ( !(1 & (status = _stmqr$send_pdu (chan, &pdu))) )
		$LOG(status, "[#%d] Error sending PDU, errno = %d", errno);

	return	status;
}


/**
 * @brief chkauth - Perform authentication checks of the remote user with has been received
 *	credentials.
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
		int		chan,
		char	*	nonce,
		unsigned short	nonlen,
		STMQR_PDU *	pdu,
		unsigned *	uid
		)
{
unsigned	status, _uid = 0;
char	digest[SHA_DIGEST_LENGTH];
short	ulen = 0, diglen = 0;
ILE3	in_items [] = { {STMQR$ATTR_UID, sizeof(int), &_uid, &ulen},
		{STMQR$ATTR_DIGEST, sizeof(digest), digest, &diglen}, $ILENULL };

	status = _stmqr$pdu2ile(pdu, in_items);
	_uid = ntohl(_uid);

	$IFTRACE(trace, __TFAC__ "[#%d] UID=%d", chan, _uid);


	if ( *uid == _uid )
		return	$LOG(STS$K_SUCCESS, "[#%d] UID=%d already has been authenticated.", chan, _uid);

	if ( !_uid || !diglen || !ulen || (diglen != SHA_DIGEST_LENGTH) )
		return	$LOG(STS$K_FATAL, "[#%d] Zero length-credentials is detected", chan);

	if ( !(1 & __db_chkauth (_uid, nonce, nonlen, digest, diglen)) )
		return	$LOG(STS$K_FATAL, "[#%d] Invalid login information for UID=%d", chan, _uid);

	*uid = _uid;

	{
	STMQR_PDU	out_pdu = {0};
	out_pdu.code = $LOG(STS$K_SUCCESS, "[#%d] UID=%d is authenticated.", chan, *uid);

	if  ( !(1 & (status = _stmqr$send_pdu (chan, &out_pdu))) )
		$LOG(status, "[#%d] Error sending PDU, errno = %d", chan, errno);
	}

	return	status;
}

int	tiget	(
		int		chan,
		STMQR_STM *	pstm,
		time_t *	since
		)
{
unsigned status, stv = 0;
STMQR_PDU pdu;

time_t	s = *since;

	if ( !pstm )
		return	$LOG(STS$K_ERROR, "[#%d] No CID has been established", chan);

	if ( (s >= pstm->since) || !pstm->tilen )
		{
		pdu.len = pdu.code = 0;

//		$IFTRACE(trace, __TFAC__ "[#%d] %08x CID=%d, pstm.since = %d vs since = %d, tilen = %d", chan,
//			pstm, pstm->cid, pstm->since, *since, pstm->tilen);

		if  ( !(1 & (status = _stmqr$send_pdu (chan, &pdu))) )
			return $LOG(status, "[#%d] Error sending PDU, errno = %d", chan, errno);

		return	SS$_NORMAL;
		}

	/*
	 * Encapsulate attributes list into the PDU
	 */
	pdu.len = 0;
	if ( status = pthread_rwlock_tryrdlock (&pstm->tilock) )
		pdu.code = $LOG(STS$K_WARN, "[#%d] pthread_rwlock_tryrdlock(&pstm->tilock) -> %d, errno = %d", chan, status, errno);
	else	{
		ILE2	out []={{STMQR$ATTR_TINFO, pstm->tilen, pstm->ti}, $ILENULL };

		$IFTRACE(trace, __TFAC__ "[#%d] %08x CID=%d -> GetTI[0:%u]='%.*s', since = %d", chan, pstm, pstm->cid, pstm->tilen, $MIN(32, pstm->tilen), pstm->ti, pstm->since);

		status = _stmqr$ile2pdu(&pdu, &out, sizeof(pdu));

		/* Store last updated TI for the future processing */
		*since = pstm->since;

		if ( stv = pthread_rwlock_unlock (&pstm->tilock) )
			stv = $LOG(STS$K_FATAL, "[#%d] pthread_rwlock_unlock(&pstm->tilock) -> %d, errno = %d", chan, stv, errno);

		if ( !(1 & status) )
			$LOG(status, "[#%d] Error during encapsulation, errno = %d", chan, errno);

		pdu.code = SS$_NORMAL;
		}

	if  ( !(1 & (status = _stmqr$send_pdu (chan, &pdu))) )
		$LOG(status, "[#%d] Error sending PDU, errno = %d", chan, errno);

	return	status;
}


int	startcid	(
		int		chan,
		STMQR_PDU *	pdu,
		unsigned	uid,
		STMQR_STM **	pstm,
	struct sockaddr_in *	saddr
		)
{
unsigned status, cid = 0;
short	cidlen = 0, vtidlen = 0, sidlen = 0, udatalen = 0;
char	sid [ 64 ];
ASC	vtid = {0}, udata = {0};
ILE3	in_items [] = { {STMQR$ATTR_CID, sizeof(cid), &cid, &cidlen},
			{STMQR$ATTR_VTID, sizeof(vtid.sts), vtid.sts, &vtidlen},
			{STMQR$ATTR_UDATA, sizeof(udata.sts), udata.sts, &udatalen},
			$ILENULL };
STMQR_CID * pcid = NULL;
STMQR_STM * _pstm = *pstm = NULL;
STMQR_PDU	ppdu ;

	/* Extract attributes for processing request */
	status = _stmqr$pdu2ile(pdu, in_items);
	cid = ntohl(cid);
	$ASCLEN(&vtid) = (unsigned char) vtidlen;
	$ASCLEN(&udata) = (unsigned char) udatalen;

	if ( !cidlen || !cid )
		return	$LOG(STS$K_FATAL, "[#%d] No CID in request", chan);

	/*
	 * Lock changes to the CID/Streams index area , lookup with CID in the index
	 **/
	if ( status = pthread_rwlock_rdlock (&cidsmtx) )
		return	$LOG(STS$K_FATAL, "[#%d] pthread_rwlock_rdlock() -> %d, errno = %d", chan, status, errno);

	if ( pcid = bsearch(&cid, cids, firstfreecid, sizeof(STMQR_CID), icmp) )
		_pstm = pcid->stm;

	if ( status = pthread_rwlock_unlock (&cidsmtx) )
		return	$LOG(STS$K_FATAL, "[#%d] pthread_rwlock_unlock() -> %d, errno = %d", chan, status, errno);


	if ( !pcid )
		{
		ppdu.len = 0;
		ppdu.code = $LOG(STS$K_FATAL, "[#%d] UID=%d request unknown CID=%d", chan, uid, cid);

		if  ( !(1 & (status = _stmqr$send_pdu (chan, &ppdu))) )
			$LOG(status, "[#%d] Error sending PDU, errno = %d", chan, errno);

		return	status;
		}

	/*
	 * Is there an Authorization URL has been defined for the stream?
	 */
	if ( $ASCLEN(&_pstm->auth) )
		{
		const ASC	r = {$ASCINI("StartCID")};

		if ( !(1 & (status = reqbyurl (&r, uid, _pstm->owner, cid, &vtid, &_pstm->auth, &udata, saddr))) )
			{
			ppdu.len = 0;
			ppdu.code = $LOG(STS$K_FATAL, "[#%d] Authorization check error UID=%d CID=%d", chan, uid, cid);
#if 0
			if  ( !(1 & (status = _stmqr$send_pdu (chan, &ppdu))) )
				$LOG(status, "[#%d] Error sending PDU, errno = %d", chan, errno);


			return	status;
#endif
			}
		}

	ppdu.len = 0;
	ppdu.code = SS$_NORMAL;

	$IFTRACE(trace, __TFAC__ "UID=%d, CID=%d, Auth='%.*s'", uid, cid, $ASC( &_pstm->auth) );

	if  ( !(1 & (status = _stmqr$send_pdu (chan, &ppdu))) )
		$LOG(status, "[#%d] Error sending PDU, errno = %d", chan, errno);

	/*
	 * From Acccounting=startcid
	 */
	{
	struct sockaddr_in saddr;
	socklen_t slen = sizeof(saddr);

	if ( status = getpeername(chan, &saddr, &slen ) )
		$LOG(status, "[#%d] getpeername(%d) -> %d, errno = %d", chan, chan, status, errno);

	sidlen = sprintf(sid, "%d:%x,%s:%d", chan, pthread_self(), inet_ntoa(saddr.sin_addr), ntohs(saddr.sin_port) );

	$IFTRACE(trace, __TFAC__ "UID=%d, CID=%d, VTID[0:%u] = '%.*s', SID[0:%u] = '%.*s'", uid, cid, $ASCLEN(&vtid), $ASC(&vtid), sidlen, sidlen, sid);

	if ( !(1 & __db_accntg (uid, cid, sidlen, sid, STMQR$ACCT_START)) )
		return	$LOG(STS$K_FATAL, "[#%d] Accounting=Start error for UID=%d, CID=%d, SID[0:%u] = '%.*s'",
			chan, uid, cid, sidlen, sidlen, sid);
	}

	*pstm = _pstm;

	return	SS$_NORMAL;
}


int	linkuid	(
		int		chan,
		STMQR_PDU *	pdu,
		unsigned	uid,
	struct sockaddr_in *	saddr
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
STMQR_PDU	ppdu ;

	/* Extract attributes for processing request */
	status = _stmqr$pdu2ile(pdu, in_items);
	cid = ntohl(cid);
	$ASCLEN(&vtid) = (unsigned char) vtidlen;
	$ASCLEN(&udata) = (unsigned char) udatalen;


	if ( !cidlen || !cid )
		return	$LOG(STS$K_FATAL, "[#%d] No CID in request", chan);

	/*
	 * Lock changes to the CID/Streams index area , lookup with CID in the index
	 */
	if ( status = pthread_rwlock_rdlock (&cidsmtx) )
		return	$LOG(STS$K_FATAL, "[#%d] pthread_rwlock_rdlock() -> %d, errno = %d", chan, status, errno);

	if ( pcid = bsearch(&cid, cids, firstfreecid, sizeof(STMQR_CID), icmp) )
		pstm = pcid->stm;

	if ( status = pthread_rwlock_unlock (&cidsmtx) )
		return	$LOG(STS$K_FATAL, "[#%d] pthread_rwlock_unlock() -> %d, errno = %d", chan, status, errno);


	if ( !pcid )
		{
		ppdu.len = 0;
		ppdu.code = $LOG(STS$K_FATAL, "[#%d] UID=%d request unknown CID=%d", chan, uid, cid);

		if  ( !(1 & (status = _stmqr$send_pdu (chan, &ppdu))) )
			$LOG(status, "[#%d] Error sending PDU, errno = %d", chan, errno);

		return	status;
		}

	/*
	 * Is there an Authorization URL has been defined for the stream?
	 */
	if ( $ASCLEN(&pstm->auth) )
		{
		ASC	r = {$ASCINI("LinkUID")};
		status = reqbyurl (&r, uid, pstm->owner, cid, &vtid, &pstm->auth, &udata, saddr);
		}

	ppdu.len = 0;
	ppdu.code = SS$_NORMAL;

	$IFTRACE(trace, __TFAC__ "UID=%d, CID=%d, udata='%.*s, Auth='%.*s'", uid, cid, $ASC(&udata), $ASC( &pstm->auth) );

	if  ( !(1 & (status = _stmqr$send_pdu (chan, &ppdu))) )
		$LOG(status, "[#%d] Error sending PDU, errno = %d", chan, errno);

	return	status;
}




void	processor	(int chan)
{
int	status, uid = 0, idle = 0, bcast = 0, quit = 0, _tmo = tmo;
time_t	since = 0;
struct pollfd pfd = {chan, POLLIN, 0};
STMQR_PDU	pdu;
STMQR_STM *	pstm = NULL;
char	nonce[SHA_DIGEST_LENGTH];
struct sockaddr_in saddr;
socklen_t slen = sizeof(saddr);

	if ( status = getpeername(chan, &saddr, &slen ) )
		$LOG(STS$K_ERROR, "[#%d] getpeername(%d) -> %d, errno = %d", chan, chan, status, errno);

	status = initauth(pfd.fd, nonce, sizeof(nonce));
	$IFTRACE(trace, __TFAC__ "[#%d] Starting session. Sent initial attributes for authentication ...", pfd.fd);

	while ( (!exit_flag) && (!quit) )
		{
		if( 0 >  (status = poll(&pfd, 1, _tmo * 1000)) )
			{
			quit = $LOG(STS$K_ERROR, "poll(%d) -> %d", pfd.fd, errno);
			break;
			}
		else if ( !pfd.revents )
			{
			/* Check Idle loops counter	*/
			if ( idletmo && (idle > idletmo) )
				{
				quit = $LOG(STS$K_ERROR, "[#%d] Idle timeout's (%d seconds) has been reached %d times, stop session.", pfd.fd, _tmo, idletmo);
				break;
				}

			//$IFTRACE(trace, __TFAC__ "#%d, pol() -> status = %d, .revents = %d, idle = %d, idletmo = %d", chan, status, pfd.revents, idle, idletmo);

			idle++;
			continue;
			}
		else if( !(pfd.revents & POLLIN) )
			{
			quit = $LOG(STS$K_ERROR, "pool(%d) -> .revents = %08x", pfd.fd, pfd.revents);
			break;
			}
//		else	$IFTRACE(trace, __TFAC__ "#%d, pol() -> status = %d, .revents = %d, idle = %d, idletmo = %d", chan, status, pfd.revents, idle, idletmo);

		/* Reset Idle loops counter	*/
		idle = 0;

		/*
		 * Get PDU from network channel ...
		 */
		if ( !(1 & (status = _stmqr$read_pdu(pfd.fd, &pdu, sizeof(pdu)))) )
			{
			status = $LOG(STS$K_ERROR, "[#%d] Error getting PDU from network buffer, status = %d, errno = %d",
				pfd.fd, status, errno);
			break;
			}

		/*
		 * State is Zero ?! Only Authentication request is allowed!
		 */
		if ( !uid && (pdu.code != STMQR$REQ_AUTH) )
			{
			status = $LOG(STS$K_ERROR, "[#%d] Got PDU with unauthorized request code = %d", pfd.fd, pdu.code);
			break;
			}

		/*
		 * Main request dispatcher
		 */
		switch (pdu.code)
			{
			case	STMQR$REQ_AUTH:
				__stats.reqs_auth++;

				/*
				 * Perform authentication of the remote user and set 'state = OK'  in success state
				 */
				if ( !uid )
					{
					if ( 1 & (status = chkauth( pfd.fd, nonce, sizeof(nonce), &pdu, &uid)) )
						$LOG(STS$K_SUCCESS, "[#%d] Open session for UID=%d.", pfd.fd, uid);
					else	quit = status;
					}
				else	{
					pdu.len = 0;
					pdu.code = $LOG(STS$K_INFO, "[#%d] Auth: Ignore ReAuthentication request for UID=%d.", pfd.fd, uid);

					if  ( !(1 & (status = _stmqr$send_pdu (chan, &pdu))) )
						quit = $LOG(status, "[#%d] Error sending PDU, errno = %d", chan, errno);
					}

				break;

			/* Broadcaster related requests	*/
			case	STMQR$REQ_REGCID:
				__stats.reqs_regcid++;

				/*
				 * Registering stream with ContentId by UID
				 */
				if ( !pstm )
					{
					if ( 1 & (status = regcid(pfd.fd, &pdu, uid, &pstm)) )
						{
						bcast = $LOG(STS$K_SUCCESS, "[#%d] Registered CID=%d by UID=%d.", pfd.fd, pstm->cid, uid);

						__stats.publishers++;
						}
					else	pstm = NULL;
					}
				else	{
					pdu.len = 0;
					pdu.code = $LOG(STS$K_WARN, "[#%d] RegCID: Ignore ReRegistration CID=%d request for UID=%d.", pfd.fd, pstm->cid, uid);

					if  ( !(1 & (status = _stmqr$send_pdu (chan, &pdu))) )
						quit = $LOG(status, "[#%d] Error sending PDU, errno = %d", pfd.fd, errno);
					}

				/* Set a I/O timeout to 60 seconds espessialy for broadcaster */
				_tmo = 60;

				break;

			case	STMQR$REQ_PUTI:
				__stats.reqs_tiput++;

				/*
				 * Publishing Torrent Info
				 */
				if ( bcast && pstm )
					status = tiput(pfd.fd, &pdu, pstm);
				else	{
					pdu.len	= 0;
					pdu.code = $LOG(STS$K_ERROR, "[#%d] PutTI: No stream has bound to UID=%d", pfd.fd, uid);

					if  ( !(1 & (status = _stmqr$send_pdu (chan, &pdu))) )
						quit = $LOG(status, "[#%d] Error sending PDU, errno = %d", pfd.fd, errno);
					}
				break;


			/* Client related requests	*/
			case	STMQR$REQ_LINKUID:
				if  ( !(1 & (status = linkuid(pfd.fd, &pdu, uid, &saddr))) )
					$LOG(status, "[#%d] Error processing LinkID for UID=%d, errno = %d", chan, uid, errno);
				break;

			case	STMQR$REQ_STARTCID:
				__stats.reqs_startcid++;

				if ( !bcast )
					{
					if  ( !(1 & (status = startcid(pfd.fd, &pdu, uid, &pstm, &saddr))) )
						$LOG(status, "[#%d] Error processing StartCID for UID=%d, errno = %d", chan, uid, errno);
					else	__stats.subscribers++;
					}
				else	{
					pdu.len = 0;
					pdu.code = $LOG(STS$K_WARN, "[#%d] Ignore illegal StartCID request for UID=%d.", pfd.fd, uid);

					if  ( !(1 & (status = _stmqr$send_pdu (chan, &pdu))) )
						quit = $LOG(status, "[#%d] Error sending PDU, errno = %d", chan, errno);
					}

				since = 0;
				break;

			case	STMQR$REQ_GETI:
				__stats.reqs_tiget++;

				if ( bcast )
					{
					pdu.len = 0;
					pdu.code = $LOG(STS$K_WARN, "[#%d] Ignore illegal GetTI request for UID=%d.", pfd.fd, uid);

					if  ( !(1 & (status = _stmqr$send_pdu (chan, &pdu))) )
						quit = $LOG(status, "[#%d] Error sending PDU, errno = %d", chan, errno);
					}
				else if ( pstm )
					status = tiget(pfd.fd, pstm, &since);
				else	{
					pdu.len = 0;
					pdu.code = $LOG(STS$K_ERROR, "[#%d] GetTI: No stream has bound to UID=%d", chan, uid);

					if  ( !(1 & (status = _stmqr$send_pdu (chan, &pdu))) )
						quit = $LOG(status, "[#%d] Error sending PDU, errno = %d", chan, errno);
					}
				break;

			case	STMQR$REQ_QUIT:
				quit	= 1;
				break;

			default:{
				pdu.code = quit = $LOG(STS$K_ERROR, "[#%d] Got PDU with unrecognized .code = %d, .len = %d", chan, pdu.code, pdu.len);
				pdu.len = 0;

				if  ( !(1 & (status = _stmqr$send_pdu (chan, &pdu))) )
					quit = $LOG(status, "[#%d] Error sending PDU, errno = %d", chan, errno);
				}

				break;
			}
		}

	/*
	 * Form Acccounting=Stop
	 */
	if (pstm )
		{
		char sid [ 96 ];

		status = sprintf(sid, "%d:%x,%s:%d", chan, pthread_self(), inet_ntoa(saddr.sin_addr), ntohs(saddr.sin_port) );

		if ( !(1 & __db_accntg (uid, pstm->cid, status, sid, !bcast ? STMQR$ACCT_STOP : STMQR$ACCT_BSTOP)) )
			$LOG(STS$K_FATAL, "[#%d] Accounting=Stop error for UID=%d, CID=%d, SID[0:%u] = '%.*s'",
				chan, uid, pstm->cid, status, status, sid);
		}

	if ( !bcast && pstm )
		__stats.subscribers = __stats.subscribers ? __stats.subscribers-- : 0;
	else if ( bcast && pstm)
		__stats.publishers = __stats.publishers ? __stats.publishers-- : 0;

	/*
	 * Shutdown context, return context into the free pool
	 */
	$LOG(STS$K_INFO, "[#%d] Stop session. status = %d, exit_flag = %d, quit = %d", pfd.fd, status, exit_flag, quit);
	_stmqr$shut(pfd.fd);
}


/**
 * @brief listener - performs listening on main socket descriptor for incomming connection reqtests,
 *	accept, allocate new QR-context from pool, send signal to the 'request processor workers crew'.
 *
 * @param ctx	-	A network context of the main socket
 */

void	listener	(int * chan)
{
int	status, sd;
struct pollfd pfd = {*chan, POLLIN, 0};
struct sockaddr_in rsock;
pthread_t	ptid;
pthread_attr_t tattr;

	$LOG(STS$K_INFO, "Starting listener on sd = %d ...", pfd.fd);

	status = pthread_attr_init (&tattr);
	status = pthread_attr_setdetachstate (&tattr, PTHREAD_CREATE_DETACHED);

	while ( !exit_flag )
		{
		/*
		 * Wait for incoming connection requests ...
		 */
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

		/*
		 * Set socket mode to non-BLOCKED mode to performs a timeout handling
		 */
		if ( 0 > fcntl(sd, F_SETFL, O_NONBLOCK) )
			{
			exit_flag = $LOG(STS$K_ERROR, "fcntl(%d, O_NONBLOCK) -> %d", sd, errno);
			close(sd);

			continue;
			}

		if ( setsockopt(sd, SOL_SOCKET, SO_KEEPALIVE, &on, sizeof(on)) == -1 )
			$LOG(STS$K_ERROR, "setsockopt(%d, SO_KEEPALIVE) -> %d", sd, errno);

		/*
		 * Reduce socket's I/O buffers usage
		 */
		status = 2 * STMQR$ATTR_TILEN;

		if ( setsockopt(sd, SOL_SOCKET, SO_RCVBUF, &status, sizeof(status)) == -1 )
			$LOG(STS$K_ERROR, "setsockopt(%d, SOL_SOCKET, SO_RCVBUF, %d) ->", sd, errno);

		if ( setsockopt(sd, SOL_SOCKET, SO_SNDBUF, &status, sizeof(status)) == -1 )
			$LOG(STS$K_ERROR, "setsockopt(%d, SOL_SOCKET, SO_SNDBUF, %d) ->", sd, errno);

		$LOG(STS$K_INFO, "Open connection from %s:%d, sd = %d.", inet_ntoa(rsock.sin_addr), ntohs(rsock.sin_port), sd);

		/*
		 * Start incomming connection listener ...
		 */
		if ( status = pthread_create(&ptid, &tattr, processor, sd))
			{
			$LOG(STS$K_FATAL, "pthread_create() -> %d", status);
			$LOG(STS$K_ERROR, "Cannot create processor thread for  %s:%d, sd = %d", inet_ntoa(rsock.sin_addr), ntohs(rsock.sin_port), sd);

			close(sd);
			}
		}

	$LOG(STS$K_INFO, "Stop listener on sd = %d, exit_flag = %d", pfd.fd, exit_flag);
}


/*
 * Emulate client for debuging purpose
 */
int	_simpleclient		(int chan)
{
int	status, i, uid = 555777, cid = 716;
STMQR_PDU pdu;
char	nonce [ 128 ], welcome [1024], ti[ STMQR$ATTR_TILEN ], pass [] = "wodbowpro555777";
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

	$IFTRACE(trace, __TFAC__ " <-Answer: code = %08x", pdu.code);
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

		$IFTRACE(trace, __TFAC__ " ->StartCID, CID=%d", cid);

		status = _stmqr$ile2pdu (&pdu, out, sizeof(pdu));
		pdu.code = STMQR$REQ_STARTCID;
		status = _stmqr$send_pdu (chan, &pdu);

		if ( !(1 & (status = _stmqr$read_pdu (chan, &pdu, sizeof(pdu)))) )
			$LOG(STS$K_FATAL," Error reading answer, status = %d, errno = %d", status, errno);

		$IFTRACE(trace, __TFAC__ " <-Answer: code = %08x", status = pdu.code);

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


		$IFTRACE(trace, __TFAC__ " ->GetTI, CID=%d", cid);

		pdu.len = tilen = 0;
		pdu.code = STMQR$REQ_GETI;
		status = _stmqr$send_pdu (chan, &pdu);

		if ( 1 & (status = _stmqr$read_pdu (chan, &pdu, sizeof(pdu))) )
			{
			status = _stmqr$pdu2ile (&pdu, in);

			$IFTRACE(trace, __TFAC__ "Answer: code = %08x, ti [0:%u] = '%.*s'",
				pdu.code, tilen , $MIN(tilen, 32), ti);
			}
		}
}


/*
 * Emulate bcaster for debuging purpose
 */
void	simpleclient		(void)
{
int	status, chan;
struct sockaddr_in lsock = {0};

	while ( !exit_flag )
		{
		/*
		 * Connect to remote server
		 */
		status = _stmqr$connect(&chan, &lsock, "127.0.0.1", STMQR$K_PORT, STMQR$K_PORT + 13);
		_simpleclient(chan);
		status = _stmqr$shut(chan);
		}
}


/*
 * Emulate bcaster for debuging purpose
 */
int	_simplestreamer		(int chan)
{
int	status, i, cid = 716, uid = 316;
short	lenwel = 0, nonlen = 0;
STMQR_PDU pdu;
char	nonce [ 128 ], welcome [1024], 	ti[1024], pass [] ="kukkiwon";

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
struct sockaddr_in lsock = {0};

	while ( !exit_flag  )
		{
		/*
		 * Connect to remote server
		 */
		status = _stmqr$connect(&chan, &lsock, "127.0.0.1", STMQR$K_PORT, STMQR$K_PORT + 13);
		_simplestreamer(chan);
		status = _stmqr$shut(chan);
		}
}


void	sig_handler (int signo)
{
	if ( (signo == SIGTERM) || (signo == SIGINT) )
		exit_flag = $LOG(STS$K_INFO, "Get the %d/%x signal, set exit_flag!", signo, signo);
}


int	main (int argc, char **argv)
{
int	status, lsd = 0, i;
struct sockaddr_in	lsock;
pthread_t ltid = {0}, ctid, stid;
struct __stats curstats = {0}, oldstats = {0};

//	__nat_pmp_addmap();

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
	 *  Initialize DB-connections pool
	 */
	if ( !(1 & (status = __db_init($ASCPTR(&dbuser), $ASCPTR(&dbpass), $ASCPTR(&dbaddr), dbport, $ASCPTR(&dbname), dbthreads))) )
		return	status;

	/*
	 * Allocate a memory for CID-stream pair area
	 */
	if ( !(cids = calloc(sizeof(STMQR_CID), maxstreams)) )
		return	$LOG(STS$K_FATAL, "Cannot allocate %u bytes for index area for %d streams, errno = %d", sizeof(STMQR_CID) * maxstreams, maxstreams, errno);
	else	$IFTRACE(trace, __TFAC__ "Allocated %u bytes for index area for %d streams", sizeof(STMQR_CID) * maxstreams, maxstreams);

	/* Initialize incomming connection listener	*/
	memset ( &lsock, 0, sizeof (struct sockaddr_in));

	lsock.sin_family = AF_INET;
	lsock.sin_addr.s_addr = INADDR_ANY;
	lsock.sin_port = htons(port);

	if ( !(1 & (status = _stmqr$init_svc(&lsd, &lsock))) )
		return	$LOG(STS$K_FATAL, "Error initialization.");

	/*
	 * Establishning a signals handler
	 */
	if ( (status = signal(SIGTERM, sig_handler)) == SIG_ERR )
		$LOG(STS$K_ERROR, "Error establishing singal's handler, error = %d", errno);
	if ( (status = signal(SIGINT, sig_handler)) == SIG_ERR )
		$LOG(STS$K_ERROR, "Error establishing singal's handler, error = %d", errno);

	/*
	 * Start incomming connection listener ...
	 */
	 if ( status = pthread_create(&ltid, 0, listener, &lsd))
		return	$LOG(STS$K_FATAL, "pthread_create() -> %d", status);

	 /*
	  * Start 'simple client' thread for debuging purpose ...
	  */
#if	0
	for (i = 0; i < 1; i++)
		if ( status = pthread_create(&ctid, 0, simpleclient, 0))
			return	$LOG(STS$K_FATAL, "pthread_create() -> %d", status);
#endif
	  /*
	   * Start 'simple broadcaster' thread for debuging purpose ...
	   */
#if	0
	for (i = 0; i < 1; i++)
	if ( status = pthread_create(&stid, 0, simplestreamer, 0))
		return	$LOG(STS$K_FATAL, "pthread_create() -> %d", status);
#endif

	 /*
	  */
	 while ( !exit_flag )
		{
		/*
		 * Sleep for chunk delta time
		 */
		for (status = 7; status = sleep(status); );

#if 0
		curstats = __stats;

		$LOG(STS$K_INFO, " - Subs - | - Pubs - | - TIput -| - TIget -| StartCID | -RegCID- | - Auth - |");

		$LOG(STS$K_INFO, "%10u|%10u|%10u|%10u|%10u|%10u|%10u|",
			curstats.subscribers, curstats.publishers, curstats.reqs_tiput, curstats.reqs_tiget, curstats.reqs_startcid,
			curstats.reqs_regcid, curstats.reqs_auth);

		$LOG(STS$K_INFO, "%+10d|%+10d|%+10d|%+10d|%+10d|%+10d|%+10d|",
			curstats.subscribers - oldstats.subscribers, curstats.publishers - oldstats.publishers,
			curstats.reqs_tiput - oldstats.reqs_tiput, curstats.reqs_tiget - oldstats.reqs_tiget,
			curstats.reqs_startcid - oldstats.reqs_startcid,
			curstats.reqs_regcid - oldstats.reqs_regcid, curstats.reqs_auth - oldstats.reqs_auth);

		oldstats= curstats;
#endif


		/* Rewind logfile ... */
		__starlet$rewindlogfile(logsize);
		}

	$LOG(STS$K_INFO, "exit_flag = %d, stopping...", exit_flag);

	_stmqr$shut(lsd);

	/* Wait for exiting threads ... */
	if ( ltid && (status = pthread_join (ltid, NULL)) )
		$LOG(STS$K_ERROR, "pthread_join() -> %d", status);

	__db_shut();

	return	$LOG(STS$K_INFO, "Program stop.");
}


