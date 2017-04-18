#define	__MODULE__	"STM-AGENT"
#define	__REVISION__	"X.54"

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
 *				xmit_stream(): changed IN_MODIFY to IN_CLOSE, replaced incorrect cloe() with fclose();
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

/*
 * Defines and includes for enable extend trace and logging
 */
//#define		__TRACE__		/* Enable $TRACE facility macro				*/
//#define		_DEBUG			/* Turn ON additional debuging output of the $LOG	*/

#define		__FAC__	"AGENT"		/* Enable empty FAC prefix				*/
#define		__TFAC__ __FAC__ ": "	/* Special prefix for $TRACE		*/
#include	"StarLet.h"		/* Trace and logging utils				*/

/* MPEGDEFS.H	*/
#define MPEG2TS$K_SYNCBYTE	0x47
#define MPEG2TS$K_PKTSZ		188


/* Global configuration parameters  */
ASC	vcache = {$ASCINI("/tmp/vcache")}, /* A directory to keep accumulated files	*/
	cfgfile = {0},		/* A name of the config file				*/
	logfile = {$ASCINI("")};/* Log file name					*/

int		trace = 0,			/* Produce extensible diagnostic output		*/
		clnt_sd = -1,			/* Descriptor of I/O network channel		*/
		cid = 0,			/* A channel id, used internally		*/
		delay = 7,			/* Delay in seconds before start streaming	*/
		hls = 0,			/* A flag that VT is the HTML5 Video player	*/
		duration = 55,			/* A duration of the videofragment (chunk)	*/
		logsize = 0;

int		chunklen = 0;			/* In case of HTML5 flas is set 'chunklen' will	*/
						/* keep a file size to be sent to VT		*/

OPTS optstbl [] =
{
	{$ASCINI("config"),	&cfgfile,sizeof(cfgfile.sts),	OPTS$K_CONF},
	{$ASCINI("cid"),	&cid,	0,			OPTS$K_INT},
	{$ASCINI("dir"),	&vcache, sizeof(vcache.sts),	OPTS$K_STR},
	{$ASCINI("trace"),	&trace,	0,			OPTS$K_OPT},
	{$ASCINI("chan"),	&clnt_sd,	0,		OPTS$K_INT},
	{$ASCINI("delay"),	&delay,	0,			OPTS$K_INT},
	{$ASCINI("hls"),	&hls,	0,			OPTS$K_OPT},
	{$ASCINI("duration"),	&duration,	0,		OPTS$K_INT},

	{$ASCINI("logfile"),	&logfile, sizeof(logfile.sts),	OPTS$K_STR},
	{$ASCINI("logsize"),	&logsize,	0,		OPTS$K_INT},

	OPTS_NULL
};
const int optslen = $ARRSZ(optstbl);

const char _usage [] =
{
	"STM-Agent	<options list>\n"
	"  options:	-dir		- where were store temp files\n"
//	"		-cid		- for internal use\n"
	"		-trace		- additional tracing\n"
	"		-delay		- start streaming delay in seconds\n"
	"example:	-dir=/tmp -trace=1\n"
};

/*
**	From and send an answer with a plyalist in the .M3U8 format
**
*/
const char	hdr_fmt  [] = {"HTTP/1.1 200 OK" CRLF "Version: HTTP/1.1" CRLF
	"Content-Type: application/vnd.apple.mpegurl" CRLF
	"Access-Control-Allow-Origin: *" CRLF
	"Connection: keep-alive" CRLF
	"Content-Length: %d" CRLF
	"Cache-Control: no-cache, max-age=0" CRLF
	"Expires: Mon, 17 Nov 1958 00:00:01" CRLF
	"Server: StarLet-TV PA/Snake Oil/" __REVISION__ "/Build at " __DATE__ " " __TIME__ CRLF
	CRLF},

	plist_fmt [] = {
	"#EXTM3U" CRLF
	"#EXT-X-VERSION:3" CRLF
	"#EXT-X-MEDIA-SEQUENCE:%d" CRLF	/*	"#EXT-X-DISCONTINUITY-SEQUENCE" CRLF	*/
	"#EXT-X-TARGETDURATION:%d" CRLF
	"#EXTINF:%d.0," CRLF
	"/hls?cid=%d" CRLF},		/* "http://127.0.0.1:6689/stream?cid=%d" CRLF	*/

	ans[] = {	"HTTP/1.1 200 OK" CRLF
				"Version: HTTP/1.1" CRLF
				"Content-Type: video/mp2t" CRLF
				"Connection: keep-alive" CRLF
				"Accept-Ranges: bytes" CRLF
				"Cache-Control: no-cache, max-age=0" CRLF
				"Expires: Mon, 17 Nov 1958 00:00:01" CRLF
				"Server: StarLet-TV PA/Snake Oil/" __REVISION__ "/Build at " __DATE__ " " __TIME__
				CRLF CRLF },

	ans_hls[] = {	"HTTP/1.1 200 OK" CRLF
				"Version: HTTP/1.1" CRLF
				"Access-Control-Allow-Origin: *" CRLF
				"Content-Type: video/mp2t" CRLF
				"Connection: keep-alive" CRLF
				"Content-Length: %d" CRLF
				"Accept-Ranges: bytes" CRLF
				"Cache-Control: no-cache, max-age=0" CRLF
				"Expires: Mon, 17 Nov 1958 00:00:01" CRLF
				"Server: StarLet-TV PA/Snake Oil/" __REVISION__ "/Build at " __DATE__ " " __TIME__
				CRLF CRLF};



pid_t	pid;				/* pid of process				*/
int	exit_flag, 			/* Global 'stop working' flag			*/
	idle_flag;			/* A global idle flag				*/

#define	IOBUFSZ		0xFFFF		/* An I/O buffers size				*/
					/* An I/O size alignet to MPEG TS packet size	*/
#define	IOREADSZ	((IOBUFSZ/MPEG2TS$K_PKTSZ) * MPEG2TS$K_PKTSZ)
#define	IOBUFCNT	(512+1024)	/* A total number of buffers			*/
#define	RETRYCOUNT	13		/* Initial retry count				*/
#define	IOTMO		(1 + (55/RETRYCOUNT))/* I/O timeout in seconds			*/
#define	MAXDEVIATION	120		/* A maximum deviation of the sequence number	*/


const mode_t semprot = S_IRWXU | S_IRWXG ;


struct _stm_buf				/* One item of Stream buffer			*/
{
	ENTRY	links;			/* Left, right links, used by queue macros	*/
	int	len;			/* Actual length of data in the buffer		*/
	char buf[IOBUFSZ];		/* Buffer itself				*/
} _stm_buf_area[IOBUFCNT];		/* We declare a static buffers area		*/

QUEUE	free_bufs = QUEUE_INITIALIZER,
	busy_bufs = QUEUE_INITIALIZER;

/* Primitives used to performs signaling	*/
pthread_cond_t	start_reading_sign,
		start_sending_sign;


char	sema_name [NAME_MAX];
sem_t	*sema_hnd;


/*
 * Output usage syntax
 */
int usage ()
{
	puts(_usage);
	return STS$K_WARN;
}

/*
**  Description:
**	Read from network socket HTTP URL-encoded formed request with timeout
**
**  Input:
**	sd	- socket descriptor
**	buf	- a buffer to accept received request
**	bufsz	- a size of the buffer
**
**  Output:
**	retlen	- a length of the HTTP request w/o termination CRLFCRLF sequence
**
**  Returns:
**	Condition code: SS$_NORMAL - on success
**
*/
int	read_request	(
			int	sd,
			char *	buf,
			int	bufsz,
			int *	retlen
			)
{
int	status, len, tmo = 5;
char	*cp;
struct pollfd pfd = {sd, POLLIN, 0};

	$IFTRACE(trace, __TFAC__ "[#%d] Start waiting HTTP URL-Encoded request (timeout = %d seconds) ...", sd, tmo);

	for ( *retlen = len = 0, cp = buf;  len < bufsz; )
		{
		/*
		 * Wait for data or disconection ...
		*/
		if( 0 >  (status = poll(&pfd, 1, tmo * 1000)) )
			return	$LOG(STS$K_FATAL, "[#%d] poll() -> %d, errno = %d", sd, status, errno);

		if ( !(pfd.revents & POLLIN) )
			continue;

		if ( 0 < (status = recv(sd, cp, bufsz - len, 0)) )
			{
			cp	+= status;
			len	+= status;

			/* <CR><LF><CR><LF> ? */
			if ( (len >= sizeof(CRLFCRLF))
				&& (status = ((*((int *) (cp - sizeof(CRLFCRLF)))) == CRLFCRLF)) )
				{
				*retlen = (len - sizeof(CRLFCRLF));
				buf[*retlen] = '\0';

				$IFTRACE(trace, __TFAC__ "Received from client buf[0:%u]\n%.*s", len, len, buf);

				return	STS$K_SUCCESS;
				}

			continue;
			}

		$IFTRACE(trace, __TFAC__ "recv() -> %d, errno = %d", status, errno);

		if ( status <= 0 )
			break;
		}

	return	$LOG(STS$K_ERROR, "[#%d] Did not get HTTP URL-encoded request in %d seconds (got %d octets)", sd, tmo, len);
}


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

	/* Compute an end of I/O operation time	*/
	etime = tmo + time(&now);

	/* Main loop ... */
	for ( len = bufsz, cp = buf; !exit_flag && len; )
		{
		/*
		 * Wait ready socket or error
		*/
		if( 0 >  (status = poll(&pfd, 1, tmo * 1000)) )
			return	$LOG(STS$K_FATAL, "[#%d] CID=%d : poll() -> %d, errno = %d", sd, cid, status, errno);

		/* Do we reach an end of I/O time ?	*/
		if ( etime < time(&now) )
			break;

		/* Unexpected events ?!			*/
		if ( pfd.revents & (~POLLOUT) )
			return	$LOG(STS$K_FATAL, "[#%d] CID=%d : poll() -> %d, .revents = %08x(%08x), errno = %d",
					sd, cid, status, pfd.revents, pfd.events, errno);

		/* No needed event at all ?!		*/
		if ( !(pfd.revents & POLLOUT) )
			{
			$IFTRACE(trace, __TFAC__ "[#%d] CID=%d : poll() -> %d, .revents = %08x(%08x), errno = %d",
						sd, cid, status, pfd.revents, pfd.events, errno);
			continue;
			}

		if ( len == (status = send(sd, cp, len, 0)) )
			return	STS$K_SUCCESS;
		else if ( !status )
			continue;

		if ( status < 0 )
			break;

		cp	+= status;
		len	-= status;
		}


	return	$LOG(STS$K_SUCCESS, "[#%d] CID=%d : Sending %d (rest %d) octets (tmo=%d), status = %d, errno = %d",
			sd, cid, bufsz, len, etime - now, status, errno);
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
int	status, hlen, blen;
char	hdr[1024], body[1024];
static time_t	seq = 0;

	if ( !seq )
		seq = time(&seq);

	blen = sprintf(body, plist_fmt,  seq++, duration + 2, duration + 1, cid );
	hlen = sprintf(hdr, hdr_fmt, blen);

	if ( !( 1 & (__sendw(clnt_sd, hdr, hlen))) )
		status = $LOG(STS$K_ERROR, "[#%d] CID=%d : send (%d octets), errno = %d", clnt_sd, cid, hlen, errno);

	if ( !( 1 & (__sendw(clnt_sd, body, blen))) )
		status = $LOG(STS$K_ERROR, "[#%d] CID=%d : send (%d octets), errno = %d", clnt_sd, cid, blen, errno);
	else	{
		status = SS$_NORMAL;
		$IFTRACE(trace, __TFAC__ "[#%d] CID=%d : Sent answer[0:%d] = \n%.*s%.*s", clnt_sd, cid, hlen, hlen, hdr, blen, body);
		}

	return	status;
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
int read_stream_file(FILE *inpf, char *fname)
{
int status = STS$K_SUCCESS, i, *iptr, misscnt = 0, bcnt;
struct	timespec stime = {0, 0}, etime = {0, 0}, delta = {IOTMO, 0};
struct _stm_buf	*sbuf = NULL;
pthread_mutex_t __mtx = PTHREAD_MUTEX_INITIALIZER;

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
			status = SS$_NORMAL;
			break;
			}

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

	return	$LOG(STS$K_SUCCESS, "[#%d] CID=%d : Loaded from '%s' %d octets, exit_flag = %d", clnt_sd, cid, fname, bcnt, exit_flag);
}



/*
 *++
 *
 * DESCRIPTION: Tranmsit a file to remonet client over TCP-connection. Thsi routine is supposed to be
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
int xmit_stream_file(FILE *inpf, char *fname)
{
int status = STS$K_SUCCESS, len, *iptr, i, misscnt = 0, bcnt = 0;
char	buf[IOREADSZ];


	/* Expect STREAM request	*/
	if ( !(1 & (status = read_request(clnt_sd, buf, sizeof(buf), &len))) )
		return	status;

	/* Send HTTP's header of answer to client */
	len = sprintf(buf, ans_hls, chunklen = ftell(inpf));
	$IFTRACE(trace, __TFAC__  "[#%d] CID=%d : ---------\n%.*s", clnt_sd, cid, len, buf);

	if ( !(1 & __sendw(clnt_sd, buf, len)) )
		return	exit_flag = $LOG(STS$K_ERROR, "[#%d] CID=%d : Error send header, send(%d octets), errno = %d",
				clnt_sd, cid, len, errno);

	/* Main reading - send loop .... */
	while (!exit_flag && !feof(inpf) )
		{
		if ( (len = fread(buf, 1, IOREADSZ, inpf)) < 0 )
			return $LOG(STS$K_ERROR, "[#%d] CID=%d : fread() error -> %d", clnt_sd, cid, errno);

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

	$LOG(status , "[#%d] CID=%d : Loaded from '%s' %d from %d octets", clnt_sd, cid, fname, bcnt, chunklen);

	if ( 1 & status )
		{
		/* Expect HLS request	*/
		if ( !(1 & (status = read_request(clnt_sd, buf, sizeof(buf), &status))) )
			return	status;

		if ( !(1 & (status = send_playlist(clnt_sd))) )
			return	status;
		}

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
int	xmit_stream(void *arg)
{
DIR     *dir;
struct  dirent *dent;
char    fname[NAME_MAX], fname2[NAME_MAX] = {0}, FileMask[NAME_MAX];
FILE    *inpf;
struct stat	sb, __sb2 = {0};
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

	if ( (wd = inotify_add_watch(fd, $ASCPTR(&vcache), /*IN_CREATE | IN_MOVED_TO |*/ IN_MODIFY)) == -1 )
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
		if ( sb.st_mtime < __sb2.st_mtime )
			continue;

		/*
		 * Store status block of the current file
		 */
		__sb2 = sb;
		strcpy(fname2, fname);
		}

	closedir(dir);

	/*
	 * Open next file in directory
	 */
	if ( fname2[0] && (inpf = fopen(fname2, "rb")) )
		{
		if ( 2 == sscanf(fname, "%d---%d.dat", &fseq, &fseq) )
			$LOG(STS$K_INFO, "[#%d] CID=%d : '%s', Seq. No = %d", clnt_sd, cid, fname, fseq);

		$LOG(STS$K_INFO, "[#%d] CID=%d : Loading '%s' ..., idle_flag = %d", clnt_sd, cid, fname, idle_flag);
		idle_flag = 0;

		if ( !(1 & xmit_stream_file(inpf, fname)) )
			$LOG(STS$K_ERROR, "[#%d] CID=%d : Error while reading from file '%s', errno = %d", clnt_sd, cid, fname, errno);

		fclose(inpf);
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
							cid, status, fseq - MAXDEVIATION, fseq + MAXDEVIATION, fseq, status);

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
			$LOG(STS$K_INFO, "[#%d] CID=%d : Loading '%s', idle_flag = %d", clnt_sd, cid,  fname, idle_flag);
			idle_flag = 0;

			if ( !(1 & xmit_stream_file(inpf, fname)) )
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
struct stat	sb, sb_old = {0};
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
		if ( 2 == sscanf(fname_old, "%d---%d", &fseq, &fseq) )
			$LOG(STS$K_INFO, "[#%d] CID=%d : '%s', Seq. No = %d", clnt_sd, cid, fname_old, fseq);

		$LOG(STS$K_INFO, "[#%d] CID=%d : Loading '%s' ..., idle_flag = %d", clnt_sd, cid, fname_old, idle_flag);
		idle_flag = 0;

		if ( !(1 & read_stream_file(inpf, fname_old)) )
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

			/*
			 *  Reading file to stream buffer
			 */
			$LOG(STS$K_INFO, "[#%d] CID=%d : Loading '%s', idle_flag = %d", clnt_sd, cid,  fname, idle_flag);
			idle_flag = 0;

			if ( !(1 & read_stream_file(inpf, fname)) )
				$LOG(STS$K_ERROR, "[#%d] CID=%d : Reading from file '%s', errno = %d", clnt_sd, cid, fname, errno);

			fclose(inpf);
			$LOG(STS$K_INFO, "[#%d] CID=%d : Transferring '%s' finished.", clnt_sd, cid, fname);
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
int status = 0, i, bcnt = 0;
struct	timespec stime = {0, 0}, etime = {0, 0}, delta = {IOTMO, 0};
struct _stm_buf	*sbuf = NULL;
pthread_mutex_t __mtx = PTHREAD_MUTEX_INITIALIZER;

	$LOG(STS$K_SUCCESS, "[#%d] CID=%d : Start sending video data on net ...", clnt_sd, cid);

	/* Send HTTP's header of answer to client	*/
	i = sizeof(ans)-1;
	if ( !(1 & __sendw(clnt_sd, ans, i)) )
		return	exit_flag = $LOG(STS$K_ERROR, "[#%d] CID=%d : send(%d octets), errno = %d",
			clnt_sd, cid, i, errno);

	/*
	 * Start sending video stream
	 */
	while ( !exit_flag )
		{
		/*
		 * Wait and get chunk/portion of data from stream buffer
		 */
		while ( !exit_flag && !(1 & ($REMQHEAD(&busy_bufs, &sbuf, &i))) )
			{
			/*
			 * Start waiting for <buf_delay> time interval.
			 */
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
			}

		if ( exit_flag )
			break;

		/* Send portion to Video-Terminal	*/
		if ( !(1 & __sendw(clnt_sd, sbuf->buf, sbuf->len)) )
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

	return exit_flag = $LOG(STS$K_INFO, "[#%d] CID=%d : Streaming thread has been stopped, %d octets sent", clnt_sd, cid, bcnt);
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
	else	$LOG(STS$K_INFO, "Get the %d/%x (%s) signal, set exit_flag!", signo, signo, strsignal(signo));

	if ( status = sem_close(sema_hnd) )
		$LOG(STS$K_ERROR, "Close %s -> %d, errno = %d", sema_name, status, errno);

	exit(signo);
}


/*
 * Main function: start scanning and streaming threads
 */
int main (int argc, char *argv[])
{
int status, i;
pthread_t scan_tid, strm_tid;
pthread_condattr_t condattr;

	$LOG(STS$K_INFO, "Rev: " __REVISION__ ", Starting ... (built  at "__DATE__ " " __TIME__ " with CC " __VERSION__ ")");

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
		}

	__starlet$showparams(optstbl);

	delay	= $RANGE(delay, 2, 17);

	/*
	 * Establishning a signals handler
	 */
	signal(SIGPIPE, SIG_IGN);	/* We don't want to crash the server due fucking unix shit */

	if ( (signal(SIGTERM, sig_handler)) == SIG_ERR )
		$LOG(STS$K_ERROR, "Error establishing singal's handler, error = %d", errno);
	if ( (signal(SIGINT, sig_handler)) == SIG_ERR )
		$LOG(STS$K_ERROR, "Error establishing singal's handler, error = %d", errno);
	if ( (signal(SIGSEGV, sig_handler)) == SIG_ERR )
		$LOG(STS$K_ERROR, "Error establishing singal's handler, error = %d", errno);
	if ( (signal(SIGUSR1, sig_handler)) == SIG_ERR )
		$LOG(STS$K_ERROR, "Error establishing singal's handler, error = %d", errno);

	/**
	*/
	sprintf(sema_name, "/StarLet-TV-CID=%d", cid);

	if ( !(sema_hnd = sem_open(sema_name, O_CREAT, semprot, cid)) )
		return	$LOG(STS$K_ERROR, "Create %s, errno = %d", sema_name, errno);

	$LOG(STS$K_INFO, "[#%d] CID=%d : Started, sema = %s/%08x", clnt_sd, cid, sema_name, sema_hnd);

	/*
	 * Allocate a big buffer for sendind data and small buffer for received
	 */
	{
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
		if ( 0 > setsockopt(clnt_sd, SOL_SOCKET, SO_RCVBUF, &status, sizeof(status)) )
			$LOG(STS$K_ERROR, "[#%d] CID=%d : setsockopt(SO_RCVBUF, %d octets), errno = %d", clnt_sd, cid, status, errno);
		else	$IFTRACE(trace, __TFAC__ "[#%d] CID=%d : SNDBUF %d -> %d octets", clnt_sd, cid, val, status);
		}
	}


	/* ... */
	if ( hls )
		{
		status = send_playlist(clnt_sd);

		if ( status = pthread_create(&strm_tid, NULL, xmit_stream, NULL) )
			{
			close(clnt_sd);
			return $LOG(STS$K_FATAL, "[#%d] CID=%d : Creation streaming thread, errno = %d", clnt_sd, cid, errno);
			}
		}
	else	{
		/*
		 * Free buffers pool pre initialization
		 */
		for (i = 0; i < IOBUFCNT; i++)
			$INSQTAIL(&free_bufs, &_stm_buf_area[i], &status);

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


	/* Looping ... waiting for something ... */
	while ( !exit_flag && ((idle_flag++)  < 60) )
		{
		for (i = 3; i = sleep(i); );

		/* Rewind logfile ... */
		__starlet$rewindlogfile(logsize);
		}


	exit_flag = exit_flag ? exit_flag : SS$_NORMAL;

	pthread_join(strm_tid, NULL);

	if ( !hls )
		pthread_join(scan_tid, NULL);

	close(clnt_sd);

	if ( status = sem_close(sema_hnd) )
		$LOG(STS$K_ERROR, "Close %s -> %d, errno = %d", sema_name, status, errno);

	return	$LOG(exit_flag, "[#%d] CID=%d : Stopped, idle_flag = %d", clnt_sd, cid, idle_flag);
}
