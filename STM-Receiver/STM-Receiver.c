/*
*++
*
*  Environment: Unix, OpenVMS, Windows
*
*  Abstract: Streaming-System project
*
*  Description: A command line utility to performs a receiving multimedia stream over HTTP,
*		accumulating in to a pool of files according control options; forms a torrent;
*
*
*  Author: Ruslan R. Laishev
*
*  Environment: M$ Windoze and other *ix-ish ...
*
*  Creation date: 20-AUG-2015
*
*  Usage:
*	$STM-Receiver <options list>
*	$STM-Receiver	-stmurl=http://185.74.221.226:3500/udp/235.0.0.160:1234
			-spool=/tmp/
			-chname="My First Channel"
			-cid=starlet
			-bitrate=512000
			-chunkdt=7
			-filedt=30
			-keep=59
			-trace
*
*
*  Modification history:
*
*	24-AUG-2015	RRL	Imported to the QT Creator.
*	27-AUG-2015	RRL	Added old files cleanup-er thread.
*	31-AUG-2015	RRL	Introduced filedt - a duration of mediastream in a single file;
*				now file size is allways aligned to chunk size boundary!!!
*	 2-AUG-2015	RRL	Added network I/O timeouts handling.
*	 4-AUG-2015	RRL	Added computing of the piece hashes on-the-fly,
*				added chunk's and file's duration validation to align single file size at
*				chunk's size boundary.
*	 7-SEP-2015	RRL	Change conpects: now we prepare : one videofragment - one torrent file.
*
*--
*/

#include	<stdio.h>
#include	<stdlib.h>
#include	<time.h>
#include	<string.h>


#if WIN32
	#include	<windows.h>
	#include	<WinSock.h>
#else
	#include	<arpa/inet.h>
	#include	<netinet/in.h>
	#include	<sys/socket.h>
	#include	<netdb.h>
	#include	<pthread.h>
	#include	<errno.h>
	#include	<fcntl.h>
	#include	<dirent.h>
	#include	<unistd.h>
	#include	<sys/select.h>
#endif

#include	"SHA1.h"

//#include	"libtorrent/lazy_entry.hpp"	/* Bit Torrent Library			*/

#define		_DEBUG		/* Turn ON additional debuging output of the $LOG	*/
#define		__TRACE__	/* Enable $TRACE facility macro				*/
#include	"StarLet.h"	/* StarLet$Utils ...					*/

#include	"bencode.h"


/*
 * Globals
 */
int	exit_flag = 0;		/* Global flag supposed to set when need to stop process correctly*/

#define	STMS$K_MINDELTA		7	/* Minimum time interval/duration	*/
#define	STMS$K_MAXFILES		128
#define	STMS$K_MAXCHUNKS	64

typedef struct	_runparams	{ /* A global configuration vector */
	ASC		spool,			/* A directory root to keep accumulated files	*/
			pref,			/* A multimedia files preffix			*/
			chname,			/* A channel readable name string		*/
			cid,			/* A channel id string, used internaly		*/
			stmurl;			/* An URI of source of videostream		*/

	unsigned	bitrate, chunksz,	/* A stream bitrate and chunk size in bytes	*/
			filesz,			/* A single file size = bitrate * filedt	*/
			trace;			/* Produce extensible diagnostic output		*/

	time_t		keep,			/* A time to keep stream			*/
			chunkdt,		/* A duration of video fragment in the chunk,	*/
						/* by another words a number of pieces in the	*/
						/* single  file.				*/
			filedt;			/* A stream duration keed in the single file	*/

	int		iochan;			/* A network I/O channel			*/

	char		hostname[128];		/* A host name and TCP-port number of the HTTP	*/
						/* stream source				*/
	unsigned short	port;

	ASC		uri;			/* A server side URI				*/
	} RUNPARAMS;

RUNPARAMS runparams = {
		{$ASCINI("/tmp")},
		{$ASCINI("$$$-")},
		{$ASCINI("UNDEF")},
		{$ASCINI("UNDEF")},
		{$ASCINI("UNDEF")},

		512000, 0,
		0,
		1,

		7*13, 7, 7*5,

		0,
		"",
		80,
		{$ASCINI("/")}
};

#define OPTS$K_INT	0		/* Integer parameter type		*/
#define OPTS$K_STR	1		/* Parameter is string			*/
#define OPTS$K_OPT	2		/* Presence - is ON, missing - - OFF	*/

struct opts	{
		char	name[16];	/* Options name				*/
		void *	ptr;		/* A pointer to buffer which will accept an option's value	*/
		size_t	sz;		/* A size of target buffer		*/
		int	type;		/* Value type, see OPTS$K_* constants	*/
	} optstbl [] = {
		{"stmurl",	&runparams.stmurl, sizeof(runparams.stmurl.sts),	OPTS$K_STR},
		{"spool",	&runparams.spool, sizeof(runparams.spool.sts),		OPTS$K_STR},
		{"pref",	&runparams.pref, sizeof(runparams.pref.sts),		OPTS$K_STR},
		{"chname",	&runparams.chname, sizeof(runparams.chname.sts),	OPTS$K_STR},
		{"cid",		&runparams.cid, sizeof(runparams.cid.sts),		OPTS$K_STR},
		{"bitrate",	&runparams.bitrate, sizeof(runparams.bitrate),		OPTS$K_INT},
		{"chunkdt",	&runparams.chunkdt, sizeof(runparams.chunkdt),		OPTS$K_INT},
		{"chunksz",	&runparams.chunksz, sizeof(runparams.chunksz),		OPTS$K_INT},
		{"keep",	&runparams.keep, sizeof(runparams.keep),		OPTS$K_INT},
		{"trace",	&runparams.trace, sizeof(runparams.trace),		OPTS$K_OPT},
		{"filedt",	&runparams.filedt, sizeof(runparams.filedt),		OPTS$K_INT},

};
const int optslen = sizeof(optstbl) / sizeof(optstbl[0]);

struct timeval	tmo = {13, 0}; /* Global network I/O timeout	*/

struct	entfname	{	/* Array to keep files and piece haseh in the current torrent	*/
	ENTRY	links;
	ASC	fname;				/* Filename	*/
	unsigned hashidx;
	char	hash[STMS$K_MAXCHUNKS] [SHA1HashSize];	/* Piece hashes	*/
} entfname [STMS$K_MAXFILES];

QUEUE	freeflist, busyflist;	/* Free and busy list of file entry	*/




const char _usage [] ={
	"$STM-Receiver <URI of video stream> <options list>\n"
};

int	usage	(void)
{
	puts(_usage);
	return	-1;
}


/*
 *  Description: check run-time parameters.
 *
 *  Implicit input:
 *	runparams:	a parameters vector
 *
 *  Output:
 *	NONE.
 *
 *  Return:
 *	condition code
 *
 */
int	chkparams	(void)
{
char	port[16];

	/*
	 * Stream URL cannot be empty!
	 */
	if ( !$ASCLEN(&runparams.stmurl) )
		return	$LOG(STS$K_ERROR, "Stream URL must be provided by -stmurl=<URL> option!", 1);

	/*
	 * Extract host and port from the URL, server's URI, we expect to see something like:
	 *	http://<host:port>/<URI>
	 *	http://185.74.221.226:3500/udp/235.0.0.160:1234
	 */
	 if ( !sscanf($ASCPTR(&runparams.stmurl), "http://%[^:]:%[^/]/%[^\n]", runparams.hostname, port, $ASCPTR(&runparams.uri)) )
		return	$LOG(STS$K_ERROR, "Cannot extract host & port parts fro the URL='%.*s'", $ASC(&runparams.stmurl) );
	$ASCLEN(&runparams.uri) = strlen($ASCPTR(&runparams.uri));

	if ( !(runparams.port = atoi(port)) )
		return	$LOG(STS$K_ERROR, "Error conversion '%s'", port);

	/*
	 *
	 */
	if ( !$ASCLEN(&runparams.chname) )
		return	$LOG(STS$K_ERROR, "Channel name is missing, use -chname=<chname>!", 1);

	if ( !$ASCLEN(&runparams.cid) )
		return	$LOG(STS$K_ERROR, "Channel Id is missing, use -cid=<cid>!", 1);

	/*
	 * Validate : keep > filedt > chunkdt
	 */
	runparams.chunkdt	= $RANGE(runparams.chunkdt, STMS$K_MINDELTA, STMS$K_MINDELTA * 13);
	runparams.filedt	= runparams.chunkdt * ((runparams.filedt / runparams.chunkdt) + 1);
	runparams.filedt	= runparams.chunkdt * $MIN(STMS$K_MAXCHUNKS, runparams.filedt/runparams.chunkdt);
	runparams.keep		= runparams.filedt * ((runparams.keep / runparams.filedt) + 1);

	/*
	 * Compute a size of the videofragment by using fragment's chunk duration and bitrate,
	 * be advised that file size must be
	 */
	runparams.bitrate	/= 8;
	if ( !(runparams.chunksz = runparams.chunkdt * runparams.bitrate) )
		return	$LOG(STS$K_ERROR, "Chunk size iz zero, check inputs: -bitrate (%u) & -chunkdt (%u)", runparams.bitrate, runparams.chunkdt);

	if ( !(runparams.filesz = runparams.filedt * runparams.chunksz) )
		return	$LOG(STS$K_ERROR, "File size iz zero, check inputs: -bitrate (%u) & -filedt (%u)", runparams.bitrate, runparams.filedt);

	return	STS$K_SUCCESS;
}


/*
 *
 *  Description: processing command line arguments to extract parameters according of options table;
 *		performs basic syntax checking, copy options values to local storage for using at run-time.
 *  Input:
 *	argc:	an argument count
 *	argv:	an array of command line options
 *
 *  Output:
 *	fills the 'runparams' vector by option
 *
 *  Return:
 *	SS$_NORMAL
 *
 */
int	getparams	(
		int	argc,
		char *	argv[]
			)
{
int	i, j, argslen, status;
char	*argp, *valp;

	/*
	* We expect to see opts in form: -<options_name>=<options_value>
	*/
	for ( i = 1; i < argc; i++ )
		{
		$TRACE("Processing argument #%u/%u = '%s'", i, argc, argv[i]);

		if ( *(argp = argv[i]) != '-')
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
		*
		*/
		for (j = 0; j < optslen; j++)
			{
			//$TRACE("argp='%s' vs optstbl[%u].name='%s', argslen=%u",argp, j, optstbl[j].name, argslen );
			if ( !(status = strncasecmp (argp, optstbl[j].name, argslen)) )
				break;
			}

		if ( !(j < optslen) )
			{
			$LOG(STS$K_ERROR, "Skip unrecognized option: %s", argv[i]);
			continue;
			}

		if ( optstbl[j].type == OPTS$K_OPT )
			{
			* ((int *)optstbl[j].ptr) = 1;

			$TRACE("%s=%s", optstbl[j].name, "ON");
			}
		else if ( optstbl[j].type == OPTS$K_INT )
			{
			* ((int *) optstbl[j].ptr) = atoi(valp);

			$TRACE("%s=%d", optstbl[j].name, * ((int *) optstbl[j].ptr));
			}
		else if ( optstbl[j].type == OPTS$K_STR )
			{
			((ASC *)optstbl[j].ptr)->len  = (unsigned char) strlen(valp);
			strncpy( ((ASC *)optstbl[j].ptr)->sts, valp, ((ASC *)optstbl[j].ptr)->len);

			$TRACE("%s='%.*s'", optstbl[j].name, $ASCP(optstbl[j].ptr));
			}
		else	{
			$LOG(STS$K_ERROR, "Skip unrecognized option's internal type : %x", optstbl[j].type);
			}
		}

	return	STS$K_SUCCESS;
}

void	outparams	(void)
{
	$LOG(STS$K_INFO, "\tspool[0:%u]\t= '%.*s'", $ASCLEN(&runparams.spool), $ASC(&runparams.spool));
	$LOG(STS$K_INFO, "\tpref[0:%u]\t= '%.*s'", $ASCLEN(&runparams.pref), $ASC(&runparams.pref));
	$LOG(STS$K_INFO, "\tchname[0:%u]\t= '%.*s'", $ASCLEN(&runparams.chname), $ASC(&runparams.chname));
	$LOG(STS$K_INFO, "\tcid[0:%u]\t= '%.*s'", $ASCLEN(&runparams.cid), $ASC(&runparams.cid));
	$LOG(STS$K_INFO, "\tstmurl[0:%u]\t= '%.*s'", $ASCLEN(&runparams.stmurl), $ASC(&runparams.stmurl));
	$LOG(STS$K_INFO, "\tchname[0:%u]\t= '%.*s'", $ASCLEN(&runparams.chname), $ASC(&runparams.chname));

	$LOG(STS$K_INFO, "\tbitrate\t= %u bytes per sec", runparams.bitrate);
	$LOG(STS$K_INFO, "\tchunksz\t= %u octets", runparams.chunksz);
	$LOG(STS$K_INFO, "\tfilesz\t= %u octets", runparams.filesz);
	$LOG(STS$K_INFO, "\ttrace\t= %u", 1 == runparams.trace);

	$LOG(STS$K_INFO, "\tkeep\t= %u sec", runparams.keep);
	$LOG(STS$K_INFO, "\tchunkdt\t= %u sec", runparams.chunkdt);
	$LOG(STS$K_INFO, "\tfiledt\t= %u sec", runparams.filedt);

	$LOG(STS$K_INFO, "\thostname\t= %s:%u", runparams.hostname, runparams.port);
	$LOG(STS$K_INFO, "\tURI[0:%u]\t='%.*s'", $ASCLEN(&runparams.uri), $ASC(&runparams.uri));
}

/*
 *
 *  Description: Establishing TCP-connection by using host and port from Stream URL,
 *		send HTTP GET and wait/recive HTTP STATUS.
 *  Imlicit input:
 *	runparams:	configuration vector
 *
 *  Output:
 *	sock:		A socket descriptor
 *
 *  Return:
 *	condition code
 *
 */
int	open_http_stream(
			int *	sock
			)
{
int	status, i;
fd_set	infdset;
struct hostent * hp = NULL;
struct sockaddr_in host;
char	buf[1024],
/*
 getfmt [] = {"GET /%s HTTP/1.1\r\n"\
			"Host: %s:%u\r\n"\
			"User-Agent: VLC/2.2.1 LibVLC/2.2.1\r\n" \
			"Range: bytes=0-\r\n"\
			"Connection: close\r\n"\
/			"Icy-MetaData: 1\r\n\r\n"};
*/

	getfmt [] = {"GET /%s HTTP/1.1\r\n"\
			"Host: %s:%u\r\n"\
			"Range: bytes=0-\r\n"\
			"Connection: close\r\n"\
			"User-Agent: STM-Receiver X-01\r\n\r\n"};

	/*
	 * Create handle of socket
	 */
	if ( 0 > (*sock = socket(AF_INET, SOCK_STREAM, 0)) )
		return	$LOG(STS$K_ERROR, "socket() -> %d", errno);

	/*
	 * Initialize socket structure
	 */
	memset( &host, 0, sizeof(host) );
	host.sin_family = AF_INET;
	host.sin_port   = htons(runparams.port);

	if ( -1 !=  (status = inet_addr(runparams.hostname)) )
		host.sin_addr.s_addr = status;
	else if ( (hp = gethostbyname(runparams.hostname)) )
		host.sin_addr.s_addr = *(int *)hp->h_addr;
	else	return  $LOG(STS$K_ERROR, "Cannot convert '%s' to internal representative", runparams.hostname);

	/*
	 * Try to connect a remote host
	 */
	for (i = 1; ; i++)
		{
		$LOG(STS$K_INFO, "Connecting to %s:%u", inet_ntoa(host.sin_addr), runparams.port);

		if ( !(status = connect( *sock,(struct sockaddr *) &host, sizeof(struct sockaddr_in))) )
			break;

		$LOG(STS$K_ERROR, "connect() -> %d", errno);

		if ( !hp )
			break;
		else if ( !hp->h_addr_list[i] )
			break;
		else if ( !(host.sin_addr.s_addr = *((int *)hp->h_addr_list[i])) )
			break;
		}

	if ( !status )
		$LOG(STS$K_INFO, "Connected to %s:%u", inet_ntoa(host.sin_addr), runparams.port);

	/*
	 * So, we has established TCP-connection,
	 * now we ready to make and send HTTP GET request, we expect dialog something like follows:

	->
		GET /udp/235.0.0.160:1234 HTTP/1.1
		Host: 185.74.221.226:3500
		User-Agent: VLC/2.2.1 LibVLC/2.2.1
		Range: bytes=0-
		Connection: close
		Icy-MetaData: 1

	<-
		HTTP/1.1 200 OK
		Server: udpxy 1.0-23.9 (prod) standard [Linux 3.13.11-ckt13-ses x86_64]
		Content-Type:application/octet-stream
	*/
	i = snprintf(buf, sizeof(buf), getfmt, $ASCPTR(&runparams.uri), inet_ntoa(host.sin_addr), runparams.port);
	if ( i != (status = send(*sock, buf, i, 0)) )
		return	$LOG(STS$K_ERROR, "send() -> %d", errno);

	$LOG(STS$K_INFO, "Sent: '%.*s'", i, buf);

	/*
	 * Set socket mote to non-BLOCKED mode to performs a timeout handling
	 */
	if ( 0 > fcntl(*sock, F_SETFL, O_NONBLOCK) )
		return	$LOG(STS$K_ERROR, "fcntl(O_NONBLOCK) -> %d", errno);

	/*
	 * Reading byte-by-byte HTTP's header up to termination sequence: <CR><LF><CR><LF>
	 */
	for (i = 0; !exit_flag; )
		{
		/*
		 * Wait for incoming data ...
		 */
		FD_ZERO(&infdset);
		FD_SET(*sock, &infdset);

		if( 0 >  (status = select(*sock + 1, &infdset, NULL, NULL, &tmo)) )
			return	$LOG(STS$K_ERROR, "select() -> %d", errno);
		else if( !FD_ISSET(*sock, &infdset) )
			continue;

		/*
		 * Get a next byte from the network buffer
		 */
		if ( 0 > (status = recv(*sock, &buf[i], 1, 0)) )
			return	$LOG(STS$K_ERROR, "recv() -> %d", errno);
		else if ( !status )
			continue;

		/*
		 * <CR><LF><CR><LF> ?
		 */
		if ( (i >= 4 )
			&& (buf[i-3] == '\r') && (buf[i-2] == '\n')
			&& (buf[i-1] == '\r') && (buf[i] == '\n') )
			break;

		i++;
		}

	$LOG(STS$K_INFO, "Recvd: '%.*s'", i, buf);


	return	STS$K_SUCCESS;
}

/*
 *++
 *  Description:  Performs scan a spool' directory for old files to be deleted.
 *--
 */
void *	purger		(void)
{
int	status;
DIR	*dir;
struct dirent *dent;
struct stat	sb;
time_t	now, past;
char	sfspec[256], buf[256];
unsigned short sflen = 0;

	/*
	 * Construct a file mask
	 */
	sflen = sprintf(sfspec, "%.*s-%.*s-", $ASC(&runparams.pref),$ASC(&runparams.cid));

	while ( !exit_flag )
		{
		/*
		 * Try to open a spool's directory structure to reading
		 */
		if ( (dir = opendir ($ASCPTR(&runparams.spool))) )
			{
			time(&now);
			past	= now - runparams.keep;

//			$TRACE("Start scanning '%.*s'", $ASC(&runparams.spool));
//			$TRACE("now = %s", ctime(&now));
//			$TRACE("past = %s", ctime(&past));

			/*
			 * Run over current file list
			 */
			while ( dent = readdir (dir) )
				{
//				$TRACE("file: '%s'", dent->d_name);

				if ( strncasecmp (dent->d_name, sfspec, sflen) )
					continue;

				/*
				 * Construct a full file specification
				 */
				sprintf(buf, "%.*s/%s", $ASC(&runparams.spool), dent->d_name);

				if ( stat(buf, &sb) )
					$LOG (STS$K_ERROR, "stat('%s') ->%d", buf, errno);
				else	{
//					$TRACE("Last modification date '%s': %s ", buf, ctime(&sb.st_mtime));

					if ( (sb.st_mtime < past) && unlink(buf) )
						$LOG (STS$K_ERROR, "unlink('%s') ->%d", buf, errno);
					}

				}

			closedir (dir);
			}
		else	{
			$LOG(STS$K_WARN, "opendir ('%.*s') -> %d", $ASC(&runparams.spool), errno);
			}


		/*
		 * Sleep for chunk delta time
		 */
		sleep(runparams.chunkdt * 2);
		}


	pthread_exit(&status);
}

/*
 *++
 *  Description: compute a hash for the given buffer, open a file or switch from has been opened to a new file;
 *		split source buffer to parts to allign file size to chunk size boundary.
 *  Input:
 *	src:	source buffer
 *	srclen:	a data length in the source buffer
 *
 *  Output:
 *	NONE
 *
 *  Return:
 *	condition code
 *--
 */
int	fragment2file	(
			char *	src,
		unsigned	srclen
			)
{
int	status;
static	int fout = 0;
static unsigned	fnum = 0, filelen = 0, chunklen = 0;
unsigned restbytes = 0;
static	SHA1Context sha1;
static struct entfname * __fent;
char	sfspec[256];

	if ( !fout )
		{
		/*
		 * Get from the list a next file name entry from free list
		 */
		if ( !(1 & $REMQHEAD(&freeflist, &__fent, &status)) )
			{
			/*
			 * No free file name entry? Then remove an 'oldest' from the 'busy list'
			 */
			if ( !(1 & $REMQHEAD(&busyflist, &__fent, &status)) )
				return	$LOG(STS$K_FATAL, "No free file slot, status=%d!!!", status);

			$LOG(STS$K_INFO, "Removed '%.*s' from torrent", $ASC(&__fent->fname));
			}

		/*
		 * Construct file name, open file, reset byte writtent counter
		 */
		fnum++;			/* Switch to next file index			*/
		chunklen = filelen = 0;	/* Reset byte counter writtent to current file,	*/
					/* and byte counter of the current piece	*/

		sprintf(sfspec, "%.*s/%.*s-%.*s-%05u.dat", $ASC(&runparams.spool),
					$ASC(&runparams.pref),$ASC(&runparams.cid), fnum);

		/*
		 * Set/Reset filename and has's counter
		 */
		$ASCLEN(&__fent->fname) = sprintf($ASCPTR(&__fent->fname), "%.*s-%.*s-%05u.dat",
					$ASC(&runparams.pref),$ASC(&runparams.cid), fnum);
		__fent->hashidx = 0;

		/*
		 * Create file ...
		 */
		if ( 0 > (fout = open(sfspec, O_CREAT | O_WRONLY, 0)) )
			return	$LOG(STS$K_ERROR, "open('%s') -> %d", sfspec, errno);
		else	$LOG(STS$K_INFO, "Open '%s' for writting stream ..., handle=%d", sfspec, fout);

		/*
		 * Initialize/Reset SHA1 context
		 */
		if ( status = SHA1Reset (&sha1) )
			return	$LOG(STS$K_ERROR, "SHA1Reset() -> %d", status);

		/*
		 * Add new file entry into the torrent
		 */
		if ( !(1 & $INSQTAIL(&busyflist, __fent, &status)) )
			return	$LOG(STS$K_FATAL, "Cannot insert a new entry '%.*s' into torrent", $ASC(&__fent->fname));

		$LOG(STS$K_INFO, "Added '%.*s' to torrent, index = #%u", $ASC(&__fent->fname), status);
		}


	/*
	 * Do we need to switch to a next chunk/piece ?
	 */
	restbytes = (chunklen + srclen) > runparams.chunksz ? (chunklen + srclen) % runparams.chunksz : 0;
	if ( restbytes )
		{
		/*
		 * Add last source portion in the current hash
		 */
		if ( status = SHA1Input (&sha1, src, srclen - restbytes) )
			return	$LOG(STS$K_ERROR, "SHA1Input(%u bytes) -> %d", srclen - restbytes, status);

		/*
		 * Store hash of the current piece
		 */
		if ( status = SHA1Result (&sha1, __fent->hash[__fent->hashidx]) )
			return	$LOG(STS$K_ERROR, "SHA1Result() -> %d", status);

//		$DUMPHEX(__fent->hash[__fent->hashidx], SHA1HashSize);

		/*
		 * Switch to a next piece
		 */
		if ( (++__fent->hashidx) > STMS$K_MAXCHUNKS )
			return	$LOG(STS$K_FATAL, "Too many chunks '%.*s', %u (is allowed %u)",
				$ASC(&__fent->fname), __fent->hashidx, STMS$K_MAXCHUNKS);

		chunklen = restbytes;
//		$TRACE("fname.hashidx = %u", __fent->hashidx);

		/*
		 * Reset hash's context and add a rest of source into the hash
		 */
		if ( status = SHA1Reset (&sha1) )
			return	$LOG(STS$K_ERROR, "SHA1Reset() -> %d", status);

		if ( status = SHA1Input (&sha1, src + srclen - restbytes, restbytes) )
			return	$LOG(STS$K_ERROR, "SHA1Input(%u bytes) -> %d", restbytes, status);
		}
	else	{
		if ( status = SHA1Input (&sha1, src, srclen) )
			return	$LOG(STS$K_ERROR, "SHA1Input(%u bytes) -> %d", srclen, status);

		chunklen += srclen;
		}

	/*
	 * Is there is enough space in the file for a new portion?
	 */
	if ( (srclen + filelen) <= runparams.filesz )
		{
		filelen += srclen;

		if ( srclen != write (fout, src, srclen) )
			return	$LOG(STS$K_ERROR, "write(%u bytes) -> %d", status, errno);

		return	STS$K_SUCCESS;
		}


	/*
	 * We need to save a portion of the src into the file, and a rest of src to a new file
	 */
	restbytes = srclen + filelen - runparams.filesz;

	if ( (srclen - restbytes) != write (fout, src, srclen - restbytes) )
		return	$LOG(STS$K_ERROR, "write(%u bytes) -> %d", status, errno);

	/*
	 * Close current file, we will start recording a new file
	 */
	if ( close(fout) )
		return	$LOG(STS$K_ERROR, "close('%.*s'/%d) -> %d", $ASC(&__fent->fname), fout, errno);

	$LOG(STS$K_INFO, "Closed '%.*s', handle=%u.", $ASC(&__fent->fname), fout);

	filelen  = fout = 0;

	return fragment2file(src + srclen - restbytes, restbytes);
}

/*
 * Description: a main thread performs receiving multimedia stream over HTTP, create a pool of files
 *		basing on chunk size parameter. We allway align a file size to chunk's size boundary.
 *
 * Imlicit input:
 *
 *	runparams:	configuration vector
 *
 */
void *	receiver	(void)
{
int	status, sock = 0;
char	buf[4096];
fd_set	infdset;

	if ( !(1 & (status = open_http_stream(&sock))) )
		{
		$LOG(status, "open_http_stream() -> %d", status);
		pthread_exit(&status);
		}

	/*
	 * So, at the point we must be ready to reading a multimedia data stream from the socket
	 * main loop ...
	 */
	while ( !exit_flag )
		{
		/*
		 * Wait for incoming data ...
		 */
		FD_ZERO(&infdset);
		FD_SET(sock, &infdset);

		if( 0 >  (status = select(sock + 1, &infdset, NULL, NULL, &tmo)) )
			{
			$LOG(STS$K_ERROR, "select() -> %d", errno);
			break;
			}
		else if( !FD_ISSET(sock, &infdset) )
			continue;

		/*
		 * Get a next portion of the media stream from the socket network buffer
		 */
		if ( 0 > (status = recv(sock, buf, sizeof(buf), 0)) )
			{
			$LOG(STS$K_ERROR, "recv() -> %d", errno);
			break;
			}
		else if ( !status )
			continue;
//		else	$TRACE("Got %u bytes", status);

		if ( !(1 & fragment2file(buf, status)))
			{
			$LOG(STS$K_ERROR, "fragment2file(%u bytes)", status);
			break;
			}
		}

	/*
	 * Something went wrong ... set global exit_flag !!!
	 */
	exit_flag = status;

	pthread_exit(&status);
}

$ASCDECL(announce_asc,		"announce");
$ASCDECL(announce_list_asc,	"announce-list");
$ASCDECL(encoding_asc,		"encoding");
$ASCDECL(publisher_asc,		"publisher");
$ASCDECL(publisher_url_asc,	"publisher-url");
$ASCDECL(info_asc,		"info");
$ASCDECL(files_asc,		"files");
$ASCDECL(length_asc,		"length");
$ASCDECL(path_asc,		"path");
$ASCDECL(name_asc,		"name");
$ASCDECL(piece_length_asc,	"piece length");
$ASCDECL(pieces_asc,		"pieces");


#if	0
info': {
  'files': [ { 'length': 334126157, 'path': [ 'ATI.2016.v19.0.0.5518.exe' ] } ],

/*
'piece length': 524288,
 'pieces':
*/

BENCODE_ITEM	files_d [] = {
			{BENCODE$K_DICT,

		info_list [] = {
			{BENCODE$K_DENT, &files_asc , 0, &files_d},
			{BENCODE$K_DENT, &piece_length_asc , &piece_length},
			{BENCODE$K_DENT, &pieces_asc , 0, &pieces},
			{0}},

};

BENCODE_ITEM	announce_str [] = {
			{BENCODE$K_STR, 0, $ASCINI("udp://bt.rutor.org:2710")},
			{0}},

		announce_list_str[] = {
			{BENCODE$K_STR, 0, $ASCINI("udp://tracker.leechers-paradise.org:6969")},
			{BENCODE$K_STR, 0, $ASCINI("http://pubt.net:2710/announce")},
			{0}},
		announce_list[] = {
			{BENCODE$K_LIST, 0, 0,	&announce_list_str},
			{0}},

		encoding_str [] = {
			{BENCODE$K_STR, 0, $ASCINI("UTF-8")},
			{0}},
		encoding [] = {
			{BENCODE$K_DENT, &encoding_asc, 0, &encoding_str},
			{0}},

		torrent_items[] = {
			{BENCODE$K_DENT, &announce_asc, 0,	&announce_str},
			{BENCODE$K_DENT, &announce_list_asc, 0,	&announce_list},
			{BENCODE$K_DENT, &encoding_asc, 0,	&encoding_str},
			{BENCODE$K_DENT, &info_asc, 0,		&info_list},
			{0}},



		root [] = {
			{BENCODE$K_DICT, 0, 0, &torrent_items},
			{0}};

#endif

int	make_torrinfo	(
		char	*	dst,
		unsigned short	dstsz,
		ASC	 *	announce,
		ASC	*	announce_list,
		unsigned	filesz,
		ASC	*	fname,
		ASC	*	name,
		unsigned	piecesz,
		void *		pieces,
		unsigned	pieceslen
			)
{
unsigned retlen = 0;

	/**/
	retlen = sprintf(dst, "d8:announce%u:%.*s", $ASCLEN(announce), $ASC(announce) );

	/**/
	retlen += sprintf(dst + retlen, "13:announce-list");
	retlen += sprintf(dst + retlen, "l");
		while (announce_list++)
			retlen += sprintf("l%u:%.*se", $ASCLEN(&announce_list), $ASC(announce_list) );
	retlen += sprintf(dst + retlen, "e");

	/**/
	retlen += sprintf(dst + retlen, "7:comment%u:%s", $ASCINI("http://www.starlet.spb.ru/") );

	/**/
	retlen += sprintf(dst + retlen, "10:created by%u:%s", $ASCINI("by StarLet Team P2P $treaming $ystem") );

	/**/
	retlen += sprintf(dst + retlen, "13:creation datei%ue", time(0));

	/**/
	retlen += sprintf(dst + retlen, "8:encoding%u:s", $ASCINI("UTF-8") );

	/**/
	retlen += sprintf(dst + retlen,  "4:infod5:filesld6:lengthi%ue4:pathl%u:%.*seee", filesz, $ASCLEN(fname), $ASC(fname) );

	/**/
	retlen += sprintf(dst + retlen, "4:name%u:%.*s", $ASCLEN(name), $ASC(name) );

	/**/
	retlen += sprintf(dst + retlen, "12:piece lengthi%ue", piecesz);

	/**/
	retlen += sprintf(dst + retlen, "6:pieces%u:", pieceslen);
}

int	main	(int argc, char *argv[])
{
int	status, *pstatus;
unsigned i, count = 0;
pthread_t rtid, ptid;
char	torrent_info[32000];
BENCODE_CTX_PACK ctx = {torrent_info, sizeof(torrent_info)};

//	status = bencode_pack(&ctx, root);
//	$TRACE("%.*s", ctx.dstlen, ctx.dst);

	/*
	 * Is there a minimum arguments?
	 */
	if ( argc < 2)
		return	usage();

	/*
	 * Process command line arguments
	 */
	if ( ! (1 & (status = getparams(argc, argv))) )
		return	status;

	/*
	 * Check for presence mandatory parameters, validate & compute run params
	 */
	if ( ! (1 & (status = chkparams())) )
		return	status;

	outparams ();

	/*
	 * Initialize filenames list
	 */
	for (i = 0; i < (sizeof(entfname)/sizeof(entfname[0])); i++)
		$INSQTAIL(&freeflist, &entfname[i], &count);


	/*
	 * Start HTTP/TCP stream receiver receiver thread
	 */
	 if ( status = pthread_create(&rtid, 0, receiver, 0 ))
		return	$LOG(STS$K_FATAL, "pthread_create() -> %d", status);

	/*
	 * Start
	 */
	 if ( status = pthread_create(&ptid, 0, purger, 0 ))
		return	$LOG(STS$K_FATAL, "pthread_create() -> %d", status);

	while ( !exit_flag )
		{
		/*
		 * Do something ...
		 */
		}

	/*
	 * Wait for exiting threads ...
	 */
	if ( status = pthread_join (rtid, &pstatus ))
		$LOG(STS$K_ERROR, "pthread_join() -> %d", status);

	if ( status = pthread_join (ptid, &pstatus ))
		$LOG(STS$K_ERROR, "pthread_join() -> %d", status);


	return	STS$K_SUCCESS;
}
