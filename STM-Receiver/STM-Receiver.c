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
			-cid=starlet
			-bitrate=512000
			-chunkdt=7
			-filedt=30
			-keep=59
			-trace
			-reghost=185.74.220.78
			-report=8869
			-uid=<uid>
			-pass=<pass>
*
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
*	10-MAR-2016	RRL	Some cosmetic changes in the open_http_stream(), simplify the configuration parameters,
*				removed 'chname', added 'registry' command line option & configuration value.
*	25-MAR-2016	RRL	Added processing configuration options from file.
*	30-MAR-2016	RRL	Changed to performs publisging TI on the QI-node.
*	25-APR-2016	RRL	Fixed a problem with collapsing 'chunksz' and overflowing 'hash' array due reducing a video data stream
*				at night time. Compution of 'chunksz' is produced/provided by ARL;
*				addded a sending TI after reconnection to the QI-node;
*	27-APR-2016	RRL	Fixed a bug with using non-reenterant gethostbyname () in the open_http_stream ();
*	 9-JUN-2016	RRL	Limit adjastment of the chunk size by lower and upper limits.
*	21-JUN-2016	RRL	Added CLI option 'logsize', rename 'log' to 'logfile'.
*	29-JUN-2016	RRL	Added logic into the regcomm() to check and publish TI at interval basis.
*	 6-JUL-2016	RRL	Added /TTLIST=<Torrent Tracker URL list> to designate optional BT Trackers;
*				changed make_torrinfo () to reduce remaking statical part of TI.
*	28-JUL-2016	RRL	Changed regcomm() to prevent connection to the QI-node in case of empty TI.
*	20-SEP-2016	RRL	Some changes to prevent potential socket descriptors leaking, other diagnostic cleanuping.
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
	#include	<signal.h>
#endif

#define		_DEBUG		/* Turn ON additional debuging output of the $LOG	*/
#define		__TRACE__	/* Enable $TRACE facility macro				*/
#define		__FAC__	"STMRCV"
#define		__TFAC__	__FAC__ ": "

#include	"StarLet.h"	/* StarLet$Utils ...					*/
#include	"STM-QInfo.h"


/*
 * Globals
 */
int	exit_flag = 0;		/* Global flag supposed to set when need to stop process correctly*/

#define	STMS$K_MINDELTA		7	/* Minimum time interval/duration	*/
#define	STMS$K_MAXCHUNKS	64
#define	STMS$K_MAXTILEN		8192*2		/* Maximum .torrent file length		*/
#define	STMS$K_MINCHUNKSZ	(512*1024)	/* Minimum chunk size = 1 MB		*/
#define	STMS$K_MAXCHUNKSZ	(3*1024*1024)

#define	STMS$K_SRCHTTP		0	/* Source is the HTTP Stream		*/
#define	STMS$K_SRCMCAST		1	/* Source is UDP Multicast		*/

/*
 * Global configuration parameters
 */
const mode_t dirprot = (__S_IREAD |__S_IWRITE |__S_IEXEC) | ((__S_IREAD |__S_IEXEC) >> 3) | ((__S_IREAD |__S_IEXEC) >> 6),
	fileprot =  (__S_IREAD |__S_IWRITE) | (__S_IREAD >> 3) | (__S_IREAD >> 6) ;

ASC		logfile = {0},		/* STDOUT is the default output device		*/
					/* Log file name				*/

		spool = {$ASCINI("/tmp")},	/* A directory root to keep accumulated files	*/
		source = {$ASCINI("StarLet")};	/* An URI of source of videostream		*/

unsigned	bitrate = 512000,	/* A stream bitrate and chunk size in bytes	*/
		chunksz,
		filesz,			/* A single file size = bitrate * filedt	*/
		trace = 0,		/* Produce extensible diagnostic output		*/
		logsize = 0;		/* A limit log file size in octets		*/


time_t		keep = STMS$K_MINDELTA * 2,/* A time to keep stream			*/
		chunkdt = STMS$K_MINDELTA,/* A duration of video fragment in the chunk,	*/
					/* by another words a number of pieces in the	*/
					/* single  file.				*/
		filedt = STMS$K_MINDELTA*5;/* A stream duration keed in the single file	*/
char		hostname[128] = {0};	/* A host name/addr and TCP-port number of the HTTP*/
					/* stream source				*/
unsigned short	port = 80;

ASC		uri = {$ASCINI("StarLet.SPb.RU")},/* A server side URI			*/

		reghost = {$ASCINI("127.0.0.1:3564")}, /* Host & port of the Registry host;
					   username and password to login on the registry*/
		pass = {0};
unsigned	cid,			/* Channel Id					*/
		uid;			/* User Id					*/

					/* Local Torrent Trecker to be as first announcer*/
ASC		ltt = {$ASCINI("http://217.12.199.132:2710/announce")},
		ttlist = {0};

time_t		rtt = 13;		/* ReTry Time - an interval in second to reconnect*/
					/* to the 'source' after drop of connection	*/
int		stype = STMS$K_SRCHTTP;	/* HTTP - 0, UDP Multicast - 1			*/

OPTS	optstbl [] = {
	{$ASCINI("config"),	NULL,		0,			OPTS$K_CONF},

	{$ASCINI("trace"),	&trace,		0,			OPTS$K_OPT},
	{$ASCINI("logfile"),	&logfile,	sizeof(logfile.sts),	OPTS$K_STR},
	{$ASCINI("logsize"),	&logsize,	0,			OPTS$K_INT},

	{$ASCINI("source"),	&source,	sizeof(source.sts),	OPTS$K_STR},
	{$ASCINI("spool"),	&spool,		sizeof(spool.sts),	OPTS$K_STR},
	{$ASCINI("cid"),	&cid,		0,			OPTS$K_INT},
	{$ASCINI("bitrate"),	&bitrate,	0,			OPTS$K_INT},
	{$ASCINI("chunkdt"),	&chunkdt,	0,			OPTS$K_INT},
	{$ASCINI("chunksz"),	&chunksz,	0,			OPTS$K_INT},

	{$ASCINI("keep"),	&keep,		0,			OPTS$K_INT},
	{$ASCINI("filedt"),	&filedt,	0,			OPTS$K_INT},
	{$ASCINI("ltt"),	&ltt,		sizeof(ltt.sts),	OPTS$K_STR},

	{$ASCINI("reghost"),	&reghost,	sizeof(reghost.sts),	OPTS$K_STR},

	{$ASCINI("uid"),	&uid,		0,			OPTS$K_INT},
	{$ASCINI("pass"),	&pass,		sizeof(pass.sts),	OPTS$K_STR},
	{$ASCINI("ttlist"),	&ttlist,	sizeof(ttlist.sts),	OPTS$K_STR},

	OPTS_NULL
};

struct timeval	tmo = {13, 0}; /* Global network I/O timeout	*/

unsigned hashidx;
char	hash[STMS$K_MAXCHUNKS + 5] [SHA_DIGEST_LENGTH],	/* Piece hashes	*/
	sfname[MAXNAMLEN],		/* Filename of stored stream data		*/
	tfspec[MAXNAMLEN],		/* Torrent file name	*/
	tibuf[STMS$K_MAXTILEN],		/* Torrent Info	as is	*/
	ti[STMQR$ATTR_TILEN];		/* Torrent Info	as is	*/
unsigned short tilen;
unsigned tiseq = 0;			/* A TI sequence number	*/

					/* Mutex and condition variables has been used	*/
					/* for signaling that new TI is ready to send	*/
					/* to registry host				*/
pthread_mutex_t	timtx = PTHREAD_MUTEX_INITIALIZER;
pthread_cond_t	ticond= PTHREAD_COND_INITIALIZER;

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
int	status, retlen = 0, fout, hlen;
static	char	tiprolog[1024];
static	short tiprolen = 0;

	/*
	* Create torrent file ...
	*/
	if ( 0 > (fout = open(tfspec, O_CREAT | O_WRONLY | O_TRUNC, fileprot)) )
		return	$LOG(STS$K_ERROR, "open('%s') -> %d", tfspec, errno);
	else	$IFTRACE(trace, __TFAC__ "Created '%s', handle=%d",  tfspec, fout);

	chmod(tfspec, fileprot);

	/*
	 * At first run we make a statical part of the Torrent Info
	 */
	if ( !tiprolen )
		{
		/*
		* First announcer
		*/
		retlen = sprintf(tibuf, "d8:announce%u:%.*s", $ASCLEN(&ltt), $ASC(&ltt) );

		/*
		 * Optional list of announcers
		 */
		retlen += sprintf(tibuf + retlen, "13:announce-list");
		retlen += sprintf(tibuf + retlen, "l");

#if 0
		retlen += sprintf(tibuf + retlen, "l%u:%se", $ASCINI("http://217.12.199.132:2710/announce"));
		retlen += sprintf(tibuf + retlen, "l%u:%se", $ASCINI("udp://217.12.199.132:2710"));

		retlen += sprintf(tibuf + retlen, "l%u:%se", $ASCINI("http://50.7.134.141:2710/announce"));
		retlen += sprintf(tibuf + retlen, "l%u:%se", $ASCINI("udp://50.7.134.141:2710"));

		retlen += sprintf(tibuf + retlen, "l%u:%se", $ASCINI("udp://185.74.220.78:2710"));
		//retlen += sprintf(tibuf + retlen, "l%u:%se", $ASCINI("udp://192.168.2.133:2710"));
#endif

		{
		char *tt = NULL, *ctx = NULL;

		while ( tt = strtok_r(ctx ? NULL : $ASCPTR(&ttlist), ",", &ctx) )
			{
			$IFTRACE(trace, __TFAC__ "tt = '%s'", tt);
			retlen += sprintf(tibuf + retlen, "l%u:%se", strlen(tt), tt);

			}
		}


	/*
		while (announce_list++)
			retlen += sprintf(tibuf + retlen, "l%u:%.*se", $ASCLEN(&announce_list), $ASC(announce_list) );
	*/

		retlen += sprintf(tibuf + retlen, "e");

		/*
		 * Comments ... - no comments
		*/
		retlen += sprintf(tibuf + retlen, "7:comment%u:%s", $ASCINI("http://www.starlet.spb.ru/") );

		/*
		 * Hmm ... place for us ...
		 */
		retlen += sprintf(tibuf + retlen, "10:created by%u:%s", $ASCINI("StarLet Team P2P multimedia $treaming $ystem") );


		/*
		 * Fucking shit
		 */
		retlen += sprintf(tibuf + retlen, "8:encoding%u:%s", $ASCINI("UTF-8") );

		memcpy(tiprolog, tibuf, tiprolen = retlen);
		}
	else	memcpy(tibuf, tiprolog, retlen = tiprolen);



	/*
	 * bitrate, chunkdt, filedt ...
	 */
	retlen += sprintf(tibuf + retlen, "7:bitratei%ue", bitrate);
	retlen += sprintf(tibuf + retlen, "7:chunkdti%ue", chunkdt);
	retlen += sprintf(tibuf + retlen, "6:filedti%ue", filedt);

	/*
	 *
	 */
	retlen += sprintf(tibuf + retlen, "13:creation datei%ue", time(0));

	/*
	 * Main section
	 */

	/* 4:infod6:lengthi1470000e4:name22:$$$--starlet-00001.dat   12:piece lengthi65536e6:pieces460: */
	retlen += sprintf(tibuf + retlen,  "4:infod6:lengthi%ue4:name%u:%s", filesz, strlen(sfname), sfname );

	/*
	 *
	 */
	retlen += sprintf(tibuf + retlen, "12:piece lengthi%ue", chunksz);

	/*
	 *
	 */
	hlen = (hashidx + 1) * SHA_DIGEST_LENGTH;
	retlen += sprintf(tibuf + retlen, "6:pieces%u:", hlen);

	$IFTRACE(trace, __TFAC__ "Torrent info[0:%u] = '%.*s ...", retlen, retlen, tibuf);

	memcpy(tibuf + retlen, hash, hlen);
	retlen += hlen;

	$IFTRACE(trace, __TFAC__ "Added %u hashes, total length = %u octets", hashidx + 1, hlen);

	tibuf[retlen++] = 'e';
	tibuf[retlen++] = 'e';

	if ( retlen != write (fout, tibuf, retlen) )
		$LOG(STS$K_ERROR, "write(%u bytes) -> %d", retlen, errno);

	if ( close(fout) )
		return	$LOG(STS$K_ERROR, "close('%s'/%d) -> %d", tfspec, fout, errno);

	$IFTRACE(trace, __TFAC__ "Closed '%s', handle=%d.", tfspec, fout);

	/*
	 * Make a copy of the TI, signaling the TIput thread that new TI is ready to send
	 */
	if ( status = pthread_mutex_lock (&timtx) )
		$LOG(STS$K_FATAL, "pthread_mutex_lock() -> %d, errno = %d", status, errno);
	else	{
		memcpy(ti, tibuf, tilen = $MIN(retlen, STMQR$ATTR_TILEN));
		$ATOMIC_INC(tiseq);	/* Increment serial number of the TI	*/

		$IFTRACE(trace, __TFAC__ "Made a TI copy, %d bytes, tiseq = %u", tilen, tiseq);

		if ( status = pthread_cond_broadcast (&ticond) )
			$LOG(STS$K_FATAL, "pthread_cond_broadcast() -> %d, errno = %d", status, errno);

		if ( status = pthread_mutex_unlock(&timtx) )
			$LOG(STS$K_FATAL, "pthread_mutex_unlock() -> %d, errno = %d", status, errno);
		}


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
char	buf[512];

	/*
	 * Stream URL cannot be empty!
	 */
	if ( !$ASCLEN(&source) )
		return	$LOG(STS$K_ERROR, "Stream URL must be provided by -source=<URL> option!", 1);

	/*
	 * Extract host and port from the URL, server's URI, we expect to see something like:
	 *	http://<host:port>/<URI>
	 *	http://185.74.221.226:3500/udp/235.0.0.160:1234
	 *	udp://235.11.0.33:1234
	 */
	if ( !sscanf($ASCPTR(&source), "udp://%[^:]:%[^/]/%[^\n]", hostname, buf) )
		{
		 if ( !sscanf($ASCPTR(&source), "http://%[^:]:%[^/]/%[^\n]", hostname, buf, $ASCPTR(&uri)) )
			return	$LOG(STS$K_ERROR, "Cannot extract host & port parts fro the URL='%.*s'", $ASC(&source) );
		 else	stype = STMS$K_SRCHTTP;
		}
	else stype = STMS$K_SRCMCAST;

	$ASCLEN(&uri) = strlen($ASCPTR(&uri));

	if ( !(port = atoi(buf)) )
		return	$LOG(STS$K_ERROR, "Error conversion '%s' to binary rpresentative", buf);

	/*
	 *
	 */
	$ASCLEN(&ttlist) = __starlet$collapse($ASCPTR(&ttlist), $ASCLEN(&ttlist));
	$ASCLEN(&ltt) = __starlet$collapse($ASCPTR(&ltt), $ASCLEN(&ltt));

	if ( !$ASCLEN(&ltt) )
		return	$LOG(STS$K_ERROR, "Local Torrent Tracker host address is missing, use -ltt=<URL>!");

	$ASCLEN(&reghost) = __starlet$collapse($ASCPTR(&reghost), $ASCLEN(&reghost));

	if ( !$ASCLEN(&reghost) )
		return	$LOG(STS$K_ERROR, "Registry host address is missing, use -reghost=<registry_host>!");

	if ( !cid )
		return	$LOG(STS$K_ERROR, "Content Id is missing, use -cid=<cid>!");

	if ( !uid )
		return	$LOG(STS$K_ERROR, "User Id is missing, use -uid=<uid>!");

	/*
	 * Validate : keep > filedt > chunkdt
	 */
	chunkdt	= $RANGE(chunkdt, STMS$K_MINDELTA, STMS$K_MINDELTA * 13);
	filedt	= chunkdt * ((filedt / chunkdt) + 1);
	filedt	= chunkdt * $MIN(STMS$K_MAXCHUNKS, filedt/chunkdt);
	keep	= filedt + $MAX(STMS$K_MINDELTA, keep);
	keep	= filedt + keep;

	/*
	 * Compute a size of the videofragment by using fragment's chunk duration and bitrate,
	 * be advised that file size must be
	 */
	bitrate	/= 8;
	if ( !(chunksz = chunkdt * bitrate) )
		return	$LOG(STS$K_ERROR, "Chunk size iz zero, check inputs: -bitrate (%u) & -chunkdt (%u)", bitrate, chunkdt);

	if ( !(filesz = filedt * bitrate) )
		return	$LOG(STS$K_ERROR, "File size iz zero, check inputs: -bitrate (%u) & -filedt (%u)", bitrate, filedt);

	/*
	 * Check and add path separator at end of directory specification
	 */
	if ( spool.sts[spool.len - 1] != __PATH_SEPARATOR )
		{
		spool.sts[spool.len++] = __PATH_SEPARATOR;
		spool.sts[spool.len] = '\0';
		}

	return	STS$K_SUCCESS;
}


void	outparams	(void)
{
	$LOG(STS$K_INFO, "spool[0:%u]\t= '%.*s'", $ASCLEN(&spool), $ASC(&spool));
	$LOG(STS$K_INFO, "cid\t= %d", cid);
	$LOG(STS$K_INFO, "source[0:%u]\t= '%.*s'", $ASCLEN(&source), $ASC(&source));

	$LOG(STS$K_INFO, "reghost[0:%u]\t= '%.*s'", $ASCLEN(&reghost), $ASC(&reghost));
	$LOG(STS$K_INFO, "uid\t= %d", uid);


	$LOG(STS$K_INFO, "chunkdt\t= %u sec", chunkdt);
	$LOG(STS$K_INFO, "filedt\t= %u sec", filedt);
	$LOG(STS$K_INFO, "keep\t= %u sec", keep);


	$LOG(STS$K_INFO, "bitrate\t= %u bytes per sec", bitrate);
	$LOG(STS$K_INFO, "chunksz\t= %u octets", chunksz);
	$LOG(STS$K_INFO, "filesz\t= %u octets", filesz);

	$LOG(STS$K_INFO, "\t%u pieces per file", filesz / chunksz );

	$LOG(STS$K_INFO, "trace\t= %u", 1 == trace);


	$LOG(STS$K_INFO, "hostname\t= %s:%u, source = %s", hostname, port,
		stype == 0 ? "HTTP" : "Multicast");

	$LOG(STS$K_INFO, "URI[0:%u]\t='%.*s'", $ASCLEN(&uri), $ASC(&uri));
	$LOG(STS$K_INFO, "LTT[0:%u]\t='%.*s'", $ASCLEN(&ltt), $ASC(&ltt));
	$LOG(STS$K_INFO, "TTLIST[0:%u]\t='%.*s'", $ASCLEN(&ttlist), $ASC(&ttlist));
	$LOG(STS$K_INFO, "RTT\t= %u secs", rtt);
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
struct hostent hpbuf = {0}, *hp = NULL;
struct sockaddr_in rsock;
char	buf[1024] = {0, 0, 0, 0} , *ptail = buf;
const char getfmt [] = {"GET /%s HTTP/1.1\r\n"\
			"Host: %s:%u\r\n"\
			"Range: bytes=0-\r\n"\
			"Connection: close\r\n"\
			"User-Agent: STM-Receiver X-01\r\n\r\n"};
struct pollfd pfd = {0, POLLIN, 0};

	/*
	 * Initialize socket structure
	 */
	memset( &rsock, 0, sizeof(rsock) );
	rsock.sin_family = AF_INET;
	rsock.sin_port   = htons(port);

#ifndef	WIN32
	if ( -1 !=  (status = inet_addr(hostname)) )
		rsock.sin_addr.s_addr = status;
	else if ( !gethostbyname_r(hostname, &hpbuf, buf, sizeof(buf), &hp, &status) )
		rsock.sin_addr.s_addr = *((int *)hp->h_addr);
	else	return  $LOG(STS$K_ERROR, "Cannot convert '%s' to internal representative, status = %d, errno = %d", hostname, status, errno);
#else
	if ( -1 !=  (status = inet_addr(host)) )
		rsock.sin_addr.s_addr = status;
	else if ( hp = gethostbyname(host) )
		rsock.sin_addr.s_addr = *((int *)hp->h_addr);
	else	return  $LOG(STS$K_ERROR, "Cannot convert '%s' to internal representative, errno = %d", hostname, errno);
#endif


	/*
	 * Create handle of socket
	 */
	if ( 0 > (pfd.fd = *sock = socket(AF_INET, SOCK_STREAM, 0)) )
		return	$LOG(STS$K_ERROR, "socket(AF_INET, SOCK_STREAM) -> %d", errno);

	/*
	 * Try to connect a remote host
	 */
	for (i = 1; i < 13; i++)
		{
		$LOG(STS$K_INFO, "Connecting sd=%d to %s:%u", *sock, inet_ntoa(rsock.sin_addr), port);

		if ( !(status = connect( *sock,(struct sockaddr *) &rsock, sizeof(struct sockaddr_in))) )
			break;

		$LOG(STS$K_ERROR, "connect(%d) -> %d", *sock, errno);

		if ( !hp )
			break;
		else if ( !hp->h_addr_list[i] )
			break;
		else if ( !(rsock.sin_addr.s_addr = *((int *)hp->h_addr_list[i])) )
			break;
		}

	/*
	 * Check result of establishing of TCP-connection
	 */
	if ( !status )
		$LOG(STS$K_INFO, "Connected sd=%d to %s:%u", *sock, inet_ntoa(rsock.sin_addr), port);
	else	{
		close(*sock);
		return STS$K_ERROR;
		}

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
	i = snprintf(buf, sizeof(buf), getfmt, $ASCPTR(&uri), inet_ntoa(rsock.sin_addr), port);
	if ( i != (status = send(*sock, buf, i, 0)) )
		{
		close(*sock);
		return	$LOG(STS$K_ERROR, "send(%d) -> %d", *sock, errno);
		}

	$LOG(STS$K_INFO, "Sent: '%.*s'", i, buf);

	/*
	 * Set socket mode to non-BLOCKED mode to performs a timeout handling
	 */
	if ( 0 > fcntl(*sock, F_SETFL, O_NONBLOCK) )
		{
		close(*sock);
		return	$LOG(STS$K_FATAL, "fcntl(%d, O_NONBLOCK) -> %d", *sock, errno);
		}

	/*
	 * Reading byte-by-byte HTTP's header up to termination sequence: <CR><LF><CR><LF>
	 */
	for (i = sizeof(buf), ptail = buf; (!exit_flag) && i; i-- )
		{
		/*
		 * Wait for incoming data ...
		 */
		if( 0 >  (status = poll(&pfd, 1, tmo.tv_sec * 1000)) )
			{
			close(*sock);
			return	$LOG(STS$K_ERROR, "poll(%d) -> %d", pfd.fd, errno);
			}
		else if ( !pfd.revents )
			continue;
		else if( !(pfd.revents & POLLIN) )
			{
			$LOG(STS$K_ERROR, "pool(%d) -> .revents = %08x, errno = %d", pfd.fd, pfd.revents, errno);
			continue;
			}

		/*
		 * Get a next byte from the network buffer
		 */
		if ( 0 > (status = recv(*sock, ptail, 1, 0)) )
			{
			close(*sock);
			return	$LOG(STS$K_ERROR, "recv(%d) -> %d", *sock, errno);
			}
		else if ( !status )
			continue;

		/*
		 * <CR><LF><CR><LF> ?
		 */
		if ( (i >= sizeof(CRLFCRLF))
			&& (status = ((*((int *) (ptail - sizeof(CRLFCRLF)))) == CRLFCRLF)) )
			break;
		else	status = STS$K_FATAL;

		ptail++;
		}

	if ( !(status & 1) )
		{
		close(*sock);
		return	status;
		}

	return	$LOG(STS$K_INFO, "Recvd: '%.*s'", ptail - buf, buf);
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
	 * Initialize socket structure
	 */
	memset( &maddr, 0, sizeof(maddr) );
	maddr.sin_family = AF_INET;
	maddr.sin_port   = htons(port);

	mreq.imr_interface.s_addr = mreq.imr_multiaddr.s_addr = maddr.sin_addr.s_addr = htonl(INADDR_ANY);

	if ( -1 !=  (status = inet_addr(hostname)) )
		maddr.sin_addr.s_addr = mreq.imr_multiaddr.s_addr = status;
	else	return  $LOG(STS$K_ERROR, "Cannot convert '%s' to internal representative", hostname);

	/*
	 * Create handle of socket
	 */
	if ( 0 > (*sock = socket(AF_INET, SOCK_DGRAM | SOCK_NONBLOCK, 0)) )
		return	$LOG(STS$K_ERROR, "socket(AF_INET, SOCK_DGRAM) -> %d", errno);

	if ( setsockopt(*sock, SOL_SOCKET, SO_REUSEADDR, &on, sizeof(on)) )
		$LOG(STS$K_WARN, "setsockopt(%d, SO_REUSEADDR) : %s", *sock, strerror(errno));
	else $IFTRACE(trace, __TFAC__ __TFAC__ "setsockopt(%d, SO_REUSEADDR) :  SUCCESS", *sock);

	if ( bind(*sock, (struct sockaddr *)&maddr, sizeof(maddr)) )
		{
		close(*sock);
		return	$LOG(STS$K_ERROR, "bind(%d, %s:%d) -> %d", *sock, inet_ntoa(maddr.sin_addr), port, errno);
		}

	/*
	 * Link to multicast group
	 */
	if ( setsockopt( *sock, IPPROTO_IP, IP_ADD_MEMBERSHIP, &mreq, sizeof(mreq)) )
		{
		close(*sock);
		return	$LOG(STS$K_ERROR, "setsockopt(%d) -> %d", *sock, errno);
		}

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
DIR	*dir;
struct dirent *dent;
struct stat	sb;
time_t	now, past;
char	buf[256], filemask[32];

	sprintf(filemask, "%d---*.*", cid);

	/*
	 * Try to open a spool's directory structure to reading
	 */
	if ( (dir = opendir ($ASCPTR(&spool))) )
		{
		time(&now);
		past	= now - keep;

		while ( dent = readdir (dir) )
			{
			//$IFTRACE(trace, __TFAC__ "file: '%s' vs '%s'", dent->d_name, scid);

			if ( !__starlet$pattern_match (dent->d_name, filemask) )
				continue;

			//$IFTRACE(trace, __TFAC__ "file: '%s' vs '%s'", dent->d_name, scid);


			/*
			 * Construct a full file specification
			 */
			sprintf(buf, "%.*s%s", $ASC(&spool), dent->d_name);

			if ( stat(buf, &sb) )
				$LOG (STS$K_ERROR, "stat('%s') ->%d", buf, errno);
			else	{
//				$IFTRACE(trace, __TFAC__ "Last modification date '%s': %s ", buf, ctime(&sb.st_mtime));

				if ( (sb.st_mtime < past) )
					{
					if ( unlink(buf) )
						$LOG (STS$K_ERROR, "unlink('%s') ->%d", buf, errno);
					else	$IFTRACE(trace, __TFAC__ "Deleted '%s'", buf);
					}
				}
			}

		closedir (dir);
		}
	else	$LOG(STS$K_WARN, "opendir ('%.*s') -> %d", $ASC(&spool), errno);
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
		clock_gettime(CLOCK_MONOTONIC_RAW, &stime);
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

		sprintf(sfspec, "%.*s%d---%010u.dat", $ASC(&spool), cid, stime.tv_sec);
		sprintf(tfspec, "%.*s%d---%010u.torrent", $ASC(&spool), cid, stime.tv_sec);

		/*
		 * Set/Reset filename and hash's counter
		 */
		sprintf(sfname, "%d---%010u.dat", cid, stime.tv_sec);

		hashidx = 0;
		seq++;

		/*
		 * Create file ...
		 */
		if ( 0 > (fout = open(sfspec, O_CREAT | O_WRONLY | O_TRUNC, fileprot)) )
			return	$LOG(STS$K_ERROR, "open('%s') -> %d", sfspec, errno);

		chmod(sfspec, fileprot);

		$IFTRACE(trace, __TFAC__ "Opened '%s', handle=%d", sfspec, fout);

		/*
		 * Initialize/Reset SHA1 context
		 */
		if ( !SHA1_Init (&sha1) )
			return	$LOG(STS$K_ERROR, "SHA_Init()");
		}


	/*
	 * Do we need to switch to a next chunk/piece ?
	 */
	restbytes = ((chunklen + srclen) < chunksz) ? 0 : (chunklen + srclen) % chunksz;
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
		 //status = make_torrinfo	(chunksz * (hashidx + 1));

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
	 * We switching to a next file in 2 case: videofragment duration or a number of hash-es
	 */
	if ( hashidx < STMS$K_MAXCHUNKS )
		{
		clock_gettime(CLOCK_MONOTONIC_COARSE, &etime);
		if ( (etime.tv_sec - stime.tv_sec) < filedt )
			return	STS$K_SUCCESS;
		}
	else	$IFTRACE(trace, __TFAC__ "hashidx = %d, maxchunks = %d", hashidx, STMS$K_MAXCHUNKS);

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

	fout = 0;

	$IFTRACE(trace, __TFAC__ "Closed '%s', handle = %d, length = %u, pieces = %u", sfname, fout, filelen, hashidx);

	status = make_torrinfo	(filelen);

	$IFTRACE(trace, __TFAC__ "Current chunksz = %u, calculated chunksz = %u octets", chunksz, filelen / chunkdt);
	chunksz = $RANGE(STMS$K_MINCHUNKSZ, STMS$K_MAXCHUNKSZ, (filelen / chunkdt));
	$IFTRACE(trace, __TFAC__ "New chunksz = %u", chunksz);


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
		$IFTRACE(trace, __TFAC__ "Try to connect ...");

		status = stype == STMS$K_SRCHTTP ?
			open_http_stream(&pfd.fd) : open_mcast_stream(&pfd.fd);

		if ( !(1 & status) )
			{
			/*
			 * In case of communication error, sleep for some time and retry to connect again ...
			 */
			$LOG(status, "open_xxx_stream() -> %d, retry for %u seconds", status, rtt);
			for (status = rtt; status = sleep(status); );

			continue;
			}

		{
		int	val;
		socklen_t len = sizeof (val);

		if ( getsockopt (pfd.fd, SOL_SOCKET, SO_RCVBUF, &val, &len) == -1 )
			$LOG(STS$K_ERROR, "getsockopt (%d, SOL_SOCKET, SO_RCVBUF) -> %d", pfd.fd, errno);

		$IFTRACE(trace, __TFAC__ "Socket Receive buffer %d bytes", val);

		status = 1024 * 2048;
		if ( val < status )
			{
			if ( setsockopt(pfd.fd, SOL_SOCKET, SO_RCVBUF, &status, sizeof(status)) == -1 )
				$LOG(STS$K_ERROR, "setsockopt(%d, SOL_SOCKET, SO_RCVBUF, %d) ->", pfd.fd, errno);
			else	$IFTRACE(trace, __TFAC__ "Socket Receive buffer %d ->%d bytes", val, status);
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
				$LOG(STS$K_ERROR, "poll(%d) -> %d", pfd.fd, errno);
				break;
				}
			else if ( !pfd.revents )
				continue;
			else if( !(pfd.revents & POLLIN) )
				{
				$LOG(STS$K_ERROR, "pool(%d) -> revents = %08x", pfd.fd, pfd.revents);
				continue;
				}

			/*
			 * Get a next portion of the media stream from the socket network buffer
			 */
			if ( 0 > (status = recv(pfd.fd, buf, sizeof(buf), 0)) )
				{
				$LOG(STS$K_ERROR, "recv(%d) -> %d", pfd.fd, errno);
				break;
				}
			else if ( !status )
				continue;
//			else	$IFTRACE(trace, __TFAC__ "Got %u bytes", status);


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

		if ( !errno && idleloops )
			$LOG(STS$K_ERROR, "Did not get any data after %u reading loops", idleloops);
		else	if ( errno )
			$LOG(STS$K_ERROR, "Stop receiving stream due errno = %d", errno);

		if ( close(pfd.fd) )
			$LOG(STS$K_ERROR, "close(%d) -> %d", pfd.fd, errno);

		} /* while ( !exit_flag ) */


	$LOG(STS$K_INFO, "Stop receiver thread, status = %d, exit_flag = %d", status, exit_flag);

	return	NULL;
}



/**
 * @brief tiput	- a thread to performs updating the Torrent Info on the QI-Registry node
 */
int	qi_tiput		(int chan)
{
int	status;
STMQR_PDU pdu;
ILE2	out [] = { {STMQR$ATTR_TINFO, tilen, ti}, $ILENULL};

	$IFTRACE(trace, __TFAC__ "[#%d]  ->PutTI, CID=%d, tiseq = %u",chan,  cid, tiseq);

	status = _stmqr$ile2pdu (&pdu, out, sizeof(pdu));
	pdu.code = STMQR$REQ_PUTI;
	status = _stmqr$send_pdu (chan, &pdu);

	if ( 1 & (status = _stmqr$read_pdu (chan, &pdu, sizeof(pdu))) )
		{
		$IFTRACE(trace, __TFAC__ "[#%d]  <-Answer: code = %08x", chan, pdu.code);
		status = pdu.code;
		}

	return	status;
}


/**
 *
 */
int	qi_auth		(int chan)
{
int	status;
short	lenwel = 0, nonlen = 0;
STMQR_PDU pdu;
char	nonce [ 128 ], welcome [1024];
ILE3	in_items [] = { {STMQR$ATTR_WELCOME, sizeof(welcome), welcome, &lenwel},
		{STMQR$ATTR_NONCE, sizeof(nonce), nonce, &nonlen},  $ILENULL};

	/*
	 * I. Authentication phase
	 *
	 * After of connection we expect a set of attributes from server as an initation of the authentication phase
	 * We expect:
	 *	Welcome message - its a just welcome message , no more
	 *	NoNonce - it's has been randomly generated sequence of octets
	 */
	if ( !(1 & (status = _stmqr$read_pdu (chan, &pdu, sizeof(pdu)))) )
		return	status;

	if ( !(1 & (status = _stmqr$pdu2ile (&pdu, in_items))) )
		return	status;

#if	0
	$IFTRACE(trace, __TFAC__ "[#%d] Welcome[0:%u] = '%.*s'", chan, lenwel, lenwel, welcome);
	$IFTRACE(trace, __TFAC__ "[#%d] NoOnce %u octets", chan, nonlen);
	$DUMPHEX(nonce, nonlen);
#endif

	{ /* I.1 Generate a SHA1 digest = f(user, nonce, password) */
	unsigned	_uid = htonl(uid);
	char	buf[128], user[128],
		digest[SHA_DIGEST_LENGTH], snonce[SHA_DIGEST_LENGTH*2];

	SHA_CTX	sha;
	ILE2	out [] = {
		{STMQR$ATTR_UID, sizeof(_uid), &_uid},
		{STMQR$ATTR_DIGEST, sizeof(digest), digest}, $ILENULL };

	/* UID + pwd */
	SHA1_Init(&sha);
	SHA1_Update (&sha, user, sprintf(user, "%d%.*s", uid, $ASC(&pass)) );
	SHA1_Final (digest, &sha);
	$BIN2HEX(digest, buf, SHA_DIGEST_LENGTH);

	/* SHA1 (SHA1(UID + pwd) + NoOnce)	*/
	SHA1_Init(&sha);
	SHA1_Update (&sha, buf, SHA_DIGEST_LENGTH * 2);

	$BIN2HEX(nonce, snonce, nonlen);

	SHA1_Update (&sha, snonce, nonlen * 2);
	SHA1_Final (digest, &sha);

	/*
	 * From PDU and send to network ...
	 */
	status = _stmqr$ile2pdu (&pdu, out, sizeof(pdu));
	pdu.code = STMQR$REQ_AUTH;
	status = _stmqr$send_pdu (chan, &pdu);

	$IFTRACE(trace, __TFAC__ "[#%d]  ->Auth, UID=%d, status = %08x", chan, uid, status);

	/*
	 * Wait and read an answer , check Authentication condition status
	 */
	if ( !(1 & (status = _stmqr$read_pdu (chan, &pdu, sizeof(pdu)))) )
		return	$LOG(STS$K_FATAL,"[#%d] Error reading answer, status = %d, errno = %d", chan, status, errno);

	$IFTRACE(trace, __TFAC__ "[#%d]  <-Answer: code = %08x", chan, pdu.code);

	if ( !(1 & (status = pdu.code)) )
		return	status;
	}

	{ /* Registering itself as a stream broadcaster	*/
	unsigned _cid = ntohl(cid);
	ILE2	out [] = { {STMQR$ATTR_CID, sizeof(_cid), &_cid}, $ILENULL};

	status = _stmqr$ile2pdu (&pdu, out, sizeof(pdu));
	pdu.code = STMQR$REQ_REGCID;
	status = _stmqr$send_pdu (chan, &pdu);

	$IFTRACE(trace, __TFAC__ "[#%d]  ->RegCID, UID=%d, status = %08x", chan, uid, status);
	}

	/*
	 * Wait and read an answer , check Authentication condition status
	 */
	if ( !(1 & (status = _stmqr$read_pdu (chan, &pdu, sizeof(pdu)))) )
		return	$LOG(STS$K_FATAL,"[#%d] Error reading answer, status = %d, errno = %d", chan, status, errno);

	$IFTRACE(trace, __TFAC__ "[#%d]  <-Answer: code = %08x", chan, pdu.code);
	return	pdu.code;
}


void	*	regcomm	(char * reghost)
{
int	status, chan = 0, _tmo = 3, port = STMQR$K_PORT;
struct	timespec stime = {0, 0}, etime = {0, 0}, delta = {_tmo, 0};
struct sockaddr_in lsock;
pthread_mutex_t __mtx = PTHREAD_MUTEX_INITIALIZER;
char	host[128], sport[32];
unsigned	__tiseq = 0;

	$LOG(STS$K_INFO, "Start Registry communication thread, reghost='%s', _tmo = %d ... ", reghost, _tmo);

	/*
	 * QI = '172.16.1.24:3353'
	 */
	if ( !sscanf(reghost, "%[^:\n]:%[^\n]", host, sport) )
		{
		$LOG (STS$K_FATAL, "Error parsing '%s'! Stop thread!", reghost);
		pthread_exit(NULL);
		}

	port = atoi(sport);
	port = port ? port : STMQR$K_PORT;

	while ( !exit_flag )
		{
		/* Don't try to anything if there is no TI */
		if ( !tilen )
			{
			for (status = STMS$K_MINDELTA; status = sleep(status); );
			continue;
			}

		/*
		 * Connect to remote server
		 */
		if ( !chan )
			{
			if (!(1 & (status = _stmqr$connect(&chan, &lsock, host, port, 0))) )
				{
				chan = 0;

				$LOG(STS$K_ERROR, "Error open connection to %s:%d, retry in %d seconds ...", host, port, _tmo);
				for (status = _tmo; status = sleep(status); );

				continue;
				}
			else	{
				/*
				 * Perform an authentication and registering itself as broadcaster for the CID
				 */
				if ( !(qi_auth(chan)) )
					{
					_stmqr$shut(chan);
					chan = 0;

					$LOG(STS$K_ERROR, "Error publishing CID=%d, retry in %d seconds ...", cid, _tmo);
					for (status = _tmo; status = sleep(status); );

					continue;
					}

				/*
				 * Send TI after connect/reconnect
				 */
				if ( tilen )
					{
					if ( status = pthread_mutex_lock(&timtx) )
						$LOG(STS$K_FATAL, "pthread_mutex_lock() -> %d, errno = %d", status, errno);
					else	{
						status = qi_tiput(chan);

						if ( pthread_mutex_unlock(&timtx) )
							$LOG(STS$K_FATAL, "pthread_mutex_unlock(), errno = %d", errno);
						}
					}

				}
			}


	       /*
		* Waiting for a condition: new TI is ready!!!
		*/
		if ( status = clock_gettime(CLOCK_REALTIME, &stime) )
		       $LOG(STS$K_ERROR, "clock_gettime -> %d", status);

		__starlet$add_time (&stime, &delta, &etime);

		if ( status = pthread_mutex_lock(&__mtx) )
			$LOG(STS$K_FATAL, "pthread_mutex_lock() -> %d, errno = %d", status, errno);

		status = pthread_cond_timedwait(&ticond, &__mtx, &etime);

		if ( pthread_mutex_unlock(&__mtx) )
			$LOG(STS$K_FATAL, "pthread_mutex_unlock(), errno = %d", errno);

		if ( status && (status != ETIMEDOUT) )
			{
			status = $LOG( STS$K_ERROR, "pthread_cond_timedwait() -> %d", status);
			continue;
			}

		if ( (status == ETIMEDOUT) && (__tiseq == tiseq) )
			continue;

		if ( status = pthread_mutex_lock(&timtx) )
			$LOG(STS$K_FATAL, "pthread_mutex_lock() -> %d, errno = %d", status, errno);
		else	{
			status = qi_tiput(chan);

			__tiseq = tiseq;

			if ( pthread_mutex_unlock(&timtx) )
				$LOG(STS$K_FATAL, "pthread_mutex_unlock(), errno = %d", errno);
			}

		if ( !(1 & status) )
			{
			_stmqr$shut(chan);
			chan = 0;

			$LOG(STS$K_ERROR, "Error publishing TI for CID=%d.", cid);
			}
		}

	_stmqr$shut(chan);

	$LOG(STS$K_INFO, "Stop Registry communication thread, exit_flag = %d", exit_flag);

}

void	sig_handler (int signo)
{
static	unsigned signalcounts = 0;

	if ( signo == SIGUSR1 )
		{
		$LOG(STS$K_INFO, "Set /TRACE=%s", (trace != trace) ? "ON" : "OFF");
		return;
		}
	else if ( (signo == SIGTERM) || (signo == SIGINT) || (signo == SIGSEGV) )
		exit_flag = $LOG(STS$K_INFO, "Get the %d/%x (%s) signal, set exit_flag!", signo, signo, strsignal(signo));
	else	$LOG(STS$K_INFO, "Get the %d/%x (%s) signal, set exit_flag!", signo, signo, strsignal(signo));

	if ( ++signalcounts > 13 )
		exit(0);
}

int	main	(int argc, char *argv[])
{
int	status;
pthread_t rcvtid, regtid;

	/*
	 * Is there a minimum arguments?
	 */
	if ( argc < 2)
		return	usage();

	$LOG(STS$K_INFO, "Starting ... (built  at "__DATE__ " " __TIME__ " with CC " __VERSION__ ")");

	/*
	 * Process configuration options from stdin or from given file
	*/
	if ( !(1 & (status = __starlet$getparams(argc, argv, optstbl))) )
		return	status;

	if ( $ASCLEN(&logfile) )
		__starlet$setlogfile($ASCPTR(&logfile));

	/*
	 * Check for presence mandatory parameters, validate & compute run params
	 */
	if ( ! (1 & (status = chkparams())) )
		return	status;
	else	outparams ();

	/*
	 * Establishning a signals handler
	 */
	if ( (signal(SIGTERM, sig_handler)) == SIG_ERR )
		$LOG(STS$K_ERROR, "Error establishing singal's handler, error = %d", errno);
	if ( (signal(SIGINT, sig_handler)) == SIG_ERR )
		$LOG(STS$K_ERROR, "Error establishing singal's handler, error = %d", errno);
	if ( (signal(SIGUSR1, sig_handler)) == SIG_ERR )
		$LOG(STS$K_ERROR, "Error establishing singal's handler, error = %d", errno);


	/*
	 * Start HTTP/TCP stream receiver receiver thread
	 */
	if ( status = pthread_create(&rcvtid, 0, receiver, 0 ))
		return	$LOG(STS$K_FATAL, "pthread_create(%s) -> %d", "receiver", status);

	 /*
	  * Start registry communication thread
	  */
	{
	char *qi = NULL, *ctx = NULL;

	while ( qi = strtok_r(ctx ? NULL : $ASCPTR(&reghost), ",", &ctx) )
		{
		$IFTRACE(trace, __TFAC__ "qi = '%s'", qi);

		if ( status = pthread_create(&regtid, 0, regcomm, qi ))
			return	$LOG(STS$K_FATAL, "pthread_create(%s) -> %d", "regcomm", status);

		$LOG(STS$K_INFO, "Created communication thread %08x for '%s'", regtid, qi);
		}
	}

	while ( !exit_flag )
		{
		purger();
		/*
		 * Sleep for chunk delta time
		 */
		for (status = STMS$K_MINDELTA; status = sleep(status); );

		/* Rewind logfile ... */
		__starlet$rewindlogfile(logsize);
		}

	/*
	 * Wait for exiting threads ...
	 */
	if ( status = pthread_join (rcvtid, NULL ))
		$LOG(STS$K_ERROR, "pthread_join() -> %d", status);


	status = $LOG(STS$K_INFO, "Stop programm. exit_flag = %d", exit_flag);
	return	exit_flag ? exit_flag : status;

}
