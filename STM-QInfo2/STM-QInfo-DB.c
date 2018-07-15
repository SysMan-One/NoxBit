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
*  Author: Ruslan R. Laishev
*
*  Environment: *ix-ish ...
*
*  Creation date: 15-MAR-2016
*
*  Modification history:
*
*	26-JUL-2016	RRL	Set exit_flag in case of SQL execution error.
*	 6-SEP-2016	RRL	Fixed SIGSEGV in the __db_shut	().
*	15-NOV-2016	RRL	Removed unused diagnostic.
*	 7-DEC-2016	RRL	Resolved a problem with using SP.
*	13-DEC-2016	RRL	Recoded __db_getstream3 ()
*	11-JAN-2017	RRL	Fixed a bug with the logic in waiting a free context in the __db_getctx () caused a module scope 'dbmtx'
*	15-JUL-2018	RRL	Cosmetic changes to reduce compilation warnings.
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
#include	"my_dbug.h"

#include	<time.h>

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

#define	MAXDBTHREADS	32

extern int	exit_flag;

enum	{/* QR_CHKAUTH, QR_GETSTREAM,*/ QR_SIGNREQ, QR_ACCTNG, QR_GETSTREAM3, QR_CHKAUTH2};

#define	PREPARED_SQL_STATEMENT	1
//#undef	PREPARED_SQL_STATEMENT


ASC	stmts [] = {
//	{$ASCINI("SELECT uai_chkauth(?, ?, ?)")},
//	{$ASCINI("SELECT uai_getstream2(?, ?)")},
	{$ASCINI("SELECT uai_signreq(?, ?)")},
	{$ASCINI("SELECT uai_acctng(?, ?, ?, ?)")},	/* rc = (uid, cid, sid, <type>);
							 type = 1: Start, 2: Stop;		*/
	{$ASCINI("CALL uai_getstream3(?, ?, ?, ?)")},
	{$ASCINI("CALL uai_chkauth2(?, ?, ?, ?, ?)")},
};
#define	QR_ENDOFLIST ($ARRSZ(stmts))

/*
 * DataBase session context structure
 */
typedef	struct _db_ctx
	{
	ENTRY	entry;			/**< Entry header		*/

	MYSQL *	mysql;			/** MySQL session context	*/

	MYSQL_STMT * stmt[QR_ENDOFLIST];/* An array of pointer to prepared SQL statments area */
}	DB_CTX;

int	dbctx_num = 0;			/* A number of has been initialized DB contexts		*/
DB_CTX	dbctx_arr [MAXDBTHREADS];
QUEUE	dbctx_list = QUEUE_INITIALIZER;

pthread_cond_t	dbcond= PTHREAD_COND_INITIALIZER;

/**
 * @brief __db_getctx - Allocate a DB context from the has been initialized pool.
 *
 * @param dbctx	- An address of has been allocated DB, by reference
 *
 * @return	- A condition code, see STS$K_* constants;
 */
int	__db_getctx	(DB_CTX **dbctx)
{
int	status, count;
struct	timespec stime = {0, 0}, etime = {0, 0}, delta = {5, 0};
pthread_mutex_t	dbmtx = PTHREAD_MUTEX_INITIALIZER;

	/* Allocate DB context		*/
	if ( 1 & $REMQHEAD(&dbctx_list, dbctx, &count) )
		return	SS$_NORMAL;

	 if ( status = clock_gettime(CLOCK_REALTIME, &stime) )
		return	$LOG(STS$K_ERROR, "clock_gettime -> %d", status);

	 __starlet$add_time (&stime, &delta, &etime);

	if ( status = pthread_mutex_lock(&dbmtx) )
		 return	$LOG( STS$K_ERROR, "pthread_mutex_lock() -> %d, errno = %d", status, errno);

	 while ( !(1 & (status = $REMQHEAD(&dbctx_list, dbctx, &count))) )
		{
		status = pthread_cond_timedwait(&dbcond, &dbmtx, &etime);

		if ( status && (status != ETIMEDOUT) )
			status = $LOG( STS$K_ERROR, "pthread_cond_timedwait() -> %d, errno = %d", status, errno);
		else if ( status == ETIMEDOUT )
			{
			status = $LOG( STS$K_ERROR, "Cannot allocate a DB context in %d second!", delta);
			break;
			}
		}

	if ( count = pthread_mutex_unlock(&dbmtx) )
		$LOG( STS$K_ERROR, "pthread_mutex_unlock() -> %d, errno = %d", count, errno);

	return	status;
}

/**
 * @brief __db_retctx	- Release has been allocated DB context and put it into the pool.
 *
 *
 * @param dbctx	- An address of DB context to be returned to pool
 *
 * @return	- A condition code, sees STS$K_* constants;
 */
int	__db_retctx	(DB_CTX * dbctx)
{
int	status, count;

	assert(dbctx);

	/* Release DB context		*/
	status = $INSQHEAD(&dbctx_list, dbctx, &count);

	status = pthread_cond_signal (&dbcond);
	status = status ? $LOG(STS$K_ERROR, "pthread_cond_timedwait() -> %d, errno = %d", status, errno)
			: SS$_NORMAL;

	return	status;
}

/**
 * @brief db_init - Initialize a pool of DB-connections context pool
 *
 * @param user	- DB user name
 * @param pass	- DB user's password
 * @param addr	- RDBMS host address
 * @param port	- RDBMS IP port number
 * @param dbname- A DB name
 * @param threads - a number of DB-connections to be open
 *
 * @return
 */

int	__db_init	(
		char	*user,
		char	*pass,
		char	*addr,
	unsigned	 port,
		char	*dbname,
	unsigned	threads
			)
{
unsigned status, on = 1, i, i2, opts = 0;// CLIENT_COMPRESS | CLIENT_SSL;

	$LOG(STS$K_INFO, "Client version: %s, thread safe = %d", mysql_get_client_info(), mysql_thread_safe ());

	/* Validate size of the DB-connections pool	*/
	threads = $RANGE(threads, 1, MAXDBTHREADS);

	if ( mysql_library_init(0, NULL, NULL) )
		return	$LOG(STS$K_ERROR, "Could not initialize MySQL library");

	/* Initialize DB-connection context		*/
	for (i = 0 ; i < threads; i++)
		{
		if ( !(dbctx_arr[i].mysql = mysql_init(NULL)) )
			break;
		if ( !i )
			$LOG(STS$K_INFO, "Server version: %d", mysql_get_server_version(dbctx_arr[i].mysql));

		mysql_options(dbctx_arr[i].mysql, MYSQL_OPT_RECONNECT, &on);

		/* Open session to the MySQL		*/
		if ( !mysql_real_connect(dbctx_arr[i].mysql, addr, user, pass, dbname, port, NULL, opts) )
			{
			$LOG(STS$K_ERROR, "#%u connect(): %s", i, mysql_error(dbctx_arr[i].mysql));
			break;
			}

		/* Prepare statements			*/
		for (i2 = 0; i2 < QR_ENDOFLIST; i2++)
			{
			if ( !(dbctx_arr[i].stmt[i2] = mysql_stmt_init(dbctx_arr[i].mysql)) )
				return	$LOG(STS$K_ERROR, "#%d/%d stmt_init() : %s", i, i2, mysql_error(dbctx_arr[i].mysql));

			if ( mysql_stmt_prepare(dbctx_arr[i].stmt[i2], $ASCPTR(&stmts[i2]), $ASCLEN(&stmts[i2])) )
				return	$LOG(STS$K_ERROR, "#%d/%d stmt_prepare('%.*s') : %s", i, i2, $ASC(&stmts[i2]), mysql_error(dbctx_arr[i].mysql));

			$TRACE("#%d/%d , dbctx:%08X, mysql:%08X, stmt = %08X, '%.*s'", i, i2, &dbctx_arr[i], dbctx_arr[i].mysql, dbctx_arr[i].stmt[i2], $ASC(&stmts[i2]));
			}
		}

	$TRACE("%u DB-connections has been requested, %u is opened", threads, i);
	threads = i;

	/*
	 * Put has been initialized DB-contexts into the free pool
	 */
	for (i = 0 ; i < threads; i++)
		$INSQTAIL(&dbctx_list, &dbctx_arr[i], &opts);

	if ( dbctx_num = threads )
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
unsigned 	i, i2;

	/* Close DB-connection	*/
	for ( i = 0; i < dbctx_num; i++)
		{
		for (i2 = 0; i2 < QR_ENDOFLIST; i2++)
			{
//			$TRACE("#%d/%d , dbctx:%08X, mysql:%08X, stmt = %08X, '%.*s'", i, i2, &dbctx_arr[i],
//					dbctx_arr[i].mysql, dbctx_arr[i].stmt[i2], $ASC(&stmts[i2]));

			mysql_stmt_close(dbctx_arr[i].stmt[i2]);
			}


		mysql_close(dbctx_arr[i].mysql);
		}

	mysql_library_end();

	return	SS$_NORMAL;
}

#if	0
/**
 * @brief __db_chkauth - Authenticate a user by calling SP with uid, nonce, digest.
 *
 * @param uid	- UID, longword unsigned
 * @param nonce	- NoOnce, character string
 * @param nonlen- NoOne lengths
 * @param digest- Digest, character string
 * @param diglen- Digest length
 *
 * @return - condition code: SS$_NORMAL - on successful checking of the credentials
 */
int	__db_chkauth	(
		unsigned uid,
		char *	nonce,
	unsigned short	nonlen,
		char *	digest,
	unsigned short	diglen
			)
{
unsigned status = SS$_NORMAL, rc = SS$_ABORT;
DB_CTX *	dbctx;
MYSQL_BIND	in[3], out;
MYSQL_RES *	res;
MYSQL_STMT *	stmt;
char		snonce[128], sdigest[128];

	/*
	 * Convert NoOnce and Digest from internal binary representative into the hex string
	 */
	nonlen = $BIN2HEX(nonce, snonce, nonlen);
	diglen = $BIN2HEX(digest, sdigest, diglen);

	/* Declare input & output parameters ... */
	memset(&in, 0, sizeof(in));
	memset(&out, 0, sizeof(out));

	in[0].buffer_type =	MYSQL_TYPE_LONG;
	in[0].buffer =		&uid;
	in[0].is_unsigned	= 1;

	in[1].buffer_type =	MYSQL_TYPE_VARCHAR;
	in[1].buffer =		snonce;
	in[1].buffer_length =	nonlen;

	in[2].buffer_type =	MYSQL_TYPE_VARCHAR;
	in[2].buffer	=	sdigest;
	in[2].buffer_length =	diglen;

	out.buffer_type =	MYSQL_TYPE_LONG;
	out.buffer =		&rc;

	/* Allocate DB context		*/
	if ( !(1 & __db_getctx(&dbctx)) )
		return	$LOG(STS$K_ERROR, "No free DB context!");

#if	PREPARED_SQL_STATEMENT
	stmt = dbctx->stmt[QR_CHKAUTH];
#else
	if ( !(stmt = mysql_stmt_init(dbctx->mysql)) )
		return	$LOG(STS$K_ERROR, "stmt_init() : %s", mysql_error(dbctx->mysql));

	if ( mysql_stmt_prepare(stmt, $ASCPTR(&stmts[QR_CHKAUTH]), $ASCLEN(&stmts[QR_CHKAUTH])) )
		return	$LOG(STS$K_ERROR, "stmt_prepare('%.*s') : %s", $ASC(&stmts[QR_CHKAUTH]), mysql_error(dbctx->mysql));
#endif

	/*
	 * Bind local variable to input argument of the SQL' routine
	 */
	if ( mysql_stmt_bind_param(stmt, in) )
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

		assert(dbctx);
		mysql_free_result(res);
		assert(dbctx);

		}
	else	status = $LOG(STS$K_ERROR, "No data is returned for UID=%d, execute(dbctx:%08X, stmt:%08X)", uid, dbctx, stmt);


#if	PREPARED_SQL_STATEMENT
	if ( mysql_stmt_reset(stmt) )
#else
	if ( mysql_stmt_close(stmt) )
#endif
		exit_flag = $LOG(STS$K_FATAL, "stmt_reset/close(dbctx:%08X, stmt:%08X) : %s", dbctx, stmt, mysql_stmt_error (stmt));

	/* Release DB context		*/
	if ( !(1 & __db_retctx(dbctx)) )
		$LOG(STS$K_FATAL, "dbctx:%08X : Cannot release!", dbctx);

	status	= (1 & status) ? rc : status;

	return	status;
}


#endif

#if	0

/**
 * @brief __db_getstream - Retreive an information for the stream with a given UID and CID;
 *
 * @param uid	- UID string, longword unsigned
 * @param cid	- Content ID, longword unsigned
 * @param auth	- Authorization URL template, counted string
 *
 * @return - condition code: SS$_NORMAL - on successful checking of the credentials
 */
int	__db_getstream	(
		unsigned	uid,
		unsigned	cid,
		ASC	*	auth
			)
{
unsigned status = SS$_NORMAL, count = 0, is_null = 0, is_error = 0;
DB_CTX *	dbctx;
MYSQL_BIND	in[2], out;
MYSQL_RES *	res;
MYSQL_STMT *	stmt;
char url [ 512 ];

	/* Declare input & output parameters ... */
	memset(&in, 0, sizeof(in));
	memset(&out, 0, sizeof(out));

	in[0].buffer_type =	in[1].buffer_type = MYSQL_TYPE_LONG;
	in[0].buffer = &uid;	in[1].buffer = &cid;
	in[0].is_unsigned =	in[1].is_unsigned = 1;

	out.buffer_type = MYSQL_TYPE_STRING;
	out.buffer_length = sizeof(url);
	out.buffer = url;
	out.length = &count;

	out.is_null= &is_null;
	out.error = &is_error;

	/* Allocate DB context		*/
	if ( !(1 & __db_getctx(&dbctx)) )
		return	$LOG(STS$K_ERROR, "No free DB context!");

#if	PREPARED_SQL_STATEMENT
	stmt = dbctx->stmt[QR_GETSTREAM];
#else
	if ( !(stmt = mysql_stmt_init(dbctx->mysql)) )
		return	$LOG(STS$K_ERROR, "stmt_init() : %s", mysql_error(dbctx->mysql));

	if ( mysql_stmt_prepare(stmt, $ASCPTR(&stmts[QR_GETSTREAM]), $ASCLEN(&stmts[QR_GETSTREAM])) )
		return	$LOG(STS$K_ERROR, "stmt_prepare('%.*s') : %s", $ASC(&stmts[QR_GETSTREAM]), mysql_error(dbctx->mysql));
#endif
	//$TRACE("dbctx:%08X, mysql:%08X, stmt:%08X, UID = %d, CID = %d", dbctx, dbctx->mysql, stmt, uid, cid);

	/*
	 * Bind local variable to input argument of the SQL' routine
	 */
	if ( mysql_stmt_bind_param(stmt, in) )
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
			memcpy($ASCPTR(auth), url, $ASCLEN(auth) = (unsigned char) count );
			}

		mysql_free_result(res);
		}
	else	status = $LOG(STS$K_ERROR, "No data is returned for UID=%d, execute(dbctx:%08X, stmt:%08X)", uid, dbctx, stmt);

#if	PREPARED_SQL_STATEMENT
	if ( mysql_stmt_reset(stmt) )
#else
	if ( mysql_stmt_close(stmt) )
#endif
		exit_flag = $LOG(STS$K_FATAL, "stmt_reset/close(dbctx:%08X, stmt:%08X) : %s", dbctx, stmt, mysql_stmt_error (stmt));

	/* Release DB context		*/
	if ( !(1 & __db_retctx(dbctx)) )
		return	$LOG(STS$K_FATAL, "dbctx:%08X : Cannot release!", dbctx);

	return	status;
}

#endif


/**
 * @brief __db_getstream - Retrieve an information for the stream with a given UID and CID;
 *
 * @param uid	- UID string, longword unsigned
 * @param cid	- Content ID, longword unsigned
 * @param auth	- Authorization URL template, counted string
 *
 * @return - condition code: SS$_NORMAL - on successful checking of the credentials
 */
int	__db_getstream3	(
		unsigned	uid,
		unsigned	cid,
		ASC	*	auth
			)
{
unsigned long  status = SS$_NORMAL, argc = 0, p_status = SS$_CANCEL, authlen = 0, is_error = 0, is_null = 0;
DB_CTX *	dbctx;
MYSQL_BIND	argv[4];
MYSQL_RES *	res;
MYSQL_STMT *	stmt;
char p_auth [ ASC$K_SZ ];

	/* Declare input & output parameters ... */
	memset(&argv, 0, sizeof(argv));

	argv[argc = 0].buffer_type =	MYSQL_TYPE_LONG;
	argv[argc].buffer =		&p_status;

	/* Using the MYSQL_TYPE_VARCHAR generate an error like Unsupported type */
	argv[++argc].buffer_type =	MYSQL_TYPE_STRING;
	argv[argc].buffer	=	&p_auth;
	argv[argc].buffer_length =	sizeof(p_auth);
	argv[argc].length	=	&authlen;
	argv[argc].error = &is_error;
	argv[argc].is_null = &is_null;

	argv[++argc].buffer_type =	MYSQL_TYPE_LONG;
	argv[argc].buffer =		&uid;
	argv[argc].is_unsigned =	1;

	argv[++argc].buffer_type =	MYSQL_TYPE_LONG;
	argv[argc].buffer =		&cid;
	argv[argc].is_unsigned =	1;

	/* Allocate DB context		*/
	if ( !(1 & __db_getctx(&dbctx)) )
		return	$LOG(STS$K_ERROR, "No free DB context!");

#if	PREPARED_SQL_STATEMENT
	stmt = dbctx->stmt[QR_GETSTREAM3];
#else
	if ( !(stmt = mysql_stmt_init(dbctx->mysql)) )
		return	$LOG(STS$K_ERROR, "stmt_init() : %s", mysql_error(dbctx->mysql));

	if ( mysql_stmt_prepare(stmt, $ASCPTR(&stmts[QR_GETSTREAM3]), $ASCLEN(&stmts[QR_GETSTREAM3])) )
		return	$LOG(STS$K_ERROR, "stmt_prepare('%.*s') : %s", $ASC(&stmts[QR_GETSTREAM3]), mysql_error(dbctx->mysql));
#endif
	//$TRACE("dbctx:%08X, mysql:%08X, stmt:%08X ('%.*s'), UID = %d, CID = %d", dbctx, dbctx->mysql, stmt, $ASC(&stmts[QR_GETSTREAM3]), uid, cid);

	/*
	 * Bind local variable to input argument of the SQL' routine
	 */
	if ( mysql_stmt_bind_param(stmt, argv) )
		status = $LOG(STS$K_ERROR, "dbctx:%08X : %s", dbctx, mysql_stmt_error (stmt));

	/*
	 * Execute preparsed SQL statement, check condition
	 */
	if ( mysql_stmt_execute(stmt) )
		status = $LOG(STS$K_ERROR, "execute(dbctx:%08X, stmt:%08X) : %s", dbctx, stmt, mysql_stmt_error (stmt));

	do	{
		if ( !dbctx->mysql->server_status & SERVER_PS_OUT_PARAMS )
			{
			status = $LOG(STS$K_WARN, "No data is returned for UID=%d, CID=%d, execute(dbctx:%08X, stmt:%08X)", uid, cid, dbctx, stmt);
			continue;
			}

		if ( ! (res = mysql_stmt_result_metadata(stmt)) )
			break;

		/*
		 * We got some result - performs a binding OUTput parameters
		 * to local variables and fetch it
		 */
		if ( mysql_stmt_bind_result(stmt, argv) )
			status = $LOG(STS$K_ERROR, "bind_result(dbctx:%08X, stmt:%08X) : %s", dbctx, stmt, mysql_stmt_error (stmt));

		while ( !(status = mysql_stmt_fetch(stmt)) );

		if ( 0 > status )
			$LOG(STS$K_ERROR, "fetch(dbctx:%08X, stmt:%08X) : %s", dbctx, stmt, mysql_stmt_error (stmt));

		mysql_free_result(res);

		/* more results? -1 = no, >0 = error, 0 = yes (keep looking) */
		if ( 0 < (status = mysql_stmt_next_result(stmt)) )
			status = $LOG(STS$K_ERROR, "MySQL Statement errno %d : %s", mysql_stmt_errno(stmt), mysql_stmt_error(stmt));

		} while ( !status );

#if	PREPARED_SQL_STATEMENT
	if ( mysql_stmt_reset(stmt) )
#else
	if ( mysql_stmt_close(stmt) )
#endif
		exit_flag = $LOG(STS$K_FATAL, "stmt_reset/close(dbctx:%08X, stmt:%08X) : %s", dbctx, stmt, mysql_stmt_error (stmt));

	/* Release DB context		*/
	if ( !(1 & __db_retctx(dbctx)) )
		exit_flag = $LOG(STS$K_FATAL, "dbctx:%08X : Cannot release!", dbctx);

	if ( 1 & p_status)
		memcpy($ASCPTR(auth), p_auth, $ASCLEN(auth)  = $MIN(authlen, ASC$K_SZ));

	return	p_status;
}

/**
 * @brief __db_signreq - Calling SP to performs a "signing" the given data buffer with a 'key' of the specified UID.
 *
 * @param uid	- UID
 * @param buf	- buffer with data to be signed
 * @param buflen- the length of the data in the buffer
 * @param out	- buffer to accept 'sign'
 * @param outlen- a size of the 'out' buffer at input , return actual data in the 'out'
 *
 * @return	- condition code
 */
int	__db_signreq	(
		unsigned	uid,
		void	*	inbuf,
		unsigned short	inlen,
		void	*	outbuf,
		unsigned short *outlen
			)
{
unsigned long status = SS$_NORMAL, count = 0, is_null = 0, is_error = 0;
DB_CTX *	dbctx = NULL;
MYSQL_BIND	in[2], out;
MYSQL_RES *	res;
MYSQL_STMT *	stmt;

	/* Declare input & output parameters ... */
	memset(&in, 0, sizeof(in));
	memset(&out, 0, sizeof(out));


	in[0].buffer_type =	MYSQL_TYPE_LONG;
	in[0].buffer = &uid;
	in[0].is_unsigned = 1;

	in[1].buffer_type =	MYSQL_TYPE_VARCHAR;
	in[1].buffer = inbuf;
	in[1].buffer_length = inlen;

	out.buffer_type =	MYSQL_TYPE_STRING;
	out.buffer_length = *outlen;
	out.buffer	= outbuf;
	out.length	= &count;

	out.is_null= &is_null;
	out.error = &is_error;

	/* Allocate DB context		*/
	if ( !(1 & __db_getctx(&dbctx)) )
		return	$LOG(STS$K_ERROR, "No free DB context!");

#if	PREPARED_SQL_STATEMENT
	stmt = dbctx->stmt[QR_SIGNREQ];
#else
	if ( !(stmt = mysql_stmt_init(dbctx->mysql)) )
		return	$LOG(STS$K_ERROR, "stmt_init() : %s", mysql_error(dbctx->mysql));

	if ( mysql_stmt_prepare(stmt, $ASCPTR(&stmts[QR_SIGNREQ]), $ASCLEN(&stmts[QR_SIGNREQ])) )
		return	$LOG(STS$K_ERROR, "stmt_prepare('%.*s') : %s", $ASC(&stmts[QR_SIGNREQ]), mysql_error(dbctx->mysql));
#endif

	/*
	 * Bind local variable to input argument of the SQL' routine
	 */
	if ( mysql_stmt_bind_param(stmt, in) )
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
		else	status = SS$_NORMAL;

		mysql_free_result(res);
		}
	else	status = $LOG(STS$K_ERROR, "No data is returned for UID=%d, execute(dbctx:%08X, stmt:%08X)", uid, dbctx, stmt);

#if	PREPARED_SQL_STATEMENT
	if ( mysql_stmt_reset(stmt) )
#else
	if ( mysql_stmt_close(stmt) )
#endif
		exit_flag = $LOG(STS$K_FATAL, "stmt_reset(dbctx:%08X, stmt:%08X) : %s", dbctx, stmt, mysql_stmt_error (stmt));


	/* Release DB context		*/
	if ( !(1 & __db_retctx(dbctx)) )
		return	$LOG(STS$K_FATAL, "dbctx:%08X : Cannot release!", dbctx);


	*outlen = (unsigned short) count;

	return	status;
}


int	__db_accntg	(
		unsigned	uid,
		unsigned	cid,
		unsigned short	sidlen,
		char *		sid,
		unsigned	atype
			)
{
unsigned status = SS$_NORMAL, count;
DB_CTX *	dbctx;
MYSQL_BIND	in[4], out;
MYSQL_RES *	res;
MYSQL_STMT *	stmt;

	/* Declare input & output parameters ... */
	memset(&in, 0, sizeof(in));
	memset(&out, 0, sizeof(out));

	in[0].buffer_type =	in[1].buffer_type = MYSQL_TYPE_LONG;
	in[0].buffer = &uid;	in[1].buffer = &cid;
	in[0].is_unsigned =	in[1].is_unsigned = 1;

	in[2].buffer_type =	MYSQL_TYPE_VARCHAR;
	in[2].buffer = sid;
	in[2].buffer_length = sidlen;

	in[3].buffer_type = MYSQL_TYPE_LONG;
	in[3].buffer = &atype;

	out.buffer_type = MYSQL_TYPE_LONG;
	out.buffer = &count;

	/* Allocate DB context		*/
	if ( !(1 & __db_getctx(&dbctx)) )
		return	$LOG(STS$K_ERROR, "No free DB context!");

#if	PREPARED_SQL_STATEMENT
	stmt = dbctx->stmt[QR_ACCTNG];
#else
	if ( !(stmt = mysql_stmt_init(dbctx->mysql)) )
		return	$LOG(STS$K_ERROR, "stmt_init() : %s", mysql_error(dbctx->mysql));

	if ( mysql_stmt_prepare(stmt, $ASCPTR(&stmts[QR_ACCTNG]), $ASCLEN(&stmts[QR_ACCTNG])) )
		return	$LOG(STS$K_ERROR, "stmt_prepare('%.*s') : %s", $ASC(&stmts[QR_ACCTNG]), mysql_error(dbctx->mysql));
#endif
	//$TRACE("dbctx:%08X, mysql:%08X, stmt:%08X, UID = %d, CID = %d", dbctx, dbctx->mysql, stmt, uid, cid);

	/*
	 * Bind local variable to input argument of the SQL' routine
	 */
	if ( mysql_stmt_bind_param(stmt, in) )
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

		mysql_free_result(res);
		}
	else	status = $LOG(STS$K_ERROR, "No data is returned for UID=%d, execute(dbctx:%08X, stmt:%08X)", uid, dbctx, stmt);

#if	PREPARED_SQL_STATEMENT
	if ( mysql_stmt_reset(stmt) )
#else
	if ( mysql_stmt_close(stmt) )
#endif
		exit_flag = $LOG(STS$K_FATAL, "stmt_reset(dbctx:%08X, stmt:%08X) : %s", dbctx, stmt, mysql_stmt_error (stmt));

	/* Release DB context		*/
	if ( !(1 & __db_retctx(dbctx)) )
		return	$LOG(STS$K_FATAL, "dbctx:%08X : Cannot release!", dbctx);

	return	status;
}


/**
 * @brief __db_chkauth2 - Authenticate a user by calling SP with uid, nonce, digest.
 *
 * @param uid	- UID, longword unsigned
 * @param nonce	- NoOnce, byte array
 * @param nonlen- NoOne lengths
 * @param digest- Digest, byte array
 * @param diglen- Digest length
 * @param flags	- User's flags has been retreived from UAF, longword unsigned
 *
 * @return - condition code: SS$_NORMAL - on successful checking of the credentials
 */
int	__db_chkauth2	(
		unsigned uid,
		char *	nonce,
	unsigned short	nonlen,
		char *	digest,
	unsigned short	diglen,
	unsigned *	flags
			)
{
int	status = SS$_NORMAL, p_status = SS$_ABORT, argc, is_null = 0;
DB_CTX *	dbctx;
MYSQL_BIND	argv[5];
MYSQL_RES *	res;
MYSQL_STMT *	stmt;
char		p_nonce[128], p_digest[128];

	/*
	 * Convert NoOnce and Digest from internal binary representative into the hex string
	 */
	nonlen = $BIN2HEX(nonce, p_nonce, nonlen);
	diglen = $BIN2HEX(digest, p_digest, diglen);

	/* Declare input & output parameters ... */
	memset(&argv, 0, sizeof(argv));

	argv[argc = 0].buffer_type =	MYSQL_TYPE_LONG;
	argv[argc].buffer =		&p_status;
	argv[argc].is_null =		&is_null;

	argv[++argc].buffer_type =	MYSQL_TYPE_LONG;
	argv[argc].buffer =		flags;
	argv[argc].is_null =		&is_null;

	argv[++argc].buffer_type =	MYSQL_TYPE_LONG;
	argv[argc].buffer =		&uid;
	argv[argc].is_null =		&is_null;
	argv[argc].is_unsigned		= 1;

	argv[++argc].buffer_type =	MYSQL_TYPE_VARCHAR;
	argv[argc].buffer =		p_nonce;
	argv[argc].buffer_length =	nonlen;
	argv[argc].is_null =		&is_null;

	argv[++argc].buffer_type =	MYSQL_TYPE_VARCHAR;
	argv[argc].buffer	=	p_digest;
	argv[argc].buffer_length =	diglen;
	argv[argc].is_null =		&is_null;


	/* Allocate DB context		*/
	if ( !(1 & __db_getctx(&dbctx)) )
		return	$LOG(STS$K_ERROR, "No free DB context!");

#if	PREPARED_SQL_STATEMENT
	stmt = dbctx->stmt[QR_CHKAUTH2];
#else
	if ( !(stmt = mysql_stmt_init(dbctx->mysql)) )
		return	$LOG(STS$K_ERROR, "stmt_init() : %s", mysql_error(dbctx->mysql));

	if ( mysql_stmt_prepare(stmt, $ASCPTR(&stmts[QR_CHKAUTH2]), $ASCLEN(&stmts[QR_CHKAUTH2])) )
		return	$LOG(STS$K_ERROR, "stmt_prepare('%.*s') : %s", $ASC(&stmts[QR_CHKAUTH2]), mysql_error(dbctx->mysql));
#endif

	/*
	 * Bind local variable to input argument of the SQL' routine
	 */
	if ( mysql_stmt_bind_param(stmt, argv) )
		status = $LOG(STS$K_ERROR, "bind_param(dbctx:%08X, stmt:%08X) : %s", dbctx, stmt, mysql_stmt_error (stmt));

	/*
	 * Execute preparsed SQL statement, check condition
	 */
	if ( mysql_stmt_execute(stmt) )
		status = $LOG(STS$K_ERROR, "execute(dbctx:%08X, stmt:%08X) : %s", dbctx, stmt, mysql_stmt_error (stmt));

	do	{
		if ( !dbctx->mysql->server_status & SERVER_PS_OUT_PARAMS )
			{
			status = $LOG(STS$K_WARN, "No data is returned for UID=%d, execute(dbctx:%08X, stmt:%08X)", uid, dbctx, stmt);
			continue;
			}

		if ( ! (res = mysql_stmt_result_metadata(stmt)) )
			break;

		/*
		 * We got some result - performs a binding OUTput parameters
		 * to local variables and fetch it
		 */
		if ( mysql_stmt_bind_result(stmt, argv) )
			status = $LOG(STS$K_ERROR, "bind_result(dbctx:%08X, stmt:%08X) : %s", dbctx, stmt, mysql_stmt_error (stmt));

		while ( !(status = mysql_stmt_fetch(stmt)) );

		if ( 0 > status )
			$LOG(STS$K_ERROR, "fetch(dbctx:%08X, stmt:%08X) : %s", dbctx, stmt, mysql_stmt_error (stmt));

		mysql_free_result(res);

		/* more results? -1 = no, >0 = error, 0 = yes (keep looking) */
		if ( 0 < (status = mysql_stmt_next_result(stmt)) )
			status = $LOG(STS$K_ERROR, "MySQL Statement errno %d : %s", mysql_stmt_errno(stmt), mysql_stmt_error(stmt));

		} while ( !status );

#if	PREPARED_SQL_STATEMENT
	if ( mysql_stmt_reset(stmt) )
#else
	if ( mysql_stmt_close(stmt) )
#endif
		exit_flag = $LOG(STS$K_FATAL, "stmt_reset/close(dbctx:%08X, stmt:%08X) : %s", dbctx, stmt, mysql_stmt_error (stmt));

	/* Release DB context		*/
	if ( !(1 & __db_retctx(dbctx)) )
		$LOG(STS$K_FATAL, "dbctx:%08X : Cannot release!", dbctx);

	return	p_status;
}



#if	0
static void test_error(MYSQL *mysql, int status)
{
	if (status)
		{
		$LOG(STS$K_ERROR, "Error: %s (errno: %d)", mysql_error(mysql), mysql_errno(mysql));
		exit(1);
		}
}
static void test_stmt_error(MYSQL_STMT *stmt, int status)
{
	if (status)
		{
		$LOG(STS$K_ERROR, "Error: %s (errno: %d)", mysql_stmt_error(stmt), mysql_stmt_errno(stmt));
		exit(1);
		}
}



int	__xx__	(void)
{
MYSQL_STMT *	stmt;
MYSQL_BIND	ps_params[3]; /* input parameter buffers */
int		int_data[3]; /* input/output values */
my_bool		is_null[3]; /* output value nullability */
int status;
DB_CTX *	dbctx;
MYSQL *		mysql;

	/* Allocate DB context		*/
	if ( !(1 & __db_getctx(&dbctx)) )
		return	$LOG(STS$K_ERROR, "No free DB context!");

	mysql = dbctx->mysql;

	/* set up stored procedure */
	status = mysql_query(mysql, "DROP PROCEDURE IF EXISTS p1");
	test_error(mysql, status);
	status = mysql_query(mysql,
		"CREATE PROCEDURE p1("
		" IN p_in INT, "
		" OUT p_out INT, "
		" INOUT p_inout INT) "
		"BEGIN "
		" SELECT p_in, p_out, p_inout; "
		" SET p_in = 100, p_out = 200, p_inout = 300; "
		" SELECT p_in, p_out, p_inout; "
		"END");
	test_error(mysql, status);
	/* initialize and prepare CALL statement with parameter placeholders */
	stmt = mysql_stmt_init(mysql);

	if (!stmt)
		{
		$LOG(STS$K_INFO, "Could not initialize statement\n");
		exit(1);
		}

	status = mysql_stmt_prepare(stmt, "CALL p1(?, ?, ?)", 16);
	test_stmt_error(stmt, status);

	/* initialize parameters: p_in, p_out, p_inout (all INT) */
	memset(ps_params, 0, sizeof (ps_params));
	ps_params[0].buffer_type = MYSQL_TYPE_LONG;
	ps_params[0].buffer = (char *) &int_data[0];

	ps_params[1].buffer_type = MYSQL_TYPE_LONG;
	ps_params[1].buffer = (char *) &int_data[1];

	ps_params[2].buffer_type = MYSQL_TYPE_LONG;
	ps_params[2].buffer = (char *) &int_data[2];

	/* bind parameters */
	status = mysql_stmt_bind_param(stmt, ps_params);
	test_stmt_error(stmt, status);

	/* assign values to parameters and execute statement */
	int_data[0]= 10; /* p_in */
	int_data[1]= 20; /* p_out */
	int_data[2]= 30; /* p_inout */
	status = mysql_stmt_execute(stmt);
	test_stmt_error(stmt, status);


	/* process results until there are no more */
	do {
	int i;
	int num_fields; /* number of columns in result */
	MYSQL_FIELD *fields; /* for result set metadata */
	MYSQL_BIND *rs_bind; /* for output buffers */

	/* the column count is > 0 if there is a result set */
	/* 0 if the result is only the final status packet */


	num_fields = mysql_stmt_field_count(stmt);

	if (num_fields > 0)
		{
		/* there is a result set to fetch */
		$LOG(STS$K_INFO, "Number of columns in result: %d\n", (int) num_fields);

		/* what kind of result set is this? */
		$LOG(STS$K_INFO, "Data: ");

		if(mysql->server_status & SERVER_PS_OUT_PARAMS)
			$LOG(STS$K_INFO, "this result set contains OUT/INOUT parameters\n");
		else	$LOG(STS$K_INFO, "this result set is produced by the procedure\n");

		MYSQL_RES *rs_metadata = mysql_stmt_result_metadata(stmt);
		test_stmt_error(stmt, rs_metadata == NULL);
		fields = mysql_fetch_fields(rs_metadata);

		if ( !(rs_bind = (MYSQL_BIND *) malloc(sizeof (MYSQL_BIND) * num_fields)) )
			{
			$LOG(STS$K_INFO, "Cannot allocate output buffers\n");
			exit(1);
			}

		memset(rs_bind, 0, sizeof (MYSQL_BIND) * num_fields);

		/* set up and bind result set output buffers */
		for (i = 0; i < num_fields; ++i)
			{
			rs_bind[i].buffer_type = fields[i].type;
			rs_bind[i].is_null = &is_null[i];

			switch (fields[i].type)
				{
				case MYSQL_TYPE_LONG:
					rs_bind[i].buffer = (char *) &(int_data[i]);
					rs_bind[i].buffer_length = sizeof (int_data);
					break;

				default:
					$LOG(STS$K_ERROR, "ERROR: unexpected type: %d.\n", fields[i].type);
				exit(1);
				}
			}

		status = mysql_stmt_bind_result(stmt, rs_bind);
		test_stmt_error(stmt, status);


		/* fetch and display result set rows */
		while (1)
			{
			status = mysql_stmt_fetch(stmt);
			if (status == 1 || status == MYSQL_NO_DATA)
				break;

			for (i = 0; i < num_fields; ++i)
				{
				switch (rs_bind[i].buffer_type)
					{
					case MYSQL_TYPE_LONG:
						if (*rs_bind[i].is_null)
							$LOG(STS$K_INFO, " val[%d] = NULL;", i);
						else	$LOG(STS$K_INFO, " val[%d] = %ld;", i, (long) *((int *) rs_bind[i].buffer));
						break;

					default:	$LOG(STS$K_INFO, " unexpected type (%d)\n", rs_bind[i].buffer_type);
					}
				}

			$LOG(STS$K_INFO, "\n");
			}

		mysql_free_result(rs_metadata); /* free metadata */
		free(rs_bind); /* free output buffers */
		}
	else	{
		/* no columns = final status packet */
		$LOG(STS$K_INFO, "End of procedure output\n");
		}


		/* more results? -1 = no, >0 = error, 0 = yes (keep looking) */
		if ( 0 < (status = mysql_stmt_next_result(stmt)) )
			test_stmt_error(stmt, status);
		} while ( !status);


	mysql_stmt_reset(stmt);
	exit(1);
}
#endif
