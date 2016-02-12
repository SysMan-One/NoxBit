#define	__MODULE__	"STM-QINFO-SVC"

/*
*++
*
*  Environment: Unix, OpenVMS
*
*  Abstract: Streaming-System project
*
*  Description: This is a server side STM Query Info componentn of the Streaming System.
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

char welcome []  = "StarLet-TV Query Info processor %x0DECBAD1 by StarLet Team";

typedef struct	_runp	{ /* A global configuration vector */
	ASC		log,	/* Log file name				*/
			spool;	/* A directory root to keep accumulated files	*/

	unsigned	trace;	/* Produce extensible diagnostic output		*/
	unsigned short	port;	/* A TCP port number to listen on		*/
	} RUNP;

RUNP runp = {
		{0},		/* STDOUT is  the default device		*/
		{$ASCINI("/tmp/")},
		1,
		STMQR$K_PORT
};

OPTS	optstbl [] = {
	{$ASCINI("log"),	&runp.log, sizeof(runp.log.sts),	OPTS$K_STR},
	{$ASCINI("spool"),	&runp.spool, sizeof(runp.spool.sts),	OPTS$K_STR},
	{$ASCINI("trace"),	&runp.trace, sizeof(runp.trace),	OPTS$K_OPT},
	{$ASCINI("port"),	&runp.port, sizeof(runp.port),		OPTS$K_PORT},

	OPTS_NULL
};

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
	if ( runp.spool.sts[runp.spool.len - 1] != __PATH_SEPARATOR )
		runp.spool.sts[runp.spool.len++] = __PATH_SEPARATOR;

	return	STS$K_SUCCESS;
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
 *
 * @return
 *	Condition code.
 *	STS$K_SUCCESS - authentication was successful
 */
int	chkauth	(
		STMQR_CTX *	ctx,
		char	*	nonce,
		unsigned short	nonlen,
		STMQR_PDU *	pdu
		)
{
int	status;
char	user[32], digest[SHA_DIGEST_LENGTH], hash [SHA_DIGEST_LENGTH],
	pass [] = "MyC00lestPazzword";
short	ulen = 0, diglen = 0, plen = sizeof(pass) - 1;
SHA_CTX	sha;
ILE3	in_items [] = {
		{STMQR$ATTR_USER, sizeof(user), user, &ulen},
		{STMQR$ATTR_DIGEST, sizeof(digest), digest, &diglen}, $ILENULL };

	status = _stmqr$pdu2ile(pdu, in_items);

	if ( !diglen || !ulen || (diglen != SHA_DIGEST_LENGTH) )
		return	$LOG(STS$K_FATAL, "[#%d] Did not get credentials", ctx->chan);

	/*
	 * Calculate a local hash
	 */
	SHA1_Init(&sha);
	SHA1_Update (&sha, user, ulen);
	SHA1_Update (&sha, pass, plen);	/* Something like a password/hash from UAF */
	SHA1_Update (&sha, nonce, nonlen);
	SHA1_Final (hash, &sha);

	if ( memcmp(digest, hash, SHA_DIGEST_LENGTH) )
		$LOG(STS$K_FATAL, "[#%d] Invalid login information for user '%.*s'", ctx->chan, ulen, user);

	return	$LOG(STS$K_SUCCESS, "[#%d] User '%.*s' has been authenticated.", ctx->chan, ulen, user);
}


int	tiget	(
		STMQR_CTX *	ctx,
		STMQR_PDU *	pdu
		)
{
int	status, finp = 0;
char	cid[128], *ti = NULL;
short	cidlen = 0, sincelen = 0;
time_t	since;
ILE3	in_items [] = {
		{STMQR$ATTR_CID, sizeof(cid), cid, &cidlen},
		{STMQR$ATTR_SINCE, sizeof(since), &since, &sincelen}, $ILENULL };

DIR	*dir;
struct dirent *dent;
struct stat sb, sb2;
char tfspec[NAME_MAX], tfspec2[NAME_MAX];

STMQR_PDU	*ppdu;

	/* Extract attributes for processing request */
	status = _stmqr$pdu2ile(pdu, in_items);
	cidlen = strnlen(cid, sizeof(cid));

	sb2.st_mtime = 0;

	$TRACE("[#%d] cid[0:%u] = '%.*s', since=%d", ctx->chan, cidlen, cidlen, cid, since);

	/* Prepare for reading spool's directory */
	if ( !(dir = opendir ($ASCPTR(&runp.spool))) )
		return	status = $LOG(STS$K_ERROR, "opendir('%.*s') -> %d", $ASC(&runp.spool), errno);

	/* Walk over spool's files ... */
	while ( dent = readdir (dir) )
		{
		/* Pattern for selection <CID>*.torrent */
		if ( status = strncasecmp (dent->d_name, cid, cidlen) )
			continue;
		if ( !(status = __starlet$pattern_match (dent->d_name, "*.torrent") ))
			continue;

		sprintf(tfspec, "%.*s%s", $ASC(&runp.spool), dent->d_name);

		if ( stat(tfspec, &sb) )
			{
			$LOG(STS$K_ERROR, "stat('%s') -> %d", tfspec, errno);
			continue;
			}

		/* Skip zero length and oldest then <since>	*/
		if ( !sb.st_size || (since && (sb.st_mtime <= since)) )
			continue;

		/* Is the current file oldest then previous ?	*/
		if ( sb.st_mtime < sb2.st_mtime )
			continue;

		/* Store status block of the current file	*/
		sb2 = sb;
		strcpy(tfspec2, tfspec);
		}

	closedir(dir);


	/* Is the any torrent file has been found ? */
	if ( !sb2.st_mtime )
		{
		/* Encapsulate attributes list into the PDU */
		if ( !(1 & (status = _stmqr$ile2pdu(&ppdu, NULL))) )
			return	$LOG(status, "[#%d] Error during encapsulation, errno = %d", ctx->chan, errno);

		ppdu->code = STS$K_WARN;

		if  ( !(1 & (status = _stmqr$send_pdu (ctx, ppdu))) )
			$LOG(status, "[#%d] Error sending PDU, errno = %d", ctx->chan, errno);

		return	STS$K_SUCCESS;
		}

	/*
	 * Allocate a buffer for whole .torrent file as is,
	 * open .torrent file, read it into the buffer to be returned
	 * to remote requester.
	 */

	if ( !(ti =  malloc(sb2.st_size)) )
		status = $LOG(STS$K_ERROR, "'%s', %malloc(%u) -> %d", tfspec2, sb2.st_size, errno);
	else if ( 0 > (finp = open(tfspec2, O_RDONLY, 0)) )
		status = $LOG(STS$K_ERROR, "open('%s') -> %d", tfspec2, errno);
	else if ( sb2.st_size != (status = read(finp, ti, sb2.st_size)) )
		status = $LOG(STS$K_ERROR, "read('%s', %u) -> %d", tfspec2, sb2.st_size, errno);
	else	status = STS$K_SUCCESS;

	if ( (finp > 0) && close(finp) )
		$LOG(STS$K_ERROR, "close('%s') -> %d", tfspec2, errno);


	{
	ILE2	out_items [] = {
			{STMQR$ATTR_TINFO, 0, ti},
			{STMQR$ATTR_SINCE, sizeof(since), &since}, $ILENULL };


	/* Set correct length of the Torrent Info attribute */
	if ( 1 & status )
		{
		out_items[0].len = sb2.st_size;
		since = sb2.st_mtime;
		}

	$TRACE("[#%d] since = %d, TI[0:%u]='%.*s ...', ans->status = %08x", ctx->chan,
		since, sb2.st_size, $MIN(16, sb2.st_size), ti, status);

	/*
	 * Encapsulate attributes list into the PDU
	 */
	if ( !(1 & (status = _stmqr$ile2pdu(&ppdu, out_items))) )
		return	$LOG(status, "[#%d] Error during encapsulation, errno = %d", ctx->chan, errno);

	ppdu->code = status | STMQR$M_CODEMSB;

	if  ( !(1 & (status = _stmqr$send_pdu (ctx, ppdu))) )
		$LOG(status, "[#%d] Error sending PDU, errno = %d", ctx->chan, errno);
	}

	free(ti);

	return	status;
}


void	processor	(STMQR_CTX *ctx)
{
int	status, state = 0;
struct pollfd pfd = {ctx->chan, POLLIN, 0};
STMQR_PDU *pdu;
char	nonce[SHA_DIGEST_LENGTH];

	$TRACE("[#%d] Starting Processor for cctx = %08x, %s:%d ...",
		ctx->chan, ctx, inet_ntoa(ctx->sock.sin_addr), ntohs(ctx->sock.sin_port) );

	status = initauth(ctx, nonce, sizeof(nonce));
	$LOG(STS$K_INFO, "[#%d] Sent initial attributes for authentication.", ctx->chan);

	while ( (!exit_flag) )
		{
		if( 0 >  (status = poll(&pfd, 1, tmo * 1000)) )
			{
			status = $LOG(STS$K_ERROR, "poll(%d) -> %d", ctx->chan, errno);
			break;
			}
		else if ( !pfd.revents )
			continue;
		else if( !(pfd.revents & POLLIN) )
			{
			status = $LOG(STS$K_ERROR, "pool(%d) -> .revents = %08x", ctx->chan, pfd.revents);
			break;
			}

		/*
		 * Get PDU from network channel ...
		 */
		if ( !(1 & (status = _stmqr$read_pdu(ctx, &pdu))) )
			{
			status = $LOG(STS$K_ERROR, "[#%d] Error getting PDU from network buffer, status = %d, errno = %d",
				ctx->chan, status, errno);
			break;
			}

		/*
		 * State is Zero ?! Only Authentication request is allowed!
		 */
		if ( !state && (pdu->code != STMQR$REQ_AUTH) )
			{
			status = $LOG(STS$K_ERROR, "[#%d] Got PDU with unauthorized .code = %d", ctx->chan, pdu->code);
			break;
			}

		/*
		 * Main request dispatcher
		 */
		switch (pdu->code)
			{
			case	STMQR$REQ_AUTH:
				/*
				 * Perform authentication of the remote user and set 'state = OK'  in success state
				 */
				state = 1 & (status = chkauth( ctx, nonce, sizeof(nonce), pdu));
				if ( state )
					$LOG(STS$K_SUCCESS, "[#%d] Open session.", ctx->chan);
				break;

			case	STMQR$REQ_GETI:
				status = tiget(ctx, pdu);
				break;
			default:
				status = $LOG(STS$K_ERROR, "[#%d] Got PDU with unrecognized .code = %d", ctx->chan, pdu->code);
				break;
			}
		}

	/*
	 * Shutdown context, return context into the free pool
	 */
	$LOG(STS$K_INFO, "[#%d] Close session. status = %d, exit_flag = %d", ctx->chan, status, exit_flag);
	_stmqr$shut(ctx);
	$INSQTAIL(&free_ctx, ctx, &status);
}


/**
 * @brief listener - performs listening on main socket descriptor for incomming connection reqtests,
 *	accept, allocate new QR-context from pool, send signal to the 'request processor workers crew'.
 *
 * @param ctx	-	A network context of the main socket
 */

void	listener	(STMQR_CTX *ctx)
{
int	status, sd, count;
STMQR_CTX	*newctx;
struct pollfd pfd = {ctx->chan, POLLIN, 0};
struct sockaddr_in rsock;
pthread_t	ptid;


	$TRACE("Starting listener, ctx = %08x, on sd = %d ...", ctx, ctx->chan);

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
		if ( ( sd = accept(ctx->chan, (struct sockaddr*)&rsock, &status) ) == -1 )
			$LOG(STS$K_FATAL, "accept (%d) -> %d", ctx->chan, errno);

		/*
		 * Set socket mote to non-BLOCKED mode to performs a timeout handling
		 */
		if ( 0 > fcntl(sd, F_SETFL, O_NONBLOCK) )
			{
			$LOG(STS$K_ERROR, "fcntl(%d, O_NONBLOCK) -> %d", sd, errno);
			close(sd);

			continue;
			}

		if ( setsockopt(sd, SOL_SOCKET, SO_KEEPALIVE, &on, sizeof(on)) == -1 )
			$LOG(STS$K_ERROR, "setsockopt(%d, SO_KEEPALIVE) -> %d", sd, errno);

		/*
		 * Loooking for a free slot in the 'clients'
		 */
		if ( !(1 & $REMQHEAD(&free_ctx, &newctx, &count)) )
			{
			$LOG(STS$K_ERROR, "No free slot for remote client %s:%d, sd = %d",
				inet_ntoa(rsock.sin_addr), ntohs(rsock.sin_port), sd );

			close(sd);

			continue;
			}

		/*
		 * Initialize client context
		 */
		memset(newctx, 0, sizeof(STMQR_CTX));
		newctx->chan	= sd;
		newctx->sock	= rsock;

		$TRACE ("New connection from %s:%d, sd = %d, cctx = %08x", inet_ntoa(rsock.sin_addr), ntohs(rsock.sin_port), sd, newctx);

		/*
		 * Start incomming connection listener ...
		 */
		if ( status = pthread_create(&ptid, 0, processor, newctx))
			{
			$LOG(STS$K_FATAL, "pthread_create() -> %d", status);
			$LOG(STS$K_ERROR, "Cannot create processor thread for  %s:%d, sd = %d, cctx = %08x",
				inet_ntoa(rsock.sin_addr), ntohs(rsock.sin_port), sd, newctx);

			close(sd);
			$INSQTAIL(&free_ctx, newctx, &count);
			}
		}
}


/*
 * Emulate client for debuging purpose
 */
void	simpleclient		(void)
{
int	status, i;
struct sockaddr_in	lsock;
STMQR_CTX *ctx;
STMQR_PDU *ppdu;
char	nonce [ 128 ], welcome [1024],
	cid[2][32] = {"MatchTV", "1Channel"},
	ti[1024];
short	tilen = 0, lenwel = 0, nonlen = 0;
ILE3	in_items [] = {
		{STMQR$ATTR_WELCOME, sizeof(welcome), welcome, &lenwel},
		{STMQR$ATTR_NONCE, sizeof(nonce), nonce, &nonlen},  $ILENULL};

time_t	since[2] = {0, 0};

	/*
	 * Connect to remote server
	 */
	status = _stmqr$connect(&ctx, &lsock, "127.0.0.1", STMQR$K_PORT);

	/*
	 * I. Authentication phase
	 *
	 * After of connection we expect a set of attributes from server as an initation of the authentication phase
	 * We expect:
	 *	Welcome message - its a just welcome message , no more
	 *	NoNonce - it's has been randomly generated sequence of octets
	 */
	status = _stmqr$read_pdu (ctx, &ppdu);
	status = _stmqr$pdu2ile (ppdu, in_items);
	free(ppdu);

	//$TRACE("Welcome[0:%u] = '%.*s'", lenwel, lenwel, welcome);
	//$TRACE("NoOnce %u octets", nonlen);
	//$DUMPHEX(nonce, nonlen);

	{ /* I.1 Generate a SHA1 digest = f(user, nonce, password) */
	char	user [] = "Darth SysMan",
		pass [] = "MyC00lestPazzword",
		digest[SHA_DIGEST_LENGTH];

	SHA_CTX	sha;

	SHA1_Init(&sha);
	SHA1_Update (&sha, user, sizeof(user)-1);
	SHA1_Update (&sha, pass, sizeof(pass)-1);
	SHA1_Update (&sha, nonce, nonlen);
	SHA1_Final (digest, &sha);

	{
	ILE2	authreq_items [] = {
		{STMQR$ATTR_USER, sizeof(user) - 1, user},
		{STMQR$ATTR_DIGEST, sizeof(digest), digest}, $ILENULL };

	status = _stmqr$ile2pdu (&ppdu, authreq_items);
	}

	ppdu->code = STMQR$REQ_AUTH;
	status = _stmqr$send_pdu (ctx, ppdu);
	}

	/*
	 * So, at this point we expect that authentication is OK,
	 * in any other case communication problem is will be take place
	 */



	/*
	 * Get Torrent Info in loop ...
	 */
	for ( i = 0 ;  !exit_flag; i = !(i++) )
		{
		for (status = 3; status = sleep(status); );

		{
		ILE2	tireq_items [] = {
				{STMQR$ATTR_CID, strnlen(cid[i], sizeof(cid[0])), cid[i]},
				{STMQR$ATTR_SINCE, sizeof(since[0]), &since[i]},
				$ILENULL};

		ILE3	tians_items [] = {
				{STMQR$ATTR_TINFO, sizeof(ti), ti, &tilen},
				{STMQR$ATTR_SINCE, sizeof(since[0]), &since[i], NULL},
				$ILENULL};

		tilen = 0;

		$TRACE("Request: since = %d, cid [0:%u] = '%.*s'", since[i], sizeof(cid[0]) - 1, sizeof(cid[0]) - 1, cid[i]);
		status = _stmqr$ile2pdu (&ppdu, tireq_items);
		ppdu->code = STMQR$REQ_GETI;
		status = _stmqr$send_pdu (ctx, ppdu);

		if ( 1 & (status = _stmqr$read_pdu (ctx, &ppdu)) )
			{
			status = _stmqr$pdu2ile (ppdu, tians_items);
			free(ppdu);

			$TRACE("Answer: code = %08x, since = %d, ti [0:%u] = '%.*s'", ppdu->code, since[i], tilen , $MIN(tilen, 32), ti);
			}
		else if ( status != STS$K_WARN )
			break;
		}

		}

	_stmqr$shut(ctx);
}

int	main (int argc, char **argv)
{
int	status, i, count;
struct sockaddr_in	lsock;
void	*ctx;
pthread_t ltid, ctid;

	/*
	 * Process command line arguments
	*/
	if ( !(1 & (status = __starlet$getparams(argc, argv, optstbl))) )
		return	status;

	if ( ! (1 & (status = chkparams ())) )
		return	status;

	if ( $ASCLEN(&runp.log) )
		__starlet$setlogfile($ASCPTR(&runp.log));

	/*
	 * Initialize service's connection pools
	 */
	for (i = 0; i < MAXCLIENTS; i++)
		$INSQTAIL(&free_ctx, &clictx[i], &count);

	$LOG(STS$K_INFO, "Initialize %d contexts", MAXCLIENTS);

	/*
	 * Initialize service
	 */
	memset ( &lsock, 0, sizeof (struct sockaddr_in));

	lsock.sin_family = AF_INET;
	lsock.sin_addr.s_addr = INADDR_ANY;
	lsock.sin_port = htons(runp.port);

	if ( !(1 & (status = _stmqr$init_svc(&ctx, &lsock))) )
		return	$LOG(STS$K_FATAL, "Error initialization.");

	/*
	 * Start incomming connection listener ...
	 */
	 if ( status = pthread_create(&ltid, 0, listener, ctx))
		return	$LOG(STS$K_FATAL, "pthread_create() -> %d", status);

	 /*
	  * Start incomming connection listener ...
	  */
	  if ( status = pthread_create(&ctid, 0, simpleclient, 0))
		 return	$LOG(STS$K_FATAL, "pthread_create() -> %d", status);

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
	_stmqr$shut(ctx);

	return	0;
}


