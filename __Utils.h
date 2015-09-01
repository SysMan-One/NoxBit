#ifdef WIN32
	#pragma once
	#define WIN32_LEAN_AND_MEAN             // Exclude rarely-used stuff from Windows headers
#endif

/*
**  Abstract: An API declaration for the StarLet$Utils stuff ...
**
**  Author: Ruslan R. Laishev
**
**  Creation date: 20-AUG-2015
**
**  Modification history:
**
**	21-AUG-201	RRL	Added $ISINRANGE macro &  routine.
**
**
*/

#ifndef	__STARLET$UTILS__
#define __STARLET$UTILS__	1

#ifdef __cplusplus
extern "C" {
#endif






/* Return minimal value from two given integers		*/
#define	$MIN(x, y)       ( (x > y)?y:x )


/* Return maximal value from two given integers		*/
#define	$MAX(x, y)       ( (x < y)?y:x )

/* Return a result of checking value in the given range, 0 - out of range, 1 - is in range */
static int __starlet$isinrange (int x, int __min__, int __max__ )
{
int	left = $MIN(__min__, __max__) , right = $MAX(__min__, __max__);

	return ( (x < left) || ( x > right ) ) ? 0 : 1;
}

/* Return value bound to left or right border	*/
#define	$ISINRANGE(x, __min__, __max__)	__starlet$isinrange(x, __min__, __max__)


/* Return value bound to left or right border	*/
static int __starlet$range (int x, int	__min__, int __max__ )
{
int	left = $MIN(__min__, __max__) , right = $MAX(__min__, __max__);

	x = $MAX(x, left);
	x = $MIN(x, right);

	return	x;
}

/* Return value bound to left or right border	*/
#define	$RANGE(x, __min__, __max__)	__starlet$range(x, __min__, __max__)


/* Tracing facility	*/
void	starlet$trace	(const char *fmt, const char *func, unsigned line, ...);

#ifdef	__TRACE__
	#define $TRACE(fmt, ...)	starlet$trace(fmt, __FUNCTION__, __LINE__ , __VA_ARGS__)
#else
	#define $TRACE(fmt, ...)	;
#endif

/* Logging facility	*/
#define STS$K_WARN	0
#define STS$K_SUCCESS	1
#define STS$K_ERROR	2
#define STS$K_INFO	3
#define STS$K_FATAL	4
#define STS$K_UNDEF	5

unsigned	starlet$log	(unsigned severity, const char *fmt, ...);
unsigned	starlet$logd	(unsigned severity, const char *fmt, const char *func, unsigned line, ...);

#ifdef	_DEBUG
	#define $LOG(severity, fmt, ...)	starlet$logd(severity, fmt, __FUNCTION__, __LINE__ , __VA_ARGS__)
#else
	#define $LOG(severity, fmt, ...)	starlet$log(severity, fmt, __VA_ARGS__)
#endif

/* Counted (length-byte-prefixed) ASCII string, see VMS's ASCIC */
typedef	struct _asc
{
	unsigned char	len;
	char	sts[255];

} ASC;

/* Initialize an ASCIC structure by given string	*/
#define $ASCINI(a)	(unsigned char)sizeof(a)-1,(a)
#define $ASCLEN(a)	(a.len)
#define $ASCPTR(a)	(a.sts)
#define	$ASC(a)		(a.len),(a.sts)
#define	$ASCP(a)	(((ASC *) a)->len),(((ASC *) a)->sts)

#define	$DUMPHEX(s,l)	__starlet$dumphex(__FUNCTION__, __LINE__ , s, l)
void	__starlet$dumphex	(const void *__fi, unsigned __li, const void *src, unsigned short srclen);

#ifdef __cplusplus
}
#endif


#endif	/*	__STARLET$UTILS__	*/
