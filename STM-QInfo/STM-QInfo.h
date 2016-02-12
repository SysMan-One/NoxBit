#ifdef WIN32
	#pragma once
	#define WIN32_LEAN_AND_MEAN             // Exclude rarely-used stuff from Windows headers
#endif


/*
*++
*
*  Environment: Unix, OpenVMS, Windows
*
*  Abstract: Streaming-System project
*
*  Description: Constant & routines and data structures/types definitons module.
*
*  Author: Ruslan R. Laishev
*
*  Environment: M$ Windoze and other *ix-ish ...
*
*  Creation date: 15-DEC-2015
*
*  Modification history:
*
*--
*/






#ifndef _STM_QINFO_H_
#define	_STM_QINFO_H_	1


#ifdef __cplusplus
extern "C" {
#endif


#define	STMQR$K_PORT		8869

#define	STMQR$REQ_AUTH		1
#define	STMQR$REQ_GETI		2

#define	STMQR$ATTR_WELCOME	1
#define	STMQR$ATTR_USER		2
#define	STMQR$ATTR_DIGEST	3
#define	STMQR$ATTR_NONCE	4
#define	STMQR$ATTR_SINCE	5

#define	STMQR$ATTR_CID		3
#define	STMQR$ATTR_TINFO	4





/**

*/
typedef	struct _stmqr_ctx
	{
	ENTRY	entry;		/**< Entry header	*/

	int	chan;		/**< Network I/O channel	*/
	struct sockaddr_in sock;/**< sockaddr_in structure */
}	STMQR_CTX;


#pragma	pack(push)
#pragma	pack(1)

#define	STMQR_TLV_SZ	4	/**< sizeof (tag) + sizeof(len)	*/

typedef	struct	_stmqr_tlv	{
	unsigned	short	tag,
				len;
	unsigned char		val[1];
}	STMQR_TLV;




#define STMQR_PDU_SZ	6	/**< sizeof (len) + sizeof(code) */

typedef	struct	_stmqr_pdu	{
	unsigned short	len;	/**< Pay load length	*/

#define	STMQR$M_CODEMSB	0x80000000
#define	STMQR$M_CODE	(~STMQR$M_CODEMSB)

				/**< MSB is set - 'code' is status, MSB is zero  - 'code' is a request code */
	unsigned	code;	/**< Request/Answer/Status code longword */

	STMQR_TLV	tlv[1];	/**< Pay load		*/
}	STMQR_PDU;

#pragma	pack(pop)

int	_stmqr$init_svc	(void **ctx, struct sockaddr_in *lsock);
int	_stmqr$connect	(void **ctx, struct sockaddr_in *lsock, char *host, unsigned port);
int	_stmqr$shut	(void *);

int	_stmqr$read_pdu	(void *ctx, STMQR_PDU **pdu);
int	_stmqr$send_pdu	(void *ctx, STMQR_PDU *pdu);

int	_stmqr$ile2pdu	(STMQR_PDU **pdu, ILE2 *items);
int	_stmqr$pdu2ile	(STMQR_PDU *pdu, ILE3	*items);



#ifdef __cplusplus
}
#endif


#endif
