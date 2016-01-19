/*
*++
*
*  Environment: Unix, OpenVMS, Windows
*
*  Abstract: Streaming-System project
*
*  Description: This module contains an RPC's services implemenations of STM's components.
*		STM-Registry component is a request processor to retrieve a Torrent Information
*		from local DB/storage and return <Torrent Info> to request originator.
*
*
*  Author: Ruslan R. Laishev
*
*  Environment: M$ Windoze and other *ix-ish ...
*
*  Creation date: 18-SEP-2015
*
*  Usage:
*	$STM-Registry
* 		-spool=/tmp/
*		-trace
*
*  Modification history:
*	23-SEP-2015	RRL	Some code clearing, improved error processing.
*	 8-OCT-2015	RRL	Added -prog=<prog num> and -vers=<version> command line options to implement
*				of the multitasking.
*	 9-OCT-2015	RRL	Added path separator validation of the .spool parameter.
*	20-OCT-2015	RRL	Code reorganizing to move out of command line arguments processing.
*	23-NOV-2015	RRL	Reduced  calling malloc/free in way to fight memory leak problem.
*	25-NOV-2015	RRL	Added -log=<logfile> option.
*	14-DEC-2015	RRL	Replaced strstr() with __starlet$pattern_match ().
*--
*/

#include	<stdlib.h>
#include	<stdio.h>
#include	<rpc/rpc.h>
#include	<rpc/types.h>
#include	<rpc/pmap_clnt.h>
#include	<sys/socket.h>
#include	<netinet/in.h>
#include	<sys/stat.h>
#include	<dirent.h>
#include	<errno.h>
#include	<fcntl.h>
#include	<unistd.h>
#include	<string.h>

#include	<arpa/inet.h>


#if 1	// Moved to .PRO file
	#define		_DEBUG		/* Turn ON additional debuging output of the $LOG	*/
	#define		__TRACE__	/* Enable $TRACE facility macro				*/
#endif

#define		__FAC__	"STMREG"
#include	"StarLet.h"	/* StarLet$Utils ...					*/

#include	"STM_Reqs.h"	/* ONC RPC/XDR definition of the requests/answer pairs
				between client and server				*/

#define RPCGEN_ACTION(routine)  routine


typedef struct	_runp	{ /* A global configuration vector */
	ASC		log,	/* Log file name				*/
			spool;	/* A directory root to keep accumulated files	*/

	unsigned	trace,	/* Produce extensible diagnostic output		*/
			prog, vers;/* A program id and version code for RPC service*/
	} RUNP;

RUNP runp = {
		{0},		/* STDOUT is  the default device		*/
		{$ASCINI("/tmp/")},
		1,
		STMREG_PROG, STMREG_VERS_1
};

OPTS	optstbl [] = {
	{$ASCINI("log"),	&runp.spool, sizeof(runp.log.sts),	OPTS$K_STR},
	{$ASCINI("spool"),	&runp.spool, sizeof(runp.spool.sts),	OPTS$K_STR},
	{$ASCINI("trace"),	&runp.trace, sizeof(runp.trace),	OPTS$K_OPT},
	{$ASCINI("prog"),	&runp.prog, sizeof(runp.prog),		OPTS$K_INT},
	{$ASCINI("vers"),	&runp.vers, sizeof(runp.vers),		OPTS$K_INT},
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



/*
 * Description: Get Torrent Info file with a given CID
 *
 * Input:
 *	req_get_ti.cid:		A Contend Id of the requested Torrent Info
 *	req_get_ti.since:	Looking for Torrent's has been created since time.
 *
 * Output:
 *	ans_get_ti:		A pointer to filed ans_get_ti structure
 *
 * Return:
 *	condition status
 */
int	stms_get_ti_1_svc	(
		req_get_ti *	req,
		ans_get_ti *	ans,
	struct svc_req *	svcrq
				)
{
int	status, finp = 0;
DIR	*dir;
struct dirent *dent;
struct stat sb, sb2;
char tfspec[NAME_MAX], tfspec2[NAME_MAX];

	sb2.st_mtime = 0;

	$TRACE("req.cid[0:%u] = '%.*s', since=%u", req->cid.CID_len, req->cid.CID_len, req->cid.CID_val, req->since);

	/*
	 *  Prepare for reading spool's directory
	 */
	if ( !(dir = opendir ($ASCPTR(&runp.spool))) )
		return	ans->status = $LOG(STS$K_ERROR, "opendir('%.*s') -> %d", $ASC(&runp.spool), errno);

	/*
	 *  Walk over spool's files ...
	 */
	while ( dent = readdir (dir) )
		{
		/*
		 * Pattern for selection <CID>*.torrent
		 */
		if ( status = strncasecmp (dent->d_name, req->cid.CID_val, req->cid.CID_len) )
			continue;

		if ( !strstr(dent->d_name, ".torrent") )
//		if ( !(status = __starlet$pattern_match (dent->d_name, "*.torrent") ))
			continue;


//		$TRACE("dent->d_name = %s", dent->d_name);


		sprintf(tfspec, "%.*s%s", $ASC(&runp.spool), dent->d_name);

		if ( stat(tfspec, &sb) )
			{
			$LOG(STS$K_ERROR, "stat('%s') -> %d", tfspec, errno);
			continue;
			}

		/*
		 * Skip zero length and oldest then <since>
		 */
		if ( !sb.st_size || (req->since && (sb.st_mtime < req->since)) )
			continue;

		/*
		 * Is the current file oldest then previous ?
		 */
		if ( sb.st_mtime < sb2.st_mtime )
			continue;

		/*
		 * Store status block of the current file
		 */
		sb2 = sb;
		strcpy(tfspec2, tfspec);
		}

	closedir(dir);

	/*
	 * Is the any torrent file has been found ?
	 */
	if ( !sb2.st_mtime )
		return	ans->status = STS$K_WARN;

//	$TRACE("%s, sb2.st_mtime = %d", tfspec2, sb2.st_mtime);


	/*
	 * Allocate a buffer for whole .torrent file as is,
	 * open .torrent file, read it into the buffer to be returned
	 * to remote requester.
	 */
	if ( !(ans->ti.TI_val =  malloc(sb2.st_size)) )
		ans->status = $LOG(STS$K_ERROR, "'%s', %malloc(%u) -> %d", tfspec2, sb2.st_size, errno);
	else if ( 0 > (finp = open(tfspec2, O_RDONLY, 0)) )
		ans->status = $LOG(STS$K_ERROR, "open('%s') -> %d", tfspec2, errno);
	else if ( sb2.st_size != (status = read(finp, ans->ti.TI_val, sb2.st_size)) )
		ans->status = $LOG(STS$K_ERROR, "read('%s', %u) -> %d", tfspec2, sb2.st_size, errno);
	else	ans->status = STS$K_SUCCESS;

	if ( (finp > 0) && close(finp) )
		$LOG(STS$K_ERROR, "close('%s') -> %d", tfspec2, errno);

	ans->ti.TI_len = sb2.st_size;

	$TRACE("TI[0:%u]='%.*s ...', ans->status = %08x", ans->ti.TI_len, $MIN(16, ans->ti.TI_len), ans->ti.TI_val, ans->status);

	return	ans->status;
}


int	stms_auth_1_svc	(
		req_auth *	req,
		ans_auth *	ans,
	struct svc_req *	svcreq
				)
{
	return	STS$K_ERROR;
}

/*
 *  Description: performs request checking, allocate memory for argument & result pair, dispatch a processing
 *	to corresponding routine, according 'stmreg_prog_1_table[]'
 *
 *  Input:
 *	rqtsp:
 *	transp:
 *
 *   Output:
 *	NONE
 *
 *   Return:
 *	NONE
 */
#include	"STM_Reqs_tbl.i"

static void
stmreg_dpt(struct svc_req *rqstp, register SVCXPRT *transp)
{
int	status;
char	argp[4096],  resp[4096];
int  (*fun)(char *, void *, struct svc_req *);

	$TRACE("[%08x:%u/#%02x]rqstp->rq_proc = %d, %s:%d", transp->xp_raddr.sin_addr.s_addr, ntohs(transp->xp_raddr.sin_port),
		rqstp->rq_proc, rqstp->rq_proc, inet_ntoa(transp->xp_raddr.sin_addr), ntohs(transp->xp_raddr.sin_port));

	if ( !rqstp->rq_proc )
		{
		svc_sendreply (transp, (xdrproc_t) xdr_void, (char *)NULL);
		return;
		}

	if ( rqstp->rq_proc > stmreg_prog_1_nproc )
		{
		$LOG(STS$K_ERROR, "[%08x:%u/#%02x]Not-implemented procedure #%d, request is ignored", transp->xp_raddr.sin_addr.s_addr, transp->xp_raddr.sin_port,
				rqstp->rq_proc, rqstp->rq_proc);
		svcerr_noproc (transp);
		return;
		}

	/*
	 * Allocate memory for argument and result, zeroing space for argument, extract argument's data
	 */
	memset(argp, 0, stmreg_prog_1_table[rqstp->rq_proc].len_arg);

	if ( !svc_getargs (transp, stmreg_prog_1_table[rqstp->rq_proc].xdr_arg , (caddr_t) argp))
		{
		$LOG(STS$K_ERROR, "[%08x:%u/#%02x]Error return svc_getargs().",
			transp->xp_raddr.sin_addr.s_addr,ntohs( transp->xp_raddr.sin_port), rqstp->rq_proc);
		svcerr_decode (transp);
		return;
		}

	memset(resp, 0, stmreg_prog_1_table[rqstp->rq_proc].len_arg);

	/*
	 * Dispatch request processing
	 */
	fun = (int (*) (char *, void *,  struct svc_req *)) stmreg_prog_1_table[rqstp->rq_proc].proc;
	status = (int) (*fun)(argp, (void *)resp, rqstp);

	if ( !svc_sendreply(transp, stmreg_prog_1_table[rqstp->rq_proc].xdr_res, resp) )
		{
		$LOG(STS$K_ERROR, "[%08x:%u/#%02x]svc_sendreply(), errno = %d",
			transp->xp_raddr.sin_addr.s_addr, ntohs(transp->xp_raddr.sin_port), rqstp->rq_proc, errno);
		svcerr_systemerr (transp);
		}

	/*
	 * Release has been allocated resources
	 */
	if ( !svc_freeargs (transp, stmreg_prog_1_table[rqstp->rq_proc].xdr_arg, (caddr_t) argp) )
		$LOG(STS$K_ERROR, "[%08x:%u/#%02x]svc_freeargs(), errno = %d",
			transp->xp_raddr.sin_addr.s_addr, ntohs(transp->xp_raddr.sin_port), rqstp->rq_proc, errno);

	xdr_free (stmreg_prog_1_table[rqstp->rq_proc].xdr_res, (caddr_t) resp);

	return;
}


int	main (int argc, char **argv)
{
int	status, on = 1;
SVCXPRT *transp;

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
	 * ONC RPC initialization
	 */
	pmap_unset (runp.prog, runp.vers);

	if ( !(transp = svcudp_create(RPC_ANYSOCK)) )
		return	$LOG( STS$K_FATAL, "Cannot create UDP service.");

	if ( !svc_register(transp, runp.prog, runp.vers, stmreg_dpt, IPPROTO_UDP) )
		$LOG(STS$K_ERROR, "Unable to register PROG=%08x, VERS=%08x on UDP", runp.prog, runp.vers);

	if ( !(transp = svctcp_create(RPC_ANYSOCK, 0, 0)) )
		return	$LOG( STS$K_FATAL, "Cannot create TCP service.");

	if ( !svc_register(transp, runp.prog, runp.vers, stmreg_dpt, IPPROTO_TCP) )
		return	$LOG( STS$K_FATAL, "Unable to register PROG=%08x, VERS=%08x on TCP", runp.prog, runp.vers);

	if ( setsockopt(transp->xp_sock, SOL_SOCKET, SO_KEEPALIVE, &on, sizeof(on)) == -1 )
		$LOG(STS$K_ERROR, "Set option SO_KEEPALIVE failed : %s", strerror(errno));


	svc_run ();

	/*
	 * Cleanuping ...
	 */
}
