/*
*++
*
*  Environment: Unix, OpenVMS, Windows
*
*  Abstract: Streaming-System project
*
*  Description: This module contains an RPC's services implemenations.
*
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
#include	<stdlib.h>


#define		_DEBUG		/* Turn ON additional debuging output of the $LOG	*/
#define		__TRACE__	/* Enable $TRACE facility macro				*/
#define		__FAC__	"%STMREG"
#include	"StarLet.h"	/* StarLet$Utils ...					*/

#include	"STM_Reqs.h"	/* ONC RPC/XDR definition of the requests/answer pairs
				between client and server				*/

/*
 * Description: Get Torrent Info file with a given CID
 */
ans_get_ti * stms_get_ti_1_svc	(
		req_get_ti *	req,
	struct svc_req *	svcrq
				)
{

	return	NULL;
}

ans_auth * stms_auth_1_svc	(
		req_auth *	req,
	struct svc_req *	svcreq
				)
{

	return	NULL;
}
