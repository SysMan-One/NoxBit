/*
*++
*
*  Environment: Unix, OpenVMS, Windows
*
*  Abstract: Streaming-System project
*
*  Description: XDR of the request-answer pairs is supposed to be used as an interface between 'STM-Client' and
*		STM-Registry components of the Streamin-System infrastructure.
*
*  Usage:  RPCGEN input file.
*
*  Author: Ruslan R. Laishev
*
*  Environment: M$ Windoze and other *ix-ish ...
*
*  Creation date: 18-SEP-2015
*
*
*  Modification history:
*
*--
*/

const	STMS_K_MAXCIDLEN = 64;
const	STMS_K_MAXTILEN	= 0xffff;
const	STMS_K_AUTH = 64;

typedef	opaque CID<STMS_K_MAXCIDLEN>;
typedef opaque TI<STMS_K_MAXTILEN>;

/*
** Request : get_torrent_info <cid>  [/after=<time>]
*/
struct	req_get_ti
{
	unsigned int	rcode;	/* Request code		*/
	CID	cid;	/* CID			*/
	unsigned int	after;	/* <after time>		*/
};

struct	ans_get_ti
{
	unsigned int	status;	/* A  request processing condition code		*/
	unsigned int	tilen;	/* A length of the data in the 'ti' field	*/
	TI	ti;	/* Torrent Info structure 'as is'		*/
};



/*
** Request : upload_stats
*/
struct	req_auth
{
	unsigned int	rcode;	/* Request code		*/
	string	user<STMS_K_AUTH>;
	string	pwd<STMS_K_AUTH>;
};

struct	ans_auth
{
	unsigned int	status;	/* A  request processing condition code		*/
	opaque	token<STMS_K_AUTH>;
};


/*
** Services definition
*/
program STMREG_PROG
{
	version STMREG_VERS_1
	{
		ans_get_ti	STMS_GET_TI	( req_get_ti) = 1;
		ans_auth	STMS_AUTH	( req_auth) = 2;
	} = 1;
} = 0x20000DEC;

/* end file STM-Reqs.X */
