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


#define		_DEBUG		/* Turn ON additional debuging output of the $LOG	*/
#define		__TRACE__	/* Enable $TRACE facility macro				*/
#define		__FAC__	"%STMREG"
#include	"StarLet.h"	/* StarLet$Utils ...					*/

#include	"STM_Reqs.h"	/* ONC RPC/XDR definition of the requests/answer pairs
				between client and server				*/

#define RPCGEN_ACTION(routine)  routine


typedef struct	_runparams	{ /* A global configuration vector */
	ASC		spool;			/* A directory root to keep accumulated files	*/

	unsigned	trace;			/* Produce extensible diagnostic output		*/
	} RUNPARAMS;

RUNPARAMS runparams = {
		{$ASCINI("/tmp/")},
		1,
};

#define OPTS$K_INT	0		/* Integer parameter type		*/
#define OPTS$K_STR	1		/* Parameter is string			*/
#define OPTS$K_OPT	2		/* Presence - is ON, missing - - OFF	*/

struct opts	{
		char	name[16];	/* Options name				*/
		void *	ptr;		/* A pointer to buffer which will accept an option's value	*/
		size_t	sz;		/* A size of target buffer		*/
		int	type;		/* Value type, see OPTS$K_* constants	*/
	} optstbl [] = {
		{"spool",	&runparams.spool, sizeof(runparams.spool.sts),		OPTS$K_STR},
		{"trace",	&runparams.trace, sizeof(runparams.trace),		OPTS$K_OPT},
};
const int optslen = sizeof(optstbl) / sizeof(optstbl[0]);

/*
 * Torrent info entries cache stuff.
 * Cache entry: key - <content Id> , value = a pointer to <torrent>
 */
#define	STMS$K_TICACHESZ	1024
typedef struct _cent	{
		ENTRY	links;
		char	cidlen,
			cid[STMS_K_MAXCIDLEN];
		TI	ti;
} CENT;
CENT	ticache [STMS$K_TICACHESZ];	/* An area to keep TI cache's entries	*/
QUEUE	ticacheque = {0, 0};			/* A list to help implement LRU		*/
unsigned	ticachecnt = 0;


/*
 *  Description: performs CID comparing , is supposed to be used in the qsort();
 *
 */
int	qcidcmp	(
	CENT	*	a,
	CENT	*	b
		)
{
int	status;

	if ( status = a->cidlen - b->cidlen )
		return	status;

	return	strncasecmp (a->cid, b->cid, a->cidlen);
}



/*
 *  Description: performs CID comparing , is supposed to be used in the bsearch();
 *
 */
int	bcidcmp	(
	CID	*	a,
	CENT	*	b
		)
{
int	status;

	if ( status = a->CID_len - b->cidlen )
		return	status;

	return	strncasecmp (a->CID_val, b->cid, a->CID_len);
}


/*
 * Description: add to cache a new entry, sort items in the 'ticache' to be ready using bsearch().
 *	if no enough space for a new entry - purge cache by deleting oldest entry;
 *
 * Input:
 *	cid:	<content ID> structure
 *	ti:	<torrent info> block itself
 *
 * Output:
 *	NONE
 *
 * Return:
 *	condition status
 */
int	cache_add_ti	(
		CID  *		cid,
		TI *		ti
			)
{
int	status, dummy;
CENT *	centp;

	/*
	 * Some sanity checks ...
	 */
	if ( !cid || !cid->CID_len || !cid->CID_val || !ti || !ti->TI_len || !ti->TI_len)
		return	STS$K_ERROR;

	if ( (cid->CID_len > STMS_K_MAXCIDLEN) || (ti->TI_len > STMS_K_MAXTILEN) )
		return	STS$K_ERROR;

	/*
	 * Is there is existen entry for the CID ?
	 */
	if ( centp = (CENT *) bsearch (&cid, ticache, ticachecnt, sizeof(CENT), bcidcmp) )
		{
		free(centp->ti.TI_val);

		if ( !(centp->ti.TI_val = malloc (centp->ti.TI_len = ti->TI_len)))
			return	$LOG(STS$K_ERROR, "malloc(%u) -> %d", ti->TI_len, errno);

		memcpy(centp->ti.TI_val, ti->TI_val, ti->TI_len);

		$MOVQHEAD(&ticacheque, centp);

		$TRACE("Update CID[0:%u] = '%.*s'", cid->CID_len, cid->CID_len, cid->CID_val);

		return	STS$K_SUCCESS;
		}

	/*
	 * Is there a free entry in the cache area?
	 */
	if ( ticachecnt < STMS$K_TICACHESZ )
		{
		centp = &ticache[ticachecnt];

		/*
		 * Add new cache entry at end of cache area
		 */
		if ( !(centp->ti.TI_val = malloc (centp->ti.TI_len = ti->TI_len)))
			return	$LOG(STS$K_ERROR, "malloc(%u) -> %d", ti->TI_len, errno);

		memcpy(centp->ti.TI_val, ti->TI_val, ti->TI_len);
		memcpy(centp->cid, cid->CID_val, centp->cidlen = (unsigned char) cid->CID_len);

		/*
		 * Add new entry into the LRU list at top!
		 */
		if ( !(1 & (status = $INSQHEAD(&ticacheque, centp, &dummy))) )
			{
			free(centp->ti.TI_val);
			return	$LOG(STS$K_ERROR, "Insert entry in LRU, status = %08x", status);
			}

		$TRACE("Added CID[0:%u] = '%.*s' at %u/%u", centp->cidlen, centp->cidlen, centp->cid, ticachecnt, STMS$K_TICACHESZ);

		/*
		 * Sort entries in the cache for using bsearch(), The
		 */
		qsort(ticache, ticachecnt, sizeof(CENT), qcidcmp);

		/*
		 * Increment TI Cache's entries count
		 */
		ticachecnt++;
		return	STS$K_SUCCESS;
		}

	/*
	 * So there is not a free entry in the cache area,
	 * we need to remove a least recently used CID entry
	 */
	if ( !(1 & (status = $REMQTAIL(&ticacheque, &centp, &dummy))) )
		return	$LOG(STS$K_ERROR, "Remove entry from LRU, status = %08x", status);

	$TRACE("Removed CID[0:%u] = '%.*s'", centp->cidlen, centp->cidlen, centp->cid);

	/*
	 *
	 */
	free(centp->ti.TI_val);

	if ( !(centp->ti.TI_val = malloc (centp->ti.TI_len = ti->TI_len)))
		return	$LOG(STS$K_ERROR, "malloc(%u) -> %d", ti->TI_len, errno);

	memcpy(centp->ti.TI_val, ti->TI_val, ti->TI_len);
	memcpy(centp->cid, cid, centp->cidlen = (unsigned char ) cid->CID_len);

	$TRACE("Added CID[0:%u] = '%.*s'", centp->cidlen, centp->cidlen, centp->cid);

	/*
	 * Put new entry into the LRU list as freshest entry!
	 */
	if ( !(1 & (status =  $INSQHEAD(&ticacheque, centp, &dummy))) )
		{
		free(centp->ti.TI_val);
		return	$LOG(STS$K_ERROR, "Insert entry in LRU, status = %08x", status);
		}

	/*
	 * Sort entries in the cache for using bsearch(), The
	 */
	qsort(ticache, ticachecnt, sizeof(CENT), qcidcmp);

	return	STS$K_SUCCESS;
}



/*
 * Description: look up and retreive TI for given CID from cache.
 *
 * Input:
 *	cidlen:	a length of the <content Id> string
 *	cid:	<content Id> string itself
 *
 * Output:
 *
 *	tilen:	a length of the <torrent info> data block
 *	ti:	a returned block with <torrent info>
 *
 * Return:
 *	condition status
 */
int	cache_get_ti	(
		CID  *		cid,
		TI *		ti
			)
{
int	status, dummy;
CENT *	centp;

	/*
	* Some sanity checks ...
	*/
	if ( !cid || !cid->CID_len || !cid->CID_val || !ti || !ti->TI_len || !ti->TI_len)
		return	STS$K_ERROR;

	if ( (cid->CID_len > STMS_K_MAXCIDLEN) || (ti->TI_len > STMS_K_MAXTILEN) )
		return	STS$K_ERROR;

	/*
	 * Lookup up a TI's row in the cache with a given CID
	 */
	if ( !(centp = (CENT *) bsearch (&cid, ticache, ticachecnt, sizeof(CENT), bcidcmp)) )
		return	STS$K_ERROR;

	/*
	 * Found this one, allocate a memory, duplicate TI content, move this cache row at top
	 * of LRU list.
	 */
	if ( !(ti->TI_val = malloc (ti->TI_len = centp->ti.TI_len)))
		return	$LOG(STS$K_ERROR, "malloc(%u) -> %d", ti->TI_len, errno);

	memcpy(ti->TI_val, centp->ti.TI_val, ti->TI_len);

	$MOVQHEAD(&ticacheque, centp);

	$TRACE("Moved at top CID[0:%u] = '%.*s'", centp->cidlen, centp->cidlen, centp->cid);

	return	STS$K_SUCCESS;
}


/*
 *
 *  Description: processing command line arguments to extract parameters according of options table;
 *		performs basic syntax checking, copy options values to local storage for using at run-time.
 *  Input:
 *	argc:	an argument count
 *	argv:	an array of command line options
 *	optstbl:	an options - value table
 *	optslen:	a number of options in the table
 *
 *  Output:
 *	fills the 'runparams' vector by option
 *
 *  Return:
 *	SS$_NORMAL
 *
 */
int	getparams	(
		int	argc,
		char *	argv[],
	struct opts *	optstbl,
	unsigned	optslen
			)
{
int	i, j, argslen, status;
char	*argp, *valp;

	/*
	* We expect to see opts in form: -<options_name>=<options_value>
	*/
	for ( i = 1; i < argc; i++ )
		{
		$TRACE("Processing argument #%u/%u = '%s'", i, argc, argv[i]);

		if ( *(argp = argv[i]) != '-')
			{
			$LOG(STS$K_ERROR, "Option must be started with a '-', skip : '%s'", argv[i]);
			continue;
			}

		if ( valp = strchr(++argp, '=') )
			{
			argslen = valp - argp;
			valp++;
			}
		else	{
			argslen = strlen(argp);
			valp = NULL;
			}

		/*
		*
		*/
		for (j = 0; j < optslen; j++)
			{
			//$TRACE("argp='%s' vs optstbl[%u].name='%s', argslen=%u",argp, j, optstbl[j].name, argslen );
			if ( !(status = strncasecmp (argp, optstbl[j].name, argslen)) )
				break;
			}

		if ( !(j < optslen) )
			{
			$LOG(STS$K_ERROR, "Skip unrecognized option: %s", argv[i]);
			continue;
			}

		switch ( optstbl[j].type )
			{
			case OPTS$K_OPT:
				* ((int *)optstbl[j].ptr) = 1;
				$TRACE("%s=%s", optstbl[j].name, "ON");
				break;

			case	OPTS$K_INT:
				* ((int *) optstbl[j].ptr) = atoi(valp);
				$TRACE("%s=%d", optstbl[j].name, * ((int *) optstbl[j].ptr));
				break;

			case	OPTS$K_STR:
				((ASC *)optstbl[j].ptr)->len  = (unsigned char) strlen(valp);
				strncpy( ((ASC *)optstbl[j].ptr)->sts, valp, ((ASC *)optstbl[j].ptr)->len);
				$TRACE("%s='%.*s'", optstbl[j].name, $ASCP(optstbl[j].ptr));
				break;

			default:
				$LOG(STS$K_ERROR, "Skip unrecognized option's internal type : %x", optstbl[j].type);
			}
		}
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
int	status, finp;
DIR	*dir;
struct dirent *dent;
char tfspec[NAME_MAX], tfspec2[NAME_MAX];
struct stat sb, sb2 = {.st_mtime = 0};

	$TRACE("req.cid[0:%u] = '%.*s', since=%u", req->cid.CID_len, req->cid.CID_len, req->cid.CID_val, req->since);


	/*
	 *  Prepare for reading spool's directory
	 */
	if ( !(dir = opendir ($ASCPTR(&runparams.spool))) )
		return	ans->status = $LOG(STS$K_ERROR, "opendir('%.*s') -> %d", $ASC(&runparams.spool), errno);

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
			continue;

		sprintf(tfspec, "%.*s%s", $ASC(&runparams.spool), dent->d_name);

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

	$TRACE("%s, sb2.st_mtime = %d", tfspec2, sb2.st_mtime);


	/*
	 * Allocate a buffer for whole .torrent file as is,
	 * open .torrent file, read it into the buffer to be returned
	 * to remote requester.
	 */
	if ( !(ans->ti.TI_val =  malloc(sb2.st_size)) )
		ans->status = $LOG(STS$K_ERROR, "'%s', %malloc(%u) -> %d", tfspec2, errno);
	else if ( 0 > (finp = open(tfspec2, O_RDONLY, 0)) )
		ans->status = $LOG(STS$K_ERROR, "open('%s') -> %d", tfspec2, errno);
	else if ( sb2.st_size != (status = read(finp, ans->ti.TI_val, sb2.st_size)) )
		ans->status = $LOG(STS$K_ERROR, "read('%s', %u) -> %d", tfspec2, errno);
	else	ans->status = STS$K_SUCCESS;

	if ( (finp > 0) && close(finp) )
		$LOG(STS$K_ERROR, "close('%s') -> %d", tfspec2, errno);

	ans->ti.TI_len = sb2.st_size;

	$TRACE("TI[0:%u]='%.*s ...', ans->status = %08x", ans->ti.TI_len, $MIN(32, ans->ti.TI_len), ans->ti.TI_val, ans->status);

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
void	*argp, *resp;
int  (*fun)(char *, void *, struct svc_req *);

	$TRACE("[%08x:%u/#%02x]rqstp->rq_proc = %d", transp->xp_raddr.sin_addr.s_addr, ntohs(transp->xp_raddr.sin_port),
		rqstp->rq_proc, rqstp->rq_proc);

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
	if ( !(argp = malloc(stmreg_prog_1_table[rqstp->rq_proc].len_arg)) )
		{
		$LOG(STS$K_ERROR, "[%08x:%u/#%02x]Allocation memory failed.",
			transp->xp_raddr.sin_addr.s_addr, ntohs(transp->xp_raddr.sin_port), rqstp->rq_proc);
		svcerr_decode (transp);
		return;
		}

	memset(argp, 0, stmreg_prog_1_table[rqstp->rq_proc].len_arg);

	if ( !svc_getargs (transp, stmreg_prog_1_table[rqstp->rq_proc].xdr_arg , (caddr_t) argp))
		{
		$LOG(STS$K_ERROR, "[%08x:%u/#%02x]Error return svc_getargs().",
			transp->xp_raddr.sin_addr.s_addr,ntohs( transp->xp_raddr.sin_port), rqstp->rq_proc);
		svcerr_decode (transp);
		return;
		}

	if ( !(resp = malloc(stmreg_prog_1_table[rqstp->rq_proc].len_res)) )
		{
		$LOG(STS$K_ERROR, "[%08x:%u/#%02x]Allocation memory failed.",
			transp->xp_raddr.sin_addr.s_addr, ntohs(transp->xp_raddr.sin_port), rqstp->rq_proc);
		svcerr_decode (transp);
		return;
		}

	memset(resp, 0, stmreg_prog_1_table[rqstp->rq_proc].len_arg);

	/*
	 * Dispatch request processing
	 */
	fun = (int (*) (char *, void *,  struct svc_req *)) stmreg_prog_1_table[rqstp->rq_proc].proc;
	status = (int) (*fun)((char *) argp, (void *)resp, rqstp);

	if ( !svc_sendreply(transp, stmreg_prog_1_table[rqstp->rq_proc].xdr_res, resp) )
		{
		$LOG(STS$K_ERROR, "[%08x:%u/#%02x]svc_sendreply().",
			transp->xp_raddr.sin_addr.s_addr, ntohs(transp->xp_raddr.sin_port), rqstp->rq_proc);
		svcerr_systemerr (transp);
		}

	/*
	 * Release has been allocated resources
	 */
	if ( !svc_freeargs (transp, stmreg_prog_1_table[rqstp->rq_proc].xdr_arg, (caddr_t) argp) )
		$LOG(STS$K_ERROR, "[%08x:%u/#%02x]svc_freeargs().",
			transp->xp_raddr.sin_addr.s_addr, ntohs(transp->xp_raddr.sin_port), rqstp->rq_proc);

	xdr_free (stmreg_prog_1_table[rqstp->rq_proc].xdr_res, (caddr_t) resp);

	free(argp);
	free(resp);

	return;
}


int	main (int argc, char **argv)
{
int	status;
SVCXPRT *transp;

	/*
	 * Process command line arguments
	*/
	if ( ! (1 & (status = getparams(argc, argv, optstbl, optslen))) )
		return	status;

	/*
	 * ONC RPC initialization
	 */
	pmap_unset (STMREG_PROG, STMREG_VERS_1);

	if ( !(transp = svcudp_create(RPC_ANYSOCK)) )
		return	$LOG( STS$K_FATAL, "cannot create UDP service.", 1);

	if ( !svc_register(transp, STMREG_PROG, STMREG_VERS_1, stmreg_dpt, IPPROTO_UDP))
		$LOG(STS$K_ERROR, "Unable to register PROG=%08x, VERS=%08x on UDP", STMREG_PROG, STMREG_VERS_1);


	if ( !(transp = svctcp_create(RPC_ANYSOCK, 0, 0)) )
		return	$LOG( STS$K_FATAL, "cannot create TCP service.", 1);

	if (!svc_register(transp, STMREG_PROG, STMREG_VERS_1, stmreg_dpt, IPPROTO_TCP))
		return	$LOG( STS$K_FATAL, "Unable to register PROG=%08x, VERS=%08x on TCP", STMREG_PROG, STMREG_VERS_1);

	svc_run ();

	/*
	 * Cleanuping ...
	 */
}
