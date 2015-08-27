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
**
**
*/

#include	<stdio.h>
#include	<stdarg.h>
#include	<time.h>

#include	"__Utils.h"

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



const char severity[STS$K_UNDEF + 1][4] = { "-W-", "-S-", "-E-", "-I-", "-F-", "-?-"};


unsigned	starlet$log
			(
		unsigned	sev,
		const char *	fmt,
			...
			)

{
va_list arglist;
char	lfmt [256] = {"%02u-%02u-%04u %02u:%02u:%02u %3s: "}, out[1024];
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
		severity[sev]);

	va_start (arglist, fmt);
	olen += vsnprintf(out + olen, sizeof(out) - olen, fmt, arglist);
	va_end (arglist);

	puts(out);

	return	_sev;
}


unsigned	starlet$logd
			(
		unsigned	sev,
		const char *	fmt,
		const char *	__fi,
		unsigned	__li,
			...
			)

{
va_list arglist;
char	lfmt [256] = {"%02u-%02u-%04u %02u:%02u:%02u [%s\\%06.6u]%3s: "}, out[1024];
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
		__fi, __li, severity[sev]);

	va_start (arglist, __li);
	olen += vsnprintf(out + olen, sizeof(out) - olen, fmt, arglist);
	va_end (arglist);

	puts(out);

	return	_sev;
}
