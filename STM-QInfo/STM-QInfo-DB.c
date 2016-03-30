#define	__MODULE__	"STM-QINFO-DB"

/*
*++
*
*  Environment: Unix
*
*  Abstract: Streaming-System project
*
*  Description: a set of utility routines to perfroms queries to MySQL RDBMS.
*
*
*  Author: Ruslan R. Laishev
*
*  Environment: *ix-ish ...
*
*  Creation date: 15-MAR-2016
*
*  Modification history:
*
*--
*/

#include	<stdlib.h>
#include	<string.h>

#include	<stdio.h>
#include	<arpa/inet.h>
#include	<netinet/in.h>
#include	<sys/socket.h>
#include	<netdb.h>
#include	<errno.h>
#include	<fcntl.h>
#include	<pthread.h>
#include	<mysql.h>
#include	<time.h>

#define		__FAC__	"STMQRSVC"	/* FAC prefix			*/
#define		__TFAC__ "STMQRSVC: "	/* Special prefix for $TRACE	*/
#include	"StarLet.h"		/* Utilities stuff		*/

#include	"STM-QInfo.h"

#define	MAXDBTHREADS	32

extern int	exit_flag;

enum	{QR_CHKAUTH, QR_GETSTREAM};

ASC	stmts [] = {
	{$ASCINI("SELECT uai_chkauth(?, ?, ?)")},
	{$ASCINI("SELECT uai_getstream2(?, ?)")},	/*	{$ASCINI("CALL uai_getstream(?, ?, ?)")} */
};
#define	QR_ENDOFLIST sizeof(stmts)/sizeof(stmts[0])

typedef	struct _db_ctx
	{
	ENTRY	entry;			/**< Entry header		*/
	MYSQL *	mysql;			/** MySQL session context	*/

	MYSQL_STMT * stmt[QR_ENDOFLIST];/* An array of pointer to prepared SQL statments area */
}	DB_CTX;

int	dbctxs = 0;
DB_CTX	dbctx [MAXDBTHREADS];
QUEUE	free_dbctx = QUEUE_INITIALIZER,
	busy_dbctx = QUEUE_INITIALIZER;

pthread_cond_t	dbcond= PTHREAD_COND_INITIALIZER;
pthread_mutex_t	dbmtx = PTHREAD_MUTEX_INITIALIZER;

int	__db_getctx	(DB_CTX **dbctx)
{
int	status, count;
struct	timespec stime = {0, 0}, etime = {0, 0}, delta = {3, 0};

	/* Allocate DB context		*/
	if ( 1 & $REMQHEAD(&free_dbctx, dbctx, &count) )
		return	SS$_NORMAL;

	 $TRACE("Cannot allocate DB context, start waiting %d seconds ...", delta);

	 if ( status = clock_gettime(CLOCK_REALTIME, &stime) )
		$LOG(STS$K_ERROR, "clock_gettime -> %d", status);

	 __starlet$add_time (&stime, &delta, &etime);

	 pthread_mutex_lock(&dbmtx);

	 while ( !(1 & (status = $REMQHEAD(&free_dbctx, dbctx, &count))) )
		{
		status = pthread_cond_timedwait(&dbcond, &dbmtx, &etime);

		if ( (status) && (status != ETIMEDOUT) )
			status = $LOG( STS$K_ERROR, "pthread_cond_timedwait() -> %d, errno = %d", status, errno);
		else if ( status == ETIMEDOUT )
			{
			status = $LOG( STS$K_ERROR, "Cannot allocate a DB context in %d second!", delta);
			break;
			}
		}

	pthread_mutex_unlock(&dbmtx);

	return	status;
}

int	__db_retctx	(DB_CTX *dbctx)
{
int	status, count;

	assert( dbctx );

	/* Allocate DB context		*/
	status = $INSQHEAD(&free_dbctx, dbctx, &count);

	status = pthread_cond_signal (&dbcond);
	status = status ? $LOG(STS$K_ERROR, "pthread_cond_timedwait() -> %d, errno = %d", status, errno)
			: SS$_NORMAL;

	return	status;
}

/**
 * @brief db_init - Initialize a pool of DB-connections context pool
 * @param user	- DB user name
 * @param pass	- DB user's password
 * @param addr	- RDBMS host address
 * @param port	- RDBMS IP port number
 * @param dbname- A DB name
 * @param threads - a number of DB-connections to be open
 * @return
 */
int	__db_init	(
		char	*user,
		char	*pass,
		char	*addr,
		int	port,
		char	*dbname,
		int	threads
		)
{
int	status, on = 1, i, i2, opts = CLIENT_COMPRESS | CLIENT_SSL | CLIENT_REMEMBER_OPTIONS | CLIENT_MULTI_RESULTS ;

	$LOG(STS$K_INFO, "Client version: %s, thread safe = %d",
		mysql_get_client_info(), mysql_thread_safe ());


	/* Validate size of the DB-connections pool	*/
	threads = $RANGE(threads, 1, MAXDBTHREADS);

	if ( mysql_library_init(0, NULL, NULL) )
		return	$LOG(STS$K_ERROR, "Could not initialize MySQL library");

	/* Initialize DB-connection context		*/
	for (i = 0 ; i < threads; i++)
		{
		if ( !(dbctx[i].mysql = mysql_init(NULL)) )
			break;
		if ( !i )
			$LOG(STS$K_INFO, "Server version: %d", mysql_get_server_version(dbctx[i].mysql));

		mysql_options(dbctx[i].mysql, MYSQL_OPT_RECONNECT, &on);

		/* Open session to the MySQL		*/
		if ( !mysql_real_connect(dbctx[i].mysql, addr, user, pass, dbname, port, NULL, opts) )
			{
			$LOG(STS$K_ERROR, "#%u connect(): %s", i, mysql_error(dbctx[i].mysql));
			break;
			}

		/* Prepare statements			*/
		for (i2 = 0; i2 < QR_ENDOFLIST; i2++)
			{
			if ( !(dbctx[i].stmt[i2] = mysql_stmt_init(dbctx[i].mysql)) )
				return	$LOG(STS$K_ERROR, "#%d/%d stmt_init() : %s", i, i2, mysql_error(dbctx[i].mysql));

			if ( mysql_stmt_prepare(dbctx[i].stmt[i2], $ASCPTR(&stmts[i2]), $ASCLEN(&stmts[i2])) )
				return	$LOG(STS$K_ERROR, "#%d/%d stmt_prepare('%.*s') : %s", i, i2, $ASC(&stmts[i2]), mysql_error(dbctx[i].mysql));

			$TRACE("#%d/%d , dbctx:%08X, mysql:%08X, stmt = %08X, '%.*s'", i, i2, &dbctx[i], dbctx[i].mysql, dbctx[i].stmt[i2], $ASC(&stmts[i2]));
			}
		}

	$TRACE("%u DB-connections has been requested, %u is opened", threads, i);
	threads = i;

	/*
	 * Put has been initialized DB-contexts into the free pool
	 */
	for (i = 0 ; i < threads; i++)
		$INSQTAIL(&free_dbctx, &dbctx[i], &opts);

	if ( dbctxs = threads )
		status = $LOG(STS$K_SUCCESS, "%u DB-connection contexts has been initialized", threads);
	else	status = $LOG(STS$K_FATAL, "No DB-connection contexts has been initialized!!!");

	return	status;
}

/**
 * @brief __db_shut - performs DB-connection closing
 * @return
 */
int	__db_shut	(void)
{
int	i2;

	/* Close DB-connection	*/
	for ( ; dbctxs; dbctxs--)
		{
		for (i2 = 0; i2 < QR_ENDOFLIST; i2++)
			mysql_stmt_close(dbctx[dbctxs].stmt[i2]);


		mysql_close(dbctx[dbctxs].mysql);
		}

	mysql_library_end();

	return	SS$_NORMAL;
}


/**
 * @brief __db_chkauth - Authenticate a user by calling SP with uid, nonce, digest.
 * @param uid	- UID, longword unsigned
 * @param nonce	- NoOnce, character string
 * @param nonlen- NoOne lengths
 * @param digest- Digest, character string
 * @param diglen- Digest length
 * @return - condition code: SS$_NORMAL - on successful checking of the credentials
 */
int	__db_chkauth	(
		unsigned uid,
		char *	nonce,
		short	nonlen,
		char *	digest,
		short	diglen
			)
{
unsigned status = SS$_NORMAL, rc = SS$_ABORT;
DB_CTX *	dbctx;
MYSQL_BIND	in[3] = {0}, out = {0};
MYSQL_RES *	res;
MYSQL_STMT *	stmt;
char		snonce[128], sdigest[128];

	/*
	 * Convert NoOnce and Digest from internal binary representative into the hex string
	 */
	nonlen = $BIN2HEX(nonce, snonce, nonlen);
	diglen = $BIN2HEX(digest, sdigest, diglen);

	/* Declare input & output parameters ... */
	in[0].buffer_type =	MYSQL_TYPE_LONG;
	in[0].buffer =		&uid;
	in[0].is_unsigned	= 1;

	in[1].buffer_type =	MYSQL_TYPE_STRING;
	in[1].buffer =		snonce;
	in[1].buffer_length =	nonlen;

	in[2].buffer_type =	MYSQL_TYPE_STRING;
	in[2].buffer =		sdigest;
	in[2].buffer_length =	diglen;

	out.buffer_type =	MYSQL_TYPE_LONG;
	out.buffer =		&rc;

	/* Allocate DB context		*/
	if ( !(1 & __db_getctx(&dbctx)) )
		return	$LOG(STS$K_ERROR, "No free DB context");

	stmt = dbctx->stmt[QR_CHKAUTH];

	if ( !(stmt = mysql_stmt_init(dbctx->mysql)) )
		return	$LOG(STS$K_ERROR, "stmt_init() : %s", mysql_error(dbctx->mysql));

	if ( mysql_stmt_prepare(stmt, $ASCPTR(&stmts[QR_CHKAUTH]), $ASCLEN(&stmts[QR_CHKAUTH])) )
		return	$LOG(STS$K_ERROR, "stmt_prepare('%.*s') : %s", $ASC(&stmts[QR_CHKAUTH]), mysql_error(dbctx->mysql));

	/*
	 * Bind local variable to input argument of the SQL' routine
	 */
	if ( mysql_stmt_bind_param(stmt, &in) )
		status = $LOG(STS$K_ERROR, "bind_param(dbctx:%08X, stmt:%08X) : %s", dbctx, stmt, mysql_stmt_error (stmt));

	/*
	 * Execute preparsed SQL statement, check condition
	 */
	if ( mysql_stmt_execute(stmt) )
		status = $LOG(STS$K_ERROR, "execute(dbctx:%08X, stmt:%08X) : %s", dbctx, stmt, mysql_stmt_error (stmt));
	else if ( res = mysql_stmt_result_metadata(stmt) )
		{
		/*
		 * We got some result - performs a binding OUTput parameters
		 * to local variables and fetch it
		 */
		if ( mysql_stmt_bind_result(stmt, &out) )
			status = $LOG(STS$K_ERROR, "bind_result(dbctx:%08X, stmt:%08X) : %s", dbctx, stmt, mysql_stmt_error (stmt));
		else if ( mysql_stmt_fetch(stmt))
			status = $LOG(STS$K_ERROR, "fetch(dbctx:%08X, stmt:%08X) : %s", dbctx, stmt, mysql_stmt_error (stmt));

		mysql_free_result(res);
		}
	else	status = $LOG(STS$K_ERROR, "No data is returned for UID=%d, execute(dbctx:%08X, stmt:%08X)", uid, dbctx, stmt);

	mysql_stmt_close(stmt);

	/* Release DB context		*/
	if ( !(1 & __db_retctx(dbctx)) )
		$LOG(STS$K_FATAL, "dbctx:%08X : Cannot release!", dbctx);

	status	= (1 & status) ? rc : status;

	return	status;
}
/**
 * @brief __db_getstream - Rertrive an information for the stream with a given UID and CID;
 * @param uid	- UID string, longword unsigned
 * @param cid	- Content ID, longword unsigned
 * @param auth	- Authorization URL template, counted string
 * @return - condition code: SS$_NORMAL - on successful checking of the credentials
 */
int	__db_getstream	(
		unsigned	uid,
		unsigned	cid,
		ASC	*	auth
			)
{
unsigned status = SS$_NORMAL, count;
DB_CTX *	dbctx;
MYSQL_BIND	in[2] = {0}, out = {0};
MYSQL_RES *	res;
MYSQL_STMT *	stmt;
char	url [ 256 ];

	/* Declare input & output parameters ... */
	in[0].buffer_type =	in[1].buffer_type = MYSQL_TYPE_LONG;
	in[0].buffer = &uid;	in[1].buffer = &cid;
	in[0].is_unsigned =	in[1].is_unsigned = 1;
	in[0].buffer_length =	in[1].buffer_length = 0;

	out.buffer_type = MYSQL_TYPE_STRING;
	out.buffer_length = sizeof(url);
	out.buffer = url;
	out.length = &count;

	/* Allocate DB context		*/
	if ( !(1 & __db_getctx(&dbctx)) )
		return	$LOG(STS$K_ERROR, "No free DB context");

	stmt = dbctx->stmt[QR_GETSTREAM];

	if ( !(stmt = mysql_stmt_init(dbctx->mysql)) )
		return	$LOG(STS$K_ERROR, "stmt_init() : %s", mysql_error(dbctx->mysql));

	if ( mysql_stmt_prepare(stmt, $ASCPTR(&stmts[QR_GETSTREAM]), $ASCLEN(&stmts[QR_GETSTREAM])) )
		return	$LOG(STS$K_ERROR, "stmt_prepare('%.*s') : %s", $ASC(&stmts[QR_GETSTREAM]), mysql_error(dbctx->mysql));

	//$TRACE("dbctx:%08X, mysql:%08X, stmt:%08X, UID = %d, CID = %d", dbctx, dbctx->mysql, stmt, uid, cid);

	/*
	 * Bind local variable to input argument of the SQL' routine
	 */
	if ( mysql_stmt_bind_param(stmt, &in) )
		status = $LOG(STS$K_ERROR, "dbctx:%08X : %s", dbctx, mysql_stmt_error (stmt));

	/*
	 * Execute preparsed SQL statement, check condition
	 */
	if ( mysql_stmt_execute(stmt) )
		status = $LOG(STS$K_ERROR, "execute(dbctx:%08X, stmt:%08X) : %s", dbctx, stmt, mysql_stmt_error (stmt));
	else if ( res = mysql_stmt_result_metadata(stmt) )
		{
		/*
		 * We got some result - performs a binding OUTput parameters
		 * to local variables and fetch it
		 */
		if ( mysql_stmt_bind_result(stmt, &out) )
			status = $LOG(STS$K_ERROR, "bind_result(dbctx:%08X, stmt:%08X) : %s", dbctx, stmt, mysql_stmt_error (stmt));

		if ( mysql_stmt_fetch(stmt) )
			status = $LOG(STS$K_ERROR, "fetch(dbctx:%08X, stmt:%08X) : %s", dbctx, stmt, mysql_stmt_error (stmt));
		else	{
			status = SS$_NORMAL;
			$ASCLEN(auth) = (unsigned char) count;
			memcpy($ASCPTR(auth), url, count);
			}

		mysql_free_result(res);
		}
	else	status = $LOG(STS$K_ERROR, "No data is returned for UID=%d, execute(dbctx:%08X, stmt:%08X)", uid, dbctx, stmt);

	if ( mysql_stmt_close(stmt) )
		$LOG(STS$K_ERROR, "stmt_reset(dbctx:%08X, stmt:%08X) : %s", dbctx, stmt, mysql_stmt_error (stmt));


	/* Release DB context		*/
	if ( !(1 & __db_retctx(dbctx)) )
		return	$LOG(STS$K_FATAL, "dbctx:%08X : Cannot release!", dbctx);

	return	status;
}
