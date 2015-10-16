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
*	$STM-Receiver	-source=http://185.74.221.226:3500/udp/235.0.0.160:1234
			-spool=/tmp/
			-chname="My First Channel"
			-cid=starlet
			-bitrate=512000
			-chunkdt=7
			-filedt=30
			-keep=59
			-trace
			-ltt="udp://bt.rutor.org:2710"
*
*	-source=http://185.74.221.226:3500/udp/235.0.0.160:1234 -spool=./  -chname="My First Channel"  -cid=starlet -bitrate=215035 -chunkdt=10 -filedt=60 -keep=240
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
*	 7-SEP-2015	RRL	Change concepts: now we prepare : one videofragment - one torrent file.
*	 8-SEP-2015	RRL	Added make_torrinfo(), changed 'source' to 'source', added 'ltt';
*	10-SEP-2015	RRL	Fixed a bug with a file truncation and piece's hashes computation;
*				jump to OpenSSL's version of the SHA1 routines.
*	11-SEP-2015	RRL	Fixed a bug with empty hash in the .torrent for a last chunk/piece.
*	14-SEP-2015	RRL	Change logic of selecting files for deletion in the purger(): now 'keep' interval is
*				added to the 'filedt' ;
*				added some more diagnostic output;
*	17-SEP-2015	RRL	Removed unused 'pref' command line option.
*	18-SEP-2015	RRL	Added 'bitrate', 'filedt', 'chunkdt' dictionary values into the torrent info structure.
*	21-SEP-2015	RRL	Correct filename part from %04x to %08x according of the 32 unsigned.
*	23-SEP-2015	RRL	Correct file duration computation from size bazed to time interval based.
*	24-SEP-2015	RRL	Changed stream file name generation to using a current time clock.
*	25-SEP-2015	RRL	Replaced select() with poll() to simplify code logic.
*	 5-OCT-2015	RRL	Correct thread's termination, some cosmetic changes, added count of un-successfull I/O operations;
*				recalculate the piece/chunk size during stream receiving.
*	 9-OCT-2015	RRL	Added path separator validation of the .spool parameter.
*	12-OCT-2015	RRL	Implement filling torrent info file concurrently with the filling stream data file.
*	13-OCT-2015	RRL	 - disabled .
*	14-OCT-2015	RRL	Changed receiver() to implement a reconnection to stream source in case of communication error.
*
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
	#include	<openssl/sha.h>
	#include	<sys/stat.h>
	#include	<time.h>
	#include	<poll.h>
#endif

#define		_DEBUG		/* Turn ON additional debuging output of the $LOG	*/
#define		__TRACE__	/* Enable $TRACE facility macro				*/
#define		__FAC__	"%STMRCV"
#include	"StarLet.h"	/* StarLet$Utils ...					*/
#include	"bencode.h"

/*
 * Globals
 */
int	exit_flag = 0;		/* Global flag supposed to set when need to stop process correctly*/

#define	STMS$K_MINDELTA		7	/* Minimum time interval/duration	*/
#define	STMS$K_MAXCHUNKS	8192

typedef struct	_runparams	{ /* A global configuration vector */
	ASC		spool,			/* A directory root to keep accumulated files	*/
			chname,			/* A channel readable name string		*/
			cid,			/* A channel id string, used internaly		*/
			source;			/* An URI of source of videostream		*/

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

	ASC		uri,			/* A server side URI				*/
			ltt;			/* Local Torrent Trecker to be as first announcer*/
	time_t		rtt;			/* ReTry Time - an interval in second to reconnect
						  to the 'source' after drop of connection	*/
	} RUNPARAMS;

RUNPARAMS runparams = {
		{$ASCINI("/tmp")},
		{$ASCINI("UNDEF")},
		{$ASCINI("UNDEF")},
		{$ASCINI("UNDEF")},

		512000, 0,
		0,
		1,

		STMS$K_MINDELTA*13, STMS$K_MINDELTA, STMS$K_MINDELTA*5,

		0,
		"",
		80,
		{$ASCINI("/")},
		{$ASCINI("udp://217.12.199.132/announce")},
		13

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
		{"source",	&runparams.source, sizeof(runparams.source.sts),	OPTS$K_STR},
		{"spool",	&runparams.spool, sizeof(runparams.spool.sts),		OPTS$K_STR},
		{"chname",	&runparams.chname, sizeof(runparams.chname.sts),	OPTS$K_STR},
		{"cid",		&runparams.cid, sizeof(runparams.cid.sts),		OPTS$K_STR},
		{"bitrate",	&runparams.bitrate, sizeof(runparams.bitrate),		OPTS$K_INT},
		{"chunkdt",	&runparams.chunkdt, sizeof(runparams.chunkdt),		OPTS$K_INT},
		{"chunksz",	&runparams.chunksz, sizeof(runparams.chunksz),		OPTS$K_INT},
		{"keep",	&runparams.keep, sizeof(runparams.keep),		OPTS$K_INT},
		{"trace",	&runparams.trace, sizeof(runparams.trace),		OPTS$K_OPT},
		{"filedt",	&runparams.filedt, sizeof(runparams.filedt),		OPTS$K_INT},
		{"ltt",		&runparams.ltt, sizeof(runparams.ltt.sts),		OPTS$K_STR},
		{"rtt",		&runparams.rtt, sizeof(runparams.rtt),			OPTS$K_INT},

};
const int optslen = sizeof(optstbl) / sizeof(optstbl[0]);

struct timeval	tmo = {13, 0}; /* Global network I/O timeout	*/

unsigned hashidx;
char	hash[STMS$K_MAXCHUNKS] [SHA_DIGEST_LENGTH],	/* Piece hashes	*/
	sfname[MAXNAMLEN],		/* Filename of stored stream data		*/
	tfspec[MAXNAMLEN];		/* Torrent file name	*/


const char _usage [] ={
	"$STM-Receiver <URI of video stream> <options list>\n"
};

int	usage	(void)
{
	puts(_usage);
	return	-1;
}



int	make_torrinfo	(
		unsigned	filesz
			)
{
char dst[16000];
int	retlen = 0, fout, hlen;

	/*
	* Create torrent file ...
	*/
	if ( 0 > (fout = open(tfspec, O_CREAT | O_WRONLY, 0)) )
		return	$LOG(STS$K_ERROR, "open('%s') -> %d", tfspec, errno);
	else	$TRACE("Created '%s', handle=%d",  tfspec, fout);

	/*
	* First announcer
	*/
	retlen = sprintf(dst, "d8:announce%u:%.*s", $ASCLEN(&runparams.ltt), $ASC(&runparams.ltt) );

	/*
	 * Optional list of announcers
	 */
	retlen += sprintf(dst + retlen, "13:announce-list");
	retlen += sprintf(dst + retlen, "l");

	//retlen += sprintf(dst + retlen, "l%u:%se", $ASCINI("http://217.12.199.132:2710/announce"));
//	retlen += sprintf(dst + retlen, "l%u:%se", $ASCINI("udp://217.12.199.132:2710/announce"));

//	retlen += sprintf(dst + retlen, "l%u:%se", $ASCINI("http://50.7.134.141:2710/announce"));
	retlen += sprintf(dst + retlen, "l%u:%se", $ASCINI("udp://50.7.134.141:2710/announce"));

/*
	while (announce_list++)
		retlen += sprintf(dst + retlen, "l%u:%.*se", $ASCLEN(&announce_list), $ASC(announce_list) );
*/

	retlen += sprintf(dst + retlen, "e");

	/*
	 * Comments ... - no comments
	*/
	retlen += sprintf(dst + retlen, "7:comment%u:%s", $ASCINI("http://www.starlet.spb.ru/") );

	/*
	 * Hmm ... place for us ...
	 */
	retlen += sprintf(dst + retlen, "10:created by%u:%s", $ASCINI("by StarLet Team P2P $treaming $ystem") );

	/*
	 * bitrate, chunkdt, filedt ...
	 */
	retlen += sprintf(dst + retlen, "7:bitratei%ue", runparams.bitrate);
	retlen += sprintf(dst + retlen, "7:chunkdti%ue", runparams.chunkdt);
	retlen += sprintf(dst + retlen, "6:filedti%ue", runparams.filedt);

	/*
	 *
	 */
	retlen += sprintf(dst + retlen, "13:creation datei%ue", time(0));

	/*
	 * Fucking shit
	 */
	retlen += sprintf(dst + retlen, "8:encoding%u:%s", $ASCINI("UTF-8") );

	/*
	 * Main section
	 */

	/* 4:infod6:lengthi1470000e4:name22:$$$--starlet-00001.dat   12:piece lengthi65536e6:pieces460: */
	retlen += sprintf(dst + retlen,  "4:infod6:lengthi%ue4:name%u:%s", filesz, strlen(sfname), sfname );

	/*
	 *
	 */
	retlen += sprintf(dst + retlen, "12:piece lengthi%ue", runparams.chunksz);

	/*
	 *
	 */
	hlen = (hashidx + 1) * SHA_DIGEST_LENGTH;
	retlen += sprintf(dst + retlen, "6:pieces%u:", hlen);

	$TRACE("Torrent info[0:%u]%.*s ...", retlen, retlen, dst);

	memcpy(dst + retlen, hash, hlen);
	retlen += hlen;

	$TRACE("Added %u hashes, total length = %u octets", hashidx + 1, hlen);

	dst[retlen++] = 'e';
	dst[retlen++] = 'e';

	if ( retlen != write (fout, dst, retlen) )
		$LOG(STS$K_ERROR, "write(%u bytes) -> %d", retlen, errno);


	if ( close(fout) )
		return	$LOG(STS$K_ERROR, "close('%s'/%d) -> %d", tfspec, fout, errno);

	$TRACE("Closed '%s', handle=%d.", tfspec, fout);

	return	STS$K_SUCCESS;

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
	if ( !$ASCLEN(&runparams.source) )
		return	$LOG(STS$K_ERROR, "Stream URL must be provided by -source=<URL> option!", 1);

	/*
	 * Extract host and port from the URL, server's URI, we expect to see something like:
	 *	http://<host:port>/<URI>
	 *	http://185.74.221.226:3500/udp/235.0.0.160:1234
	 */
	 if ( !sscanf($ASCPTR(&runparams.source), "http://%[^:]:%[^/]/%[^\n]", runparams.hostname, port, $ASCPTR(&runparams.uri)) )
		return	$LOG(STS$K_ERROR, "Cannot extract host & port parts fro the URL='%.*s'", $ASC(&runparams.source) );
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
	runparams.keep		= runparams.filedt + $MAX(STMS$K_MINDELTA, runparams.keep);
	runparams.keep		= runparams.filedt + runparams.keep;

	/*
	 * Compute a size of the videofragment by using fragment's chunk duration and bitrate,
	 * be advised that file size must be
	 */
	runparams.bitrate	/= 8;
	if ( !(runparams.chunksz = runparams.chunkdt * runparams.bitrate) )
		return	$LOG(STS$K_ERROR, "Chunk size iz zero, check inputs: -bitrate (%u) & -chunkdt (%u)", runparams.bitrate, runparams.chunkdt);

	if ( !(runparams.filesz = runparams.filedt * runparams.bitrate) )
		return	$LOG(STS$K_ERROR, "File size iz zero, check inputs: -bitrate (%u) & -filedt (%u)", runparams.bitrate, runparams.filedt);

	/*
	 * Check and add path separator at end of directory specification
	 */
	if ( runparams.spool.sts[runparams.spool.len - 1] != __PATH_SEPARATOR )
		runparams.spool.sts[runparams.spool.len++] = __PATH_SEPARATOR;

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
//		$TRACE("Processing argument #%u/%u = '%s'", i, argc, argv[i]);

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

//			$TRACE("%s=%s", optstbl[j].name, "ON");
			}
		else if ( optstbl[j].type == OPTS$K_INT )
			{
			* ((int *) optstbl[j].ptr) = atoi(valp);

//			$TRACE("%s=%d", optstbl[j].name, * ((int *) optstbl[j].ptr));
			}
		else if ( optstbl[j].type == OPTS$K_STR )
			{
			((ASC *)optstbl[j].ptr)->len  = (unsigned char) strlen(valp);
			strncpy( ((ASC *)optstbl[j].ptr)->sts, valp, ((ASC *)optstbl[j].ptr)->len);

//			$TRACE("%s='%.*s'", optstbl[j].name, $ASCP(optstbl[j].ptr));
			}
		else	$LOG(STS$K_ERROR, "Skip unrecognized option's internal type : %x", optstbl[j].type);
		}

	return	STS$K_SUCCESS;
}

void	outparams	(void)
{
	$LOG(STS$K_INFO, "PARAM, spool[0:%u]\t= '%.*s'", $ASCLEN(&runparams.spool), $ASC(&runparams.spool));
	$LOG(STS$K_INFO, "PARAM, chname[0:%u]\t= '%.*s'", $ASCLEN(&runparams.chname), $ASC(&runparams.chname));
	$LOG(STS$K_INFO, "PARAM, cid[0:%u]\t= '%.*s'", $ASCLEN(&runparams.cid), $ASC(&runparams.cid));
	$LOG(STS$K_INFO, "PARAM, source[0:%u]\t= '%.*s'", $ASCLEN(&runparams.source), $ASC(&runparams.source));

	$LOG(STS$K_INFO, "PARAM, chunkdt\t= %u sec", runparams.chunkdt);
	$LOG(STS$K_INFO, "PARAM, filedt\t= %u sec", runparams.filedt);
	$LOG(STS$K_INFO, "PARAM, keep\t= %u sec", runparams.keep);


	$LOG(STS$K_INFO, "PARAM, bitrate\t= %u bytes per sec", runparams.bitrate);
	$LOG(STS$K_INFO, "PARAM, chunksz\t= %u octets", runparams.chunksz);
	$LOG(STS$K_INFO, "PARAM, filesz\t= %u octets", runparams.filesz);

	$LOG(STS$K_INFO, "PARAM, %u piece per file", runparams.filesz / runparams.chunksz );

	$LOG(STS$K_INFO, "PARAM, trace\t= %u", 1 == runparams.trace);


	$LOG(STS$K_INFO, "PARAM, hostname\t= %s:%u", runparams.hostname, runparams.port);
	$LOG(STS$K_INFO, "PARAM, URI[0:%u]\t='%.*s'", $ASCLEN(&runparams.uri), $ASC(&runparams.uri));
	$LOG(STS$K_INFO, "PARAM, LTT[0:%u]\t='%.*s'", $ASCLEN(&runparams.ltt), $ASC(&runparams.ltt));
	$LOG(STS$K_INFO, "PARAM, RTT = %u secs", runparams.rtt);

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
struct hostent * hp = NULL;
struct sockaddr_in host;
char	buf[1024], getfmt [] = {"GET /%s HTTP/1.1\r\n"\
			"Host: %s:%u\r\n"\
			"Range: bytes=0-\r\n"\
			"Connection: close\r\n"\
			"User-Agent: STM-Receiver X-01\r\n\r\n"};
struct pollfd pfd = {0, POLLIN, 0};

	/*
	 * Create handle of socket
	 */
	if ( 0 > (pfd.fd = *sock = socket(AF_INET, SOCK_STREAM, 0)) )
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
	for (i = 1; i < 13; i++)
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

	/*
	 * Check result of establishing of TCP-connection
	 */
	if ( !status )
		$LOG(STS$K_INFO, "Connected to %s:%u", inet_ntoa(host.sin_addr), runparams.port);
	else	return STS$K_ERROR;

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
	 * Set socket mode to non-BLOCKED mode to performs a timeout handling
	 */
	if ( 0 > fcntl(*sock, F_SETFL, O_NONBLOCK) )
		return	$LOG(STS$K_FATAL, "fcntl(O_NONBLOCK) -> %d", errno);

	/*
	 * Reading byte-by-byte HTTP's header up to termination sequence: <CR><LF><CR><LF>
	 */
	for (i = 0; (!exit_flag) && (i < sizeof(buf)); )
		{
		/*
		 * Wait for incoming data ...
		 */
		if( 0 >  (status = poll(&pfd, 1, tmo.tv_sec * 1000)) )
			return	$LOG(STS$K_ERROR, "poll() -> %d", errno);
		else if ( !pfd.revents )
			continue;
		else if( !(pfd.revents & POLLIN) )
			{
			$LOG(STS$K_ERROR, "pool() -> .revents = %08x", pfd.revents);
			continue;
			}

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
		if ( status = ((i >= 4)
			&& (buf[i-3] == '\r') && (buf[i-2] == '\n')
			&& (buf[i-1] == '\r') && (buf[i] == '\n')) )
			break;
		else	status = STS$K_FATAL;

		i++;
		}

	if ( !(status & 1) )
		return	status;

	return	$LOG(STS$K_INFO, "Recvd: '%.*s'", i, buf);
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
char	buf[256];

	while ( !exit_flag )
		{
		/*
		 * Try to open a spool's directory structure to reading
		 */
		if ( (dir = opendir ($ASCPTR(&runparams.spool))) )
			{
			time(&now);
			past	= now - runparams.keep;

			while ( dent = readdir (dir) )
				{
//				$TRACE("file: '%s'", dent->d_name);

				if ( strncasecmp (dent->d_name, $ASCPTR(&runparams.cid), $ASCLEN(&runparams.cid)) )
					continue;

				/*
				 * Construct a full file specification
				 */
				sprintf(buf, "%.*s%s", $ASC(&runparams.spool), dent->d_name);

				if ( stat(buf, &sb) )
					$LOG (STS$K_ERROR, "stat('%s') ->%d", buf, errno);
				else	{
//					$TRACE("Last modification date '%s': %s ", buf, ctime(&sb.st_mtime));

					if ( (sb.st_mtime < past) )
						{
						if ( unlink(buf) )
							$LOG (STS$K_ERROR, "unlink('%s') ->%d", buf, errno);
						else	$TRACE ("Deleted '%s'", buf);
						}
					}
				}

			closedir (dir);
			}
		else	$LOG(STS$K_WARN, "opendir ('%.*s') -> %d", $ASC(&runparams.spool), errno);

		/*
		 * Sleep for chunk delta time
		 */
		for (status = runparams.filedt + 3; status = sleep(status); );
		}

	exit_flag = exit_flag ? exit_flag : status;

	return	NULL;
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
int	stream2file	(
			char *	src,
		unsigned	srclen
			)
{
static	int fout = 0;
static unsigned filelen = 0, chunklen = 0;
static	struct timespec stime = {0,0}, etime = {0,0};
unsigned restbytes = 0, status;
static	SHA_CTX sha1;
char	sfspec[256];


	if ( !fout )
		{
		/*
		 * Construct file name, open file, reset byte writtent counter
		 */
		chunklen = filelen = 0;	/* Reset byte counter writtent to current file,	*/
					/* and byte counter of the current piece	*/

					/* Save a start time of mediastream capturing	*/
		clock_gettime(CLOCK_MONOTONIC_COARSE, &stime);

		sprintf(sfspec, "%.*s%.*s-%08x.dat", $ASC(&runparams.spool),$ASC(&runparams.cid), stime.tv_sec);
		sprintf(tfspec, "%.*s%.*s-%08x.torrent", $ASC(&runparams.spool),$ASC(&runparams.cid), stime.tv_sec);

		/*
		 * Set/Reset filename and hash's counter
		 */
		sprintf(sfname, "%.*s-%08x.dat", $ASC(&runparams.cid), stime.tv_sec);

		hashidx = 0;

		/*
		 * Create file ...
		 */
		if ( 0 > (fout = open(sfspec, O_CREAT | O_WRONLY | O_TRUNC, 0)) )
			return	$LOG(STS$K_ERROR, "open('%s') -> %d", sfspec, errno);

		$TRACE("Opened '%s', handle=%d", sfspec, fout);

		/*
		 * Initialize/Reset SHA1 context
		 */
		if ( !SHA1_Init (&sha1) )
			return	$LOG(STS$K_ERROR, "SHA_Init()", 1);
		}


	/*
	 * Do we need to switch to a next chunk/piece ?
	 */
	restbytes = ((chunklen + srclen) < runparams.chunksz) ? 0 : (chunklen + srclen) % runparams.chunksz;
	if ( restbytes )
		{
		/*
		 * Add last source portion in the current hash
		 */
		if ( !SHA1_Update (&sha1, src, srclen - restbytes) )
			return	$LOG(STS$K_ERROR, "SHA_Update(%u bytes)", srclen - restbytes);

		/*
		 * Store hash of the current piece
		 */
		if ( !SHA1_Final (hash[hashidx], &sha1) )
			return	$LOG(STS$K_ERROR, "SHA1Result(hashindex = %u)", hashidx);

		/*
		 *  Expiremental feature: making torrent info with every new piece/chunk filled.
		 *  Disabled  ...
		 */
		 //status = make_torrinfo	(runparams.chunksz * (hashidx + 1));

		/*
		 * Switch to a next piece
		 */
		++hashidx;
		if ( hashidx > STMS$K_MAXCHUNKS )
			return	$LOG(STS$K_FATAL, "Too many chunks '%s', %u (is allowed %u)", sfname, hashidx, STMS$K_MAXCHUNKS);

		chunklen = restbytes;

		/*
		 * Reset hash's context and add a rest of source into the hash
		 */
		if ( !SHA1_Init (&sha1) )
			return	$LOG(STS$K_ERROR, "SHA_Init()", 1);

		if ( !SHA1_Update (&sha1, src + srclen - restbytes, restbytes) )
			return	$LOG(STS$K_ERROR, "SHA_Update(%u bytes)", restbytes);
		}
	else	{
		if ( !SHA1_Update (&sha1, src, srclen) )
			return	$LOG(STS$K_ERROR, "SHA_Update(%u bytes)", srclen);

		chunklen += srclen;
		}


	/*
	 * Write a next videshit portion into the file
	 */
	filelen += srclen;

	if ( srclen != write (fout, src, srclen) )
		return	$LOG(STS$K_ERROR, "write(%u bytes) -> %d", srclen, errno);

	/*
	 * Do we need to switch output file?
	 */
	clock_gettime(CLOCK_MONOTONIC_COARSE, &etime);
	if ( (etime.tv_sec - stime.tv_sec) < runparams.filedt )
		return	STS$K_SUCCESS;

	/*
	if ( filelen < runparams.filesz )
		return	STS$K_SUCCESS;
	*/

	/*
	 *
	 */
	if ( !SHA1_Final (hash[hashidx], &sha1) )
		return	$LOG(STS$K_ERROR, "SHA1Result(hashindex = %u)", hashidx);

	/*
	 * Close current file, we will start recording a new file
	 */
	if ( fout = close(fout) )
		return	$LOG(STS$K_ERROR, "close('%s'/%d) -> %d", sfname, fout, errno);

	$TRACE("Closed '%s', handle = %d, length = %u, pieces = %u", sfname, fout, filelen, hashidx);

	status = make_torrinfo	(filelen);

	$TRACE("Set/Change chunksz = %u - > %u octets", runparams.chunksz, filelen / runparams.chunkdt);

	runparams.chunksz = filelen / runparams.chunkdt;

	return	status;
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
int	status, idleloops;
char	buf[8192];
struct pollfd pfd = {0, POLLIN, 0};

	while ( !exit_flag )
		{
		/*
		 * Initate an HTTP session with source of the multimedia stream
		 */
		$TRACE("Try to connect ...");

		if ( !(1 & (status = open_http_stream(&pfd.fd))) )
			{
			/*
			 * In case of communication error, sleep for some time and retry to connect again ...
			 */
			$LOG(status, "open_http_stream() -> %d, retry for %u seconds", status, runparams.rtt);
			for (status = runparams.rtt; status = sleep(status); );

			continue;
			}

		/*
		 * So, at the point we must be ready to reading a multimedia data stream from the socket ...
		 */
		for (idleloops = 0; (!exit_flag) && idleloops < 13; )
			{
			/*
			 * Wait for incoming data ...
			 */
			idleloops++;

			if( 0 >  (status = poll(&pfd, 1, tmo.tv_sec * 1000)) )
				{
				$LOG(STS$K_ERROR, "poll() -> %d", errno);
				break;
				}
			else if ( !pfd.revents )
				continue;
			else if( !(pfd.revents & POLLIN) )
				{
				$LOG(STS$K_ERROR, "pool() -> revents = %08x", pfd.revents);
				continue;
				}

			/*
			 * Get a next portion of the media stream from the socket network buffer
			 */
			if ( 0 > (status = recv(pfd.fd, buf, sizeof(buf), 0)) )
				{
				$LOG(STS$K_ERROR, "recv() -> %d", errno);
				break;
				}
			else if ( !status )
				continue;
	//		else	$TRACE("Got %u bytes", status);


			if ( !(1 & stream2file(buf, status)))
				{
				$LOG(STS$K_ERROR, "stream2file(%u bytes)", status);
				break;
				}

			/*
			 * This loop was a useful ....
			 */
			idleloops = 0;
			}

		if ( idleloops )
			exit_flag = $LOG(STS$K_ERROR, "Did not get any data after %u reading loops", idleloops);

		if ( close(pfd.fd) )
			exit_flag = $LOG(STS$K_ERROR, "close(%d) -> %d", pfd.fd, errno);

		} /* while ( !exit_flag ) */

	return	NULL;
}


#if	0
int	vrfhash	(void)
{
int	finp, status;
SHA_CTX	sha1;
char	h[SHA_DIGEST_LENGTH];
char	buf[16384];


	finp = open("$$$--starlet-00001.dat", O_RDONLY);
	status = read(finp, buf, sizeof(buf));
	status = close(finp);

	status = SHA1_Init (&sha1);
	status = SHA1_Update (&sha1, &buf, sizeof(buf));
	status = SHA1_Final (&h, &sha1);

	$DUMPHEX(&h, sizeof(h));

	return	STS$K_SUCCESS;
}
#endif

int	main	(int argc, char *argv[])
{
int	status;
pthread_t rtid, ptid;

	$LOG(STS$K_INFO, "Starting ... (build  at "__DATE__ " " __TIME__ " with CC " __VERSION__ ")");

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

	/*
	 * Print out run params to the sys$output
	 */
	outparams ();

	/*
	 * Start HTTP/TCP stream receiver receiver thread
	 */
	 if ( status = pthread_create(&rtid, 0, receiver, 0 ))
		return	$LOG(STS$K_FATAL, "pthread_create() -> %d", status);

	/*
	 * Start old files deletion thread
	 */
	 if ( status = pthread_create(&ptid, 0, purger, 0 ))
		return	$LOG(STS$K_FATAL, "pthread_create() -> %d", status);


	while ( !exit_flag )
		{
		/*
		 * Do something ...
		 */
		sleep(5);
		}

	/*
	 * Wait for exiting threads ...
	 */
	if ( status = pthread_join (rtid, NULL ))
		$LOG(STS$K_ERROR, "pthread_join() -> %d", status);

	if ( status = pthread_join (ptid, NULL ))
		$LOG(STS$K_ERROR, "pthread_join() -> %d", status);

	return	STS$K_SUCCESS;
}
