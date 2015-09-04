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
**
**--
*/
#include	<string.h>

#include	"ssdef.h"
#include	"bencode.h"

#define		_DEBUG		/* Turn ON additional debuging output of the $LOG	*/
#define		__TRACE__	/* Enable $TRACE facility macro				*/
#include	"__Utils.h"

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
	if ( (len + ctx->dst + ctx->dstlen) > ctx->dstsz )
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
	if ( (len + srclen  + ctx->dst + ctx->dstlen) > ctx->dstsz )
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
 *++
 *  Description: Pack (encode by Bencod-ing) input dictionary element into the output buffer.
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

int	bencode_pack_intlist (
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

	/*
	 * Encode string's length
	 */
	len = sprintf(buf, "%u:", srclen);

	/*
	 * Check free spece in the output buffer
	 */
	if ( (len + srclen  + ctx->dst + ctx->dstlen) > ctx->dstsz )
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
