/*
**++
**
**  Abstract: Streaming-System project
**
**  Description: Bencode API data and structure definitions, a set of routines to marshaling/unmarshaling.
**
**  Author: Ruslan R. Laishev
**
**  Environment: OpenVMS, M$ Windoze and other *ix-ish ...
**
**  Creation date: 1-SEP-2015
**
**  Modification history:
**
**
**--
*/


#include	"StarLet.h"


#ifndef	__BENCODE_H
#define	__BENCODE_H 1

#ifdef __cplusplus
extern "C" {
#endif

enum
{
	BENCODE$K_INT	= 1,
	BENCODE$K_STR	= 2,
	BENCODE$K_LIST	= 4,
	BENCODE$K_DICT	= 8,
	BENCODE$K_DENT	= 0x10,
	BENCODE$K_LENT	= 0x20

};

typedef struct	_bencode_item
	{
	unsigned	code;	/* Element type, see BENCODE$K_* constants*/

	ASC	 *	name;	/* Key name for dictionary item		*/

	unsigned short	sz;	/* A size of simple (int, str) value
				  or number of items for a list/dict	*/
	char *		ptr;	/* Pointer to a value			*/
} BENCODE_ITEM;

typedef	struct	_bencode_ctx_pack
	{
	char	*	dst;	/* A pointer to buffer to keep encoded	*/
	unsigned	dstsz,	/* A size of the destination buffer	*/
			dstlen,	/* An actual length of data in the dest	*/
			adjlen,	/* A length of last added element	*/
			level;	/* Recursion level			*/

} BENCODE_CTX_PACK;

int	bencode_pack_int(BENCODE_CTX_PACK *ctx, int *src, unsigned short srclen);
int	bencode_pack_str(BENCODE_CTX_PACK *ctx, const char *src, unsigned short srclen);


#ifdef __cplusplus
}
#endif

#endif
