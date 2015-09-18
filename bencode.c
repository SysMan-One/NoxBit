/*
**++
**
**  Abstract: Streaming-System project
**
**  Description: Bencode API.
**
**  Author: Ruslan R. Laishev
**
**  Environment: OpenVMS, M$ Windoze and other *ix-ish ...
**
**  Creation date: 1-SEP-2015
**
**  Modification history:
**
**	 7-SEP-2015	RRL	Added top leve routine to performs marshaling.
**
**
**--
*/
#include	<stdlib.h>
#include	<stdio.h>
#include	<string.h>
#include	<stdarg.h>


#define		_DEBUG		/* Turn ON additional debuging output of the $LOG	*/
#define		__TRACE__	/* Enable $TRACE facility macro				*/
#include	"StarLet.h"

#include	"ssdef.h"
#include	"bencode.h"

/*
 *++
 *  Description: Pack (encode by Bencod-ing) input integer value into the output buffer.
 *
 *	Integers are encoded as follows: i<integer encoded in base ten ASCII>e
 *	The initial i and trailing e are beginning and ending delimiters.
 *	You can have negative numbers such as i-3e. Only the significant
 *	digits should be used, one cannot pad the Integer with zeroes. such as i04e. However, i0e is valid.
 *
 *	Example: i3e represents the integer "3"
 *
 * Input:
 *	ctx:	a context
 *	src:	source value
 *
 * Imlicit output:
 *	ctx:	adajnced dstlen, adjlen fields.
 *
 * Return:
 *	condition code
 *--
 */

int	bencode_pack_int (
		BENCODE_CTX_PACK *	ctx,
				int *	src,
			unsigned short	srclen
			)
{
unsigned short len = 0;
char	buf[32];

	/*
	 *  Sanity check
	 */
	if ( !ctx )
		return	SS$_ACCVIO;

	if ( !ctx->dst )
		return	SS$_ACCVIO;

	if ( !srclen || !src )
		return	SS$_ACCVIO;

	/*
	 * Encode Int into the char buffer
	 */
	len = sprintf(buf, "i%de", *src);

	/*
	 * Check free spece in the output buffer
	 */
	if ( (len + ctx->dstlen) > ctx->dstsz )
		return	SS$_INSFMEM;

	memcpy(ctx->dst + ctx->dstlen, buf, len);
	ctx->dstlen += (ctx->adjlen = len);

	return	SS$_NORMAL;
}


/*
 *++
 *  Description: Pack (encode by Bencod-ing) input string into the output buffer.
 *
 *	Bencoded strings are encoded as follows: <string length encoded in base ten ASCII>:<string data>, or key:value
 *	Note that there is no constant beginning delimiter, and no ending delimiter.
 *
 *	Example: 4:spam represents the string "spam"
 *	Example: 0: represents the empty string ""
 *
 * Input:
 *	ctx:	a context
 *	src:	source value
 *
 * Imlicit output:
 *	ctx:	adajnced dstlen, adjlen fields.
 *
 * Return:
 *	condition code
 *--
 */

int	bencode_pack_str (
		BENCODE_CTX_PACK *	ctx,
			const char *	src,
			unsigned short	srclen
			)
{
unsigned short len = 0;
char	buf[32];

	/*
	 *  Sanity check
	 */
	if ( !ctx )
		return	SS$_ACCVIO;

	if ( !ctx->dst )
		return	SS$_ACCVIO;

	if ( srclen && (!src) )
		return	SS$_ACCVIO;

	/*
	 * Encode string's length
	 */
	len = sprintf(buf, "%u:", srclen);

	/*
	 * Check free spece in the output buffer
	 */
	if ( (len + srclen + ctx->dstlen) > ctx->dstsz )
		return	SS$_INSFMEM;

	memcpy(ctx->dst + ctx->dstlen, buf, len);
	ctx->dstlen += (ctx->adjlen = len);

	if ( srclen )
		{
		memcpy(ctx->dst + ctx->dstlen, src, srclen);
		ctx->dstlen += srclen;
		ctx->adjlen += srclen;
		}

	return	SS$_NORMAL;
}


/*
 * Description: top level routine to performs a marshaling bencode tree into plain byte sequence.
 *
 * Input:
 *	ctx:	a context structure
 *	item:	an item list 2 array
 *	count:	an number of items
 *
 * Implicit output:
 *	ctx:	contains buffer with the has been marshaled data
 *
 * Return:
 *	condition code
 */
int	bencode_pack	(
		BENCODE_CTX_PACK *	ctx,
		BENCODE_ITEM	*	item
				)
{
int	status, i;

	ctx->level++;

	/*
	 * Run over one level
	 */
	for (i = 0; item->code; i++, item++)
		{
		$TRACE("level = %u, item #%u, item->code = %u, len = %u, ptr = %x", ctx->level, i, item->code, item->sz, item->ptr);

		switch	(item->code)
			{
			case	BENCODE$K_INT:
				if ( !(1 & (status = bencode_pack_int (ctx, item->ptr, item->sz))) )
					{
					$LOG(status, "bencode_pack_int(), level = %u", ctx->level);
					return	status;
					}
				break;

			case	BENCODE$K_STR:
				if ( !(1 & (status = bencode_pack_str (ctx, item->ptr, item->sz))) )
					{
					$LOG(status, "bencode_pack_str(), level = %u", ctx->level);
					return	status;
					}
				break;

			case	BENCODE$K_LIST:
			case	BENCODE$K_DICT:
				if ( ctx->dstlen < ctx->dstsz )
					ctx->dst[ctx->dstlen++] = item->code == BENCODE$K_LIST ? 'l' : 'd';
				else	return $LOG(STS$K_ERROR, "cannot add a dict/list's prefix, no free space in the buffer, level = %u", ctx->level);

				if ( !(1 & (status = bencode_pack(ctx, item->ptr))) )
					return	status;

				if ( ctx->dstlen < ctx->dstsz)
					ctx->dst[ctx->dstlen++] = 'e';
				else	return $LOG(STS$K_ERROR, "cannot add terminator, no free space in the buffer, level = %u", ctx->level);

				break;

			case	BENCODE$K_DENT:
				/* Put 'key' name */
				if ( !(1 & (status = bencode_pack_str(ctx, $ASCPTR(item->name), $ASCLEN(item->name)))) )
					return $LOG(STS$K_ERROR, "cannot add a dictionary's key[0:%u] = '%.*s', level = %u",
						$ASCLEN(&item->ptr), $ASC(&item->ptr), ctx->level);

				if ( !(1 & (status = bencode_pack(ctx, item->ptr))) )
					return	status;

				break;

			default:
				return	$LOG(STS$K_ERROR, "level = %u, item #%u, item->code = %u, len = %u, ptr = %x", ctx->level, i, item->code, item->sz, item->ptr);

			}

		}

	return	STS$K_SUCCESS;
}

#if	0
int	bencode_test	(void)
{

}
#endif
