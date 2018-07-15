#define	__MODULE__	"STM-Receiver"
#define	__REVISION__	"X.54-04"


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
*	13-OCT-2016	RRL	Changed forming 'seq' in the _stream2file() to prevent file duplication has been formed on different hosts;
*				resolved a trouble has been introduced by using CLOCK_MONOTONIC_COARSE.
*	18-OCT-2016	RRL	Redesigned open_http_stream () to handle redirection (HTTP/1.1 302 Moved Temporarily).
*	19-OCT-2016	RRL	Replaced gethostbyname () with getaddrinfo ().
*	20-OCT-2016	RRL	Disable static linking due unresolved problem with getaddrinfo ().
*	 9-NOV-2016	RRL	Added option /DETACH to start process in detached mode.
*	11-NOV-2016	RRL	Changed some messages from 'log' to 'trace' status.
*	22-NOV-2016	RRL	Fixed a logic bug in the receiver(), now in case of any file I/O troubles we set 'exit_flag' to performs a
*				hard restart!
*	24-NOV-2016	RRL	Improved error diagnostic, reduced I/O timeout from 13 to 7;
*				fixed bug with zero file handle (0 - it's STDIN);
*	 2-DEC-2016	RRL	Improved incomplete write to disk file.
*	14-DEC-2016	RRL	Added a hack to detecting I-Frame; change buffer's size to granulate to the MPEG-TS packet size;
*				changed stream2file () to performs switching to new file on I-Frame.
*	16-DEC-2016	RRL	Disabled piece of code wish should detect I-Frame due some logic problem.
*	20-DEC-2016	RRL	Changed default 'keep' equaly to 'filedt';
*				changed purger () to look to last status change time inseatd of last modification
*	21-DEC-2016	RRL	Fixed SIGSEGV due incorrect format's specifier;
*				improved error handling in the regcomm()
*	26-DEC-2016	RRL	!!! Disabled again switching by I-Frame logic - need to be deeply investigated in a future !!!
*
*	23-MAY-2017	RRL	Removed using Non-Blocking I/O on sockets;
*				added sending STMQR$ATTR_DURATION, STMQR$ATTR_BITRATE into qi_tiput ();
*
*	 8-JUN-2016	RRL	X.54-02
*				Improved error messaging;
*				fixed error with "GET //";
*
*	 9-JUN-2017	RRL	Fixed calculation of the chunksize.
*
*	24-JUL-2017	RRL	X.54-03 : Change a file numeration logic, replace a just timestamp by incremented from base timestamp;
*
*	-trace  -config=Receiver.cfg  -cid=23 -spool=./ -source=http://185.74.221.230:10000/udp/235.9.2.2:1234
*
*	29-MAY-2018	RRL	X.54-4 : Fixed a bug with checking of termination sequence in the open_http_stream().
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

#ifndef	_POSIX_MONOTONIC_CLOCK
	#error	"No MONOTONIC_CLOCK has been implemented!!!!"
#endif

#ifndef	WIN32
#pragma GCC diagnostic push
#pragma GCC diagnostic ignored  "-Wparentheses"
#pragma GCC diagnostic ignored  "-Wformat"
#pragma GCC diagnostic ignored  "-Wpointer-sign"
#pragma GCC diagnostic ignored  "-Wsign-compare"

#endif

#if	0
	/* See definitons in the .PRO file	*/
	#define	_DEBUG	/* Turn ON additional debuging output of the $LOG	*/
	#define	__TRACE__	/* Enable $TRACE facility macro				*/
#endif

#define		__FAC__	"STMRCV"
#define		__TFAC__	__FAC__ ": "

#include	"StarLet.h"	/* StarLet$Utils ...					*/
#include	"STM-QInfo.h"


#pragma	pack	(push)
#pragma	pack	(1)

#define	__NEW_STARLET	1
#include	"MPEGDEFS.H"
#pragma	pack	(pop)


/*
 * Globals
 */
int	exit_flag = 0;		/* Global flag supposed to set when need to stop process correctly*/

#define	STMS$K_MINDELTA		3	/* Minimum time interval/duration	*/
#define	STMS$K_MAXCHUNKS	64
#define	STMS$K_MAXTILEN		8192*2	/* Maximum .torrent file length		*/
#define	STMS$K_MINCHUNKSZ	(512*1024)/* Minimum chunk size = 1 MB		*/
#define	STMS$K_MAXCHUNKSZ	(3*1024*1024)
#define	STMS$K_MAXBITRATE	(16*1024*1024*8)

#define	STMS$K_SRCHTTP		0	/* Source is the HTTP Stream		*/
#define	STMS$K_SRCMCAST		1	/* Source is UDP Multicast		*/

/*
 * Global configuration parameters
 */
const mode_t dirprot = (__S_IREAD |__S_IWRITE |__S_IEXEC) | ((__S_IREAD |__S_IEXEC) >> 3) | ((__S_IREAD |__S_IEXEC) >> 6),
	fileprot =  (__S_IREAD |__S_IWRITE) | (__S_IREAD >> 3) | (__S_IREAD >> 6) ;

ASC		logfile = {0},		/* STDOUT is the default output device		*/
					/* Log file name				*/

		spool = {$ASCINI("/tmp")},/* A directory root to keep accumulated files	*/
		source = {$ASCINI("<proto>://<host>:port/<path>")};	/* An URI of source of videostream		*/

unsigned	bitrate = 512000,	/* A stream bitrate and chunk size in bytes	*/
		chunksz,
		filesz,			/* A single file size = bitrate * filedt	*/
		trace = 0,		/* Produce extensible diagnostic output		*/
		logsize = 0;		/* A limit log file size in octets		*/

time_t		keep = STMS$K_MINDELTA * 5,/* A time to keep stream			*/
		chunkdt = STMS$K_MINDELTA,/* A duration of video fragment in the chunk,	*/
					/* by another words a number of pieces in the	*/
					/* single  file.				*/
		filedt = STMS$K_MINDELTA*5;/* A stream duration keed in the single file	*/
char		hostname[256] = {0};	/* A host name/addr and TCP-port number of the HTTP*/
					/* stream source				*/
ASC		uri = {$ASCINI("/")},	/* A server side URI				*/

		reghost = {$ASCINI("127.0.0.1:3564")}, /* Host & port of the Registry host;
					   username and password to login on the registry*/
		pass = {0};
unsigned	cid,			/* Channel Id					*/
		uid,			/* User Id					*/
		detach = 0;		/* A flag to start process as detachecd		*/

					/* Local Torrent Tracker to be as first announcer*/
ASC		ltt = {$ASCINI("udp://127.0.0.1:2710")},
		ttlist = {$ASCINI("udp://127.0.0.1:2710")};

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

	{$ASCINI("detach"),	&detach,	0,			OPTS$K_OPT},

	OPTS_NULL
};

const int	iotmo = 23;		/* Global network I/O timeout, sec	*/

unsigned hashidx;
char	hash[STMS$K_MAXCHUNKS + 5] [SHA_DIGEST_LENGTH],	/* Piece hashes	*/
	sfname[MAXNAMLEN],		/* Filename.ext of the stream data		*/
	tfspec[MAXNAMLEN],		/* Full scpecefication of the Torrent file name	*/
	sfspec[MAXNAMLEN],		/* Full specification of the Stream data file	*/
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
		return	$LOG(STS$K_ERROR, "CID=%d : open('%s') -> %d", cid, tfspec, errno);
	else	$IFTRACE(trace, __TFAC__ "CID=%d : Created '%s', fd = %d",  cid, tfspec, fout);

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
			$IFTRACE(trace, __TFAC__ "CID=%d : tt = '%s'", cid, tt);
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
		retlen += sprintf(tibuf + retlen, "7:comment%u:%s", $ASCINI("www.noxbit.com") );

		/*
		 * Hmm ... place for us ...
		 */
		retlen += sprintf(tibuf + retlen, "10:created by%u:%s", $ASCINI("Natural born system/network cheaters STARLET$TEAM") );


		/*
		 * Fucking shit
		 */
		retlen += sprintf(tibuf + retlen, "8:encoding%u:%s", $ASCINI("UTF-8") );

		memcpy(tiprolog, tibuf, tiprolen = retlen);
		}
	else	memcpy(tibuf, tiprolog, retlen = tiprolen);

#if	0
	/*
	 * bitrate, chunkdt, filedt ...
	 */
	retlen += sprintf(tibuf + retlen, "7:bitratei%ue", bitrate);
	retlen += sprintf(tibuf + retlen, "7:chunkdti%ue", chunkdt);
	retlen += sprintf(tibuf + retlen, "6:filedti%ue", filedt);
#endif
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

	$IFTRACE(trace, __TFAC__ "CID=%d : Torrent info[0:%u] = '%.*s ...", cid, retlen, retlen, tibuf);

	memcpy(tibuf + retlen, hash, hlen);
	retlen += hlen;

	$IFTRACE(trace, __TFAC__ "CID=%d : Added %u hashes, total %u octets", cid, hashidx + 1, hlen);

	tibuf[retlen++] = 'e';
	tibuf[retlen++] = 'e';

	if ( retlen != (status = write (fout, tibuf, retlen)) )
		$LOG(STS$K_ERROR, "CID=%d : write(%d, %u octets) -> %d, errno = %d", cid, fout, retlen, status, errno);

	if ( close(fout) )
		return	$LOG(STS$K_ERROR, "CID=%d : close('%s'/%d) -> %d", cid, tfspec, fout, errno);

	$IFTRACE(trace, "CID=%d : '%s' (fd = %d, %u octets) has been created", cid, tfspec, fout, retlen);

	/*
	 * Make a copy of the TI, signaling the TIput thread that new TI is ready to send
	 */
	if ( status = pthread_mutex_lock (&timtx) )
		$LOG(STS$K_FATAL, "CID=%d : pthread_mutex_lock() -> %d, errno = %d", cid, status, errno);
	else	{
		memcpy(ti, tibuf, tilen = $MIN(retlen, STMQR$ATTR_TILEN));
		$ATOMIC_INC(tiseq);	/* Increment serial number of the TI	*/

		$IFTRACE(trace, __TFAC__ "CID=%d : Made a TI copy, %d bytes, tiseq = %u", cid, tilen, tiseq);

		if ( status = pthread_cond_broadcast (&ticond) )
			$LOG(STS$K_FATAL, "CID=%d : pthread_cond_broadcast() -> %d, errno = %d", cid, status, errno);

		if ( status = pthread_mutex_unlock(&timtx) )
			$LOG(STS$K_FATAL, "CID=%d : pthread_mutex_unlock() -> %d, errno = %d", cid, status, errno);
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
char	buf[512] = {0}, host[256];
int	port = 0;

	if ( !cid )
		return	$LOG(STS$K_ERROR, "Content Id is missing, use -cid=<cid>!");

	/*
	 * Stream URL cannot be empty!
	 */
	if ( !$ASCLEN(&source) )
		return	$LOG(STS$K_ERROR, "CID=%d : Stream URL must be provided by -source=<URL> option!", cid);


	/*
	 * Extract host and port from the URL, server's URI, we expect to see something like:
	 *	http://<host:port>/<URI>
	 *	http://185.74.221.226:3500/udp/235.0.0.160:1234
	 *	udp://235.11.0.33:1234
	 */
	if ( !sscanf($ASCPTR(&source), "udp://%[^:\n]:%[^/\n]/%[^\n]", host, buf) )
		{
		if ( 3 != sscanf($ASCPTR(&source), "http://%[^:/\n]:%[^/\n]/%[^\n]", host, buf, $ASCPTR(&uri)) )
			if ( 2 != sscanf($ASCPTR(&source), "http://%[^/\n]/%[^\n]", host, $ASCPTR(&uri)) )
				if ( 2 != sscanf($ASCPTR(&source), "http://%[^:\n]:%[^/\n]", host, buf) )
					return	$LOG(STS$K_ERROR, "CID=%d : Cannot parse <proto>://host:port/<path>  parts from the URL='%.*s'", cid, $ASC(&source) );

		stype = STMS$K_SRCHTTP;
		}
	else stype = STMS$K_SRCMCAST;

	$ASCLEN(&uri) = strlen($ASCPTR(&uri));

	port = atoi(buf);

	if ( stype == STMS$K_SRCHTTP)
		port = port ? port : 80;
	else if ( !port)
		return	$LOG(STS$K_ERROR, "CID=%d : Error conversion port number '%s' to binary representative", cid, buf);

	/*
	 *
	 */
	$ASCLEN(&ttlist) = __starlet$collapse($ASCPTR(&ttlist), $ASCLEN(&ttlist));
	$ASCLEN(&ltt) = __starlet$collapse($ASCPTR(&ltt), $ASCLEN(&ltt));

	if ( !$ASCLEN(&ltt) )
		return	$LOG(STS$K_ERROR, "CID=%d : Local Torrent Tracker host address is missing, use -ltt=<URL>!", cid);

	$ASCLEN(&reghost) = __starlet$collapse($ASCPTR(&reghost), $ASCLEN(&reghost));

	if ( !$ASCLEN(&reghost) )
		return	$LOG(STS$K_ERROR, "CID=%d : Registry host address is missing, use -reghost=<registry_host>!", cid);

	if ( !uid )
		return	$LOG(STS$K_ERROR, "CID=%d : User Id is missing, use -uid=<uid>!", cid);

	/*
	 * Validate : keep > filedt > chunkdt
	 */
	chunkdt	= $RANGE(chunkdt, STMS$K_MINDELTA, STMS$K_MINDELTA * 13);
	filedt	= $MAX(chunkdt, filedt);
	keep	= $MAX(filedt + 1, keep);

	/*
	 * Compute a size of the videofragment by using fragment's chunk duration and bitrate,
	 * be advised that file size must be
	 */
	bitrate	/= 8;
	if ( !(chunksz = chunkdt * bitrate) )
		return	$LOG(STS$K_ERROR, "CID=%d : Chunk size iz zero, check inputs: -bitrate (%u) & -chunkdt (%u)", cid, bitrate, chunkdt);
	chunksz = (chunksz/MPEG2TS$K_PKTSZ) * MPEG2TS$K_PKTSZ;

	if ( !(filesz = filedt * bitrate) )
		return	$LOG(STS$K_ERROR, "CID=%d : File size iz zero, check inputs: -bitrate (%u) & -filedt (%u)", cid, bitrate, filedt);
	filesz = (filesz/MPEG2TS$K_PKTSZ) * MPEG2TS$K_PKTSZ;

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
	$LOG(STS$K_INFO, "spool          = '%.*s'", $ASC(&spool));
	$LOG(STS$K_INFO, "CID            = %d", cid);
	$LOG(STS$K_INFO, "source         = '%.*s', type = %s", $ASC(&source),
		stype == 0 ? "HTTP" : "Multicast");

	$LOG(STS$K_INFO, "reghost        = '%.*s'", $ASC(&reghost));
	$LOG(STS$K_INFO, "UID            = %d", uid);


	$LOG(STS$K_INFO, "chunkdt        = %u sec", chunkdt);
	$LOG(STS$K_INFO, "filedt         = %u sec", filedt);
	$LOG(STS$K_INFO, "keep           = %u sec", keep);


	$LOG(STS$K_INFO, "bitrate        = %u octets per sec", bitrate);
	$LOG(STS$K_INFO, "chunksz        = %u octets", chunksz);
	$LOG(STS$K_INFO, "filesz         = %u octets", filesz);

	$LOG(STS$K_INFO, "pieces per file= %u ", filesz / chunksz );

	$LOG(STS$K_INFO, "trace          = %s", trace ? "On" : "Off");


	$LOG(STS$K_INFO, "URI            ='%.*s'", $ASC(&uri));
	$LOG(STS$K_INFO, "LTT            ='%.*s'", $ASC(&ltt));
	$LOG(STS$K_INFO, "TTLIST         ='%.*s'", $ASC(&ttlist));
	$LOG(STS$K_INFO, "RTT            = %u secs", rtt);
}


static inline int	__setsockflag	(
		int	sd,
		int	flag
			)
{
int	status;

	if ( 0 > (status = fcntl(sd, F_GETFL, 0)) )
		return	$LOG(STS$K_FATAL, "fcntl(%d, F_GETFL) -> %d", sd, errno);

	if ( !(status & flag) )
		if ( 0 > (status = fcntl(sd, F_SETFL, status | flag)) )
			return	$LOG(STS$K_FATAL, "fcntl(%d, F_SETFL, 0x%08x) -> %d", sd, errno, status | flag);

	return	STS$K_SUCCESS;
}


static inline int	__clrsockflag	(
		int	sd,
		int	flag
			)
{
int	status;

	if ( 0 > (status = fcntl(sd, F_GETFL, 0)) )
		return	$LOG(STS$K_FATAL, "fcntl(%d, F_GETFL) -> %d", sd, errno);

	if ( (status & flag) )
		if ( 0 > (status = fcntl(sd, F_SETFL, status  & (~flag))) )
			return	$LOG(STS$K_FATAL, "fcntl(%d, F_SETFL, 0x%08x) -> %d", sd, errno, status  & (~flag) );

	return	STS$K_SUCCESS;
}


static void *	__get_in_addr(struct sockaddr *sa)
{
	if (sa->sa_family == AF_INET)
		return &(((struct sockaddr_in*)sa)->sin_addr);

	return &(((struct sockaddr_in6*)sa)->sin6_addr);
}


static	int	__connect	(
			int *	chan,
	struct sockaddr_in *	rsock,
		char	*	host,
		unsigned	port,
		unsigned	portend
			)
{
int	status, i;
struct pollfd pfd = {0, POLLOUT, 0};
struct addrinfo hints, *adilist, *adip;
char	buf[512], service[32];

	/*
	 * If there is a port range has been defined by 'portend'
	 * try to connect() in loop ...
	 */
	if ( portend )
		{
		for ( i = $MIN(port, portend); i < $MAX(port, portend); i++ )
			if ( 1 & (status = __connect(chan, rsock, host, i, 0)) )
				return	status;
		}

	/*
	 * Initialize socket structure
	 */
	memset(&hints, 0, sizeof hints);
	hints.ai_family = AF_INET;
	hints.ai_socktype = SOCK_STREAM;
	sprintf(service, "%d", port);

	if ( status = getaddrinfo(host, service, &hints, &adilist) )
		return	$LOG(STS$K_ERROR, "getaddrinfo(%s,%u) -> %d (%s)", host, port, status, gai_strerror(status));

	/*
	 * Create handle of socket
	 */
	if ( 0 > (pfd.fd = socket(AF_INET, SOCK_STREAM, 0)) )
		return	$LOG(STS$K_FATAL, "socket(AF_INET, SOCK_STREAM) -> %d", errno);

	if ( !( 1 & __setsockflag (pfd.fd, O_NONBLOCK)) )
		{
		close (pfd.fd);
		return	$LOG(STS$K_FATAL, "fcntl(%u) -> %d", pfd.fd, errno);
		}

	/*
	 * Try to connect a remote host
	 */
	for(adip = adilist; adip; adip = adip->ai_next)
		{
		memcpy(rsock, adip->ai_addr, adip->ai_addrlen);
		inet_ntop(adip->ai_family, __get_in_addr((struct sockaddr *)adip->ai_addr), buf, sizeof (buf));

		$IFTRACE(trace, __TFAC__ "CID=%d : Connecting to %s (%s:%u) ...", cid, host, buf, port);

		if ( 0 > (status = connect(pfd.fd, adip->ai_addr, adip->ai_addrlen))
			&& (errno != EINPROGRESS) && (errno !=EALREADY) )
			$LOG(STS$K_ERROR, "connect(%s:%u) -> status = %d, %d", buf , port, status, errno);
		else	{
			/* Start waiting for establishing TCP-connection ... */
			if( 0 >  (status = poll(&pfd, 1, iotmo * 1000)) )
				$LOG(STS$K_ERROR, "poll(%d, POLLIN | POLLOUT | POLLPRI) -> status = %d, %d", pfd.fd, status, errno);
			else if ( (status == 1) && (pfd.revents == POLLOUT) )
				{
				//$TRACE("status = %d, errno = %d, pfd.revents = %08x, POOLIN = %08x", status, errno, pfd.revents, POLLOUT);
				status = 0;
				break;
				}
			else	{
				status = $LOG(STS$K_ERROR, "CID=%d : Connection request to %s (%s:%u) timeout.", cid, host, buf, port);
				errno = ETIMEDOUT;
				}
			}
		}

	freeaddrinfo(adilist);

	/*
	 * Check result of establishing of TCP-connection
	 */
	if ( !status )
		$LOG(STS$K_SUCCESS, "[#%d] CID=%d : Connected to %s (%s:%u)", pfd.fd, cid, host, buf, port);
	else	{
		close(pfd.fd);
		return STS$K_ERROR;
		}


	if ( !( 1 & __clrsockflag (pfd.fd, O_NONBLOCK)) )
		{
		close (pfd.fd);
		return	$LOG(STS$K_FATAL, "fcntl(%u) -> %d", pfd.fd, errno);
		}


	*chan = pfd.fd;

	return	STS$K_SUCCESS;
}



/*
 *
 *  Description: Establishing TCP-connection by using host and port from Stream URL,
 *		send HTTP GET and wait/receive HTTP STATUS.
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
		int *	iosd,
		char *	src
			)
{
int	status, len, port = 0;
struct sockaddr_in rsock;
char	buf[8192] = {0} , *cp = buf, host[256], path[256] = "/";
const char getfmt [] = {"GET /%s HTTP/1.1" CRLF \
			"Host: %s:%u" CRLF \
			"Range: bytes=0-" CRLF \
			"Connection: close" CRLF \
			"User-Agent: VLC/2.2.4 LibVLC/2.2.4" CRLF \
			CRLF };
struct pollfd pfd = {0, POLLIN, 0};

	/* Sanity check ...	*/
	if ( !src )
		return	STS$K_ERROR;
	else if ( ! (*src) )
		return	STS$K_ERROR;

	/* Compress string ...	*/
	for ( ;*src && isspace(*src); src++ );


	/*
	 * Extract host and port from the URL, server's URI, we expect to see something like:
	 *	http://<host:port>/<URI>
	 *	http://185.74.221.226:3500/udp/235.0.0.160:1234
	 *	udp://235.11.0.33:1234
	 */
	if ( 3 != sscanf(src, "http://%[^:/\n]:%[^/\n]/%[^\n]", host, buf, path) )
		if ( 2 != sscanf(src, "http://%[^/\n]/%[^\n]", host, path) )
			if ( 2 != sscanf(src, "http://%[^:\n]:%[^/\n]", host, buf) )
				return	$LOG(STS$K_ERROR, "CID=%d : Cannot parse <proto>://<host>:<port>/<path>  parts from the URL='%s'", cid, src);

	port = atoi(buf);
	port = port ? port : 80;

	if ( !(1 & (status = __connect (&pfd.fd, &rsock, host, port, 0))) )
		return	status;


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
	len = snprintf(buf, sizeof(buf), getfmt, (*path == '/') ? "" : path, host, port);

	if ( len != (status = send(pfd.fd, buf, len, 0)) )
		{
		close(*iosd);
		return	$LOG(STS$K_ERROR, "[#%d] CID=%d : send('%.*s') -> %d, errno = %d", pfd.fd, cid, len, buf, status, errno);
		}


	$LOG(STS$K_SUCCESS, "[#%d] CID=%d : Sent HTTP request (%d octets): '%.*s'", pfd.fd, cid, len, len, buf);

	/*
	 * Reading byte-by-byte HTTP's header up to termination sequence: <CR><LF><CR><LF>
	 */
	for (len = sizeof(buf), cp = buf; (!exit_flag) && len;)
		{
		/*
		 * Wait for incoming data ...
		 */
		if( 0 >  (status = poll(&pfd, 1, iotmo * 1000)) )
			{
			close(pfd.fd);
			return	$LOG(STS$K_ERROR, "[#%d] CID=%d : poll() -> %d, errno = %d", pfd.fd, cid, status, errno);
			}
		else if ( !pfd.revents )
			continue;


		/* Unexpected events ?!			*/
		if ( pfd.revents & (~POLLIN) )
			{
			close(pfd.fd);
			return	$LOG(STS$K_FATAL, "[#%d] CID=%d : poll() -> %d, .revents = %08x(%08x), errno = %d",
					pfd.fd, cid, status, pfd.revents, pfd.events, errno);
			}

		if( !(pfd.revents & POLLIN) )
			{
			$LOG(STS$K_ERROR, "[#%d] CID=%d : pool() -> .revents = %08x, errno = %d", pfd.fd, cid, pfd.revents, errno);
			continue;
			}

		/*
		 * Get a next byte from the network buffer
		 */
		if ( 0 >= (status = recv(pfd.fd, cp, 1, 0)) )
			{
			close(pfd.fd);
			return	$LOG(STS$K_ERROR, "[#%d] CID=%d : recv() -> %d, errno = %d", pfd.fd, cid, status, errno);
			}

		cp++;
		len--;

		/*
		 * <CR><LF><CR><LF> ?
		 */
		if ( ((cp - buf) >= sizeof(CRLFCRLF_LW))
			&& (status = ((*((int *) (cp - sizeof(CRLFCRLF_LW)))) == CRLFCRLF_LW)) )
			{
			//status = SS$_NORMAL;
			len = cp - buf;
			break;
			}

		status = STS$K_FATAL;
		}

	$IFTRACE(trace, "[#%d] CID=%d : buf[0:%d] = '%.*s', status = %d, errno = %d", pfd.fd, cid, cp - buf, cp - buf, buf, status, errno);

	if ( !(status & 1) )
		{
		close(pfd.fd);
		return	$LOG(status, "[#%d] CID=%d : Reading HTTP request, errno = %d", pfd.fd, cid, errno);
		}

	$LOG(STS$K_SUCCESS, "[#%d] CID=%d : Received HTTP answer (%d octets): '%.*s'", pfd.fd, cid, cp - buf, cp - buf, buf);

	if ( 2 != sscanf( buf, "%s %d", path,  &status) )
		status = $LOG(STS$K_ERROR, "[#%d] CID=%d : Cannot extract HTTP status from '%.*s'", pfd.fd, cid, 15, buf);

	/* 200 !!!	*/
	if ( (status/100) == 2 )
		{
		*iosd = pfd.fd;
		return	SS$_NORMAL;
		}

	close(pfd.fd);

	/* 302 ...	*/
	if ( (status/100) == 3 )
		{
		char tag [] = "Location:", nsrc[1024];

		if ( ! (cp = strstr(buf, tag)) )
			return	STS$K_ERROR;

		$LOG(STS$K_WARN, "[#%d] CID=%d : Detected redirection to '%s' ...", pfd.fd, cid, cp);


		if ( sscanf(cp + sizeof(tag) - 1, "%[^\n\r]", nsrc) )
			return	open_http_stream (iosd, nsrc);
		}


	return	$LOG(STS$K_ERROR, "[#%d] CID=%d : Connection to '%s' rejected by HTTP status %d (%.*s)", pfd.fd, cid, src, status, 15, buf);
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
int	status, on = 1, port = 0;
struct sockaddr_in maddr;
struct ip_mreq	mreq;
char	host[256] = {0}, buf[256] = {0};

	if ( 2 != sscanf($ASCPTR(&source), "udp://%[^:\n]:%[^/\n]/%[^\n]", host, buf) )
		return	$LOG(STS$K_ERROR, "CID=%d : Cannot parse <proto>://<host>:<port> parts from the URL='%s'", cid, $ASCPTR(&source));

	port = atoi(buf);

	/*
	 * Initialize socket structure
	 */
	memset( &maddr, 0, sizeof(maddr) );
	maddr.sin_family = AF_INET;
	maddr.sin_port   = htons(port);

	mreq.imr_interface.s_addr = mreq.imr_multiaddr.s_addr = maddr.sin_addr.s_addr = htonl(INADDR_ANY);

	if ( -1 !=  (status = inet_addr(host)) )
		maddr.sin_addr.s_addr = mreq.imr_multiaddr.s_addr = status;
	else	return  $LOG(STS$K_ERROR, "CID=%d : Cannot convert '%s' to internal representative", cid, host);

	/*
	 * Create handle of socket
	 */
	if ( 0 > (*sock = socket(AF_INET, SOCK_DGRAM, 0)) )
		return	$LOG(STS$K_ERROR, "socket(AF_INET, SOCK_DGRAM) -> %d", errno);

	if ( setsockopt(*sock, SOL_SOCKET, SO_REUSEADDR, &on, sizeof(on)) )
		$LOG(STS$K_WARN, "setsockopt(%d, SO_REUSEADDR) : %s", *sock, strerror(errno));
	else $IFTRACE(trace, __TFAC__ __TFAC__ "setsockopt(%d, SO_REUSEADDR) :  SUCCESS", *sock);

	if ( status = bind(*sock, (struct sockaddr *)&maddr, sizeof(maddr)) )
		{
		close(*sock);
		return	$LOG(STS$K_ERROR, "[#%d] CID=%d : bind(%s:%d) -> %d, errno = %d", *sock, cid, inet_ntoa(maddr.sin_addr), port, status, errno);
		}

	/*
	 * Link to multicast group
	 */
	if ( status = setsockopt( *sock, IPPROTO_IP, IP_ADD_MEMBERSHIP, &mreq, sizeof(mreq)) )
		{
		close(*sock);
		return	$LOG(STS$K_ERROR, "setsockopt(%d) -> %d, errno = %d", *sock, status, errno);
		}

	return	$LOG(STS$K_SUCCESS, "[#%d] CID=%d : Linked with multicast group %s", *sock, cid, inet_ntoa(mreq.imr_multiaddr));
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
			if ( !__starlet$pattern_match (dent->d_name, filemask) )
				continue;

			/*
			 * Construct a full file specification
			 */
			sprintf(buf, "%.*s%s", $ASC(&spool), dent->d_name);

			if ( stat(buf, &sb) )
				$LOG (STS$K_ERROR, "CID=%d : stat('%s') ->%d", cid, buf, errno);
			else	{
				if ( (sb.st_mtime < past) )
					{
					if ( unlink(buf) )
						$LOG (STS$K_ERROR, "CID=%d : unlink('%s') ->%d", cid, buf, errno);
					else	$IFTRACE(trace, __TFAC__ "CID=%d : Deleted '%s'", cid, buf);
					}
				}
			}

		closedir (dir);
		}
	else	$LOG(STS$K_WARN, "CID=%d : opendir ('%.*s') -> %d", cid, $ASC(&spool), errno);
}



#if 0
void	_dump_pes	(
		char *	buf,
	unsigned short	buflen
			)
{
MPEG2TS_PES  * pes = (MPEG2TS_PES *) buf;

	/* Check for PES-packet start code prefix = %x00 00 01 */
	if ( pes->mpeg2ts$b_spc[0] || pes->mpeg2ts$b_spc[0] || (pes->mpeg2ts$b_spc[0] != 1) )
		return;

	$IFTRACE(trace, "PES: sid = .2x, len = %.4x, fl1 = %.2x, fl2 = %.2x, hlen = %.2x",
		pes->mpeg2ts$b_sid, ntohs (pes->mpeg2ts$w_len), pes->mpeg2ts$b_flags1, pes->mpeg2ts$b_flags2, pes->mpeg2ts$b_hlen);


}

void	dump_mpegts	(
		char * buf,
	unsigned short buflen
			)
{
MPEG2TS_PKT *h;
unsigned	lh = 0, sync, pid, pri, pusi, tei;
unsigned char * ch = (unsigned char *) &lh;
unsigned short  sh;

	if ( !buflen || !buf )
		return;

	h = (MPEG2TS_PKT *) buf;

#if	0
	$IFTRACE(trace, "TS[%.4d octets, %.2d pkts]: %08.8x -> Sync : %02x, PID = %03x, PRI = %02x, PUSI = %02x, TEI = %02x, CNT = %.2d, AFC = %02x, TSC = %02x",
		buflen, buflen/188,
		h->mpeg2ts$l_hdr,
		h->mpeg2ts$b_sync, h->mpeg2ts$v_pid, h->mpeg2ts$v_pri, h->mpeg2ts$v_pusi, h->mpeg2ts$v_tei,
		h->mpeg2ts$v_cnt, h->mpeg2ts$v_afc, h->mpeg2ts$v_tsc);
#endif

	sync = *ch;
	lh = ntohl(h->mpeg2ts$l_hdr);

	sh = ntohs(h->mpeg2ts$w__2w);

	pid = sh & MPEG2TS$M_PID >> 3;
	pri = sh & MPEG2TS$M_PRI >> 2;
	pusi= sh & MPEG2TS$M_PUSI >> 1;
	tei = sh & MPEG2TS$M_TEI;

	if ( !pid || (pid == 0x1000) )
		{
		$IFTRACE(trace, "#%.2d TS[%.4d octets, %.2d pkts]: %08.8x -> Sync : %02x, PID = %03x, PRI = %02x, PUSI = %02x, TEI = %02x, CNT = %.2d, AFC = %02x, TSC = %02x",
			tsfrmidx,
			buflen, buflen/188,
			lh,
			sync, pid, pri, pusi, tei,
			h->mpeg2ts$v_cnt, h->mpeg2ts$v_afc, h->mpeg2ts$v_tsc);

			if ( h->mpeg2ts$v_afc & MPEG2TS$AFC_ADT )
				{
				MPEG2TS_AF * af = (MPEG2TS_AF *) &h->mpeg2ts$b_data;

				if ( af-> mpeg2ts$b_len )
					if ( af->mpeg2ts$b_flags & MPEG2TS$M_RAND )
						{
						$IFTRACE(trace, "I-Frame !!!");
						return	1;
						}
				}
		}

	tsfrmidx++;

	if ( buflen - MPEG2TS$K_PKTSZ )
		dump_mpegts (buf + MPEG2TS$K_PKTSZ, buflen - MPEG2TS$K_PKTSZ);


	/* We waiting Payload Unit Start Indicator is set */
	if ( !pusi )
		return;

}

#endif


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
int	avpkt2file	(
		char	*buf,
		int	 buflen
			)
{
static	int fout = -1, fseq = 0;	/* don't use 0 - it's STDIN file number */
static unsigned filelen = 0, chunklen = 0;
static	struct timespec stime = {0, 0}, etime = {0, 0};
unsigned restbytes = 0;
int	status;
static	SHA_CTX sha1;

	if ( 0 > fout )
		{
		/*
		 * Save a timestamp of begining recording ...
		 */
		clock_gettime(CLOCK_REALTIME, &stime);
		fseq = fseq ? fseq + 1 : stime.tv_sec;

		/*
		 * Construct file name, open file, reset byte writtent counter
		 */
		chunklen = filelen = 0;	/* Reset byte counter written to current file,	*/
					/* and byte counter of the current piece	*/

		sprintf(sfspec, "%.*s%d---%010u.dat", $ASC(&spool), cid, fseq);
		sprintf(tfspec, "%.*s%d---%010u.torrent", $ASC(&spool), cid, fseq);

		/*
		 * Set/Reset filename and hash's counter
		 */
		sprintf(sfname, "%d---%010u.dat", cid, fseq);

		hashidx = 0;

		/*
		 * Create file ...
		 */
		if ( 0 > (fout = open(sfspec, O_CREAT | O_WRONLY | O_TRUNC, fileprot)) )
			return	$LOG(STS$K_ERROR, "CID=%d : open('%s') -> %d", cid, sfspec, errno);

		chmod(sfspec, fileprot);

		$IFTRACE(trace, "CID=%d : '%s' (fd = %d) has been opened for writting", cid, sfspec, fout);

		/* Initialize/Reset SHA1 context */
		if ( !SHA1_Init (&sha1) )
			return	$LOG(STS$K_ERROR, "SHA_Init()");
		}

	clock_gettime(CLOCK_REALTIME, &etime);

	/*
	 * Do we need to switch to a next chunk/piece ?
	 */
	restbytes = ((chunklen + buflen) < chunksz) ? 0 : (chunklen + buflen) % chunksz;
	if ( restbytes )
		{
		/* Add last source portion in the current hash */
		if ( !SHA1_Update (&sha1, buf, buflen - restbytes) )
			return	$LOG(STS$K_ERROR, "SHA_Update(%u octets)", buflen - restbytes);

		/* Store hash of the current piece */
		if ( !SHA1_Final (hash[hashidx], &sha1) )
			return	$LOG(STS$K_ERROR, "SHA1Result(hashindex = %u)", hashidx);

		/* Switch to a next piece */
		++hashidx;
		if ( hashidx > STMS$K_MAXCHUNKS )
			return	$LOG(STS$K_FATAL, "CID=%d : Too many chunks '%s', %u (is allowed %u)", cid, sfname, hashidx, STMS$K_MAXCHUNKS);

		chunklen = restbytes;

		/* Reset hash's context and add a rest of source into the hash */
		if ( !SHA1_Init (&sha1) )
			return	$LOG(STS$K_ERROR, "SHA_Init()", 1);

		if ( !SHA1_Update (&sha1, buf + buflen - restbytes, restbytes) )
			return	$LOG(STS$K_ERROR, "SHA_Update(%u octets)", restbytes);
		}
	else	{
		if ( !SHA1_Update (&sha1, buf, buflen) )
			return	$LOG(STS$K_ERROR, "SHA_Update(%u octets)", buflen);

		chunklen += buflen;
		}

	/*
	 * Write a next videoshit portion into the file
	 */
	filelen += buflen;

	if ( buflen != (status = write (fout, buf, buflen)) )
		return	$LOG(STS$K_ERROR, "CID=%d : write(%d, %u octets) -> %d, errno = %d", cid, fout, buflen, status, errno);

	/*
	 * We switching to a next file in 2 case: videofragment duration or a number of hash-es
	 */
	if ( hashidx < STMS$K_MAXCHUNKS )
		{
		if ( (etime.tv_sec - stime.tv_sec) < filedt )
			return	STS$K_SUCCESS;
		}
	else	$IFTRACE(trace, __TFAC__ "CID=%d : hashidx = %d, maxchunks = %d", cid, hashidx, STMS$K_MAXCHUNKS);

	/*
	 *
	 */
	if ( !SHA1_Final (hash[hashidx], &sha1) )
		$LOG(STS$K_ERROR, "SHA1Result(hashindex = %u)", hashidx);

	/*
	 * Close current file, we will start recording a new file
	 */
	if ( close(fout) )
		return	$LOG(STS$K_ERROR, "CID=%d : close('%s'/%d) -> %d", cid, sfname, fout, errno);

	bitrate	= 8 * (filelen/filedt);

	$IFTRACE(trace, "CID=%d : '%s' (fd = %d, %u octets, pieces = %u, bitrate = %d bps, duration = %d sec) has been created", cid,
		sfspec, fout, filelen, hashidx, bitrate, filedt);

	fout = -1;

	status = make_torrinfo	(filelen);

	$IFTRACE(trace, __TFAC__ "CID=%d : Current chunksz = %u, calculated chunksz = %u octets", cid, chunksz, filelen / filedt * chunkdt);
	chunksz = (filelen / filedt) * chunkdt;
	chunksz = $MIN(chunksz, STMS$K_MAXBITRATE);
	chunksz = (chunksz/MPEG2TS$K_PKTSZ) * MPEG2TS$K_PKTSZ;
	$IFTRACE(trace, __TFAC__ "CID=%d : New chunksz = %u", cid, chunksz);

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

int	receiver	(void)
{
int	status = 0, idle_loops;
char	buf[8192];
struct pollfd pfd = {0, POLLIN, 0};

	$LOG(STS$K_INFO, "CID=%d : Starting receiver thread ...", cid);

	while ( !exit_flag )
		{
		/*
		 * Initate an HTTP session with source of the multimedia stream
		 */
		$IFTRACE(trace, __TFAC__ "CID=%d : Try to connect to network stream ...", cid);

		status = stype == STMS$K_SRCHTTP ?
			open_http_stream(&pfd.fd, $ASCPTR(&source)) : open_mcast_stream(&pfd.fd);

		if ( !(1 & status) )
			{
			/*
			 * In case of communication error, sleep for some time and retry to connect again ...
			 */
			$LOG(status, "CID=%d : open_xxx_stream() -> %d, retry for %u seconds", cid, status, rtt);
			for (status = rtt; status = sleep(status); );

			continue;
			}


		{
		int	val;
		socklen_t len = sizeof (val);

		if ( getsockopt (pfd.fd, SOL_SOCKET, SO_RCVBUF, &val, &len) == -1 )
			$LOG(STS$K_ERROR, "CID=%d : getsockopt (%d, SOL_SOCKET, SO_RCVBUF) -> %d", cid, pfd.fd, errno);

		$IFTRACE(trace, __TFAC__ "CID=%d : Socket Receive buffer %d bytes", cid, val);

#if	0
		status = 1024 * 2048;
		if ( val < status )
			{
			if ( setsockopt(pfd.fd, SOL_SOCKET, SO_RCVBUF, &status, sizeof(status)) == -1 )
				$LOG(STS$K_ERROR, "setsockopt(%d, SOL_SOCKET, SO_RCVBUF, %d) ->", pfd.fd, errno);
			else	$IFTRACE(trace, __TFAC__ "Socket Receive buffer %d ->%d bytes", val, status);
			}
#endif
		}

		/*
		 * So, at the point we must be ready to reading a multimedia data stream from the socket ...
		 */
		for (idle_loops = 0; (!exit_flag) && (idle_loops < iotmo); )
			{
			/*
			 * Wait for incoming data ...
			 */
			idle_loops++;

			if( 0 >  (status = poll(&pfd, 1, iotmo * 1000)) )
				{
				$LOG(STS$K_ERROR, "[#%d] CID=%d : poll() -> %d, errno = %d", pfd.fd, cid, status, errno);
				break;
				}
			else if( !(pfd.revents & POLLIN) )
				{
				$LOG(STS$K_WARN, "[#%d] CID=%d : pool() -> %d, revents = %08x(%08x), errno = %d", pfd.fd, cid, status, pfd.revents, pfd.events, errno);
				$LOG(STS$K_WARN, "[#%d] CID=%d : Did not get stream data in %d seconds, attempt %d/%d ...", pfd.fd, cid, iotmo, idle_loops, iotmo);
				continue;
				}

			/*
			 * Get a next portion of the media stream from the socket network buffer
			 */
			if ( 0 >= (status = recv(pfd.fd, buf, sizeof(buf), 0)) )
				{
				$LOG(STS$K_ERROR, "[#%d] CID=%d : recv() -> %d, errno = %d", pfd.fd, cid, status, errno);
				break;
				}
//			else	$IFTRACE(trace, __TFAC__ "Got %u octets", status);


			if ( !(1 & avpkt2file(buf, status)))
				{
				exit_flag = $LOG(STS$K_FATAL, "CID=%d : stream2file(%u octets)", cid, status);
				break;
				}

			/*
			 * This loop was a useful ....
			 */
			idle_loops = 0;
			}

		if ( !errno && idle_loops )
			exit_flag = $LOG(STS$K_FATAL, "CID=%d : id not get any data after %d (%d) reading loops", cid, idle_loops, iotmo);
		else	if ( errno )
			exit_flag = $LOG(STS$K_FATAL, "CID=%d : Stop receiving stream due errno = %d", cid, errno);

		if ( close(pfd.fd) )
			exit_flag = $LOG(STS$K_FATAL, "CID=%d : close(%d), errno = %d", cid, pfd.fd, errno);

		} /* while ( !exit_flag ) */


	return	$LOG(STS$K_FATAL, "CID=%d : Stop receiver thread, status = %d, exit_flag = %d", cid, status, exit_flag);
}




/**
 * @brief tiput	- a thread to performs updating the Torrent Info on the QI-Registry node
 */
int	qi_tiput		(int chan)
{
int	status, __bitrate = htonl(bitrate);
STMQR_PDU pdu;
ILE2	out [] = { {STMQR$ATTR_TINFO, tilen, ti},
		{STMQR$ATTR_BITRATE, sizeof(__bitrate), &__bitrate},
		$ILENULL};

	$IFTRACE(trace, __TFAC__ "[#%d] CID=%d : ->PutTI, tiseq = %u, duration = %d, bitrate = %d", chan,  cid, tiseq, filedt, bitrate);

	status = _stmqr$ile2pdu (&pdu, out, sizeof(pdu));
	pdu.code = STMQR$REQ_PUTI;
	status = _stmqr$send_pdu (chan, &pdu);

	if ( !(1 & (status = _stmqr$read_pdu (chan, &pdu, sizeof(pdu)))) )
		return	$LOG(status, "[#%d] CID=%d : Error reading answer to PuTI request", chan, cid);

	$IFTRACE(trace, __TFAC__ "[#%d] CID=%d :  <-Answer: code = %08x", chan, cid, pdu.code);

	return	pdu.code;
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
		return	$LOG(status, "CID=%d : Reading welcome message", cid);

	if ( !(1 & (status = _stmqr$pdu2ile (&pdu, in_items))) )
		return	$LOG(status, "CID=%d : Illformed welcome message", cid);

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
		return	$LOG(STS$K_FATAL,"[#%d] CID=%d : Error reading authentication answer, status = %d, errno = %d", chan, cid, status, errno);

	$IFTRACE(trace, __TFAC__ "[#%d] CID=%d : <-Answer: code = %08x", chan, cid, pdu.code);

	if ( !(1 & (status = pdu.code)) )
		return	status;
	}

	{ /* Registering itself as a stream broadcaster	*/
	unsigned _cid = ntohl(cid), __filedt = htonl(filedt), __bitrate = htonl(bitrate);
	ILE2	out [] = { {STMQR$ATTR_CID, sizeof(_cid), &_cid},
			{STMQR$ATTR_BITRATE, sizeof(__bitrate), &__bitrate},
			{STMQR$ATTR_DURATION, sizeof(__filedt), &__filedt},
			$ILENULL};


	status = _stmqr$ile2pdu (&pdu, out, sizeof(pdu));
	pdu.code = STMQR$REQ_REGCID;
	status = _stmqr$send_pdu (chan, &pdu);

	$IFTRACE(trace, __TFAC__ "[#%d] CID=%d : ->RegCID, UID=%d, status = %08x", chan, cid, uid, status);
	}

	/*
	 * Wait and read an answer , check Authentication condition status
	 */
	if ( !(1 & (status = _stmqr$read_pdu (chan, &pdu, sizeof(pdu)))) )
		return	$LOG(STS$K_FATAL,"[#%d] CID=%d : Error reading answer, status = %d, errno = %d", chan, cid, status, errno);

	$IFTRACE(trace, __TFAC__ "[#%d] CID=%d : <-Answer: code = %08x", chan, cid, pdu.code);
	return	pdu.code;
}


int	regcomm	(char * reghost)
{
int	status, chan = 0, port = STMQR$K_PORT;
struct	timespec stime = {0, 0}, etime = {0, 0}, delta = {iotmo, 0};
pthread_mutex_t __mtx = PTHREAD_MUTEX_INITIALIZER;
char	host[128], sport[32];
unsigned	__tiseq = 0;

	$LOG(STS$K_INFO, "CID=%d : Start Registry communication thread, reghost='%s', I/O timeout = %d seconds ... ", cid, reghost, iotmo);

	/*
	 * QI = '172.16.1.24:3353'
	 */
	if ( !sscanf(reghost, "%[^:\n]:%[^\n]", host, sport) )
		{
		$LOG (STS$K_FATAL, "CID=%d : Error parsing '%s'! Stop thread!", cid, reghost);
		pthread_exit(NULL);
		}

	port = atoi(sport);
	port = port ? port : STMQR$K_PORT;

	while ( !exit_flag )
		{
		/* Don't try to do anything if there is no TI */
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
			if (!(1 & (status = _stmqr$connect(&chan, host, port, 0))) )
				{
				chan = 0;

				$LOG(STS$K_ERROR, "CID=%d : Error open connection to %s:%d, retry in %d seconds ...", cid, host, port, iotmo);

				for (status = iotmo; status = sleep(status); );

				continue;
				}
			else	{
				/*
				 * Performs an authentication and registering itself as broadcaster for the CID
				 */
				if ( !(1 & qi_auth(chan)) )
					{
					_stmqr$shut(chan);
					chan = 0;

					$LOG(STS$K_ERROR, "CID=%d : Error open session, retry in %d seconds ...", cid, iotmo);

					for (status = iotmo; status = sleep(status); );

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

						if ( !(1 & status) )
							{
							$LOG(STS$K_ERROR, "[#%d] CID=%d : Error publishing, retry in %d seconds ...", chan, cid, iotmo);

							_stmqr$shut(chan);
							chan = 0;

							for (status = iotmo; status = sleep(status); );

							continue;
							}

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
			status = $LOG( STS$K_ERROR, "pthread_cond_timedwait() -> %d, errno = %d", status, errno);
			continue;
			}

		if ( (status == ETIMEDOUT) && (__tiseq == tiseq) )
			continue;

		if ( status = pthread_mutex_lock(&timtx) )
			status = $LOG(STS$K_FATAL, "pthread_mutex_lock() -> %d, errno = %d", status, errno);
		else	{
			status = qi_tiput(chan);

			__tiseq = tiseq;

			if ( pthread_mutex_unlock(&timtx) )
				$LOG(STS$K_FATAL, "pthread_mutex_unlock(), errno = %d", errno);
			}

		if ( !(1 & status) )
			{
			$LOG(STS$K_ERROR, "[#%d] CID=%d : Error publishing, retry in %d seconds ...", chan, cid, iotmo);

			_stmqr$shut(chan);
			chan = 0;

			for (status = iotmo; status = sleep(status); );
			}
		}

	_stmqr$shut(chan);

	return	$LOG(STS$K_INFO, "[#%d] CID=%d : Stop Registry communication thread, reghost='%s', exit_flag = %d", chan, cid, reghost, exit_flag);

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
		{
		$LOG(STS$K_FATAL | STS$K_SYSLOG, "Abnormal programm termination");
		_exit(0);
		}
}

int	main	(int argc, char *argv[])
{
int	status;
pthread_t rcvtid, regtid;
pid_t pid = 0, sid = 0;

	$LOG(STS$K_INFO, "Starting ... (built  at "__DATE__ " " __TIME__ " with CC " __VERSION__ ")");

	/*
	 * Process configuration options from stdin or from given file
	*/
	if ( !(1 & (status = __starlet$getparams(argc, argv, optstbl))) )
		return	status;

	if ( $ASCLEN(&logfile) )
		{
		__starlet$setlogfile($ASCPTR(&logfile));

		$LOG(STS$K_INFO, "CID=%d : Starting ... (built  at "__DATE__ " " __TIME__ " with CC " __VERSION__ ")", cid);
		}

	__starlet$showparams(optstbl);

	/*
	 * Check for presence mandatory parameters, validate & compute run params
	 */
	if ( ! (1 & (status = chkparams())) )
		return	status;
	else	outparams ();

	if ( detach )
		{
		/*
		 * Detach current process ...
		 */
		if ( 0 > (pid = fork()) )
			return	status = $LOG(STS$K_FATAL, "CID=%d : fork(), errno = %d", cid, errno);
		else	if ( pid )
			return	status = $LOG(STS$K_SUCCESS, "CID=%d : Process created with PID=%d.", cid, pid);

		umask(0);

		if ( 0 > (sid = setsid()) )
			$LOG(STS$K_FATAL, "CID=%d : setsid(), errno = %d", cid, errno);

		// Close stdin. stdout and stderr
		close(STDIN_FILENO);
		close(STDOUT_FILENO);
		close(STDERR_FILENO);

		$LOG(STS$K_SUCCESS, "CID=%d : Started in detached mode SID=%d.", cid, sid);
		}

	/*
	 * Establishning a signals handler
	 */
	signal(SIGPIPE, SIG_IGN);	/* We don't want to crash the server due fucking unix shit */

	if ( (signal(SIGTERM, sig_handler)) == SIG_ERR )
		$LOG(STS$K_ERROR, "CID=%d : Error establishing signal's handler, error = %d", cid, errno);
	if ( (signal(SIGINT, sig_handler)) == SIG_ERR )
		$LOG(STS$K_ERROR, "CID=%d : Error establishing signal's handler, error = %d", cid, errno);
	if ( (signal(SIGSEGV, sig_handler)) == SIG_ERR )
		$LOG(STS$K_ERROR, "CID=%d : Error establishing signal's handler, error = %d", cid, errno);
	if ( (signal(SIGUSR1, sig_handler)) == SIG_ERR )
		$LOG(STS$K_ERROR, "CID=%d : Error establishing signal's handler, error = %d", cid, errno);

	/*
	 * Start HTTP/TCP stream receiver receiver thread
	 */
	if ( status = pthread_create(&rcvtid, 0, receiver, 0 ))
		return	$LOG(STS$K_FATAL, "CID=%d : pthread_create(%s) -> %d, errno = %d", "receiver", cid, status, errno);

	 /*
	  * Start registry communication thread
	  */
	{
	char *qi = NULL, *ctx = NULL;

	while ( qi = strtok_r(ctx ? NULL : $ASCPTR(&reghost), ",", &ctx) )
		{
		$IFTRACE(trace, __TFAC__ "qi = '%s'", qi);

		if ( status = pthread_create(&regtid, 0, regcomm, qi) )
			return	$LOG(STS$K_FATAL, "CID=%d : pthread_create(%s) -> %d, errno = %d", "regcomm", cid, status, errno);

		$LOG(STS$K_INFO, "CID=%d : Created communication thread %08x for '%s'", cid, regtid, qi);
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
		$LOG(STS$K_ERROR, "CID=%d : pthread_join() -> %d, errn0 = %d", cid, status, errno);

	status = $LOG(STS$K_INFO, "CID=%d : Stop programm. exit_flag = %d", cid, exit_flag);
	return	exit_flag ? exit_flag : status;

}
