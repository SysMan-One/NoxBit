/*
**  Abstract: Utility routines
**
**  Author: Ruslan R. Laishev
**
**  Creation date: 20-AUG-2015
**
**  Modification history:
**
**	25-AUG-2015	RRL	Restored from memory after deletion.
**	 1-SEP-2015	RRL	Added startlet$dumphex().
**
**
*/

#include	<stdio.h>
#include	<stdarg.h>
#include	<time.h>
#include	<ctype.h>

#include	"StarLet.h"


/*
 *++
 *  Description: dump byte array to sys$output in hex
 *
 *--
 */
void	__starlet$dumphex	(
		const void *	__fi,
		unsigned	__li,
		const void *	src,
		unsigned short	srclen
			)
{
char	lfmt [256] = {"%02u-%02u-%04u %02u:%02u:%02u [%s\\%06.6u]"},
	out[128];
unsigned char *srcp = src, low, high;
unsigned olen, i, j;
struct tm *tm_ptr;
time_t now;

	/*
	** Out to buffer "DD-MM-YYYY HH:MM:SS.msec [<function>\<line>]" prefix
	*/
	time(&now);
	tm_ptr = localtime(&now);

	olen = sprintf (out, lfmt,
		tm_ptr->tm_mday, tm_ptr->tm_mon + 1, 1900+tm_ptr->tm_year,
		tm_ptr->tm_hour, tm_ptr->tm_min, tm_ptr->tm_sec,
		__fi, __li);

	puts(out);

	memset(out, ' ', sizeof(out));

	/*
	** Format variable part of string line
	*/
	for (i = 0; i < ((srclen / 16));  i++)
		{
		sprintf(out, "\t+%02x  ", i * 16);
		memset(out + 6, ' ', sizeof(out) - 6);

		for (j = 0; j < 16; j++, srcp++)
			{
			high = (*srcp) >> 4;
			low = (*srcp) & 0x0f;

			out[6 + j * 3] = high + ((high < 10) ? '0' : 'a' - 10);
			out[6 + j * 3 + 1] = low + ((low < 10) ? '0' : 'a' - 10);

			out[6 + 16*3 + 2 + j] = isprint(*srcp) ? *srcp : '.';
			}

		out[sizeof(out)] = '\0';
		puts (out);
		}

	if ( srclen % 16 )
		{
		sprintf(out, "\t+%02x  ", i * 16);
		memset(out + 6, ' ', sizeof(out) - 6);

		for (j = 0; j < srclen % 16; j++, srcp++)
			{
			high = (*srcp) >> 4;
			low = (*srcp) & 0x0f;

			out[6 + j * 3] = high + ((high < 10) ? '0' : 'a' - 10);
			out[6 + j * 3 + 1] = low + ((low < 10) ? '0' : 'a' - 10);

			out[6 + 16*3 + 2 + j] = isprint(*srcp) ? *srcp : '.';
			}

		out[sizeof(out)] = '\0';
		puts (out);
		}

}



/*
 *++
 *  Description: print to sys$output a programm trace information, supposed to be caled from
 *		$TRACE 	macro.
 *
 *--
 */

void	starlet$trace	(
		const char *	fmt,
		const char *	__fi,
		unsigned	__li,
			...
			)
{
va_list arglist;
char	lfmt [256] = {"%02u-%02u-%04u %02u:%02u:%02u [%s\\%06.6u] "}, out[1024];
unsigned olen;
struct tm *tm_ptr;
time_t now;

	/*
	** Out to buffer "DD-MM-YYYY HH:MM:SS.msec [<function>\<line>]" prefix
	*/
	time(&now);
	tm_ptr = localtime(&now);

	olen = sprintf (out, lfmt,
		tm_ptr->tm_mday, tm_ptr->tm_mon + 1, 1900+tm_ptr->tm_year,
		tm_ptr->tm_hour, tm_ptr->tm_min, tm_ptr->tm_sec,
		__fi, __li);

	/*
	** Format variable part of string line
	*/
	va_start (arglist, __li);
	olen += vsnprintf(out + olen, sizeof(out) - olen, fmt, arglist);
	va_end (arglist);

	puts (out);
}

const char severity[STS$K_UNDEF + 1][16] = { "-W-", "-S-", "-E-", "-I-", "-F-", "-?-"};

unsigned	starlet$log
			(
		const char *	fac,
		unsigned	sev,
		const char *	fmt,
			...
			)

{
va_list arglist;
char	lfmt [256] = "%02u-%02u-%04u %02u:%02u:%02u %s%3s", out[1024];
unsigned olen, _sev = sev;
struct tm *tm_ptr;
time_t now;

	/*
	** Some sanity check
	*/
	if ( !($ISINRANGE(sev, STS$K_WARN, STS$K_INFO)) )
		sev = STS$K_UNDEF;

	/*
	** Out to buffer "DD-MM-YYYY HH:MM:SS.msec [<function>\<line>]-E-:" prefix
	*/
	time(&now);
	tm_ptr = localtime(&now);

	olen = sprintf (out, lfmt,
		tm_ptr->tm_mday, tm_ptr->tm_mon + 1, 1900+tm_ptr->tm_year,
		tm_ptr->tm_hour, tm_ptr->tm_min, tm_ptr->tm_sec,
		fac, severity[sev]);

	va_start (arglist, fmt);
	olen += vsnprintf(out + olen, sizeof(out) - olen, fmt, arglist);
	va_end (arglist);

	puts(out);

	return	_sev;
}


unsigned	starlet$logd
			(
		const char *	fac,
		unsigned	sev,
		const char *	fmt,
		const char *	__fi,
		unsigned	__li,
			...
			)

{
va_list arglist;
char	lfmt [256] = {"%02u-%02u-%04u %02u:%02u:%02u [%s\\%06.6u] %s%3s"}, out[1024];
unsigned olen, _sev = sev;
struct tm *tm_ptr;
time_t now;

	/*
	** Some sanity check
	*/
	if ( !($ISINRANGE(sev, STS$K_WARN, STS$K_INFO)) )
		sev = STS$K_UNDEF;

	/*
	** Out to buffer "DD-MM-YYYY HH:MM:SS.msec [<function>\<line>]-E-:" prefix
	*/
	time(&now);
	tm_ptr = localtime(&now);

	olen = sprintf (out, lfmt,
		tm_ptr->tm_mday, tm_ptr->tm_mon + 1, 1900+tm_ptr->tm_year,
		tm_ptr->tm_hour, tm_ptr->tm_min, tm_ptr->tm_sec,
		__fi, __li, fac, severity[sev]);

	va_start (arglist, __li);
	olen += vsnprintf(out + olen, sizeof(out) - olen, fmt, arglist);
	va_end (arglist);

	puts(out);

	return	_sev;
}
