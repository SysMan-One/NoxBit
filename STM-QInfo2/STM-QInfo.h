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
*	31-MAR-2016	RRL	Removed unused structures/objects definitions.
*	23-JUN-2016	RRL	Added STMQR$ATTR_TOKEN to carry token attrubute from bcaster to QI and bcaster.
*	14-JUL-2016	RRL	Renamed STMQR$ATTR_TOKEN to STMQR$ATTR_DATA.
*	25-NOV-2016	RRL	Added STMQR_STM.refcnt to maintains a number of consumers.
*	30-NOV-2016	RRL	Added STMQR$ATTR_PID - Bit Torrent's peer id.
*	30-MAR-2017	RRL	Added STMQR$ATTR_GOURL - An URL to be show to end-user
*
*	17-MAY-2017	RRL	Added STMQR$ATTR_BITRATE - a stream bitrate,  bits/second;
*				STMQR$ATTR_DURATION - a duration of the videofragment/chunk, seconds;
*
*	13-JUN-2017	RRL	Added bitrate, duration into the STMQR_STM.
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
#define	STMQR$REQ_QUIT		7	/* Logout		*/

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
#define	STMQR$ATTR_UDATA	10
#define	STMQR$ATTR_PID		11
#define	STMQR$ATTR_GOURL	12
#define	STMQR$ATTR_BITRATE	13
#define	STMQR$ATTR_DURATION	14
#define	STMQR$K_DURATION	55	/* Default duration in seconds	*/



#define	STMQR$ACCT_START	1
#define	STMQR$ACCT_STOP		2
#define	STMQR$ACCT_BSTART	3
#define	STMQR$ACCT_BSTOP	4

#define	STM$K_STATEOFF		0
#define	STM$K_STATEON		1



/*
 * A data area to keep all infor about Stream
 */
#ifndef	WIN32
typedef	struct	_stmqr_stm
	{
	pthread_rwlock_t	tilock;	/* A longword supposed to lock changes of TI
					in configuration: multiple readers - single writer,
					the writer is preffered*/
	pthread_cond_t		ticond;

	volatile unsigned short tilen;	/* A length actual data in the 'ti'	*/
	char	ti [STMQR$ATTR_TILEN];	/* An area to keep TI			*/
	time_t	since;			/* A timestamp of the 'ti'		*/

	unsigned		cid,	/* Content Id				*/
				owner,	/* Owner's User Id			*/
				refcnt;	/* A references count			*/
	void *			pubsess;/* A pointer of the publisher context	*/

	ASC	auth;			/* An Authorization URL			*/
	int	bitrate,		/* A channel's bitrate			*/
		duration;		/* A channel's fragment/chunk duration	*/
}	STMQR_STM;

typedef	struct	_stmqr_cid
	{
	unsigned	cid;
	STMQR_STM *	stm;
} STMQR_CID;
#endif


#pragma	pack(push)
#pragma	pack(1)

#define	STMQR_TLV_SZ	4	/**< sizeof (tag) + sizeof(len)	*/

typedef	struct	_stmqr_tlv	{
	unsigned	short	tag,
				len;
	unsigned char		val[1];
}	STMQR_TLV;

#define STMQR$K_PDU_HDRSZ	6	/**< sizeof (len) + sizeof(code) */
#define STMQR$K_PDU_MAXSZ	(4096+STMQR_TLV_SZ+STMQR$K_PDU_HDRSZ)

typedef	struct	_stmqr_pdu	{
	unsigned short	len;	/**< Pay load length	*/

#define	STMQR$M_CODEMSB	0x80000000
#define	STMQR$M_CODE	(~STMQR$M_CODEMSB)

				/**< MSB is set - 'code' is status, MSB is zero  - 'code' is a request code */
	unsigned	code;	/**< Request/Answer/Status code longword */

	union	{
		STMQR_TLV	tlv[1];	/**< Pay load		*/
		char	data[STMQR$K_PDU_MAXSZ];
		};
}	STMQR_PDU;


#pragma	pack(pop)

int	_stmqr$init_svc	(int *chan, struct sockaddr_in *lsock);
int	_stmqr$connect	(int *chan, char *host, unsigned port, unsigned portend);
int	_stmqr$shut	(int chan);

int	_stmqr$read_pdu	(int chan, STMQR_PDU *pdu, unsigned short maxlen);
int	_stmqr$send_pdu	(int chan, STMQR_PDU *pdu);

int	_stmqr$ile2pdu	(STMQR_PDU *pdu, ILE2 *items, unsigned short maxlen);
int	_stmqr$pdu2ile	(STMQR_PDU *pdu, ILE3	*items);



int	__db_init	(char *user, char *pass, char *addr, unsigned port, char *dbname, unsigned threads);
int	__db_shut	(void);
int	__db_chkauth	(unsigned uid, char *nonce, unsigned short nonlen, char *digest, unsigned short diglen);
int	__db_getstream	(unsigned uid, unsigned	cid, ASC *auth);
int	__db_signreq	(unsigned uid, char *inbuf, unsigned short inlen, char	*outbuf, unsigned short *outlen);
int	__db_accntg	(unsigned uid, unsigned cid, unsigned short sidlen, char *sid, unsigned atype);

#ifdef __cplusplus
}
#endif


#endif
