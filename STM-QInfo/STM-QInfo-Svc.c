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
*	29-DEC-2015	RRL	Improved diagnostic output. Some other non-principal changes.
*	15-MAR-2016	RRL	Redesigned server logic according latest changes of the Streaming System
*				infrastructure architecture, now QI is a central point of accumulation of the short
*				live information for TI and users' sessions contexts.
*
*--
*/

#include	<stdlib.h>
#include	<string.h>


#if WIN32
#include	<windows.h>
#include	<WinSock.h>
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

#endif

#define		__FAC__	"STMQRSVC"	/* FAC prefix			*/
#define		__TFAC__ "STMQRSVC: "	/* Special prefix for $TRACE	*/
#include	"StarLet.h"		/* Utilities stuff		*/

#include	"STM-QInfo.h"

static const int on	= 1,		/* Just ON option		*/
		tmo	= 3;		/* Timeout in seconds for I/O, poll, select */

#define	MAXCLIENTS	1024

int	exit_flag = 0;

STMQR_CTX	clictx [MAXCLIENTS];
QUEUE	free_ctx = QUEUE_INITIALIZER,
	busy_ctx = QUEUE_INITIALIZER;

					/* A mutex to sync access to the cids/streams area */
pthread_mutex_t	cidsmtx = PTHREAD_MUTEX_INITIALIZER;
STMQR_STM *	streams = NULL;		/* Area to keep streams' contexts		*/
STMQR_CID  *	cids;			/* Area to keep CID-stream sorted pairs		*/
volatile unsigned firstfreecid = 0,		/* A counter of current served streams		*/
		cidssem = 0;		/* A dumb semaphore: set - don't touch cids/streams */

char welcome []  = "StarLet-TV Query Info processor %x0DECBAD1 by StarLet Team";

/*
 * A global configuration vector
*/
ASC	log = {0},			/* Log file name				*/
	spool = {$ASCINI("/tmp/")},	/* A directory root to keep accumulated files	*/
	dbuser,	dbpass, dbaddr, dbname;

unsigned	trace = 1,		/* Produce extensible diagnostic output		*/
	maxstreams = 512,		/* A maximum server streams count		*/
	dbport = 0,
	dbthreads = 5,			/* A size of connections pool to DB Server	*/
	idletmo = 0;			/* A max Idle loops for the client context	*/
unsigned short	port = STMQR$K_PORT;	/* A TCP port number to listen on		*/


OPTS	optstbl [] = {
	{$ASCINI("config"),	NULL,	0,			OPTS$K_CONF},
	{$ASCINI("log"),	&log, sizeof(log.sts),		OPTS$K_STR},
	{$ASCINI("trace"),	&trace, sizeof(trace),		OPTS$K_OPT},
	{$ASCINI("port"),	&port, sizeof(port),		OPTS$K_PORT},

	{$ASCINI("maxstreams"),	&maxstreams, sizeof(maxstreams),OPTS$K_INT},
	{$ASCINI("idletmo"),	&idletmo, sizeof(idletmo),	OPTS$K_INT},

	{$ASCINI("dbuser"),	&dbuser, sizeof(dbuser.sts),	OPTS$K_STR},
	{$ASCINI("dbpass"),	&dbpass, sizeof(dbpass.sts),	OPTS$K_STR},
	{$ASCINI("dbaddr"),	&dbaddr, sizeof(dbaddr.sts),	OPTS$K_STR},
	{$ASCINI("dbport"),	&dbport, sizeof(dbport),	OPTS$K_PORT},
	{$ASCINI("dbname"),	&dbname, sizeof(dbname.sts),	OPTS$K_STR},
	{$ASCINI("dbthreads"),	&dbthreads, sizeof(dbthreads),	OPTS$K_INT},

	OPTS_NULL
};

static	int	icmp	(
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
		spool.sts[spool.len++] = __PATH_SEPARATOR;

	dbthreads	= $MAX(1, dbthreads);

	return	STS$K_SUCCESS;
}

/**
 * @brief regcid - Register a stream, is supposed to be called by broadcaster to declare itself
 *	as stream originator with the given CID.
 *
 * @param ctx	- session context
 * @param pdu	- PDU
 *
 * @return
 *	Condition code.
 *	STS$K_SUCCESS - authentication was successful
 */
int	regcid	(
		int		chan,
		STMQR_PDU *	pdu,
		unsigned	uid,
		STMQR_STM **	pstm,
		unsigned *	cid
		)
{
unsigned	status, _cid = 0, exist = 0;
ASC		auth = {0};
short	cidlen = 0;
ILE3	in_items [] = { {STMQR$ATTR_CID, sizeof(_cid), &_cid, &cidlen}, $ILENULL };
STMQR_STM *	_pstm;
STMQR_CID *	pcid;

	status = _stmqr$pdu2ile(pdu, in_items);

	if ( !cidlen || !cid )
		return	$LOG(STS$K_FATAL, "[#%d] No CID in request", chan);

	_cid = ntohl(_cid);

	if ( exist = (pcid = bsearch(&_cid, cids, firstfreecid, sizeof(STMQR_CID), icmp)) )
		_pstm = pcid->stm;
	else	{
		if ( firstfreecid >= maxstreams )
			return	$LOG(STS$K_ERROR, "[#%d] No free CID's slot.", chan);

		if ( ! (_pstm = calloc(sizeof(STMQR_STM), 1)) )
			return	$LOG(STS$K_FATAL, "[#%d] No free memory for UID=%d, CID=%d, errno = %d", chan, uid, _cid, errno);
		}

	if ( !(1 & __db_getstream (uid, _cid, &auth)) )
		return	$LOG(STS$K_FATAL, "[#%d] Cannot get stream information for UID=%d, CID=%d", chan, uid, _cid);

	$TRACE("[#%d] UID=%d, CID=%d, auth='%.*s'", chan, uid, _cid, $ASC(&auth));

	_pstm->auth = auth;


	if ( !exist )
		{
		/* Lock mutex, and set 'semaphore' to prevent access to the cids/streams tables */
		pthread_mutex_lock(&cidsmtx);
		cidssem = 1;

		*cid = cids[firstfreecid].cid = _cid;
		*pstm = cids[firstfreecid].stm = _pstm;

		firstfreecid++;

		qsort(cids, firstfreecid, sizeof(STMQR_CID), icmp);

		cidssem = 0;
		pthread_mutex_unlock(&cidsmtx);
		}

	/*
	 * Send SUCCESS
	 */
	{
	STMQR_PDU	ppdu = {0};

	ppdu.code = $LOG(STS$K_SUCCESS, "[#%d] UID=%d has been registered for CID=%d", chan, uid, _cid);

	if  ( !(1 & (status = _stmqr$send_pdu (chan, &ppdu))) )
		$LOG(status, "[#%d] Error sending PDU, errno = %d", chan, errno);
	}

	return	status;
}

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

	pstm->tilock	= 1;

	pstm->tilen	= $MIN(tilen, STMQR$ATTR_TILEN);
	memcpy(pstm->ti, ti, pstm->tilen);
	time(&pstm->since);

	pstm->tilock	= 0;

	$TRACE("[#%d] <-PutTI[0:%u]='%.*s', since = %d", chan, tilen, $MIN(32, tilen), ti, pstm->since);

	/*
	 * Send SUCCESS
	 */
	{
	STMQR_PDU	ppdu = {.code = SS$_NORMAL};

	if  ( !(1 & (status = _stmqr$send_pdu (chan, &ppdu))) )
		$LOG(status, "[#%d] Error sending PDU, errno = %d", chan, errno);
	}

	return	SS$_NORMAL;
}




/**
 * @brief initauth - Initialize security context and send credentials to remote site
 *	at connection established phase.
 *
 * @param ctx	- communication context
 * @param nonce	- No Once to be generated
 * @param nonlen- No Once's length
 *
 * @return
 *	Condition code.
 */
int	initauth(
		STMQR_CTX *	ctx,
		char	*	nonce,
		unsigned short	nonlen
		)
{
int	status;
ILE2	out_items [] = {
		{STMQR$ATTR_WELCOME, sizeof(welcome), welcome},
		{STMQR$ATTR_NONCE, nonlen, nonce},  $ILENULL};

STMQR_PDU	*ppdu;

	/*
	 * Generate a random 'no once' token
	 */
	RAND_pseudo_bytes(nonce, nonlen);

	/*
	 * Encapsulate attributes list into the PDU
	 */
	if ( !(1 & (status = _stmqr$ile2pdu(&ppdu, out_items))) )
		return	$LOG(status, "[#%d] Error during encapsulation, errno = %d", errno);

	if  ( !(1 & (status = _stmqr$send_pdu (ctx, ppdu))) )
		$LOG(status, "[#%d] Error sending PDU, errno = %d", errno);

	free(ppdu);

	return	status;
}


/**
 * @brief chkauth - Perform authentication checks of the remote user with has been received
 *	credentials.
 *
 * @param ctx	- communication context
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
ILE3	in_items [] = {
		{STMQR$ATTR_UID, sizeof(int), &_uid, &ulen},
		{STMQR$ATTR_DIGEST, sizeof(digest), digest, &diglen}, $ILENULL };

	status = _stmqr$pdu2ile(pdu, in_items);
	_uid = ntohl(_uid);

	if ( *uid == _uid )
		return	$LOG(STS$K_SUCCESS, "[#%d] UID=%d already has been authenticated.", chan, _uid);

	if ( !_uid || !diglen || !ulen || (diglen != SHA_DIGEST_LENGTH) )
		return	$LOG(STS$K_FATAL, "[#%d] Zero length-credential is detected", chan);

	if ( !(1 & __db_chkauth (_uid, nonce, nonlen, digest, diglen)) )
		return	$LOG(STS$K_FATAL, "[#%d] Invalid login information for UID=%d", chan, *uid);

	*uid = _uid;

	{
	STMQR_PDU	outpdu = {0};
	outpdu.code = status = $LOG(STS$K_SUCCESS, "[#%d] UID=%d is authenticated.", chan, _uid);

	if  ( !(1 & (status = _stmqr$send_pdu (chan, &outpdu))) )
		$LOG(status, "[#%d] Error sending PDU, errno = %d", chan, errno);
	}

	return	status;
}

int	tiget	(
		int		chan,
		STMQR_PDU *	pdu,
		STMQR_STM *	pstm
		)
{
unsigned status, sincelen = 0;
time_t	since = 0;
ILE3	in [] ={{STMQR$ATTR_SINCE, sizeof(since), &since, &sincelen}, $ILENULL };
ILE2	out []={{STMQR$ATTR_TINFO, pstm->tilen, pstm->ti},
		{STMQR$ATTR_SINCE, sizeof(pstm->since), &pstm->since}, $ILENULL };

	/* Extract attributes for processing request */
	status = _stmqr$pdu2ile(pdu, in);

	if ( since > pstm->since )
		{
		STMQR_PDU outpdu = {0};

		if  ( !(1 & (status = _stmqr$send_pdu (chan, &outpdu))) )
			$LOG(status, "[#%d] Error sending PDU, errno = %d", chan, errno);

		return	SS$_NORMAL;
		}



	$TRACE("[#%d] since = %d, TI[0:%u]='%.*s ...'", chan, since, out[0].len, $MIN(16, out[0].len), out[0].ptr);

	/*
	 * Encapsulate attributes list into the PDU
	 */
	{
	STMQR_PDU * outpdu;

	pstm->tilock	= 1;

	if ( !(1 & (status = _stmqr$ile2pdu(&outpdu, &out))) )
		$LOG(status, "[#%d] Error during encapsulation, errno = %d", chan, errno);
	else	{
		outpdu->code = SS$_NORMAL;

		if  ( !(1 & (status = _stmqr$send_pdu (chan, outpdu))) )
			$LOG(status, "[#%d] Error sending PDU, errno = %d", chan, errno);
		}

	pstm->tilock	= 0;
	free(outpdu);
	}

	return	status;
}


int	startcid	(
		int		chan,
		STMQR_PDU *	pdu,
		unsigned	uid,
		STMQR_STM **	pstm
		)
{
unsigned status, cid = 0;
short	cidlen = 0;
ILE3	in_items [] = { {STMQR$ATTR_CID, sizeof(cid), &cid, &cidlen}, $ILENULL };
STMQR_CID * pcid = NULL;

	/* Extract attributes for processing request */
	status = _stmqr$pdu2ile(pdu, in_items);
	cid = ntohl(cid);

	if ( !cidlen || !cid )
		return	$LOG(STS$K_FATAL, "[#%d] No CID in request", chan);

	$TRACE("[#%d] Start CID=%d, UID=%d", chan, cid, uid);

	pthread_mutex_lock (&cidsmtx);
	cidssem = 1;

	if ( pcid = bsearch(&cid, cids, firstfreecid, sizeof(STMQR_CID), icmp) )
		*pstm = pcid->stm;

	cidssem = 0;
	pthread_mutex_unlock (&cidsmtx);

	if ( !pcid )
		{
		STMQR_PDU	ppdu = {0};

		ppdu.code = $LOG(STS$K_FATAL, "[#%d] UID=%d request unknown CID=%d", chan, uid, cid);

		if  ( !(1 & (status = _stmqr$send_pdu (chan, &ppdu))) )
			$LOG(status, "[#%d] Error sending PDU, errno = %d", chan, errno);
		}
	else	{
		STMQR_PDU	ppdu = {.code = SS$_NORMAL};

		$TRACE("UID=%d, CID=%d, Auth='%.*s'", uid, cid, $ASC( &(*pstm)->auth) );

		if  ( !(1 & (status = _stmqr$send_pdu (chan, &ppdu))) )
			$LOG(status, "[#%d] Error sending PDU, errno = %d", chan, errno);
		}

	return	status;
}



void	processor	(int chan)
{
int	status, uid = 0, cid = 0, idle = 0, bcast = 0;
struct pollfd pfd = {chan, POLLIN, 0};
STMQR_PDU *	inpdu;
STMQR_STM *	pstm = NULL;
char	nonce[SHA_DIGEST_LENGTH];

	$TRACE("[#%d] Starting Processor ...", pfd.fd);

	status = initauth(pfd.fd, nonce, sizeof(nonce));
	$TRACE("[#%d] Sent initial attributes for authentication.", pfd.fd);

	while ( (!exit_flag) )
		{
		if( 0 >  (status = poll(&pfd, 1, tmo * 1000)) )
			{
			status = $LOG(STS$K_ERROR, "poll(%d) -> %d", pfd.fd, errno);
			break;
			}
		else if ( !pfd.revents )
			{
			/* Check Idle loops counter	*/
			if ( idletmo && (idle > idletmo) )
				{
				$LOG(STS$K_ERROR, "[#%d] Idle timeout has been reached, stop session.", pfd.fd);
				break;
				}

			continue;
			}
		else if( !(pfd.revents & POLLIN) )
			{
			status = $LOG(STS$K_ERROR, "pool(%d) -> .revents = %08x", pfd.fd, pfd.revents);
			break;
			}

		/* Reset Idle loops counter	*/
		idle = 0;

		/*
		 * Get PDU from network channel ...
		 */
		if ( !(1 & (status = _stmqr$read_pdu(pfd.fd, &inpdu))) )
			{
			status = $LOG(STS$K_ERROR, "[#%d] Error getting PDU from network buffer, status = %d, errno = %d",
				pfd.fd, status, errno);
			break;
			}

		/*
		 * State is Zero ?! Only Authentication request is allowed!
		 */
		if ( !uid && (inpdu->code != STMQR$REQ_AUTH) )
			{
			status = $LOG(STS$K_ERROR, "[#%d] Got PDU with unauthorized request code = %d", pfd.fd, inpdu->code);
			break;
			}

		/*
		 * Main request dispatcher
		 */
		switch (inpdu->code)
			{
			case	STMQR$REQ_AUTH:
				/*
				 * Perform authentication of the remote user and set 'state = OK'  in success state
				 */
				if ( !uid )
					{
					if ( 1 & (status = chkauth( pfd.fd, nonce, sizeof(nonce), inpdu, &uid)) )
						$LOG(STS$K_SUCCESS, "[#%d] Open session for UID=%d.", pfd.fd, uid);
					else	uid = 0;
					}
				else	$LOG(STS$K_WARN, "[#%d] Ignore ReAuthentication request for UID=%d.", pfd.fd, uid);

				break;

			/* Broadcaster related requests	*/
			case	STMQR$REQ_REGCID:
				/*
				 * Registering stream with ContentId by UID
				 */
				if ( !cid )
					{
					if ( 1 & (status = regcid(pfd.fd, inpdu, uid, &pstm, &cid)) )
						bcast = $LOG(STS$K_SUCCESS, "[#%d] Registered CID=%d by UID=%d.", pfd.fd, cid, uid);
					else	cid = 0;
					}
				else	$LOG(STS$K_WARN, "[#%d] Ignore ReRegistrationCID request for UID=%d.", pfd.fd, uid);

				break;

			case	STMQR$REQ_PUTI:
				if ( cid && pstm )
					status = tiput(pfd.fd, inpdu, pstm);
				break;


			/* Client related requests	*/
			case	STMQR$REQ_STARTCID:
				status = startcid(pfd.fd, inpdu, uid, &pstm);
				break;

			case	STMQR$REQ_GETI:
				if ( pstm )
					status = tiget(pfd.fd, inpdu, pstm);
				else	{
					STMQR_PDU	outpdu = {0};
					outpdu.code = status = $LOG(STS$K_ERROR, "[#%d] No steream has bound to UID=%d", chan, uid);

					if  ( !(1 & (status = _stmqr$send_pdu (chan, &outpdu))) )
						$LOG(status, "[#%d] Error sending PDU, errno = %d", chan, errno);
					}
				break;


			default:{
				STMQR_PDU	outpdu = {0};
				outpdu.code = status = $LOG(STS$K_ERROR, "[#%d] Got PDU with unrecognized .code = %d", chan, inpdu->code);

				if  ( !(1 & (status = _stmqr$send_pdu (chan, &outpdu))) )
					$LOG(status, "[#%d] Error sending PDU, errno = %d", chan, errno);
				}

				break;
			}
		}

	/*
	 * Shutdown context, return context into the free pool
	 */
	$LOG(STS$K_INFO, "[#%d] Close session. status = %d, exit_flag = %d", pfd.fd, status, exit_flag);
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

	$TRACE("Starting listener sd = %d ...", pfd.fd);

	while ( !exit_flag )
		{
		/*
		 * Wait for incoming connection requests ...
		 */
		if( 0 >  (status = poll(&pfd, 1, tmo * 1000)) )
			{
			$LOG(STS$K_ERROR, "poll() -> %d", errno);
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
			$LOG(STS$K_FATAL, "accept (%d) -> %d", pfd.fd, errno);

		/*
		 * Set socket mode to non-BLOCKED mode to performs a timeout handling
		 */
		if ( 0 > fcntl(sd, F_SETFL, O_NONBLOCK) )
			{
			$LOG(STS$K_ERROR, "fcntl(%d, O_NONBLOCK) -> %d", sd, errno);
			close(sd);

			continue;
			}

		if ( setsockopt(sd, SOL_SOCKET, SO_KEEPALIVE, &on, sizeof(on)) == -1 )
			$LOG(STS$K_ERROR, "setsockopt(%d, SO_KEEPALIVE) -> %d", sd, errno);

		status = 2 * STMQR$ATTR_TILEN;

		if ( setsockopt(sd, SOL_SOCKET, SO_RCVBUF, &status, sizeof(status)) == -1 )
			$LOG(STS$K_ERROR, "setsockopt(%d, SOL_SOCKET, SO_RCVBUF, %d) ->", sd, errno);

		if ( setsockopt(sd, SOL_SOCKET, SO_SNDBUF, &status, sizeof(status)) == -1 )
			$LOG(STS$K_ERROR, "setsockopt(%d, SOL_SOCKET, SO_SNDBUF, %d) ->", sd, errno);

		$TRACE ("New connection from %s:%d, sd = %d", inet_ntoa(rsock.sin_addr), ntohs(rsock.sin_port), sd);

		/*
		 * Start incomming connection listener ...
		 */
		if ( status = pthread_create(&ptid, 0, processor, sd))
			{
			$LOG(STS$K_FATAL, "pthread_create() -> %d", status);
			$LOG(STS$K_ERROR, "Cannot create processor thread for  %s:%d, sd = %d", inet_ntoa(rsock.sin_addr), ntohs(rsock.sin_port), sd);

			close(sd);
			}
		}
}


/*
 * Emulate client for debuging purpose
 */
void	simpleclient		(void)
{
int	status, i, chan = 0, uid = 135, cid = 716;
struct sockaddr_in	lsock;
STMQR_PDU *ppdu;
char	nonce [ 128 ], welcome [1024], ti[ STMQR$ATTR_TILEN ], pass [] = "kukkiwon";
short	tilen = 0, lenwel = 0, nonlen = 0;
ILE3	in_items [] = {
		{STMQR$ATTR_WELCOME, sizeof(welcome), welcome, &lenwel},
		{STMQR$ATTR_NONCE, sizeof(nonce), nonce, &nonlen},  $ILENULL};

time_t	since = 0;
pthread_t	tid = pthread_self ();

	/*
	 * Connect to remote server
	 */
	status = _stmqr$connect(&chan, &lsock, "127.0.0.1", STMQR$K_PORT);

	/*
	 * I. Authentication phase
	 *
	 * After of connection we expect a set of attributes from server as an initation of the authentication phase
	 * We expect:
	 *	Welcome message - its a just welcome message , no more
	 *	NoNonce - it's has been randomly generated sequence of octets
	 */
	status = _stmqr$read_pdu (chan, &ppdu);
	status = _stmqr$pdu2ile (ppdu, in_items);
	free(ppdu);

	//$TRACE("Welcome[0:%u] = '%.*s'", lenwel, lenwel, welcome);
	//$TRACE("NoOnce %u octets", nonlen);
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
	status = _stmqr$ile2pdu (&ppdu, out);

	ppdu->code = STMQR$REQ_AUTH;
	status = _stmqr$send_pdu (chan, ppdu);

	free(ppdu);

	/*
	 * Wait and read an answer , check Authentication condition status
	 */
	if ( !(1 & (status = _stmqr$read_pdu (chan, &ppdu))) )
		$LOG(STS$K_FATAL," Error reading answer, status = %d, errno = %d", status, errno);
	else	{
		$TRACE(" <-Answer: code = %08x", ppdu->code);
		free(ppdu);
		}
	}

	if ( !(1 & status) )
		return;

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

		$TRACE(" ->StartCID, CID=%d", cid);

		status = _stmqr$ile2pdu (&ppdu, out);
		ppdu->code = STMQR$REQ_STARTCID;
		status = _stmqr$send_pdu (chan, ppdu);

		free(ppdu);

		if ( !(1 & (status = _stmqr$read_pdu (chan, &ppdu))) )
			$LOG(STS$K_FATAL," Error reading answer, status = %d, errno = %d", status, errno);
		else	{
			$TRACE(" <-Answer: code = %08x", status = ppdu->code);
			free(ppdu);

			if ( 1 & status )
				break;

			for (status = 3; status = sleep(status); );
			}
		}


	/*
	 * Get Torrent Info in loop ...
	 */
	for ( i = 0 ;  !exit_flag; i++ )
		{
		ILE3	in [] ={ {STMQR$ATTR_TINFO, sizeof(ti), ti, &tilen},
				{STMQR$ATTR_SINCE, sizeof(since), &since, NULL},
				$ILENULL};

		ILE2	out []={ {STMQR$ATTR_SINCE, sizeof(since), &since}, $ILENULL};

		for (status = 3; status = sleep(status); );


		$TRACE(" ->GetTI, CID=%d", cid);

		tilen = 0;

		status = _stmqr$ile2pdu (&ppdu, out);
		ppdu->code = STMQR$REQ_GETI;
		status = _stmqr$send_pdu (chan, ppdu);

		free(ppdu);

		if ( 1 & (status = _stmqr$read_pdu (chan, &ppdu)) )
			{
			status = _stmqr$pdu2ile (ppdu, in);

			$TRACE("Answer: code = %08x, since = %d, ti [0:%u] = '%.*s'",
				ppdu->code, since, tilen , $MIN(tilen, 32), ti);
			free(ppdu);
			}
		}

	_stmqr$shut(chan);
}


/*
 * Emulate bcaster for debuging purpose
 */
int	_simplestreamer		(int chan)
{
int	status, i, cid = 716, uid = 316;
short	lenwel = 0, nonlen = 0;
STMQR_PDU *ppdu;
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
	status = _stmqr$read_pdu (chan, &ppdu);
	status = _stmqr$pdu2ile (ppdu, in_items);
	free(ppdu);

	//$TRACE("Welcome[0:%u] = '%.*s'", lenwel, lenwel, welcome);
	//$TRACE("NoOnce %u octets", nonlen);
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
	status = _stmqr$ile2pdu (&ppdu, out);

	ppdu->code = STMQR$REQ_AUTH;
	status = _stmqr$send_pdu (chan, ppdu);

	free(ppdu);

	/*
	 * Wait and read an answer , check Authentication condition status
	 */
	if ( !(1 & (status = _stmqr$read_pdu (chan, &ppdu))) )
		return	$LOG(STS$K_FATAL," Error reading answer, status = %d, errno = %d", status, errno);
	else	{
		$TRACE("<-Answer: code = %08x", ppdu->code);
		free(ppdu);
		}
	}



	{ /* Registering itself as a stream broadcaster	*/
	unsigned _cid = ntohl(cid);
	ILE2	out [] = { {STMQR$ATTR_CID, sizeof(_cid), &_cid}, $ILENULL};

	$TRACE("->RegCID, CID=%d", cid);

	status = _stmqr$ile2pdu (&ppdu, out);

	ppdu->code = STMQR$REQ_REGCID;
	status = _stmqr$send_pdu (chan, ppdu);

	free(ppdu);

	/*
	 * Wait and read an answer , check Authentication condition status
	 */
	if ( !(1 & (status = _stmqr$read_pdu (chan, &ppdu))) )
		return	$LOG(STS$K_FATAL," Error reading answer, status = %d, errno = %d", status, errno);
	else	{
		$TRACE(" <-Answer: code = %08x", ppdu->code);
		free(ppdu);
		}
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

		for (status = 3; status = sleep(status); );

		out[0].len = sprintf(ti, "#%d CID=%d, UID=%d", i, cid, uid);

		$TRACE(" ->PutTI, CID=%d, TI[0:%u] = '%.*s'", cid, out[0].len, out[0].len, ti);

		status = _stmqr$ile2pdu (&ppdu, out);
		ppdu->code = STMQR$REQ_PUTI;
		status = _stmqr$send_pdu (chan, ppdu);

		free(ppdu);

		if ( ! (1 & (status = _stmqr$read_pdu (chan, &ppdu))) )
			break;

		$TRACE(" <-Answer: code = %08x", ppdu->code);
		free(ppdu);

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

	while ( 1 )
		{
		/*
		 * Connect to remote server
		 */
		status = _stmqr$connect(&chan, &lsock, "127.0.0.1", STMQR$K_PORT);
		_simplestreamer(chan);
		status = _stmqr$shut(chan);
		}
}


int	main (int argc, char **argv)
{
int	status, i, lsd = 0;
struct sockaddr_in	lsock;
pthread_t ltid, ctid, stid;

	$LOG(STS$K_INFO, "Starting ... (built  at "__DATE__ " " __TIME__ " with CC " __VERSION__ ")");

	/*
	 * Process configuration options from stdin or from given file
	*/
	if ( !(1 & (status = __starlet$getparams(argc, argv, optstbl))) )
		return	status;

	if ( ! (1 & (status = chkparams ())) )
		return	status;

	if ( $ASCLEN(&log) )
		__starlet$setlogfile($ASCPTR(&log));

	/*
	 *  Initialize DB-connections pool
	 */
	if ( !(1 & (status = __db_init($ASCPTR(&dbuser), $ASCPTR(&dbpass), $ASCPTR(&dbaddr), dbport, $ASCPTR(&dbname), dbthreads))) )
		return	status;

	/*
	 * Allocate a memory for CID-stream pair area
	 */
#if	1
	if ( !(cids = calloc(sizeof(STMQR_CID), maxstreams)) )
		return	$LOG(STS$K_FATAL, "Cannot allocate %u bytes for index area for %d streams, errno = %d", sizeof(STMQR_CID) * maxstreams, maxstreams, errno);
	else	$TRACE("Allocated %u bytes for index area for %d streams", sizeof(STMQR_CID) * maxstreams, maxstreams);
#endif

	/* Initialize incomming connection listener	*/
	memset ( &lsock, 0, sizeof (struct sockaddr_in));

	lsock.sin_family = AF_INET;
	lsock.sin_addr.s_addr = INADDR_ANY;
	lsock.sin_port = htons(port);

	if ( !(1 & (status = _stmqr$init_svc(&lsd, &lsock))) )
		return	$LOG(STS$K_FATAL, "Error initialization.");

	/*
	 * Start incomming connection listener ...
	 */
	 if ( status = pthread_create(&ltid, 0, listener, &lsd))
		return	$LOG(STS$K_FATAL, "pthread_create() -> %d", status);

	 /*
	  * Start 'simple client' thread for debuging purpose ...
	  */
#if	0
	for (i = 0; i < 13; i++)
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
		 for (status =3; status = sleep(status); );
		 }

	 /*
	  * Wait for exiting threads ...
	  */
	 if ( status = pthread_join (ltid, NULL ))
		 $LOG(STS$K_ERROR, "pthread_join() -> %d", status);

	/*
	 *
	 */
	_stmqr$shut(lsd);
	__db_shut();

	return	1;
}


