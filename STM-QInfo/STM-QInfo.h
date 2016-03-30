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
*	15-MAR-2016	RRL	Added TMQR$REQ_PUTI,
*
*--
*/


#ifndef _STM_QINFO_H_
#define	_STM_QINFO_H_	1


#ifdef __cplusplus
extern "C" {
#endif


#define	STMQR$K_PORT		0x0dec	/*3564			*/

#define	STMQR$REQ_AUTH		1	/* Authenticate		*/
#define	STMQR$REQ_REGCID	2	/* Registering Stream with Content Id at QI	*/
#define	STMQR$REQ_STARTCID	3	/* Start sending stream with CID		*/
#define	STMQR$REQ_LINKUID	4	/* Map User's Ids	*/
#define	STMQR$REQ_GETI		5	/* Get TI		*/
#define	STMQR$REQ_PUTI		6	/* Put TI		*/

#define	STMQR$ATTR_WELCOME	1
#define	STMQR$ATTR_UID		2
#define	STMQR$ATTR_DIGEST	3
#define	STMQR$ATTR_NONCE	4
#define	STMQR$ATTR_SINCE	5
#define	STMQR$ATTR_VTID		6	/* VideoTerminal (eq. TV, VLC, FlashPlayer)	*/

#define	STMQR$ATTR_CID		7
#define	STMQR$ATTR_TINFO	8
#define	STMQR$ATTR_TILEN	4096
#define	STMQR$ATTR_AUTH		9

/*
 * A data area to keep all infor about Stream
 */
typedef	struct	_stmqr_stm
	{
	volatile unsigned	tilock;	/* A longword supposed to lock changes of TI */
	volatile unsigned short tilen;	/* A length actual data in the 'ti'	*/
	char	ti [STMQR$ATTR_TILEN];	/* An area to keep TI			*/
	time_t	since;			/* A timestamp of the 'ti'		*/

	ASC	auth;			/* An Authorization URL			*/
}	STMQR_STM;

typedef	struct	_stmqr_cid
	{
	unsigned	cid;
	STMQR_STM *	stm;
} STMQR_CID;


/**
* A client/broadcaster session context structure
*/
typedef	struct _stmqr_ctx
	{
	ENTRY	entry;		/**< Entry header		*/

	int	chan;		/**< Network I/O channel	*/
	struct sockaddr_in sock;/**< sockaddr_in structure	*/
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

int	_stmqr$init_svc	(int *chan, struct sockaddr_in *lsock);
int	_stmqr$connect	(int *chan, struct sockaddr_in *lsock, char *host, unsigned port);
int	_stmqr$shut	(int chan);

int	_stmqr$read_pdu	(int chan, STMQR_PDU **pdu);
int	_stmqr$send_pdu	(int chan, STMQR_PDU *pdu);

int	_stmqr$ile2pdu	(STMQR_PDU **pdu, ILE2 *items);
int	_stmqr$pdu2ile	(STMQR_PDU *pdu, ILE3	*items);



#ifdef __cplusplus
}
#endif


#endif
