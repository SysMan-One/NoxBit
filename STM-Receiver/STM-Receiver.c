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
*	20-OCT-2015	RRL	Code reorganizing to move out of command line arguments processing.
*	26-OCT-2015	RRL	Implemented autoreconnection after lossing incoming stream.
*	12-NOV-2015	RRL	Some code cleanuping from unused stuff, moved purger() from thread to a main loop
*				to reduce process's quantum slicing.
*	17-NOV-2015	RRL	Added support of receiving stream by capturing multicast traffic.
*	25-NOV-2015	RRL	Added -log=<logfile> option.
*	14-DEC-2015	RRL	Removed LZO2 stuff due ineffective block-oriented compression on the short blocks;
*				changed stream2file () to use file numbering starting with clock.
*	24-DEC-2015	RRL	Changed open_mcast_stream() : link mcast on all interface, some other cosmetic changes.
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
#define		__FAC__	"STMRCV"
#define		__TFAC__	__FAC__ ": "
#include	"StarLet.h"	/* StarLet$Utils ...					*/


/*
 * Globals
 */
int	exit_flag = 0;		/* Global flag supposed to set when need to stop process correctly*/

#define	STMS$K_MINDELTA		7	/* Minimum time interval/duration	*/
#define	STMS$K_MAXCHUNKS	8192

#define	STMS$K_SRCHTTP		0	/* Source is the HTTP Stream		*/
#define	STMS$K_SRCMCAST		1	/* Source is UDP Multicast		*/

typedef struct	_runparams	{ /* A global configuration vector */
	ASC		log,			/* Log file name				*/
			spool,			/* A directory root to keep accumulated files	*/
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

	char		hostname[128];		/* A host name/addr and TCP-port number of the HTTP*/
						/* stream source				*/
	unsigned short	port;

	ASC		uri,			/* A server side URI				*/
			ltt;			/* Local Torrent Trecker to be as first announcer*/
	time_t		rtt;			/* ReTry Time - an interval in second to reconnect
						  to the 'source' after drop of connection	*/
	int		stype;			/* HTTP - 0, UDP Multicast - 1			*/
	} RUNPARAMS;

RUNPARAMS runp = {
		{0},				/* STDOUT is the default output device		*/
		{$ASCINI("/tmp")},
		{$ASCINI("UNDEF")},
		{$ASCINI("UNDEF")},
		{$ASCINI("UNDEF")},

		512000, 0,
		0,
		1,

		STMS$K_MINDELTA*13, STMS$K_MINDELTA, STMS$K_MINDELTA*5,

		"",
		80,
		{$ASCINI("/")},
		{$ASCINI("http://217.12.199.132:2710/announce")},
		13,				/* ReTry Time			*/
		STMS$K_SRCHTTP			/* HTTP stream is expected	*/
};

OPTS	optstbl [] = {
	{$ASCINI("log"),	&runp.log, sizeof(runp.log.sts),		OPTS$K_STR},
	{$ASCINI("source"),	&runp.source, sizeof(runp.source.sts),		OPTS$K_STR},
	{$ASCINI("spool"),	&runp.spool, sizeof(runp.spool.sts),		OPTS$K_STR},
	{$ASCINI("chname"),	&runp.chname, sizeof(runp.chname.sts),		OPTS$K_STR},
	{$ASCINI("cid"),	&runp.cid, sizeof(runp.cid.sts),		OPTS$K_STR},
	{$ASCINI("bitrate"),	&runp.bitrate, sizeof(runp.bitrate),		OPTS$K_INT},
	{$ASCINI("chunkdt"),	&runp.chunkdt, sizeof(runp.chunkdt),		OPTS$K_INT},
	{$ASCINI("chunksz"),	&runp.chunksz, sizeof(runp.chunksz),		OPTS$K_INT},
	{$ASCINI("keep"),	&runp.keep, sizeof(runp.keep),			OPTS$K_INT},
	{$ASCINI("trace"),	&runp.trace, sizeof(runp.trace),		OPTS$K_OPT},
	{$ASCINI("filedt"),	&runp.filedt, sizeof(runp.filedt),		OPTS$K_INT},
	{$ASCINI("ltt"),	&runp.ltt, sizeof(runp.ltt.sts),		OPTS$K_STR},
	{$ASCINI("rtt"),	&runp.rtt, sizeof(runp.rtt),			OPTS$K_INT},
	OPTS_NULL
};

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
	retlen = sprintf(dst, "d8:announce%u:%.*s", $ASCLEN(&runp.ltt), $ASC(&runp.ltt) );

	/*
	 * Optional list of announcers
	 */
	retlen += sprintf(dst + retlen, "13:announce-list");
	retlen += sprintf(dst + retlen, "l");

	retlen += sprintf(dst + retlen, "l%u:%se", $ASCINI("http://217.12.199.132:2710/announce"));
	retlen += sprintf(dst + retlen, "l%u:%se", $ASCINI("udp://217.12.199.132:2710/announce"));

	retlen += sprintf(dst + retlen, "l%u:%se", $ASCINI("http://50.7.134.141:2710/announce"));
	retlen += sprintf(dst + retlen, "l%u:%se", $ASCINI("udp://50.7.134.141:2710/announce"));

//	retlen += sprintf(dst + retlen, "l%u:%se", $ASCINI("udp://185.74.220.78:2710/announce"));
//	retlen += sprintf(dst + retlen, "l%u:%se", $ASCINI("udp://192.168.2.171:2710/announce"));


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
	retlen += sprintf(dst + retlen, "7:bitratei%ue", runp.bitrate);
	retlen += sprintf(dst + retlen, "7:chunkdti%ue", runp.chunkdt);
	retlen += sprintf(dst + retlen, "6:filedti%ue", runp.filedt);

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
	retlen += sprintf(dst + retlen, "12:piece lengthi%ue", runp.chunksz);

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
	if ( !$ASCLEN(&runp.source) )
		return	$LOG(STS$K_ERROR, "Stream URL must be provided by -source=<URL> option!", 1);

	/*
	 * Extract host and port from the URL, server's URI, we expect to see something like:
	 *	http://<host:port>/<URI>
	 *	http://185.74.221.226:3500/udp/235.0.0.160:1234
	 *	udp://235.11.0.33:1234
	 */
	if ( !sscanf($ASCPTR(&runp.source), "udp://%[^:]:%[^/]/%[^\n]", runp.hostname, port) )
		{
		 if ( !sscanf($ASCPTR(&runp.source), "http://%[^:]:%[^/]/%[^\n]", runp.hostname, port, $ASCPTR(&runp.uri)) )
			return	$LOG(STS$K_ERROR, "Cannot extract host & port parts fro the URL='%.*s'", $ASC(&runp.source) );
		 else	runp.stype = STMS$K_SRCHTTP;
		}
	else runp.stype = STMS$K_SRCMCAST;

	$ASCLEN(&runp.uri) = strlen($ASCPTR(&runp.uri));

	if ( !(runp.port = atoi(port)) )
		return	$LOG(STS$K_ERROR, "Error conversion '%s' to binary rpresentative", port);

	/*
	 *
	 */
	if ( !$ASCLEN(&runp.chname) )
		return	$LOG(STS$K_ERROR, "Channel name is missing, use -chname=<chname>!", 1);

	if ( !$ASCLEN(&runp.cid) )
		return	$LOG(STS$K_ERROR, "Channel Id is missing, use -cid=<cid>!", 1);

	/*
	 * Validate : keep > filedt > chunkdt
	 */
	runp.chunkdt	= $RANGE(runp.chunkdt, STMS$K_MINDELTA, STMS$K_MINDELTA * 13);
	runp.filedt	= runp.chunkdt * ((runp.filedt / runp.chunkdt) + 1);
	runp.filedt	= runp.chunkdt * $MIN(STMS$K_MAXCHUNKS, runp.filedt/runp.chunkdt);
	runp.keep		= runp.filedt + $MAX(STMS$K_MINDELTA, runp.keep);
	runp.keep		= runp.filedt + runp.keep;

	/*
	 * Compute a size of the videofragment by using fragment's chunk duration and bitrate,
	 * be advised that file size must be
	 */
	runp.bitrate	/= 8;
	if ( !(runp.chunksz = runp.chunkdt * runp.bitrate) )
		return	$LOG(STS$K_ERROR, "Chunk size iz zero, check inputs: -bitrate (%u) & -chunkdt (%u)", runp.bitrate, runp.chunkdt);

	if ( !(runp.filesz = runp.filedt * runp.bitrate) )
		return	$LOG(STS$K_ERROR, "File size iz zero, check inputs: -bitrate (%u) & -filedt (%u)", runp.bitrate, runp.filedt);

	/*
	 * Check and add path separator at end of directory specification
	 */
	if ( runp.spool.sts[runp.spool.len - 1] != __PATH_SEPARATOR )
		runp.spool.sts[runp.spool.len++] = __PATH_SEPARATOR;

	return	STS$K_SUCCESS;
}


void	outparams	(void)
{
	$LOG(STS$K_INFO, "spool[0:%u]\t= '%.*s'", $ASCLEN(&runp.spool), $ASC(&runp.spool));
	$LOG(STS$K_INFO, "chname[0:%u]\t= '%.*s'", $ASCLEN(&runp.chname), $ASC(&runp.chname));
	$LOG(STS$K_INFO, "cid[0:%u]\t= '%.*s'", $ASCLEN(&runp.cid), $ASC(&runp.cid));
	$LOG(STS$K_INFO, "source[0:%u]\t= '%.*s'", $ASCLEN(&runp.source), $ASC(&runp.source));

	$LOG(STS$K_INFO, "chunkdt\t= %u sec", runp.chunkdt);
	$LOG(STS$K_INFO, "filedt\t= %u sec", runp.filedt);
	$LOG(STS$K_INFO, "keep\t= %u sec", runp.keep);


	$LOG(STS$K_INFO, "bitrate\t= %u bytes per sec", runp.bitrate);
	$LOG(STS$K_INFO, "chunksz\t= %u octets", runp.chunksz);
	$LOG(STS$K_INFO, "filesz\t= %u octets", runp.filesz);

	$LOG(STS$K_INFO, "\t%u pieces per file", runp.filesz / runp.chunksz );

	$LOG(STS$K_INFO, "trace\t= %u", 1 == runp.trace);


	$LOG(STS$K_INFO, "hostname\t= %s:%u, source = %s", runp.hostname, runp.port,
		runp.stype == 0 ? "HTTP" : "Multicast");

	$LOG(STS$K_INFO, "URI[0:%u]\t='%.*s'", $ASCLEN(&runp.uri), $ASC(&runp.uri));
	$LOG(STS$K_INFO, "LTT[0:%u]\t='%.*s'", $ASCLEN(&runp.ltt), $ASC(&runp.ltt));
	$LOG(STS$K_INFO, "RTT\t= %u secs", runp.rtt);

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
		return	$LOG(STS$K_ERROR, "socket(AF_INET, SOCK_STREAM) -> %d", errno);

	/*
	 * Initialize socket structure
	 */
	memset( &host, 0, sizeof(host) );
	host.sin_family = AF_INET;
	host.sin_port   = htons(runp.port);

	if ( -1 !=  (status = inet_addr(runp.hostname)) )
		host.sin_addr.s_addr = status;
	else if ( (hp = gethostbyname(runp.hostname)) )
		host.sin_addr.s_addr = *(int *)hp->h_addr;
	else	return  $LOG(STS$K_ERROR, "Cannot convert '%s' to internal representative", runp.hostname);

	/*
	 * Try to connect a remote host
	 */
	for (i = 1; i < 13; i++)
		{
		$LOG(STS$K_INFO, "Connecting to %s:%u", inet_ntoa(host.sin_addr), runp.port);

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
		$LOG(STS$K_INFO, "Connected to %s:%u", inet_ntoa(host.sin_addr), runp.port);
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
	i = snprintf(buf, sizeof(buf), getfmt, $ASCPTR(&runp.uri), inet_ntoa(host.sin_addr), runp.port);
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
			$LOG(STS$K_ERROR, "pool() -> .revents = %08x, errno = %d", pfd.revents, errno);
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
 *
 *  Description: Initalize a socket  and binding it to a given multicast group.
 *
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
int	open_mcast_stream(
			int *	sock
			)
{
int	status, on = 1;
struct sockaddr_in maddr;
struct ip_mreq	mreq;

	/*
	 * Create handle of socket
	 */
	if ( 0 > (*sock = socket(AF_INET, SOCK_DGRAM | SOCK_NONBLOCK, 0)) )
		return	$LOG(STS$K_ERROR, "socket(AF_INET, SOCK_DGRAM) -> %d", errno);

	if ( setsockopt(*sock, SOL_SOCKET, SO_REUSEADDR, &on, sizeof(on)) )
		$LOG(STS$K_WARN, "setsockopt(%d, SO_REUSEADDR) : %s", *sock, strerror(errno));
	else $TRACE(__TFAC__ "setsockopt(%d, SO_REUSEADDR) :  SUCCESS", *sock);

	/*
	 * Initialize socket structure
	 */
	memset( &maddr, 0, sizeof(maddr) );
	maddr.sin_family = AF_INET;
	maddr.sin_port   = htons(runp.port);

	mreq.imr_interface.s_addr = mreq.imr_multiaddr.s_addr = maddr.sin_addr.s_addr = htonl(INADDR_ANY);

	if ( -1 !=  (status = inet_addr(runp.hostname)) )
		maddr.sin_addr.s_addr = mreq.imr_multiaddr.s_addr = status;
	else	return  $LOG(STS$K_ERROR, "Cannot convert '%s' to internal representative", runp.hostname);

	if ( bind(*sock, (struct sockaddr *)&maddr, sizeof(maddr)) )
		return	$LOG(STS$K_ERROR, "bind(%s:%d) -> %d", inet_ntoa(maddr.sin_addr), runp.port);

	/*
	 * Link to multicast group
	 */
	if ( -1 !=  (status = inet_addr(runp.hostname)) )
		mreq.imr_multiaddr.s_addr = status;
	else	return  $LOG(STS$K_ERROR, "Cannot convert '%s' to internal representative", runp.hostname);

	if ( setsockopt( *sock, IPPROTO_IP, IP_ADD_MEMBERSHIP, &mreq, sizeof(mreq)) )
		return	$LOG(STS$K_ERROR, "setsockopt() -> %d", errno);

	/*
	 * Set socket mode to non-BLOCKED mode to performs a timeout handling
	 */
//	if ( 0 > fcntl(*sock, F_SETFL, O_NONBLOCK) )
//		return	$LOG(STS$K_FATAL, "fcntl(O_NONBLOCK) -> %d", errno);

	return	$LOG(STS$K_INFO, "Linked with multicast group  %s", inet_ntoa(mreq.imr_multiaddr));
}


/*
 *++
 *  Description:  Performs scan a spool' directory for old files to be deleted.
 *--
 */
void	purger		(void)
{
int	status;
DIR	*dir;
struct dirent *dent;
struct stat	sb;
time_t	now, past;
char	buf[256];

	/*
	 * Try to open a spool's directory structure to reading
	 */
	if ( (dir = opendir ($ASCPTR(&runp.spool))) )
		{
		time(&now);
		past	= now - runp.keep;

		while ( dent = readdir (dir) )
			{
//				$TRACE("file: '%s'", dent->d_name);

			if ( strncasecmp (dent->d_name, $ASCPTR(&runp.cid), $ASCLEN(&runp.cid)) )
				continue;

			/*
			 * Construct a full file specification
			 */
			sprintf(buf, "%.*s%s", $ASC(&runp.spool), dent->d_name);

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
	else	$LOG(STS$K_WARN, "opendir ('%.*s') -> %d", $ASC(&runp.spool), errno);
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
static unsigned filelen = 0, chunklen = 0, seq = 0;
static	struct timespec stime = {0,0}, etime = {0,0};
unsigned restbytes = 0, status;
static	SHA_CTX sha1;
char	sfspec[256];

	/*
	 * Initialize file's sequence numbering ...
	 */
	if ( !seq )
		{
		clock_gettime(CLOCK_MONOTONIC, &stime);
		seq = stime.tv_sec;
		}


	if ( !fout )
		{
		/*
		 * Construct file name, open file, reset byte writtent counter
		 */
		chunklen = filelen = 0;	/* Reset byte counter writtent to current file,	*/
					/* and byte counter of the current piece	*/

					/* Save a start time of mediastream capturing	*/
		clock_gettime(CLOCK_MONOTONIC, &stime);

		sprintf(sfspec, "%.*s%.*s---%010u.dat", $ASC(&runp.spool),$ASC(&runp.cid), stime.tv_sec);
		sprintf(tfspec, "%.*s%.*s---%010u.torrent", $ASC(&runp.spool),$ASC(&runp.cid), stime.tv_sec);

		/*
		 * Set/Reset filename and hash's counter
		 */
		sprintf(sfname, "%.*s---%010u.dat", $ASC(&runp.cid), stime.tv_sec);

		hashidx = 0;
		seq++;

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
			return	$LOG(STS$K_ERROR, "SHA_Init()");
		}


	/*
	 * Do we need to switch to a next chunk/piece ?
	 */
	restbytes = ((chunklen + srclen) < runp.chunksz) ? 0 : (chunklen + srclen) % runp.chunksz;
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
		 //status = make_torrinfo	(runp.chunksz * (hashidx + 1));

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
	 * Write a next videoshit portion into the file
	 */
	filelen += srclen;

	if ( srclen != write (fout, src, srclen) )
		return	$LOG(STS$K_ERROR, "write(%u bytes) -> %d", srclen, errno);

	/*
	 * Do we need to switch output file?
	 */
	clock_gettime(CLOCK_MONOTONIC_COARSE, &etime);
	if ( (etime.tv_sec - stime.tv_sec) < runp.filedt )
		return	STS$K_SUCCESS;

	/*
	 *
	 */
	if ( !SHA1_Final (hash[hashidx], &sha1) )
		return	$LOG(STS$K_ERROR, "SHA1Result(hashindex = %u)", hashidx);

	/*
	 * Close current file, we will start recording a new file
	 */
	if ( close(fout) )
		return	$LOG(STS$K_ERROR, "close('%s'/%d) -> %d", sfname, fout, errno);

	$TRACE("Closed '%s', handle = %d, length = %u, pieces = %u", sfname, fout, filelen, hashidx);

	status = make_torrinfo	(filelen);

	$TRACE("Set/Change chunksz = %u - > %u octets", runp.chunksz, filelen / runp.chunkdt);

	runp.chunksz = filelen / runp.chunkdt;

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

	$LOG(STS$K_INFO, "Starting receiver thread ...");

	while ( !exit_flag )
		{
		/*
		 * Initate an HTTP session with source of the multimedia stream
		 */
		$TRACE("Try to connect ...");

		status = runp.stype == STMS$K_SRCHTTP ?
			open_http_stream(&pfd.fd) : open_mcast_stream(&pfd.fd);

		if ( !(1 & status) )
			{
			/*
			 * In case of communication error, sleep for some time and retry to connect again ...
			 */
			$LOG(status, "open_xxx_stream() -> %d, retry for %u seconds", status, runp.rtt);
			for (status = runp.rtt; status = sleep(status); );

			continue;
			}

		{
		int	val;
		socklen_t len = sizeof (val);

		status = sizeof(status);
		if ( getsockopt (pfd.fd, SOL_SOCKET, SO_RCVBUF, &val, &len) == -1 )
			$LOG(STS$K_ERROR, "getsockopt (%d, SOL_SOCKET, SO_RCVBUF) -> %d", pfd.fd, errno);

		$TRACE("Socket Receive buffer %d bytes", val);

		status = 1024 * 2048;
		if ( val < status )
			{
			if ( setsockopt(pfd.fd, SOL_SOCKET, SO_RCVBUF, &status, sizeof(status)) == -1 )
				$LOG(STS$K_ERROR, "setsockopt(%d, SOL_SOCKET, SO_RCVBUF, %d) ->", pfd.fd, errno);
			else	$TRACE("Socket Receive buffer %d ->%d bytes", val, status);
			}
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
//			else	$TRACE("Got %u bytes", status);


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
			$LOG(STS$K_ERROR, "Did not get any data after %u reading loops", idleloops);

		if ( close(pfd.fd) )
			$LOG(STS$K_ERROR, "close(%d) -> %d", pfd.fd, errno);

		} /* while ( !exit_flag ) */


	$LOG(STS$K_INFO, "Stop receiver thread, status = %d, exit_flag = %d", status, exit_flag);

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
pthread_t rtid;

	/*
	 * Is there a minimum arguments?
	 */
	if ( argc < 2)
		return	usage();

	$LOG(STS$K_INFO, "Starting ... (built  at "__DATE__ " " __TIME__ " with CC " __VERSION__ ")");

	/*
	 * Process command line arguments
	 */
	if ( ! (1 & (status = __starlet$getparams(argc, argv, optstbl))) )
		return	status;

	if ( $ASCLEN(&runp.log) )
		__starlet$setlogfile($ASCPTR(&runp.log));


	/*
	 * Check for presence mandatory parameters, validate & compute run params
	 */
	if ( ! (1 & (status = chkparams())) )
		return	status;
	else	outparams ();

	/*
	 * Start HTTP/TCP stream receiver receiver thread
	 */
	 if ( status = pthread_create(&rtid, 0, receiver, 0 ))
		return	$LOG(STS$K_FATAL, "pthread_create() -> %d", status);


	while ( !exit_flag )
		{
		purger();
		/*
		 * Sleep for chunk delta time
		 */
		for (status = 2 * runp.keep; status = sleep(status); );
		}

	/*
	 * Wait for exiting threads ...
	 */
	if ( status = pthread_join (rtid, NULL ))
		$LOG(STS$K_ERROR, "pthread_join() -> %d", status);

	return	STS$K_SUCCESS;
}
