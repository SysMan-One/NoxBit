#define	__MODULE__	"STARLET"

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
**	11-SEP-2015	RRL	Some cosmetic changes, added some piece of routine's description.
**	16-SEP-2015	RRL	Fixed incorrect severity status validation in the starlet$log[d]() routines.
**	 7-OCT-2015	RRL	Added miliseconds in the timestamp, replace time() with clock_gettime ().
**	20-OCT-2015	RRL	Added __starlet$getparams (), OPTS to performs command line arguments parsing.
**	27-OCT-2015	RRL	Added additional check for length of the string parameters in the __starlet$getparams ();
**				added NUL byte at end ASC.sts.
**	29-OCT-2015	RRL	Adopted for Windows.
**	 3-NOV-2015	RRL	Changes to reduce warnings under M$ VC.
**	12-NOV-2015	RRL	Added processingf of OPTS$K_PORT, OPTS$K_IP4 in the __starlet$getparams().
**	20-NOV-2015	RRL	Using inet_addr () instead of inet_aton() in the __starlet$getparams().
**	25-NOV-2015	RRL	Added __starlet$setlogfile () routine to set default file is supposed to be used for
**				output in the $TRACE/$LOG/$DUMPHEX routines;
**				changed $TRACE/$LOG/$DUMPHEX routines to use 'logoutput' global file handler.
**	27-NOV-2015	RRL	Added (stolen from VMS Source listings) __starlet$pattern_match().
**	 2-DEC-2015	RRL	Added TRUE/FALSE definitions for *ix environment.
**	18-DEC-2015	RRL	Fixed garbage output in the __starlet$dumphex ().
**	25-DEC-2015	RRL	Changed $log, $trace routines to printout module.
**	28-DEC-2015	RRL	Fixed bugs in the __starlet$pattern_match().
**	15-MAR-2016	RRL	Added definition of the __starlet$readparams () - read parameters from a given file.
**				_starlet$trim() - removes leading and trailing spaces or tabs.
**	25-MAR-2016	RRL	Added __starlet$readconfig() to process options from a given file;
**				added new OPTS$K_CONF option to mark a configuration file to be processed recursively.
**
**
*/


#ifdef	WIN32
#include	<windows.h>
#include	<winsock.h>
#include	<sys/timeb.h>

#define _CRT_SECURE_NO_WARNINGS	1

#endif

#include	<stdio.h>
#include	<stdarg.h>
#include	<time.h>
#include	<ctype.h>
#include	<string.h>
#include	<stdlib.h>
#include	<errno.h>
#include	<ctype.h>



#ifndef	WIN32
#include	<arpa/inet.h>
#include	<pthread.h>
#include	<execinfo.h>
#else
	#define	pthread_self()	(0xDEADBEEF)
#endif

#ifndef	__TRACE__
#define		__TRACE__	/* Enable $TRACE facility macro				*/
#endif

#include	"StarLet.h"


#ifndef	WIN32
#pragma GCC diagnostic push
#pragma GCC diagnostic ignored  "-Wparentheses"
#endif



FILE	*logoutput = NULL;	/* Default descriptor for default output device		*/


/*
 *
 *  Description: processing command line arguments to extract parameters according of options table;
 *		performs basic syntax checking, copy options values to local storage for using at run-time.
 *  Input:
 *	argc:	an argument count
 *	argv:	an array of command line options
 *	opts:	options' table, address of array terminated by 'NUL' entry
 *
 *  Output:
 *	fills the 'runparams' vector by option
 *
 *  Return:
 *	SS$_NORMAL
 *
 */
int	__starlet$readparams	(
			int	argc,
			char *	argv[],
			OPTS *	opts
			)
{
int	i;
FILE	*finp = stdin;
size_t	argslen;
char	*argp, *valp;
OPTS	*optp;
char	buf[132];

	/*
	 * Is the configuration file has been specified ?
	 */
	if ( argc == 2 )
		{
		//$TRACE ("Try to open input file '%s'", argv[1]);

		if ( ! (finp = fopen(argv[1], "r")) )
			return	$LOG(STS$K_FATAL, "Error open file '%s', errno = ", argv[1], errno);
		}

	/*
	* We expect to see opts in form: -<options_name>=<options_value>
	*/
	for ( i = 1; fgets(buf, sizeof(buf), finp); i++ )
		{
		if ( !__starlet$uncomment(buf, strlen(buf), '!') )
			continue;

		if ( !__starlet$trim(buf, strlen(buf)) )
			continue;

		//$TRACE("Processing line #%u: '%s'", i, buf);

		if ( (*(argp = buf) != '-') && (*(argp = buf) != '/') )
			{
			$LOG(STS$K_ERROR, "Option must be started with a '-', skip : '%s'", buf);
			continue;
			}

		if ( valp = strchr(++argp, '=') )
			{
			argslen = valp - argp;
			valp++;
			}
		else	{
			argslen = strlen(argp);
			valp = NULL;
			}

		/*
		* Compare a given from command line option name against options list,
		* we expect that options list is terminated by zero-length entry
		*/
		for (optp = opts; $ASCLEN(&optp->name); optp++)
			{
//			$TRACE("argp[0:%u]='%.*s' vs optp.name[0:%u]='%.*s'", argslen, argslen, argp,
//				$ASCLEN(&optp->name), $ASC(&optp->name) );


#if WIN32
			if ( !(_strnicmp (argp, $ASCPTR(&optp->name), $MIN(argslen, $ASCLEN(&optp->name)))) )
#else
			if ( !(strncasecmp (argp, $ASCPTR(&optp->name), $MIN(argslen, $ASCLEN(&optp->name)))) )
#endif

				break;
			}

		if ( !$ASCLEN(&optp->name) )
			{
			$LOG(STS$K_ERROR, "Skip unrecognized option: '%s'", argv[i]);
			continue;
			}

		switch ( optp->type )
			{
			case	OPTS$K_PORT:
				* ((unsigned short  *) optp->ptr) = (unsigned short) atoi(valp);
				break;

			case	OPTS$K_IP4:
#ifdef WIN32
				if ( ! ((*(long *) optp->ptr) =  inet_addr (valp)) )
#else
				if ( !inet_aton(valp, (struct in_addr *) optp->ptr) )
#endif
					$LOG(STS$K_ERROR, "Error conversion '%s' to IP4 address", valp);
				break;

			case	OPTS$K_OPT:
				* ((int *)optp->ptr) = 1;
//				$TRACE("%.*s=%s", $ASC(&optp->name), "ON");
				break;

			case	OPTS$K_INT:
				* ((int *) optp->ptr) = atoi(valp);
//				$TRACE("%.*s=%d", $ASC(&optp->name), * ((int *) optp->ptr));
				break;

			case	OPTS$K_STR:
				((ASC *)optp->ptr)->len  = (unsigned char) strnlen(valp, sizeof(((ASC *)optp->ptr)->sts));
				memcpy( ((ASC *)optp->ptr)->sts, valp, ((ASC *)optp->ptr)->len);
				((ASC *)optp->ptr)->sts[((ASC *)optp->ptr)->len] = '\0';
//				$TRACE("%.*s='%.*s'", $ASC(&optp->name), $ASC(optp->ptr));
				break;

			default:
				$LOG(STS$K_ERROR, "Unrecognized option's '%.*s' internal type : %x", $ASC(&optp->name), optp->type);
			}
		}


	for (optp = opts; $ASCLEN(&optp->name); optp++)
		{
		switch ( optp->type )
			{
			case	OPTS$K_PORT:
				$LOG(STS$K_INFO, "%.*s = %d (0x%04.4x)", $ASC(&optp->name),
					 *((unsigned short *) optp->ptr), *((unsigned short *) optp->ptr));
				break;

			case	OPTS$K_IP4:
				$LOG(STS$K_INFO, "%.*s = %s", $ASC(&optp->name), inet_ntoa( *((struct in_addr *) optp->ptr)) );
				break;

			case	OPTS$K_OPT:
				$LOG(STS$K_INFO, "%.*s = %s", $ASC(&optp->name), * ((int *)optp->ptr) ? "ON" : "OFF");
				break;

			case	OPTS$K_INT:
				$LOG(STS$K_INFO, "%.*s = %d (0x%x)", $ASC(&optp->name), *((int *) optp->ptr), *((int *) optp->ptr));
				break;

			case	OPTS$K_STR:
				$LOG(STS$K_INFO, "%.*s[0:%u] ='%.*s'", $ASC(&optp->name), ((ASC *)optp->ptr)->len, $ASC(optp->ptr));
				break;
			}
		}


	if ( finp != stdin )
		fclose(finp);


	return	STS$K_SUCCESS;
}





/*
 *
 *  Description: processing command line arguments to extract parameters according of options table;
 *		performs basic syntax checking, copy options values to local storage for using at run-time.
 *  Input:
 *	fconf:	A configuration file to be processed
 *	opts:	options' table, address of array terminated by 'NUL' entry
 *
 *  Output:
 *	fills the 'runparams' vector by option
 *
 *  Return:
 *	SS$_NORMAL
 *
 */
int	__starlet$readconfig	(
			char *	fconf,
			OPTS *	opts
			)
{
int	i;
FILE	*finp = stdin;
size_t	argslen;
char	*argp, *valp;
OPTS	*optp;
char	buf[256];

	/*
	 * Is the configuration file has been specified ?
	 */
	if ( fconf && (*fconf) )
		{
		if ( !(finp = fopen(fconf, "r")) )
			return	$LOG(STS$K_FATAL, "Error open file '%s', errno = %d", fconf, errno);
		}

	/*
	* We expect to see opts in form: -<options_name>=<options_value>
	*/
	for ( i = 1; fgets(buf, sizeof(buf), finp); i++ )
		{
		if ( !__starlet$uncomment(buf, strlen(buf), '!') )
			continue;

		if ( !__starlet$trim(buf, strlen(buf)) )
			continue;

		//$TRACE("Processing line #%u: '%s'", i, buf);

		if ( (*(argp = buf) != '-') && (*(argp = buf) != '/') )
			{
			$LOG(STS$K_ERROR, "Option must be started with a '-', skip : '%s'", buf);
			continue;
			}

		if ( valp = strchr(++argp, '=') )
			{
			argslen = valp - argp;
			valp++;
			}
		else	{
			argslen = strlen(argp);
			valp = NULL;
			}

		/*
		* Compare a given from command line option name against options list,
		* we expect that options list is terminated by zero-length entry
		*/
		for (optp = opts; $ASCLEN(&optp->name); optp++)
			{
//			$TRACE("argp[0:%u]='%.*s' vs optp.name[0:%u]='%.*s'", argslen, argslen, argp,
//				$ASCLEN(&optp->name), $ASC(&optp->name) );


#if WIN32
			if ( !(_strnicmp (argp, $ASCPTR(&optp->name), $MIN(argslen, $ASCLEN(&optp->name)))) )
#else
			if ( !(strncasecmp (argp, $ASCPTR(&optp->name), $MIN(argslen, $ASCLEN(&optp->name)))) )
#endif

				break;
			}

		if ( !$ASCLEN(&optp->name) )
			{
			$LOG(STS$K_ERROR, "Skip unrecognized option: '%s'", argp);
			continue;
			}

		switch ( optp->type )
			{
			case	OPTS$K_PORT:
				* ((unsigned short  *) optp->ptr) = (unsigned short) atoi(valp);
				break;

			case	OPTS$K_IP4:
#ifdef WIN32
				if ( ! ((*(long *) optp->ptr) =  inet_addr (valp)) )
#else
				if ( !inet_aton(valp, (struct in_addr *) optp->ptr) )
#endif
					$LOG(STS$K_ERROR, "Error conversion '%s' to IP4 address", valp);
				break;

			case	OPTS$K_OPT:
				* ((int *)optp->ptr) = 1;
//				$TRACE("%.*s=%s", $ASC(&optp->name), "ON");
				break;

			case	OPTS$K_INT:
				* ((int *) optp->ptr) = atoi(valp);
//				$TRACE("%.*s=%d", $ASC(&optp->name), * ((int *) optp->ptr));
				break;

			case	OPTS$K_STR:
				((ASC *)optp->ptr)->len  = (unsigned char) strnlen(valp, sizeof(((ASC *)optp->ptr)->sts));
				memcpy( ((ASC *)optp->ptr)->sts, valp, ((ASC *)optp->ptr)->len);
				((ASC *)optp->ptr)->sts[((ASC *)optp->ptr)->len] = '\0';
//				$TRACE("%.*s='%.*s'", $ASC(&optp->name), $ASC(optp->ptr));
				break;

			default:
				$LOG(STS$K_ERROR, "Unrecognized option's '%.*s' internal type : %x", $ASC(&optp->name), optp->type);
			}
		}


	for (optp = opts; $ASCLEN(&optp->name); optp++)
		{
		switch ( optp->type )
			{
			case	OPTS$K_PORT:
				$LOG(STS$K_INFO, "%.*s = %d (0x%04.4x)", $ASC(&optp->name),
					 *((unsigned short *) optp->ptr), *((unsigned short *) optp->ptr));
				break;

			case	OPTS$K_IP4:
				$LOG(STS$K_INFO, "%.*s = %s", $ASC(&optp->name), inet_ntoa( *((struct in_addr *) optp->ptr)) );
				break;

			case	OPTS$K_OPT:
				$LOG(STS$K_INFO, "%.*s = %s", $ASC(&optp->name), * ((int *)optp->ptr) ? "ON" : "OFF");
				break;

			case	OPTS$K_INT:
				$LOG(STS$K_INFO, "%.*s = %d (0x%x)", $ASC(&optp->name), *((int *) optp->ptr), *((int *) optp->ptr));
				break;

			case	OPTS$K_STR:
				$LOG(STS$K_INFO, "%.*s[0:%u] ='%.*s'", $ASC(&optp->name), ((ASC *)optp->ptr)->len, $ASC(optp->ptr));
				break;
			}
		}


	if ( finp != stdin )
		fclose(finp);


	return	STS$K_SUCCESS;
}





/*
 *
 *  Description: processing command line arguments to extract parameters according of options table;
 *		performs basic syntax checking, copy options values to local storage for using at run-time.
 *  Input:
 *	argc:	an argument count
 *	argv:	an array of command line options
 *	opts:	options' table, address of array terminated by 'NUL' entry
 *
 *  Output:
 *	fills the 'runparams' vector by option
 *
 *  Return:
 *	SS$_NORMAL
 *
 */
int	__starlet$getparams	(
			int	argc,
			char *	argv[],
			OPTS *	opts
			)
{
int	i;
size_t	argslen;
char	*argp, *valp;
OPTS	*optp;

	/*
	* We expect to see opts in form: -<options_name>=<options_value>
	*/
	for ( i = 1; i < argc; i++ )
		{
//		$TRACE("Processing argument #%u/%u = '%s'", i, argc, argv[i]);

		if ( (*(argp = argv[i]) != '-') && (*(argp = argv[i]) != '/') )
			{
			$LOG(STS$K_ERROR, "Option must be started with a '-', skip : '%s'", argv[i]);
			continue;
			}

		if ( valp = strchr(++argp, '=') )
			{
			argslen = valp - argp;
			valp++;
			}
		else	{
			argslen = strlen(argp);
			valp = NULL;
			}

		/*
		* Compare a given from command line option name against options list,
		* we expect that options list is terminated by zero-length entry
		*/
		for (optp = opts; $ASCLEN(&optp->name); optp++)
			{
//			$TRACE("argp[0:%u]='%.*s' vs optp.name[0:%u]='%.*s'", argslen, argslen, argp,
//				$ASCLEN(&optp->name), $ASC(&optp->name) );


#if WIN32
			if ( !(_strnicmp (argp, $ASCPTR(&optp->name), $MIN(argslen, $ASCLEN(&optp->name)))) )
#else
			if ( !(strncasecmp (argp, $ASCPTR(&optp->name), $MIN(argslen, $ASCLEN(&optp->name)))) )
#endif

				break;
			}

		if ( !$ASCLEN(&optp->name) )
			{
			$LOG(STS$K_ERROR, "Skip unrecognized option: '%s'", argv[i]);
			continue;
			}

		switch ( optp->type )
			{
			case	OPTS$K_CONF:
				__starlet$readconfig (valp, opts);
				break;

			case	OPTS$K_PORT:
				* ((unsigned short  *) optp->ptr) = (unsigned short) atoi(valp);
				break;

			case	OPTS$K_IP4:
#ifdef WIN32
				if ( ! ((*(long *) optp->ptr) =  inet_addr (valp)) )
#else
				if ( !inet_aton(valp, (struct in_addr *) optp->ptr) )
#endif
					$LOG(STS$K_ERROR, "Error conversion '%s' to IP4 address", valp);
				break;

			case	OPTS$K_OPT:
				* ((int *)optp->ptr) = 1;
//				$TRACE("%.*s=%s", $ASC(&optp->name), "ON");
				break;

			case	OPTS$K_INT:
				* ((int *) optp->ptr) = atoi(valp);
//				$TRACE("%.*s=%d", $ASC(&optp->name), * ((int *) optp->ptr));
				break;

			case	OPTS$K_STR:
				((ASC *)optp->ptr)->len  = (unsigned char) strnlen(valp, sizeof(((ASC *)optp->ptr)->sts));
				memcpy( ((ASC *)optp->ptr)->sts, valp, ((ASC *)optp->ptr)->len);
				((ASC *)optp->ptr)->sts[((ASC *)optp->ptr)->len] = '\0';
//				$TRACE("%.*s='%.*s'", $ASC(&optp->name), $ASC(optp->ptr));
				break;

			default:
				$LOG(STS$K_ERROR, "Unrecognized option's '%.*s' internal type : %x", $ASC(&optp->name), optp->type);
			}
		}


	for (optp = opts; $ASCLEN(&optp->name); optp++)
		{
		switch ( optp->type )
			{
			case	OPTS$K_PORT:
				$LOG(STS$K_INFO, "%.*s = %d (0x%04.4x)", $ASC(&optp->name),
					 *((unsigned short *) optp->ptr), *((unsigned short *) optp->ptr));
				break;

			case	OPTS$K_IP4:
				$LOG(STS$K_INFO, "%.*s = %s", $ASC(&optp->name), inet_ntoa( *((struct in_addr *) optp->ptr)) );
				break;

			case	OPTS$K_OPT:
				$LOG(STS$K_INFO, "%.*s = %s", $ASC(&optp->name), * ((int *)optp->ptr) ? "ON" : "OFF");
				break;

			case	OPTS$K_INT:
				$LOG(STS$K_INFO, "%.*s = %d (0x%x)", $ASC(&optp->name), *((int *) optp->ptr), *((int *) optp->ptr));
				break;

			case	OPTS$K_STR:
				$LOG(STS$K_INFO, "%.*s[0:%u] ='%.*s'", $ASC(&optp->name), ((ASC *)optp->ptr)->len, $ASC(optp->ptr));
				break;
			}
		}

	return	STS$K_SUCCESS;
}


/*
 *++
 *  Description: dump byte array to sys$output in hex, is supposed to be called indirectly by $DUMPHEX macro.
 *
 * Input:
 *	__fi:	A file name or module name string
 *	__li:	Line number in the sourve file
 *	src:	A pointer to source buffer  do be dumped
 *	srclen:	A Length of the source buffer
 *
 * Output:
 *	NONE
 * Return:
 *	NONE
 *
 *--
 */
void	__starlet$dumphex	(
		char *	__fi,
		unsigned	__li,
		void *	src,
		unsigned short	srclen
			)
{
char	lfmt [256] = {"%02u-%02u-%04u %02u:%02u:%02u.%03u [%s\\%06.6u] Dump of %u octets follows:"}, out[80];
unsigned char *srcp = (unsigned char *) src, low, high;
int olen = 0, i, j;
struct tm *tm_ptr;
struct timespec now;

	/*
	** Out to buffer "DD-MM-YYYY HH:MM:SS.msec [<function>\<line>]" prefix
	*/
	____time(&now);
	tm_ptr = localtime((time_t *)&now);

	olen = sprintf (out, lfmt,
		tm_ptr->tm_mday, tm_ptr->tm_mon + 1, 1900 + tm_ptr->tm_year,
		tm_ptr->tm_hour, tm_ptr->tm_min, tm_ptr->tm_sec, now.tv_nsec/1000000,
		__fi, __li, srclen);

	/* Add <LF> at end of record*/
	out[olen++] = '\n';
	fwrite (out, olen , 1, logoutput ? logoutput : stdout);

	memset(out, ' ', sizeof(out));

	/*
	** Format variable part of string line
	*/
	for (i = 0; i < ((srclen / 16));  i++)
		{
		olen = sprintf(out, "\t+%04x:  ", i * 16);
		memset(out + olen, ' ', sizeof(out) - olen);

		for (j = 0; j < 16; j++, srcp++)
			{
			high = (*srcp) >> 4;
			low = (*srcp) & 0x0f;

			out[olen + j * 3] = high + ((high < 10) ? '0' : 'a' - 10);
			out[olen + j * 3 + 1] = low + ((low < 10) ? '0' : 'a' - 10);

			out[olen + 16*3 + 2 + j] = isprint(*srcp) ? *srcp : '.';
			}

		/* Add <LF> at end of record*/
		out[sizeof(out) - 1] = '\n';

		/* Write to file and flush buffer depending on severity level */
		fwrite (out, sizeof(out) , 1, logoutput ? logoutput : stdout);
		}

	if ( srclen % 16 )
		{
		olen = sprintf(out, "\t+%04x:  ", i * 16);
		memset(out + olen, ' ', sizeof(out) - olen);

		for (j = 0; j < srclen % 16; j++, srcp++)
			{
			high = (*srcp) >> 4;
			low = (*srcp) & 0x0f;

			out[olen + j * 3] = high + ((high < 10) ? '0' : 'a' - 10);
			out[olen + j * 3 + 1] = low + ((low < 10) ? '0' : 'a' - 10);

			out[olen + 16*3 + 2 + j] = isprint(*srcp) ? *srcp : '.';
			}

		/* Add <LF> at end of record*/
		out[sizeof(out) - 1] = '\n';

		/* Write to file and flush buffer depending on severity level */
		fwrite (out, sizeof(out) , 1, logoutput ? logoutput : stdout);
		}
}


/*
 *++
 *  Description: print to sys$output a programm trace information, supposed to be called from
 *		$TRACE 	macro.
 *
 * Input:
 *	fmt:	A format string
 *	__fi:	A file name or module name string
 *	__li:	Line number in the source file
 *	...	Format string arguments
 * Output:
 *	NONE
 * Return:
 *	NONE
 *
 *--
 */

void	starlet$trace	(
		const char *	fmt,
		const char *	__mod,
		const char *	__fi,
		unsigned	__li,
			...
			)
{
va_list arglist;
char	lfmt [256] = {"%02u-%02u-%04u %02u:%02u:%02u.%03u [%08x %s\\%06.6u] "},
	mfmt [256] = {"%02u-%02u-%04u %02u:%02u:%02u.%03u [%08x %s\\%s\\%06.6u] "},
	out[1024];
unsigned olen;
struct tm *tm_ptr;
struct timespec now;

	/*
	** Out to buffer "DD-MM-YYYY HH:MM:SS.msec [<function>\<line>]" prefix
	*/
	____time(&now);
	tm_ptr = localtime((time_t *) &now);

	olen = __mod
		? sprintf (out, mfmt, tm_ptr->tm_mday, tm_ptr->tm_mon + 1, 1900+tm_ptr->tm_year,
		tm_ptr->tm_hour, tm_ptr->tm_min, tm_ptr->tm_sec, now.tv_nsec/1000000,
		pthread_self(), __mod, __fi, __li)
		: sprintf (out, lfmt, tm_ptr->tm_mday, tm_ptr->tm_mon + 1, 1900+tm_ptr->tm_year,
			tm_ptr->tm_hour, tm_ptr->tm_min, tm_ptr->tm_sec, now.tv_nsec/1000000,
		pthread_self(), __fi, __li);


	/*
	** Format variable part of string line
	*/
	va_start (arglist, __li);
	olen += vsnprintf(out + olen, sizeof(out) - olen, fmt, arglist);
	va_end (arglist);

	/* Add <LF> at end of record*/
	out[olen++] = '\n';

	/* Write to file and flush buffer */
	fwrite (out, olen , 1, logoutput ? logoutput : stdout);
	fflush (logoutput);
}

/*
 *
 */
const char severity[STS$K_UNDEF + 1][16] = { "-W:", "-S:", "-E:", "-I:", "-F:", "-?:"};

unsigned	starlet$log
			(
		const char *	fac,
		unsigned	sev,
		const char *	fmt,
			...
			)

{
va_list arglist;
char	lfmt [256] = "%02u-%02u-%04u %02u:%02u:%02u.%03u %08x %%%s%3s", out[1024];
unsigned olen, _sev = sev;
struct tm *tm_ptr;
struct timespec now;

	/*
	** Some sanity check
	*/
	if ( !($ISINRANGE(sev, STS$K_WARN, STS$K_FATAL)) )
		sev = STS$K_UNDEF;

	/*
	** Out to buffer "DD-MM-YYYY HH:MM:SS.msec [<function>\<line>]<FAC>-E:" prefix
	*/
	____time(&now);
	tm_ptr = localtime((time_t *)&now);

	olen = sprintf (out, lfmt,
		tm_ptr->tm_mday, tm_ptr->tm_mon + 1, 1900+tm_ptr->tm_year,
		tm_ptr->tm_hour, tm_ptr->tm_min, tm_ptr->tm_sec, now.tv_nsec/1000000,
		pthread_self(), fac, severity[sev]);

	va_start (arglist, fmt);
	olen += vsnprintf(out + olen, sizeof(out) - olen, fmt, arglist);
	va_end (arglist);

	/* Add <LF> at end of record*/
	out[olen++] = '\n';

	/* Write to file and flush buffer depending on severity level */
	fwrite (out, olen , 1, logoutput ? logoutput : stdout);

	if ( _sev != STS$K_SUCCESS )
		fflush (logoutput);

	return	_sev;
}


unsigned	starlet$logd
			(
		const char *	fac,
		unsigned	sev,
		const char *	fmt,
		const char *	__mod,
		const char *	__fi,
		unsigned	__li,
			...
			)

{
va_list arglist;
char	lfmt [256] = {"%02u-%02u-%04u %02u:%02u:%02u.%03u [%08x %s\\%06.6u] %%%s%3s"},
	mfmt [256] = {"%02u-%02u-%04u %02u:%02u:%02u.%03u [%08x %s\\%s\\%06.6u] %%%s%3s"},
	out[1024];
unsigned olen, _sev = sev;
struct tm *tm_ptr;
struct timespec now;

	/*
	** Some sanity check
	*/
	if ( !($ISINRANGE(sev, STS$K_WARN, STS$K_FATAL)) )
		sev = STS$K_UNDEF;

	/*
	** Out to buffer "DD-MM-YYYY HH:MM:SS.msec [<function>\<line>]-E-:" prefix
	*/
	____time(&now);
	tm_ptr = localtime((time_t *)&now);

	olen = __mod
		? sprintf (out, mfmt, tm_ptr->tm_mday, tm_ptr->tm_mon + 1, 1900+tm_ptr->tm_year,
			tm_ptr->tm_hour, tm_ptr->tm_min, tm_ptr->tm_sec, now.tv_nsec/1000000,
			pthread_self(), __mod, __fi, __li, fac, severity[sev])
		: sprintf (out, lfmt, tm_ptr->tm_mday, tm_ptr->tm_mon + 1, 1900+tm_ptr->tm_year,
			tm_ptr->tm_hour, tm_ptr->tm_min, tm_ptr->tm_sec, now.tv_nsec/1000000,
			pthread_self(), __fi, __li, fac, severity[sev]);

	va_start (arglist, __li);
	olen += vsnprintf(out + olen, sizeof(out) - olen, fmt, arglist);
	va_end (arglist);

	/* Add <LF> at end of record*/
	out[olen++] = '\n';

	/* Write to file and flush buffer depending on severity level */
	fwrite (out, olen , 1, logoutput ? logoutput : stdout);

	if ( _sev != STS$K_SUCCESS )
		fflush (logoutput);
	return	_sev;
}

/*
 * Description: Open a file to be used as default output file for $TRACE/$LOG/$DUMPHEX routines.
 *		File will be opene in shared for read and append mode!
 *
 *  Input:
 *	logfile:	a log file name string, ASCIZ
 *
 *  Implicit output:	global logoutput variable
 *
 *  Return:
 *	condition status, see STS$ constants
 */
int	__starlet$setlogfile	(
		const char *	logfile
				)
{
	if ( !logfile )
		return	STS$K_SUCCESS;

	if ( !*logfile)
		return	STS$K_SUCCESS;

	if ( logoutput = fopen(logfile, "a") )
		return $LOG(STS$K_SUCCESS, "Log file '%s' has been opened.", logfile);

	return	$LOG(STS$K_ERROR, "Error opening log file '%s', errno = %d.", logfile, errno);
}




/*
	http://starlet.deltatelecom.ru/ovms82src/debug/lis/strings.lis

				Source Listing                  19-NOV-2004 08:39:18  Compaq C V6.5-001-48BCD           Page 42
								 4-MAR-2003 15:31:10  $1$DGA1016:[DEBUG_2.SRC]STRINGS.C;1
*/

/*++***********************************************************************/
/*
 * FUNCTION : C_STR$pattern_match
 *
 * FUNCTIONALITY :
 *  This function is passed a pattern and a string to match against the
 *  pattern.  The pattern may contain wildcards (*,%), where '*' matches
 *  0 or more occurrences of anything, and '%' matches any one character.
 *  In addition, a '\' in the pattern string will translate the next
 *  character as literal.  This is a recursive routine.
 *
 * COMMUNICATION :
 *
 *  PROTOTYPE/PARAMETERS :
 *      (see below)
 *
 *  RETURN VALUE :
 *      int : success or failure
 *
 *  ERROR HANDLING :
 *
 * ALGORITHM :
 *  establish a pointer to the first character in the magic string
 *  and a pointer to the first character in the text string.
 *
 *   while there are still characters:
 *    If the current character in the magic string is not a wild card
 *    and they are different, then declare it a mismatch.  If they
 *    point to identical characters, then advance each pointer by one
 *    and go aroung the loop again.
 *
 *    If the magic string pointer points at a WILD_PERCENT, then advance
 *    both pointers, regardless of what's in the test string.
 *
 *    If the magic pointer points to WILD_STAR, then try matching the
 *    rest of the magic string at each character position in the text
 *    string by calling C_STR$pattern_match (i.e. this function)
 *    recursively.  If any of those succeed then declare this one a success.
 *
 * CAVEATS :
 *  (1) pattern$ is assumed to be preprocessed, i.e, * replaced by WILD_STAR,
 *     '%' replaced by WILD_PERCENT, '\<character>' by '<character>', etc.
 *
 *  (2) str$, however, is LITERAL, ie, it does not have wildcards or
 *      '\<character>', etc.  *, %, and \ are given no special treatment.
 *
 * HISTORY :
 *
 *  V0 - V7
 *
 *  12-JUL-89   A. Seigel
 *      (1) Created this function.
 *
 *  11-SEP-89   A. Seigel
 *      (1) Fixed bug with literals (\) in pattern$.
 *

		       Source Listing                  19-NOV-2004 08:39:18  Compaq C V6.5-001-48BCD           Page 43
							4-MAR-2003 15:31:10  $1$DGA1016:[DEBUG_2.SRC]STRINGS.C;1

 *  V8
 *
 *  24-MAY-1990        J. Bell
 *      (1) ANSI-ized declaration.
 *
 *
 *	27-NOV-2015	RRL	Some reformating.
 */
/*--***********************************************************************/

#define WILD_PERCENT	'%'
#define WILD_STAR	'*'

#ifndef	FALSE
#define	FALSE	0
#endif

#ifndef	TRUE
#define	TRUE	1
#endif


int	__starlet$pattern_match	(
		char	*	str$,        /* A LITERAL string to match */
		char	*	pattern$     /* Pattern, with potential wildcards (*,%) to * match the string.*/
				)
{
int done = FALSE, matched_to_eos = FALSE;

	while((*pattern$ != '\0') && (!done) && ( ((*str$=='\0') && ( (*pattern$==WILD_STAR)) ) || (*str$!='\0')) )
		{
		switch (*pattern$)
			{
			case WILD_STAR:
				pattern$++;
				matched_to_eos=FALSE;
				while ( (*str$ != '\0') && (! ( matched_to_eos = __starlet$pattern_match( str$++, pattern$))));

				if ( matched_to_eos )
					{
					while (*str$ != '\0') str$++;
					while (*pattern$ != '\0') pattern$++;
					}
				break;

			case WILD_PERCENT:
				pattern$++;
				str$++;
				break;

			/* case '\\':*/
			/* pattern$++;*/

			default:
				if (*str$ == *pattern$)
					{
					str$++;
					pattern$++;
					}
				else done = TRUE;
			}
		}

	while (*pattern$ == WILD_STAR) pattern$++;

	return ( (*str$ == '\0') && (*pattern$ == '\0') );


}
/******************* end of C_STR$pattern_match *******************/


#ifndef	WIN32

void	__starlet$traceback	(char *expr, int cond)
{
int j, nptrs;
    #define SIZE 100
void *buffer[100];
char **strings;

	if ( !cond )
		return;

	nptrs = backtrace(buffer, SIZE);
	fprintf(stderr, "Breake on condition '%s', depth = %d", expr, nptrs);

	if ( !(strings = backtrace_symbols(buffer, nptrs)) )
		{
		perror("backtrace_symbols");
		exit(EXIT_FAILURE);
		}

	for (j = 0; j < nptrs; j++)
		fprintf(stderr, "\t%s\n", strings[j]);

	exit(EXIT_FAILURE);
}
#endif



#ifndef	WIN32
#pragma GCC diagnostic pop
#endif



#if __STARLET_DEBUG__


OPTS	opts [] = {
		OPTS_NULL
};


#define	IOBUFSZ		4096		/* A size of single buffer			*/
#define	IOBUFCNT	4096		/* A total number of buffers			*/

struct _stm_buf				/* One item of Stream buffer			*/
{
	ENTRY	links;			/* Left, right links, used by queue macros	*/
	int	len;			/* Actual length of data in the buffer		*/
	int	ref;			/* Count of reference				*/
	char buf[IOBUFSZ];		/* Buffer itself				*/
} _stm_buf_area[IOBUFCNT];		/* We declare a static buffers area		*/

QUEUE	free_bufs = QUEUE_INITIALIZER,
	busy_bufs = QUEUE_INITIALIZER;


DWORD WINAPI worker_f2b (void *arg)
{
int	status, count, i;
struct _stm_buf	* sbuf;

	$LOG(STS$K_INFO, "tid : %08x running ...", GetCurrentThreadId());

	for (i = 0; i < 10000 * 500; i++)
		{
		if ( !(i %  10000) )
			$LOG(STS$K_INFO, "tid:%08x, iteration %d", GetCurrentThreadId(), i);

		if ( !(1 & (status = $REMQHEAD(&free_bufs, &sbuf, &count))) )
			{
			$LOG(STS$K_ERROR, "$REMQHEAD() ->  %d, count = %d", status, count);
			continue;
			}

		if ( !sbuf )
			$LOG(STS$K_FATAL, "sbuf == NULL");


		if ( !(1 & (status = status = $INSQTAIL(&busy_bufs, sbuf, &count))) )
			$LOG(STS$K_ERROR, "$INSQTAIL() ->  %d", status);
		}
}

DWORD WINAPI worker_b2f (void *arg)
{
	int	status, count, i;
	struct _stm_buf	* sbuf;

	$LOG(STS$K_INFO, "tid : %08x running ...", GetCurrentThreadId());

	for (i = 0; i < 10000 * 500; i++)
		{
		if ( !(i %  10000) )
			$LOG(STS$K_INFO, "tid:%08x, iteration %d", GetCurrentThreadId(), i);

		if ( !(1 & (status = $REMQHEAD(&busy_bufs, &sbuf, &count))) )
			{
			$LOG(STS$K_ERROR, "$REMQHEAD() ->  %d, count = %d", status, count);
			continue;
			}


		if ( !sbuf )
			$LOG(STS$K_FATAL, "sbuf == NULL");


		if ( !(1 & (status = status = $INSQTAIL(&free_bufs, sbuf, &count))) )
			$LOG(STS$K_ERROR, "$INSQTAIL() ->  %d", status);
		}
}



int	main (int argc, char *argv[])
{
int count, i;
HANDLE scan_tid;


	/*
	**
	*/
	i = __starlet$pattern_match("ch33---0010904935.torrent", "*.torrent");

	i = __starlet$pattern_match("Hello World!!!", "*llo*");




	__starlet$getparams(argc, argv, opts);
//	__starlet$setlogfile("logfile2.log");


	//InitializeSRWLock(&free_bufs.lock);


	for (i = 0; i < IOBUFCNT; i++)
		$INSQTAIL(&free_bufs, &_stm_buf_area[i], &count);



	for (i = 0; i <  32; i++)
		{
		if ( (scan_tid = CreateThread(NULL, 0, worker_f2b, NULL, 0, NULL)) == NULL )
			return $LOG(STS$K_ERROR, "Creation streaming thread was failed : %d", GetLastError());
		}


	for (i = 0; i <  32; i++)
		{
		if ( (scan_tid = CreateThread(NULL, 0, worker_b2f, NULL, 0, NULL)) == NULL )
			return $LOG(STS$K_ERROR, "Creation streaming thread was failed : %d", GetLastError());
		}

	WaitForSingleObject(scan_tid, INFINITE);

	return STS$K_SUCCESS;
}

#endif
