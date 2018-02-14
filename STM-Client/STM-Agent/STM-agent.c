#define	__MODULE__	"STM-AGENT"
#define	__REVISION__	"X.54-05"

/*
 *++
 *
 *  ENVIRONMENT: Linux
 *
 *  ABSTRACT: STM-Agent module: contains implementation of process,
 *		which send stream from directory to VT
 *
 *  AUTHOR: Artem R. Laishev
 *
 *  CREATION DATE: 31-AUG-2015
 *
 *  MODIFICATION HISTORY:
 *
 *	 8-OCT-2015	RRL	Some cosmetic changes.
 *
 *	19-NOV-2015	RRL	Socket decsriptor now is -chan=<socket descriptor>;
 *				some code cleanuping and reorganizing.
 *
 *	21-NOV-2015	RRL	Stop process execution in case of 13 idle loops.
 *
 *	25-NOV-2015	RRL	Corrected buffers counter computation in the "ready buffers count" trace messages;
 *				added -log=<logfile> option.
 *
 *	27-SEP-2016	ARL	Back port from Windows.
 *
 *	14-FEB-2017	RRL	Improving error diagnostic, fixed incorrect semaphore name.
 *
 *	16-FEB-2017	RRL	Fixed format typoes "% ;", added signal handler to catching possible crashes.
 *
 *	23-FEB-2017	RRL	Changed size of buffers to reorganize I/O.
 *
 *	28-FEB-2017	RRL	Correct a bug with using close() instead of fclose().
 *
 *	14-MAR-2017	RRL	Changed IO_WRITE_CLOSE to IO_MODIFY; fixed a bug with incorrect IOTMO;
 *
 *	16-MAR-2017	RRL	Correct diagnostic message in the __sendw ();
 *				added closing of semaphores in the signal's handler;
 *
 *	31-MAR-2017	RRL	Added __REVISION__ module's attribute;
 *				increment revision level to X.54;
 *				added /CONFIG and /LOGFILE&/LOGSIZE options;
 *				improved I/O error handling in the __sendw();
 *				(): changed IN_MODIFY to IN_CLOSE, replaced incorrect cloe() with fclose();
 *				read_stream(): replaced incorrect cloe() with fclose();
 *				improved error diagnostics;
 *
 *	 5-APR-2017	RRL	Fixed calling of sem_open() with incorrect set of arguments, added 'permission' and 'value',
 *				we expect to fix sem_open()- > errno = 13.
 *
 *	 7-APR-2017	RRL	Improving error handling/diagnostic in the read_stream_file ();
 *
 *	18-APR-2017	RRL	Fixed a bug with extraction of the fseq for extistent file in the
 *				read_stream();
 *
 *	21-APR-2017	RRL	Introduced changes related to the HLS support from the STM-Agent.c/Win32.
 *
 *	25-APR-2017	RRL	Added streaming over mutlicast.
 *
 *	28-APR-2017	RRL	Added /BUFCNT
 *
 *	11-MAY-2017	ARL/RRL	Fixed a bug with extracting a file sequence number for existen file in the read_stream (), xmit_stream ();
 *				redesiging a main loop;
 *				improved diagnostic mesages.
 *
 *	15-MAY-2017	RRL	X.54-02: Redesign __sendw_mcast () to use clock_nanosleep() with deadline time;
 *				stole clock resolution correction from VLC's.
 *
 *	16-MAY-2017	RRL	Added some more diagnostics, align I/O buffer to 7 * 188 = 1316 octets.
 *
 *	17-MAY-2017	ARL/RRL	Fixed an incorrect EOF handling in the read_stream_file();
 *				reduced send buffer size for UDP/Multicast mode to MCAST_SENDSZ;
 *				added handling of the EAGAIN in the __sendw_mcast ();
 *
 *	27-MAY-2017	RRL	Some cleauping.
 *
 *	29-MAY-2017	RRL	Added validation of the 'duration';
 *				restore idle checking based on the 2*duration seconds interval;
 *
 *	 1-JUN-2017	RRL	Restored an incorrectly removed setting of the exit_flag on reaching of idle loops.
 *
 *	14-JUN-2017	RRL	X.54-03: Fighting with the premature dropping of connection by the players like SS-IPTV;
 *				Added sending of the MPEG2TS Null frame in case of no-video data ready to send.
 *
 *	15-JUN-2017	RRL	Added validation of the /DURATION argument.
 *
 *	 3-JUL-2017	RRL	X.54-04: Improved error handling of __send(Null MPEG2TS) in the send_stream().
 *
 *	14-FEB-2018	RRL	Improved error handling in the __sendw();
 *--
 */

#include	<stdio.h>
#include	<stdlib.h>
#include	<unistd.h>
#include	<errno.h>
#include	<string.h>
#include	<dirent.h>
#include	<poll.h>
#include	<fcntl.h>
#include	<time.h>
#include	<sys/stat.h>
#include	<semaphore.h>
#include	<signal.h>
#include	<pthread.h>
#include	<sys/socket.h>
#include	<sys/inotify.h>

#include	<arpa/inet.h>
#include	<netinet/in.h>
#include	<sys/socket.h>
#include	<netdb.h>
#include	<sys/stat.h>



/*
 * Defines and includes for enable extend trace and logging
 */
//#define		__TRACE__		/* Enable $TRACE facility macro			*/
//#define		_DEBUG			/* Turn ON additional debuging output of the $LOG*/

#define		__FAC__	"AGENT"			/* Enable empty FAC prefix			*/
#define		__TFAC__ __FAC__ ": "		/* Special prefix for $TRACE			*/
#include	"StarLet.h"			/* Trace and logging utils			*/

#ifndef	__ARCH__NAME__
#define	__ARCH__NAME__	"VAX"
#endif

/* MPEGDEFS.H	*/
#define MPEG2TS$K_SYNCBYTE	0x47
#define MPEG2TS$K_PKTSZ		188
#define	MCAST_SENDSZ	((1500/MPEG2TS$K_PKTSZ)*MPEG2TS$K_PKTSZ)

						/* An I/O size aligned to MPEG TS packet size	*/
#define	IOREADSZ	((0xFFFFU/MCAST_SENDSZ) * MCAST_SENDSZ)
#define	IOBUFCNT	64			/* A total number of buffers			*/


/* Global configuration parameters  */
ASC	vcache = {$ASCINI("/tmp/vcache")},	/* A directory to keep accumulated files*/
	cfgfile = {0},				/* A name of the config file			*/
	logfile = {0},				/* Log file name				*/
	req_sid = {0},
	req_mcast = {0};			/* Parameters set for multicatsing		*/

int		trace = 0,			/* Produce extensible diagnostic output		*/
		clnt_sd = -1,			/* Descriptor of I/O network channel		*/
		cid = 0,			/* A channel id, used internally		*/
		delay = 7,			/* Delay in seconds before start streaming	*/
		hls = 0,			/* A flag that VT is the HTML5 Video player	*/
		duration = 55,			/* A duration of the videofragment (chunk)	*/
		logsize = 0,
		chunk = 0,
		bufcnt = IOBUFCNT;

int		chunklen = 0;			/* In case of HTML5 flas is set 'chunklen' will	*/
						/* keep a file size to be sent to VT		*/
OPTS optstbl [] =
{
	{$ASCINI("config"),	&cfgfile,sizeof(cfgfile.sts),	OPTS$K_CONF},

	{$ASCINI("sid"),	&req_sid, sizeof(req_sid.sts),	OPTS$K_STR},
	{$ASCINI("chunk"),	&chunk, 0,			OPTS$K_INT},
	{$ASCINI("cid"),	&cid,	0,			OPTS$K_INT},
	{$ASCINI("dir"),	&vcache, sizeof(vcache.sts),	OPTS$K_STR},
	{$ASCINI("trace"),	&trace,	0,			OPTS$K_OPT},
	{$ASCINI("chan"),	&clnt_sd,	0,		OPTS$K_INT},
	{$ASCINI("delay"),	&delay,	0,			OPTS$K_INT},
	{$ASCINI("hls"),	&hls,	0,			OPTS$K_OPT},
	{$ASCINI("duration"),	&duration,	0,		OPTS$K_INT},

	{$ASCINI("mcast"),	&req_mcast, sizeof(req_mcast.sts),OPTS$K_STR},

	{$ASCINI("logfile"),	&logfile, sizeof(logfile.sts),	OPTS$K_STR},
	{$ASCINI("logsize"),	&logsize,	0,		OPTS$K_INT},

	{$ASCINI("bufcnt"),	&bufcnt,	0,		OPTS$K_INT},


	OPTS_NULL
};
const int optslen = $ARRSZ(optstbl);

struct sockaddr_in maddr;

/*
**	From and send an answer with a playlist in the .M3U8 format
**
*/
const char	hdr_fmt  [] = {"HTTP/1.1 200 OK" CRLF "Version: HTTP/1.1" CRLF
		"Content-Type: application/vnd.apple.mpegurl" CRLF
		"Access-Control-Allow-Origin: *" CRLF
		"Connection: close" CRLF
		"Content-Length: %d" CRLF
		"Cache-Control: no-cache, max-age=0" CRLF
		"Expires: Mon, 17 Nov 1958 00:00:01" CRLF
		"Server: StarLet-TV PA/" __REVISION__ "/" __ARCH__NAME__ "/Build at " __DATE__ " " __TIME__ CRLF
		CRLF},

	plist_fmt [] = {
		"#EXTM3U" CRLF
		"#EXT-X-VERSION:3" CRLF
		"#EXT-X-MEDIA-SEQUENCE:%d" CRLF	/*	"#EXT-X-DISCONTINUITY-SEQUENCE" CRLF	*/
		"#EXT-X-TARGETDURATION:%d" CRLF
		"#EXTINF:%d.0," CRLF
		"hls.chunk?cid=%d&sid=%d&chunk=%d" CRLF},	/* "http://127.0.0.1:6689/stream?cid=%d" CRLF	*/

	ans[] = {	"HTTP/1.1 200 OK" CRLF
		"Version: HTTP/1.1" CRLF
		"Content-Type: video/mp2t" CRLF
		"Connection: close" CRLF
		"Accept-Ranges: bytes" CRLF
		"Cache-Control: no-cache, max-age=0" CRLF
		"Expires: Mon, 17 Nov 1958 00:00:01" CRLF
		"Server: StarLet-TV PA/" __REVISION__ "/" __ARCH__NAME__ "/Build at " __DATE__ " " __TIME__ CRLF
		CRLF },

	ans_hls[] = {	"HTTP/1.1 200 OK" CRLF
		"Version: HTTP/1.1" CRLF
		"Access-Control-Allow-Origin: *" CRLF
		"Content-Type: video/mp2t" CRLF
		"Connection: close" CRLF
		"Content-Length: %d" CRLF
		"Accept-Ranges: bytes" CRLF
		"Cache-Control: no-cache, max-age=0" CRLF
		"Expires: Mon, 17 Nov 1958 00:00:01" CRLF
		"Server: StarLet-TV PA/" __REVISION__ "/" __ARCH__NAME__ "/Build at " __DATE__ " " __TIME__ CRLF
		CRLF };



pid_t	pid;				/* pid of process				*/
int	exit_flag, 			/* Global 'stop working' flag			*/
	idle_loops;			/* A global idle flag				*/


#define	RETRYCOUNT	13		/* Initial retry count				*/
#define	IOTMO		(1 + (55/RETRYCOUNT))/* I/O timeout in seconds			*/
#define	MAXDEVIATION	120		/* A maximum deviation of the sequence number	*/


const mode_t semprot = S_IRWXU | S_IRWXG ;


struct timespec	__clock_resolution;

struct _stm_buf				/* One item of Stream buffer			*/
{
	ENTRY	links;			/* Left, right links, used by queue macros	*/
	struct timespec titnvl;		/* An interval of MPEG-TS frames		*/
	int	len;			/* Actual length of data in the buffer		*/
	char buf[IOREADSZ];		/* Buffer itself				*/
} * _stm_buf_area;			/* We declare a static buffers area		*/


QUEUE	free_bufs = QUEUE_INITIALIZER,
	busy_bufs = QUEUE_INITIALIZER;

/* Primitives used to performs signaling	*/
pthread_cond_t	start_reading_sign,
		start_sending_sign;


char	sema_name [NAME_MAX];
sem_t	*sema_hnd = NULL;


/*
**  Description:
**	Wait for socket become ready to accept new data, send.
**
**  Input:
**	sd	- socket descriptor
**	buf	- a buffer with data
**	bufsz	- a size of data in the buffer
**
**  Returns:
**	Condition code: SS$_NORMAL - on success
**
*/
static inline int __sendw
			(
		int	sd,
		char	*buf,
		int	 bufsz
			)

{
int	status = 0, len = 0, tmo = 27;
char	*cp;
struct pollfd pfd = {sd, POLLOUT, 0};
time_t	now, etime;

	/* Sanity check	*/
	if ( !buf || !bufsz )
		return	SS$_NORMAL;


	/* Compute an end of I/O operation time	*/
	etime = tmo + time(&now);

	/* Main loop ... */
	for ( len = bufsz, cp = buf; !exit_flag && len; )
		{
		/*
		 * Wait ready socket or error
		*/
		if( 0 >  (status = poll(&pfd, 1, tmo * 1000)) )
			{
			$LOG(STS$K_FATAL, "[#%d] CID=%d : poll() -> %d, errno = %d", sd, cid, status, errno);
			break;
			}

		/* Do we reach an end of I/O time ?	*/
		if ( etime < time(&now) )
			{
			$LOG(STS$K_FATAL, "[#%d] CID=%d : I/O timeout reached", sd, cid);
			break;
			}

		/* Unexpected events ?!			*/
		if ( pfd.revents & (~POLLOUT) )
			{
			$LOG(STS$K_FATAL, "[#%d] CID=%d : poll() -> %d, Unexpected: .revents = %08x(%08x), errno = %d",
					sd, cid, status, pfd.revents, pfd.events, errno);
			break;
			}

		/* No needed event at all ?!		*/
		if ( !(pfd.revents & POLLOUT) )
			{
			$IFTRACE(trace, __TFAC__ "[#%d] CID=%d : poll() -> %d, No POLLOUT: .revents = %08x(%08x), errno = %d",
					sd, cid, status, pfd.revents, pfd.events, errno);
			continue;
			}

		if ( len == (status = send(sd, cp, len, 0)) )
			return	STS$K_SUCCESS;

		if ( 0 >= status )
			break;

		cp	+= status;
		len	-= status;
		}

	return	$LOG(STS$K_ERROR, "[#%d] CID=%d : Sent %d (rest %d) octets (tmo=%d), status = %d, errno = %d, exit_flag = %d",
			sd, cid, bufsz, len, etime - now, status, errno, exit_flag);
}


/*
**  Description:
**	Wait for socket become ready to accept new data, send.
**
**  Input:
**	sd	- socket descriptor
**	buf	- a buffer with data
**	bufsz	- a size of data in the buffer
**	tintvl	- an interval of sending MPEG-TS frames.
**
**  Returns:
**	Condition code: SS$_NORMAL - on success
**
*/
static inline int __sendw_mcast
		(
		int	sd,
		char	*buf,
		int	 bufsz,
	struct timespec *tintvl
			)

{
int	status = 0, len = 0, sts2;
char	*cp;
static const socklen_t	alen = sizeof(struct sockaddr);
struct	timespec tstart = {0, 0}, tend = {0, 0}, tdelta = {0, 0};
static   struct timespec __ts;

	if ( memcmp(&__ts, tintvl, sizeof(__ts)) )
		{
		$IFTRACE(trace, "============================================================");
		__ts = *tintvl;
		}


	/* Main loop ... */
	for ( len = bufsz, cp = buf; !exit_flag && len; )
		{
		clock_gettime(CLOCK_MONOTONIC, &tstart);

		status = sendto(sd, cp,  $MIN(len,  MCAST_SENDSZ), 0, &maddr, alen);

		__starlet$add_time(&tstart, tintvl, &tend);

		tend.tv_nsec -= __clock_resolution.tv_nsec;
		tend.tv_nsec -= 1000;

		while ((sts2 = clock_nanosleep (CLOCK_MONOTONIC, TIMER_ABSTIME, &tend, NULL)) == EINTR);

		if ( sts2 )
			$LOG(STS$K_ERROR, "[#%d] CID=%d : clock_nanosleep() -> %d, errno = %d", sd, cid, sts2, errno);

		if ( len == status )
			return	STS$K_SUCCESS;

		else if ( !status )
			continue;

		if ( (status < 0) && (errno != EAGAIN) )
			break;

		cp	+= status;
		len	-= status;
		}

	return	$LOG(STS$K_ERROR, "[#%d] CID=%d : Sent %d from %d octets, status = %d, errno = %d, exit_flag = %d",
			sd, cid, len, bufsz, status, errno, exit_flag);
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
int	__init_mcast	(
			int *	sd
			)
{
int	status, on = 1, port = 0;
char	host[256] = {NAME_MAX}, buf[NAME_MAX] = {0}, intf [NAME_MAX] = {0} ;

	if ( 2 != sscanf($ASCPTR(&req_mcast), "%[^:\n]:%[^/\n]/%[^\n]", host, buf, intf) )
		return	$LOG(STS$K_FATAL, "CID=%d : Illformed arguments list '%.*s'", cid, $ASC(&req_mcast));

	port = atoi(buf);

	/*
	 * Initialize socket structure
	 */
	memset( &maddr, 0, sizeof(maddr) );
	maddr.sin_family = AF_INET;
	maddr.sin_port   = htons(port);

	if ( -1 !=  (status = inet_addr(host)) )
		maddr.sin_addr.s_addr = status;
	else	return  $LOG(STS$K_FATAL, "CID=%d : Cannot convert '%s' to internal representative", cid, host);

	/*
	 * Create handle of socket
	 */
	if ( 0 > (*sd = socket(AF_INET, SOCK_DGRAM | SOCK_NONBLOCK, 0)) )
		return	$LOG(STS$K_FATAL, "CID=%d : socket(AF_INET, SOCK_DGRAM) -> %d", cid, errno);

	if ( setsockopt(*sd, SOL_SOCKET, SO_REUSEADDR, &on, sizeof(on)) )
		$LOG(STS$K_WARN, "setsockopt(%d, SO_REUSEADDR) : %s", *sd, strerror(errno));
	else $IFTRACE(trace, __TFAC__ "[#%d] CID=%d : setsockopt(%d, SO_REUSEADDR) :  SUCCESS", *sd, cid);

	/*
	 * Optionaly try to bind the socket to particalar network interface
	 */
	if ( intf[0] && (status = setsockopt(*sd, SOL_SOCKET, SO_BINDTODEVICE, intf, strlen(intf))) )
		$LOG(STS$K_ERROR, "[#%d] CID=%d : setsockopt(SO_BINDTODEVICE, %s) -> %d, errno = %d", *sd, cid, intf, status, errno);

	if ( trace && (status = setsockopt(*sd, IPPROTO_IP, IP_MULTICAST_LOOP, &on, sizeof(on))) )
		$LOG(STS$K_ERROR, "[#%d] CID=%d : setsockopt(SO_BINDTODEVICE) -> %d, errno = %d", *sd, cid, status, errno);

	status = MCAST_SENDSZ;
	if ( 0 > setsockopt(*sd, SOL_SOCKET, SO_SNDBUF, &status, sizeof(status)) )
		$LOG(STS$K_ERROR, "[#%d] CID=%d : setsockopt(SO_SNDBUF, %d octets), errno = %d", *sd, cid, status, errno);

	return	$LOG(STS$K_SUCCESS, "[#%d] CID=%d : Initialized multicast to %s:%d", *sd, cid, inet_ntoa(maddr.sin_addr), ntohs(maddr.sin_port));
}


/*
**  Description:
**	Form playlist in the M3U8 format, send to client.
**
**  Input:
**	sd	- socket descriptor
**
**  Returns:
**	Condition code: SS$_NORMAL - on success
**
*/

int	send_playlist	(
		int	clnt_sd
			)
{
int	hlen, blen;
char	hdr[1024], body[1024];
static time_t	seq = 0;

	if ( !seq )
		seq = time(&seq);

	blen = sprintf(body, plist_fmt,  seq, duration + 2, duration + 1, cid, getpid(), seq);
	hlen = sprintf(hdr, hdr_fmt, blen);

	seq++;

	if ( !( 1 & (__sendw(clnt_sd, hdr, hlen))) )
		return	$LOG(STS$K_ERROR, "[#%d] CID=%d : send (%d octets), errno = %d", clnt_sd, cid, hlen, errno);

	if ( !( 1 & (__sendw(clnt_sd, body, blen))) )
		return	$LOG(STS$K_ERROR, "[#%d] CID=%d : send (%d octets), errno = %d", clnt_sd, cid, blen, errno);

	$IFTRACE(trace, __TFAC__ "[#%d] CID=%d : Sent M3U8[0:%d] = \n%.*s%.*s", clnt_sd, cid, hlen, hlen, hdr, blen, body);

	return	SS$_NORMAL;
}


/*
 *++
 *
 * DESCRIPTION: Read a has been opened data file by portion IOBUFSZ, fill busy buffers pool by ready to send data.
 *
 *  INPUT:
 *      hFile[in] - handle of file, which will be read
 *	fname[in] - name of current processed file
 *
 *  OUTPUT:
 *	fill busy buffers pool by ready data to send
 *
 *  RETURN VALUE:
 *      status code (See StarLet.h ->STS$K Codes)
 *
 *--
 */
int	read_stream_file	(FILE *inpf, char *fname, int fsize)
{
int status = STS$K_SUCCESS, i, *iptr, misscnt = 0, bcnt;
struct	timespec stime = {0, 0}, etime = {0, 0}, delta = {IOTMO, 0}, tintvl = {0, 0};
struct _stm_buf	*sbuf = NULL;
pthread_mutex_t __mtx = PTHREAD_MUTEX_INITIALIZER;

	//tintvl.tv_nsec = (duration * 1000000000L)/(fsize/MCAST_SENDSZ);
	tintvl.tv_nsec = 1000000000L/(fsize/MCAST_SENDSZ);
	tintvl.tv_nsec *= duration;

	$IFTRACE(trace, "'%s', %d octets, %d nanosecs interval, %d octets", fname, fsize, tintvl.tv_nsec, MCAST_SENDSZ);

	/* Main reading loop ...	*/
	for ( bcnt = 0, sbuf = NULL; !exit_flag; )
		{
		if ( !sbuf )
			{
			/*
			 * Wait and get any free buffer
			 */
			while ( !exit_flag && !(1 & (status = $REMQHEAD(&free_bufs, &sbuf, &i))) )
				{
				/*
				 * Start waiting for <buf_delay> time interval.
				 */
				if ( status = clock_gettime(CLOCK_MONOTONIC, &stime) )
					$LOG(STS$K_FATAL, "[#%d] CID=%d : clock_gettime() -> %d, errno = %d", clnt_sd, cid, status, errno);

				__starlet$add_time (&stime, &delta, &etime);

				pthread_mutex_lock(&__mtx);
				status = pthread_cond_timedwait(&start_reading_sign, &__mtx, &etime);
				pthread_mutex_unlock(&__mtx);

				if ( status && (status != ETIMEDOUT) )
					return exit_flag = $LOG(STS$K_FATAL, "[#%d] CID=%d : pthread_cond_timedwait() -> %d, errno = %d", clnt_sd, cid, status, errno);
				}
			}

		if ( exit_flag )
			break;

		if ( (sbuf->len = fread(sbuf->buf, 1, IOREADSZ, inpf)) < 0 )
			return $LOG(STS$K_ERROR, "[#%d] CID=%d : fread() error -> %d", clnt_sd, cid, errno);
		else if ( !sbuf->len )	/* End-Of-File detected	*/
			{
			/* Return buffer to free pool	*/
			if ( !(1 & (status = $INSQTAIL(&free_bufs, sbuf, &i))) )
				exit_flag = $LOG(STS$K_FATAL, "[#%d] CID=%d : Insert to free buffers pool error -> %d", clnt_sd, cid, status);

			status = SS$_NORMAL;
			break;
			}


		sbuf->titnvl = tintvl;


		bcnt += sbuf->len;

		if ( sbuf->len < IOREADSZ )
			{/* Last portion of data from the file, EOF */
			if ( !(1 & (status = $INSQTAIL(&busy_bufs, sbuf, &i))) )
				exit_flag = $LOG(STS$K_FATAL, "[#%d] CID=%d : Insert to busy buffers pool error -> %d", clnt_sd, cid, status);

			break;
			}

		/*
		 * Check a data in the buffer for a consecution of zero octets (we don't expect so in the real multimedia stream),
		 * for performance reason  stepping by 4 bytes.
		 */
		for (i = MPEG2TS$K_PKTSZ, iptr = (int *) &sbuf->buf[IOREADSZ - i*sizeof(int)]; i && !(*iptr); i--, iptr++);

		if ( i )
			{
			/* Put ready buffer into the 'ready buffers pool'	*/
			if ( !(1 & (status = $INSQTAIL(&busy_bufs, sbuf, &i))) )
				return	exit_flag = $LOG(STS$K_ERROR, "[#%d] CID=%d : Insert to busy buffers pool error -> %d", clnt_sd, cid, status);

			/* Signaling to waiters, level: 1 / 25% / 50% / 75% /100%	*/
			if ( !i || (i == (IOBUFCNT/4-1)) || (i == (IOBUFCNT/2-1)) || (i == (IOBUFCNT-IOBUFCNT/4-1)) || (i == (IOBUFCNT-1)) )
				{
				if ( (status = pthread_cond_signal(&start_sending_sign)) )
					exit_flag = $LOG(STS$K_ERROR, "[#%d] CID=%d : pthread_cond_signal() error -> %d", clnt_sd, cid, errno);
				}

			sbuf = NULL;
			misscnt = 0;

			continue;
			}

		/*
		 * If we have got the data from the file into the two buffer and zero-bytes was took place
		 * we have to wait some time and re-read current fragment from file - but no more then RETRYCOUNT times
		 */
		if ( ++misscnt > RETRYCOUNT )
			return	$LOG(STS$K_ERROR, "[#%d] CID=%d : '%s' - stop reading file after %d attempts (zero-blocks).", clnt_sd, cid, fname, RETRYCOUNT);

		/*
		 * Move file pointer back to previous position (before read first buffer),
		 * wait <IOTMO> seconds for incoming data from a network ...
		 */
		if ( status = fseek(inpf, -sbuf->len, SEEK_CUR) )
			$LOG(STS$K_ERROR, "[#%d] CID=%d : fseek() -> %d, error -> %d", clnt_sd, cid, status, errno);

		bcnt -= sbuf->len;

		$LOG(STS$K_WARN, "[#%d] CID=%d : '%s' - waiting %d seconds ... (%d/%d)", clnt_sd, cid, fname, IOTMO, misscnt, RETRYCOUNT);

		for ( i = IOTMO; i = sleep(i);  ); /* Sleep ... and wait that new data will be received and stored in the file ...*/
		}

	return	$LOG(STS$K_SUCCESS, "[#%d] CID=%d : End loading from '%s' %d octets, exit_flag = %d", clnt_sd, cid, fname, bcnt, exit_flag);
}



/*
 *++
 *
 * DESCRIPTION: Tranmsit a file to remote client over TCP-connection. Thsi routine is supposed to be
 *	used in the HLS mode to performs sync I/O.
 *
 *  INPUT:
 *      hFile[in] - handle of file, which will be read
 *	fname[in] - name of current processed file
 *
 *
 *  RETURN VALUE:
 *      status code (See StarLet.h ->STS$K Codes)
 *
 *--
 */
int send_hls_chunk	(FILE *inpf, char *fname)
{
int status = STS$K_SUCCESS, len, *iptr, i, misscnt = 0, bcnt = 0;
char	buf[IOREADSZ];
struct stat	sb;

	stat(fname, &sb);
	chunklen = sb.st_size;

	/* Send HTTP's header MP2TS */
	len = sprintf(buf, ans_hls, chunklen);
	$IFTRACE(trace, __TFAC__  "[#%d] CID=%d : ---------\n%.*s", clnt_sd, cid, len, buf);

	if ( !(1 & __sendw(clnt_sd, buf, len)) )
		return	exit_flag = $LOG(STS$K_ERROR, "[#%d] CID=%d : Error send header, send(%d octets), errno = %d",
				clnt_sd, cid, len, errno);

	/* Main reading - send loop .... */
	while (!exit_flag && !feof(inpf) )
		{
		if ( (len = fread(buf, 1, IOREADSZ, inpf)) < 0 )
			return $LOG(STS$K_ERROR, "[#%d] CID=%d : fread() error -> %d", clnt_sd, cid, errno);
		else if ( !len )	/* EOF */
			break;

		bcnt += len;

		/*
		 * Check a data in the buffer for a consecution of zero octets (we don't expect so in the real multimedia stream),
		 * for performance reason  stepping by 4 bytes.
		 */
		for (i = MPEG2TS$K_PKTSZ, iptr = (int *) &buf[IOREADSZ - i*sizeof(int)]; i && !(*iptr); i--, iptr++);

		if ( i )
			{
			if ( !(1 & __sendw(clnt_sd, buf, len)) )
				{
				status = $LOG(STS$K_INFO, "[#%d] CID=%d : send (%d octets), errno = %d", clnt_sd, cid, len, errno);
				break;
				}

			misscnt = 0;
			continue;
			}

		/*
		 * If we have got the data from the file into the two buffer and zero-bytes was took place
		 * we have to wait some time and re-read current fragment from file - but no more then RETRYCOUNT times
		 */
		if ( ++misscnt > RETRYCOUNT )
			{
			$LOG(STS$K_ERROR, "[#%d] CID=%d : '%s' - skip block after %d attempts.", clnt_sd, cid, fname, misscnt);

			if ( !(1 & __sendw(clnt_sd, buf, len)) )
				{
				status = $LOG(STS$K_ERROR, "[#%d] CID=%d : send (%d octets), errno = %d", clnt_sd, cid, len, errno);
				break;
				}

			misscnt = 0;

			continue;
			}


		/*
		 * Move file pointer back to previous position (before read first buffer),
		 * wait <IOTMO> seconds for incoming data from a network ...
		 */
		if ( status = fseek(inpf, -len, SEEK_CUR) )
			$LOG(STS$K_ERROR, "[#%d] CID=%d : fseek(%d) -> %d, error -> %d", clnt_sd, cid, -len, status, errno);

		bcnt	-= len;

		$LOG(STS$K_WARN, "[#%d] CID=%d : '%s' - waiting %d seconds ... (%d/%d)", clnt_sd, cid, fname, IOTMO, misscnt, RETRYCOUNT);

		for ( i = IOTMO; i = sleep(i);  ); /* Sleep ... and wait that new data will be received and stored in the file ...*/
		}

	$LOG(status , "[#%d] CID=%d : End loading from '%s' %d from %d octets, errno = %d", clnt_sd, cid, fname, bcnt, chunklen, errno);

	return status;
}




/*
 *++
 *
 * DESCRIPTION:
 *      Read files in specified directory and sent in to stream buffer
 *          (Processed in separate thread)
 *
 *  INPUT:
 *      arg[in] - pointer to the name of the directory, contains files, corresponding content_id
 *
 *  OUTPUT:
 *	NONE
 *
 *  RETURN VALUE:
 *      always NULL
 *
 *--
 */
int	send_hls	(void *arg)
{
DIR     *dir;
struct  dirent *dent;
char    fname[NAME_MAX], fname_old[NAME_MAX] = {0}, FileMask[NAME_MAX];
FILE    *inpf;
struct stat	sb, sb_old = {0};
int	length, fd, wd, status, i, n_sz = sizeof(struct inotify_event), fseq = 0;
char	n_buf[n_sz + NAME_MAX + 1];
struct	inotify_event *event;
struct	pollfd pfd = {0, POLLIN, 0};

	/*
	 * Init inotify and add watching
	 */
	if ( (fd = inotify_init()) == -1 )
		return	$LOG(exit_flag = STS$K_FATAL, "[#%d] CID=%d : inotify_init(), errno = %d", clnt_sd, cid, errno);

	if ( (wd = inotify_add_watch(fd, $ASCPTR(&vcache), IN_CLOSE_WRITE)) == -1 )
		return	$LOG(exit_flag = STS$K_FATAL, "[#%d] CID=%d : inotify_add_watch() failure -> %d", clnt_sd, cid, errno);

	pfd.fd = fd;


	/* Save path to the directory with torrent files with specified CID and open it */
	if ( !(dir = opendir($ASCPTR(&vcache))) )
		return	$LOG(exit_flag = STS$K_FATAL, "[#%d] CID=%d : Opening directory '%.*s' failure -> %d", clnt_sd, cid, $ASC(&vcache), errno);

	sprintf(FileMask, "%d---*.dat", cid);

	/* Looking for a latest stream file for the <CID> */
	while ( dent = readdir(dir) )
		{
		/*
		 * Skip unrelated files ...
		 */
		if ( !(1 & __starlet$pattern_match(dent->d_name, FileMask)) )
			continue;

		sprintf(fname, "%.*s" __PATH_SEPARATOR_S "%s", $ASC(&vcache), dent->d_name);

		if ( stat(fname, &sb) )
			{
			$LOG(STS$K_ERROR, "[#%d] CID=%d : stat('%s') -> %d", clnt_sd, cid, fname, errno);
			continue;
			}

		/* * Is the current file oldest then previous ? */
		if ( sb.st_mtime < sb_old.st_mtime )
			continue;

		/*
		 * Store status block of the current file
		 */
		sb_old = sb;
		strcpy(fname_old, fname);
		}

	closedir(dir);

	/*
	 * Open next file in directory
	 */
	if ( fname_old[0] && (inpf = fopen(fname_old, "rb")) )
		{
		char *cp;

		if ( !(cp = strrchr (fname_old, __PATH_SEPARATOR)) )
			cp = fname_old;
		else	cp++;

		if ( 2 == sscanf(cp, "%d---%d", &fseq, &fseq) )
			$LOG(STS$K_INFO, "[#%d] CID=%d : '%s', Seq. No = %d", clnt_sd, cid, fname_old, fseq);

		$LOG(STS$K_INFO, "[#%d] CID=%d : Loading '%s' ..., idle_loops = %d", clnt_sd, cid, fname_old, idle_loops);
		idle_loops = 0;

		if ( !(1 & send_hls_chunk(inpf, fname_old)) )
			$LOG(STS$K_ERROR, "[#%d] CID=%d : Error while reading from file '%s', errno = %d", clnt_sd, cid, fname_old, errno);

		fclose(inpf);

		return	SS$_NORMAL;
		}
	else	{
		$LOG(STS$K_INFO, "[#%d] CID=%d : Delay %d sec ... ", clnt_sd, cid, delay);
		for (status = delay; status = sleep(status); );
		}

	$LOG(STS$K_INFO, "[#%d] CID=%d : Start waiting new files ...", clnt_sd, cid);


	/*
	 * Now we start reading files by using inotify
	 */
	while ( !exit_flag )
		{
		/* Wait for file event ... */
		if( (status = poll(&pfd, 1,  1000)) <= 0 )
			{
			if ( status < 0 )
				$LOG(STS$K_ERROR, "[#%d] CID=%d : poll() error -> %d", clnt_sd, cid, errno);

			continue;
			}

		/*
		 * Read data from buffer, reset idle loops counter
		 */
		length = read(fd, &n_buf[0], sizeof(n_buf));

		/*
		 * If caught few notifies
		 */
		for (i = 0; (i < length) && !exit_flag; i += n_sz + event->len)
			{
			event = (struct inotify_event*)&n_buf[i];

			/* Skip unrelated files ...*/
			if ( !(1 & __starlet$pattern_match(event->name, FileMask)) )
				continue;

			/*
			 * Check file sequence
			 */
			if ( (2 == sscanf(event->name, "%d---%d", &status, &status)) && !(status == fseq) )
				{
				if ( !$ISINRANGE(status , fseq - MAXDEVIATION, fseq + MAXDEVIATION) )
					{
					/*
					* A sequence of the new file is out of range - we need to resynchronizing
					*/
					$LOG(STS$K_WARN, "[#%d] CID=%d : %d out of range [%d ; %d], reset sequence %d to = %d",
							clnt_sd, cid, status, fseq - MAXDEVIATION, fseq + MAXDEVIATION, fseq, status);

					fseq = status;
					}
				else if ( fseq > status )
					{
					$LOG (STS$K_ERROR, "[#%d] CID=%d : %d out of sequence (expected > %u)", clnt_sd, cid, status, fseq);
					continue;
					}
				else	{
					$LOG(STS$K_INFO, "[#%d] CID=%d : Current Seq. No = %d, new Seq. No = %d", clnt_sd, cid, fseq, status);
					fseq = status;
					}
				}
			else if ( fseq == status )
				continue;

			/*
			 * Open next file in directory
			 */
			sprintf(fname, "%.*s" __PATH_SEPARATOR_S "%s", $ASC(&vcache), event->name);
			if ( !(inpf = fopen(fname, "rb")) )
				{
				$LOG(STS$K_ERROR, "[#%d] CID=%d : Opening file '%s', errno = %d", clnt_sd, cid, fname, errno);
				continue;
				}

			/*
			 *  Reading file to stream buffer
			 */
			$LOG(STS$K_INFO, "[#%d] CID=%d : Loading '%s', idle_loops = %d", clnt_sd, cid,  fname, idle_loops);
			idle_loops = 0;

			if ( !(1 & send_hls_chunk(inpf, fname)) )
				$LOG(STS$K_ERROR, "[#%d] CID=%d : Reading from file '%s', errno = %d", clnt_sd, cid, fname, errno);

			fclose(inpf);
			}
		}

	inotify_rm_watch(fd, wd);
	close(fd);

	return	$LOG(exit_flag, "[#%d] CID=%d : Scanning thread for '%.*s' was stopped", clnt_sd, cid, $ASC(&vcache));
}




/*
 *++
 *
 * DESCRIPTION:
 *      Read files in specified directory and sent in to stream buffer
 *          (Processed in separate thread)
 *
 *  INPUT:
 *      arg[in] - pointer to the name of the directory, contains files, corresponding content_id
 *
 *  OUTPUT:
 *	NONE
 *
 *  RETURN VALUE:
 *      always NULL
 *
 *--
 */
int	read_stream(void *arg)
{
DIR     *dir;
struct  dirent *dent;
char    fname[NAME_MAX], fname_old[NAME_MAX] = {0}, FileMask[NAME_MAX];
FILE    *inpf;
struct stat	sb = {0}, sb_old = {0};
int	length, fd, wd, status, i, n_sz = sizeof(struct inotify_event), fseq = 0;
char	n_buf[n_sz + NAME_MAX + 1];
struct	inotify_event *event;
struct	pollfd pfd = {0, POLLIN, 0};

	$LOG(STS$K_SUCCESS, "[#%d] CID=%d : Start scanning thread for '%s' ...", clnt_sd, cid, $ASCPTR(&vcache));

	/*
	 * Init inotify and add watching
	 */
	if ( (fd = inotify_init()) == -1 )
		return	$LOG(exit_flag = STS$K_FATAL, "[#%d] CID=%d : inotify_init(), errno = %d", clnt_sd, cid, errno);

	if ( (wd = inotify_add_watch(fd, $ASCPTR(&vcache), /*IN_CREATE | IN_MOVED_TO |*/ IN_CLOSE_WRITE)) == -1 )
		return	$LOG(exit_flag = STS$K_FATAL, "[#%d] CID=%d : inotify_add_watch() failure -> %d", clnt_sd, cid, errno);

	pfd.fd = fd;

	/* Save path to the directory with torrent files with specified CID and open it */
	if ( !(dir = opendir($ASCPTR(&vcache))) )
		return	$LOG(exit_flag = STS$K_FATAL, "[#%d] CID=%d : Opening directory '%.*s' failure -> %d", clnt_sd, cid, $ASC(&vcache), errno);

	sprintf(FileMask, "%d---*.dat", cid);

	/* Looking for a latest stream file for the <CID> */
	while ( dent = readdir(dir) )
		{
		/*
		 * Skip unrelated files ...
		 */
		if ( !(1 & __starlet$pattern_match(dent->d_name, FileMask)) )
			continue;

		sprintf(fname, "%.*s" __PATH_SEPARATOR_S "%s", $ASC(&vcache), dent->d_name);

		if ( stat(fname, &sb) )
			{
			$LOG(STS$K_ERROR, "[#%d] CID=%d : stat('%s') -> %d", clnt_sd, cid, fname, errno);
			continue;
			}

		/* * Is the current file oldest then previous ? */
		if ( sb.st_mtime < sb_old.st_mtime )
			continue;

		/*
		 * Store status block of the current file
		 */
		sb_old = sb;
		strcpy(fname_old, fname);
		}

	closedir(dir);

	/*
	 * Open next file in directory
	 */
	if ( fname_old[0] && (inpf = fopen(fname_old, "rb")) )
		{
		char *cp;

		if ( !(cp = strrchr (fname_old, __PATH_SEPARATOR)) )
			cp = fname_old;
		else	cp++;

		if ( 2 == sscanf(cp, "%d---%d", &fseq, &fseq) )
			$LOG(STS$K_INFO, "[#%d] CID=%d : '%s', Seq. No = %d", clnt_sd, cid, fname_old, fseq);

		$LOG(STS$K_INFO, "[#%d] CID=%d : Loading existen '%s' ..., idle_loops = %d", clnt_sd, cid, fname_old, idle_loops);
		idle_loops = 0;

		if ( !(1 & read_stream_file(inpf, fname_old, sb_old.st_size)) )
			$LOG(STS$K_ERROR, "[#%d] CID=%d : Error while reading from file '%s', errno = %d", clnt_sd, cid, fname_old, errno);

		fclose(inpf);
		$LOG(STS$K_INFO, "[#%d] CID=%d : Transferring '%s' finished", clnt_sd, cid, fname_old);
		}
	else	{
		$LOG(STS$K_INFO, "[#%d] CID=%d : Delay %d sec ... ", clnt_sd, cid, delay);
		sleep(delay);
		}

	$LOG(STS$K_INFO, "[#%d] CID=%d : Start waiting new files ...", clnt_sd, cid);

	/*
	 * Now we start reading files by using inotify
	 */
	while ( !exit_flag )
		{
		/* Wait for file event ... */
		if( (status = poll(&pfd, 1, 1000)) <= 0 )
			{
			if ( status < 0 )
				$LOG(STS$K_ERROR, "CID=%d : poll() error -> %d", cid, errno);
			continue;
			}

		/*
		 * Read data from buffer, reset idle loops counter
		 */
		length = read(fd, &n_buf[0], sizeof(n_buf));

		/*
		 * If caught few notifies
		 */
		for (i = 0; (i < length) && !exit_flag; i += n_sz + event->len)
			{
			event = (struct inotify_event*)&n_buf[i];

			/* Skip unrelated files ...*/
			if ( !(1 & __starlet$pattern_match(event->name, FileMask)) )
				continue;

			/*
			 * Check file sequence
			 */
			if ( (2 == sscanf(event->name, "%d---%d", &status, &status)) && !(status == fseq) )
				{
				if ( !$ISINRANGE(status , fseq - MAXDEVIATION, fseq + MAXDEVIATION) )
					{
					/*
					* A sequence of the new file is out of range - we need to resynchronizing
					*/
					$LOG(STS$K_WARN, "[#%d] CID=%d : %d out of range [%d ; %d], reset sequence %d to = %d",
							clnt_sd, cid, status, fseq - MAXDEVIATION, fseq + MAXDEVIATION, fseq, status);

					fseq = status;
					}
				else if ( fseq > status )
					{
					$LOG (STS$K_ERROR, "[#%d] CID=%d : %d out of sequence (expected > %u)", clnt_sd, cid, status, fseq);
					continue;
					}
				else	{
					$LOG(STS$K_INFO, "[#%d] CID=%d : Current Seq. No = %d, new Seq. No = %d", clnt_sd, cid, fseq, status);
					fseq = status;
					}
				}
			else if ( fseq == status )
				continue;

			/*
			 * Open next file in directory
			 */
			sprintf(fname, "%.*s" __PATH_SEPARATOR_S "%s", $ASC(&vcache), event->name);
			if ( !(inpf = fopen(fname, "rb")) )
				{
				$LOG(STS$K_ERROR, "[#%d] CID=%d : Opening file '%s', errno = %d", clnt_sd, cid, fname, errno);
				continue;
				}

			if ( stat(fname, &sb) )
				{
				$LOG(STS$K_ERROR, "[#%d] CID=%d : stat('%s') -> %d", clnt_sd, cid, fname, errno);
				continue;
				}

			/*
			 *  Reading file to stream buffer
			 */
			$LOG(STS$K_INFO, "[#%d] CID=%d : Loading '%s', idle_loops = %d", clnt_sd, cid,  fname, idle_loops);
			idle_loops = 0;

			if ( !(1 & read_stream_file(inpf, fname, sb.st_size)) )
				$LOG(STS$K_ERROR, "[#%d] CID=%d : Reading from file '%s', errno = %d", clnt_sd, cid, fname, errno);

			fclose(inpf);
			$LOG(STS$K_INFO, "[#%d] CID=%d : Loaded '%s' %d octets.", clnt_sd, cid, fname, sb.st_size);
			}
		}

	inotify_rm_watch(fd, wd);
	close(fd);

	if ( (status = pthread_cond_signal(&start_sending_sign)) )
		$LOG(STS$K_FATAL, "[#%d] CID=%d : pthread_cond_signal() -> %d, errno = %d", clnt_sd, cid, status, errno);

	return	$LOG(exit_flag, "[#%d] CID=%d : Scanning thread for '%.*s' was stopped", clnt_sd, cid, $ASC(&vcache));
}


/*
 *++
 *
 *  DESCRIPTION:
 *	Sending stream chunks from stream buffer to terminals
 *      (Processed in separate thread)
 *
 *  INPUT:
 *	arg[in] - pointer to socket descriptor of client
 *
 *  OUTPUT:
 *	NONE
 *
 *  RETURN VALUE:
 *      NONE
 *
 *--
 */
void	*send_stream	(void *arg)
{
int status = 0, i, bcnt = 0, continuity_counter = 0;
struct	timespec stime = {0, 0}, etime = {0, 0}, delta = {IOTMO, 0};
struct _stm_buf	*sbuf = NULL;
pthread_mutex_t __mtx = PTHREAD_MUTEX_INITIALIZER;
char	null_mpeg2ts[MPEG2TS$K_PKTSZ];

	$LOG(STS$K_SUCCESS, "[#%d] CID=%d : Start sending video data on net ...", clnt_sd, cid);

	if ( !$ASCLEN(&req_mcast) )
		{
		/* Send HTTP's header of answer to client	*/
		i = sizeof(ans)-1;
		if ( !(1 & __sendw(clnt_sd, ans, i)) )
			return	exit_flag = $LOG(STS$K_ERROR, "[#%d] CID=%d : send(%d octets), errno = %d",
				clnt_sd, cid, i, errno);
		}

	/*
	 * Start sending video stream
	 */
	memset (null_mpeg2ts, 0xff, MPEG2TS$K_PKTSZ);

	while ( !exit_flag )
		{
		/*
		 * Wait and get chunk/portion of data from stream buffer
		 */
		while ( !exit_flag && !(1 & ($REMQHEAD(&busy_bufs, &sbuf, &i))) )
			{
			/* Construct header of the MPEG2TS Null frame		*/
			null_mpeg2ts[0]	= MPEG2TS$K_SYNCBYTE;
			null_mpeg2ts[1]	= 0x1F;
			null_mpeg2ts[2]	= 0xFF;
			null_mpeg2ts[3]	= continuity_counter = (0x0F & (continuity_counter++));

			if ( !$ASCLEN(&req_mcast) )
				if ( !(1 & (__sendw(clnt_sd, null_mpeg2ts, MPEG2TS$K_PKTSZ))) )
					{
					exit_flag = $LOG(STS$K_ERROR, "[#%d] CID=%d : Sending  MPEG2TS Null frame, count #%d", clnt_sd, cid, continuity_counter);
					break;
					}


			$IFTRACE(trace, __TFAC__ "[#%d] CID=%d : Sent MPEG2TS Null frame, count #%d", clnt_sd, cid, continuity_counter);

			/*
			 * Start waiting for <buf_delay> time interval.
			 */
			$IFTRACE(trace, "[#%d] CID=%d : Out pool is empty, hibernating ...", clnt_sd, cid);

			if ( status = clock_gettime(CLOCK_MONOTONIC, &stime) )
				$LOG(STS$K_ERROR, "[#%d] CID=%d : clock_gettime() -> %d, errno = %d", clnt_sd, cid, status, errno);

			__starlet$add_time(&stime, &delta, &etime);

			pthread_mutex_lock(&__mtx);
			status = pthread_cond_timedwait(&start_sending_sign, &__mtx, &etime);
			pthread_mutex_unlock(&__mtx);

			if ( status && (status != ETIMEDOUT) )
				{
				exit_flag = $LOG(STS$K_ERROR, "[#%d] CID=%d : pthread_cond_timedwait() -> %d, errno = %d", clnt_sd, cid, status, errno);
				break;
				}

			$IFTRACE(trace, "[#%d] CID=%d : Woke-uped ...", clnt_sd, cid);
			}

		if ( exit_flag )
			break;

		/* Send portion to Video-Terminal	*/

		continuity_counter	= 0;

		if ( $ASCLEN(&req_mcast) )
			status = __sendw_mcast (clnt_sd, sbuf->buf, sbuf->len, &sbuf->titnvl);
		else status = __sendw(clnt_sd, sbuf->buf, sbuf->len);

		if ( !(1 & status) )
			{
			exit_flag = $LOG(STS$K_ERROR, "[#%d] CID=%d : send(%d octets), errno = %d", clnt_sd, cid, sbuf->len, errno);
			break;
			}

		bcnt += status;

		/* Return buffer to free buffers pool	*/
		if ( !(1 & (status = $INSQTAIL(&free_bufs, sbuf, &i))) )
			{
			exit_flag = $LOG(STS$K_ERROR, "[#%d] CID=%d : Insert to busy buffers pool error -> %d", clnt_sd, cid, status);
			break;
			}

		/*
		 * Number of free buffers 50% / 75% / 90% / 100% - send signal
		 */
		if ( (i == (IOBUFCNT/2-1)) || (i == (IOBUFCNT-IOBUFCNT/4-1)) || (i == (IOBUFCNT-IOBUFCNT/10-1)) || (i == (IOBUFCNT-1)) )
			{
			if ( (status = pthread_cond_signal(&start_reading_sign)) )
				exit_flag = $LOG(STS$K_FATAL, "[#%d] CID=%d : pthread_cond_signal() -> %d", clnt_sd, cid, status);
			}
		}

	if ( (status = pthread_cond_signal(&start_reading_sign)) )
		$LOG(STS$K_FATAL, "[#%d] CID=%d : pthread_cond_signal() -> %d", clnt_sd, cid, status);

	return exit_flag = $LOG(STS$K_INFO, "[#%d] CID=%d : Streaming thread has been stopped, %d octets sent, exit_flag = %d", clnt_sd, cid, bcnt, exit_flag);
}


void	sig_handler (int signo)
{
int	status;

	if ( signo == SIGUSR1 )
		{
		$LOG(STS$K_INFO, "Set /TRACE=%s", (trace != trace) ? "ON" : "OFF");
		return;
		}
	else if ( (signo == SIGTERM) || (signo == SIGINT) || (signo == SIGSEGV) )
		exit_flag = $LOG(STS$K_INFO, "Get the %d/%x (%s) signal, set exit_flag!", signo, signo, strsignal(signo));
	else	$LOG(STS$K_INFO, "Get the %d/%x (%s) signal", signo, signo, strsignal(signo));

	if ( sema_hnd && (status = sem_close(sema_hnd)) )
		$LOG(STS$K_ERROR, "Close %s -> %d, errno = %d", sema_name, status, errno);

	//__starlet$traceback();

	_exit(signo);
}

int	mcast_file	(char *srcfile)
{
int	status, len;
FILE	*finp;
char	buf[MCAST_SENDSZ];

	status = __init_mcast(&clnt_sd);

	finp = fopen(srcfile, "rb");
	while ( !feof(finp))
		{
		struct timespec delta = {0, 200*1000000000L};


		len = fread(buf, 1, sizeof(buf), finp);
		status = __sendw_mcast (clnt_sd, buf, len, &delta);
		}

	fclose(finp);

}

/*
 * Main function: start scanning and streaming threads
 */
int	main (int argc, char *argv[])
{
int status, i;
pthread_t scan_tid, strm_tid;
pthread_condattr_t condattr;

	$LOG(STS$K_INFO, "Rev: " __REVISION__ "/"  __ARCH__NAME__   ", Starting ... (built  at "__DATE__ " " __TIME__ " with CC " __VERSION__ ")");

	/*
	 * Process command line arguments
	 */
	__starlet$getparams(argc, argv, optstbl);

	/*
	 * Log file name generation
	*/
	if ( $ASCLEN(&logfile) )
		{
		char	buf[1024];

		sprintf(buf, $ASCPTR(&logfile), __MODULE__, getpid ());

		__starlet$setlogfile(buf);

		$LOG(STS$K_INFO, "Rev: " __REVISION__ "/"  __ARCH__NAME__   ", Starting ... (built  at "__DATE__ " " __TIME__ " with CC " __VERSION__ ")");
		}
	else	{
		setbuf(stdout, NULL);
		setbuf(stderr, NULL);
		}

	delay	= $RANGE(delay, 2, 17);
	duration= duration ? $RANGE(duration, 7, 67) : 57;

	__starlet$showparams(optstbl);

	/*
	 * Establishning a signals handler
	 */
	signal(SIGPIPE, SIG_IGN);	/* We don't want to crash the server due fucking unix shit */

	if ( (signal(SIGTERM, sig_handler)) == SIG_ERR )
		$LOG(STS$K_ERROR, "Error establishing signal's handler, error = %d", errno);
	if ( (signal(SIGINT, sig_handler)) == SIG_ERR )
		$LOG(STS$K_ERROR, "Error establishing signal's handler, error = %d", errno);
	if ( (signal(SIGSEGV, sig_handler)) == SIG_ERR )
		$LOG(STS$K_ERROR, "Error establishing signal's handler, error = %d", errno);
	if ( (signal(SIGUSR1, sig_handler)) == SIG_ERR )
		$LOG(STS$K_ERROR, "Error establishing signal's handler, error = %d", errno);

	/**
	*/
	sprintf(sema_name, "/StarLet-TV-CID=%d", cid);

	$IFTRACE(trace, __TFAC__ "[#%d] CID=%d : Create sema = '%s', mode = %x/%o",  clnt_sd, cid, sema_name, semprot, semprot);

	if ( !(sema_hnd = sem_open(sema_name, O_CREAT, semprot, cid)) )
		return	$LOG(STS$K_ERROR, "Create %s, errno = %d", sema_name, errno);

	$LOG(STS$K_INFO, "[#%d] CID=%d : Started, sema = %s/%08x", clnt_sd, cid, sema_name, sema_hnd);

	if ( !$ASCLEN(&req_mcast) )
		{
		/*
		 * Allocate a big buffer for sendind data and small buffer for received
		 */
		int	val;
		socklen_t len = sizeof (val);

		status = 8192;
		if ( 0 > setsockopt(clnt_sd, SOL_SOCKET, SO_RCVBUF, &status, sizeof(status)) )
			$LOG(STS$K_ERROR, "[#%d] CID=%d : setsockopt(SO_RCVBUF, %d octets), errno = %d", clnt_sd, cid, status, errno);
		else	$IFTRACE(trace, __TFAC__ "[#%d] CID=%d : RCVBUF %d octets", clnt_sd, cid, status);

		if ( 0 > getsockopt (clnt_sd, SOL_SOCKET, SO_SNDBUF, &val, &len) )
			$LOG(STS$K_ERROR, "[#%d] CID=%d : getsockopt (SO_SNDBUF), errno = %d", clnt_sd, cid, errno);

		$IFTRACE(trace, __TFAC__ "[#%d] CID=%d : SNDBUF %d octets",  clnt_sd, cid, val);

		status = 32 * IOREADSZ;
		if ( val < status )
			{
			if ( 0 > setsockopt(clnt_sd, SOL_SOCKET, SO_SNDBUF, &status, sizeof(status)) )
				$LOG(STS$K_ERROR, "[#%d] CID=%d : setsockopt(SO_SNDBUF, %d octets), errno = %d", clnt_sd, cid, status, errno);
			else	$IFTRACE(trace, __TFAC__ "[#%d] CID=%d : SNDBUF %d -> %d octets", clnt_sd, cid, val, status);
			}
		}


	/* ... */
	if ( hls )
		{
		if ( !chunk )
			/* Send M3U8	*/
			status = send_playlist(clnt_sd);
			/* Send chunk	*/
		else	status = send_hls($ASCPTR(&vcache));
		}
	else	{
		if ( clock_getres (CLOCK_REALTIME, &__clock_resolution) || (__clock_resolution.tv_sec != 0) )
			{
			__clock_resolution.tv_sec = 0;
			__clock_resolution.tv_nsec = 30 * 1000;
			}
		else	__clock_resolution.tv_nsec = (__clock_resolution.tv_nsec + 500) / 1000;

		$IFTRACE( trace, "[#%d] CID=%d : clock resolution = {%d, %d}", clnt_sd, cid, __clock_resolution.tv_sec, __clock_resolution.tv_nsec);


		if ( $ASCLEN(&req_mcast) )
			{
			//close(clnt_sd);
			status = __init_mcast(&clnt_sd);
			}

		/*
		 * Free buffers pool pre initialization
		 */
		bufcnt = $MAX(bufcnt, 2);
		if ( !( _stm_buf_area = calloc(sizeof(struct _stm_buf), bufcnt)) )
			return	$LOG(STS$K_FATAL, "Allocating I/O buffer area (%d octets), %d buffers (%d octets)",
				sizeof(struct _stm_buf) * bufcnt, bufcnt, IOREADSZ);

		for (i = 0; i < bufcnt; i++)
			$INSQTAIL(&free_bufs, &_stm_buf_area[i], &status);

		$LOG(STS$K_SUCCESS, "Initialized I/O buffer area (%d octets), %d buffers (%d octets)",
			sizeof(struct _stm_buf) * bufcnt, bufcnt, IOREADSZ);

		/*
		 * Set condition attributes
		 */
		if ( status = pthread_condattr_init (&condattr) )
			return $LOG(STS$K_FATAL, "pthread_condattr_init() -> %d", status);

		if ( status = pthread_condattr_setclock(&condattr, CLOCK_MONOTONIC) )
			return $LOG(STS$K_FATAL, "pthread_condattr_setclock() -> %d", status);

		if ( status = pthread_cond_init(&start_reading_sign, &condattr) )
			return $LOG(STS$K_FATAL, "pthread_cond_init() -> %d", status);

		if ( status = pthread_cond_init(&start_sending_sign, &condattr) )
			return $LOG(STS$K_FATAL, "pthread_cond_init() -> %d", status);

		/*
		 * Start dir scanning thread
		 */
		if ( status = pthread_create(&scan_tid, NULL, read_stream, NULL) )
			{
			close(clnt_sd);
			return $LOG(STS$K_FATAL, "[#%d] CID=%d : Creation scanning thread was failed -> %d, errno = %d", clnt_sd, cid, status, errno);
			}

		/*
		 * Start streaming thread
		 */
		if ( status = pthread_create(&strm_tid, NULL, send_stream, NULL) )
			{
			close(clnt_sd);
			return $LOG(STS$K_FATAL, "[#%d] CID=%d : Creation streaming thread was failed -> %d, errno = %d", clnt_sd, cid, status, errno);
			}
		}


	/* non-HLS mode: looping ... waiting for something ... */
	if ( !hls )
		{
		while (!exit_flag && ((idle_loops++)  < (2 * duration)) )
			{
			for (i = 3; i = sleep(i); );

			/* Rewind logfile ... */
			__starlet$rewindlogfile(logsize);
			}

		/* We must set exit_flag to stop threads by normal procedure */
		if ( !exit_flag )
			exit_flag = $LOG(STS$K_WARN, "[#%d] CID=%d : Stop main loop at %d idle loop, fire up exit_flag.", clnt_sd, cid, idle_loops);


		pthread_join(strm_tid, NULL);
		pthread_join(scan_tid, NULL);
		}

	close(clnt_sd);

	if ( status = sem_close(sema_hnd) )
		$LOG(STS$K_ERROR, "[#%d] CID=%d : Close %s -> %d, errno = %d", clnt_sd, cid, sema_name, status, errno);

	return	$LOG(STS$K_INFO, "[#%d] CID=%d : Stopped, idle_loops (2*duration) = %d, exit_flag = %d", clnt_sd, cid, idle_loops, exit_flag);
}
