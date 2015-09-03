/*
**++
**
**  Abstract: Streaming-System project
**
**  Description: Bencode API data and structure definitions.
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
	BENCODE$K_DICT	= 8
};

typedef struct	_bencode_element
	{
	unsigned	type;	/* Element type, see BENCODE$K_* constants*/
} BENCODE_ELEMENT;

typedef	struct	_bencode_ctx_pack
	{
	char	*	dst;	/* A pointer to buffer to keep encoded	*/
	unsigned	dstsz,	/* A size of the destination buffer	*/
			dstlen,	/* An actual length of data in the dest	*/
			adjlen;	/* A length of last added element	*/

} BENCODE_CTX_PACK;

int	bencode_pack_int(BENCODE_CTX_PACK *ctx, int *src, unsigned short srclen);
int	bencode_pack_str(BENCODE_CTX_PACK *ctx, const char *src, unsigned short srclen);


#ifdef __cplusplus
}
#endif

#endif
