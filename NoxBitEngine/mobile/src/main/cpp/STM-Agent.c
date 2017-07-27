#define	__MODULE__	"STM-AGENT"
#define	__REVISION__	"X.54"

/*
 *  ENVIRONMENT: Linux/Google Android
 *
 *  ABSTRACT: STM-Agent module: contains implementation of process,
 *		which send stream from directory to VT
 *
 *  AUTHOR: Artem R. Laishev
 *
 *  CREATION DATE: 31-AUG-2015
 *
 *  MODIFICATION HISTORY:
 *	 8-OCT-2015	RRL	Some cosmetic changes.
 *	19-NOV-2015	RRL	Socket decsriptor now is -chan=<socket descriptor>;
 *				some code cleanuping and reorganizing.
 *	21-NOV-2015	RRL	Stop process execution in case of 13 idle loops.
 *	25-NOV-2015	RRL	Corrected buffers counter computation in the "ready buffers count" trace messages;
 *				added -log=<logfile> option.
 *	27-SEP-2016	ARL	Back port from Windows.
 *	14-FEB-2017	RRL	Improving error diagnostic, fixed incorrect semaphore name.
 *	16-FEB-2017	RRL	Fixed format typoes "% ;", added signal handler to catching possible crashes.
 *	23-FEB-2017	RRL	Changed size of buffers to reorganize I/O.
 *	15-MAR-2017	ARL Linux and Android versions are merged
 *	15-JUN-2017 ARL Added sending NULL frame if busy pool is empty
 *	20-JUN-2017 ARL Removed flag IN_CREATE at inotify register
 *	21-JUN-2017 ARL Added checking status of sending NULL frame
 *	22-JUN-2017 ARL Fixed incorrect displaying of size NULL frame (sbuf->len changed to MPEG2TS$K_PKTSZ )
 *
 */
#include	<sys/socket.h>
#include	<sys/inotify.h>
#include	<unistd.h>
#include	<stdio.h>
#include	<errno.h>
#include	<string.h>
#include	<dirent.h>
#include	<pthread.h>
#include	<poll.h>
#include	<fcntl.h>
#include	<time.h>
#include	<sys/stat.h>
#include	<semaphore.h>
#include	<signal.h>


/* Defines and includes for enable extend trace and logging
 */
#define     __TRACE__							/* Enable $TRACE facility macro				*/
#define     __FAC__    "AGENT"          		/* Enable facility prefix					*/
#define     __TFAC__ __FAC__": "    			/* Special prefix for $TRACE				*/
#include	"StarLet.h"							/* Trace and logging utils					*/

/* MPEGDEFS.H
 */
#define MPEG2TS$K_SYNCBYTE	0x47
#define MPEG2TS$K_PKTSZ		188

/* Global configuration parameters
 */
static ASC 	vcache = {$ASCINI("/sdcard/vcache")};/* A dir to keep accumulated files				*/

static int 	trace = 0,                    		/* Produce extensible diagnostic output			*/
			clnt_sd = -1,                  		/* Descriptor of I/O network channel			*/
			cid = 0,                    		/* A channel id, used internally				*/
			delay = 5,							/* Delay in seconds before start streaming		*/
			hls = 0,							/* A flag that VT is the HTML5 Video player		*/
			duration = 55,						/* A duration of the videofragment (chunk)		*/
			chunklen = 0;						/* In case of HTML5 flas is set 'chunklen' will
												 * keep a file size to be sent to VT			*/

static OPTS optstbl[] =
{
		{$ASCINI("cid"), 		&cid, 		0, 					OPTS$K_INT},
		{$ASCINI("dir"), 		&vcache, 	sizeof(vcache.sts),	OPTS$K_STR},
		{$ASCINI("trace"), 		&trace, 	0, 					OPTS$K_OPT},
		{$ASCINI("chan"), 		&clnt_sd,	0, 					OPTS$K_INT},
		{$ASCINI("delay"), 		&delay, 	0, 					OPTS$K_INT},
		{$ASCINI("hls"),		&hls,		0,					OPTS$K_OPT},
		{$ASCINI("duration"),	&duration,	0,					OPTS$K_INT},
		OPTS_NULL
};

static const int optslen = sizeof(optstbl) / sizeof(optstbl[0]);

static const char _usage [] =
{
	"STM-Agent	<options list>\n"
	"  options:	-dir		- where were store temp files\n"
//	"			-cid		- for internal use\n"
	"			-trace		- additional tracing\n"
	"			-delay		- start streaming delay in seconds\n"
	"example:	-dir=/tmp -trace=1\n"
};

/* Header of answer which will be sent to client
 */
/*
**	From and send an answer with a plyalist in the .M3U8 format
**
*/
static const char
hdr_fmt  [] = {
		"HTTP/1.1 200 OK" CRLF
		"Version: HTTP/1.1" CRLF
		"Content-Type: application/vnd.apple.mpegurl" CRLF
		"Access-Control-Allow-Origin: *" CRLF
		"Connection: keep-alive" CRLF
		"Content-Length: %d" CRLF
		"Cache-Control: no-cache, max-age=0" CRLF
		"Expires: Mon, 17 Nov 1958 00:00:01" CRLF
		"Server: StarLet-TV/Peer-Agent/X.53/Build at " __DATE__ " " __TIME__ CRLF
		CRLF},

plist_fmt [] = {
		"#EXTM3U" CRLF
		"#EXT-X-VERSION:3" CRLF
		"#EXT-X-MEDIA-SEQUENCE:%d" CRLF	/*	"#EXT-X-DISCONTINUITY-SEQUENCE" CRLF	*/
		"#EXT-X-TARGETDURATION:%d" CRLF
		"#EXTINF:%d.0," CRLF
		"/hls?cid=%d" CRLF},		/* "http://127.0.0.1:6689/stream?cid=%d" CRLF	*/

ans[] = {
		"HTTP/1.1 200 OK" CRLF
		"Version: HTTP/1.1" CRLF
		"Content-Type: application/octet-stream" CRLF
		"Access-Control-Allow-Origin: *" CRLF
		"Connection: close" CRLF
		"Accept-Ranges: bytes" CRLF
		"Cache-Control: no-cache, max-age=0" CRLF
		"Expires: Mon, 17 Nov 1958 00:00:01" CRLF
		"Server: StarLet-TV/Peer-Agent/X.53/Build at " __DATE__ " " __TIME__
		CRLF CRLF},

ans_hls[] = {
		"HTTP/1.1 200 OK" CRLF
		"Version: HTTP/1.1" CRLF
		"Access-Control-Allow-Origin: *" CRLF
		"Content-Type: video/mp2t" CRLF
		"Connection: keep-alive" CRLF
		"Content-Length: %d" CRLF
		"Accept-Ranges: bytes" CRLF
		"Cache-Control: no-cache, max-age=0" CRLF
		"Expires: Mon, 17 Nov 1958 00:00:01" CRLF
		"Server: StarLet-TV/Peer-Agent/X.53/Build at " __DATE__ " " __TIME__
		CRLF CRLF};

static pid_t	pid;							/* pid of process								*/
static int 		exit_flag,                		/* Global 'stop working' flag					*/
				idle_flag;             	 		/* A global idle flag							*/

#define	IOBUFSZ			0xFFFF					/* An I/O buffers size							*/
/* An I/O size alignet to MPEG TS packet size	*/
#define	IOREADSZ		((IOBUFSZ/MPEG2TS$K_PKTSZ) * MPEG2TS$K_PKTSZ)
#define	IOBUFCNT		128						/* A total number of buffers					*/
#define	RETRYCOUNT		13						/* Initial retry count							*/
#define	IOTMO			1 //(55/RETRYCOUNT)		/* I/O timeout in seconds						*/
#define	MAXDEVIATION	120						/* A maximum deviation of the sequence number	*/

static struct _stm_buf                    		/* One item of Stream buffer					*/
{
	ENTRY links;								/* Left, right links, used by queue macros		*/
	int len;									/* Actual length of data in the buffer			*/
	char buf[IOBUFSZ];            				/* Buffer itself								*/
} _stm_buf_area[IOBUFCNT];						/* We declare a static buffers area				*/

static QUEUE	free_bufs = QUEUE_INITIALIZER,
				busy_bufs = QUEUE_INITIALIZER;

/* Primitives used to performs signaling
 */
static pthread_cond_t 	start_reading_sign = PTHREAD_COND_INITIALIZER,
						start_sending_sign = PTHREAD_COND_INITIALIZER;


/*
 *  Description:
 *		Wait for socket become ready to accept new data, send.
 *
 *  Input:
 *		sd		- socket descriptor
 *		buf		- a buffer with data
 *		bufsz	- a size of data in the buffer
 *
 *  Returns:
 *		Condition code: SS$_NORMAL - on success
 *
 */
static inline int __sendw(int sd, void *buf, int bufsz)
{
int	status, len, tmo = 27;
char *cp;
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
		/* Wait ready socket or error */
		if( 0 >  (status = poll(&pfd, 1, tmo * 1000)) )
            return	$LOG(STS$K_FATAL, "[#%d] CID=%d : poll() -> %d, errno = %d", sd, cid, status, errno);

		/* Do we reach an end of I/O time ?	*/
		if ( etime < time(&now) )
        {
            $LOG(STS$K_FATAL, "[#%d] CID=%d : I/O timeout reached", sd, cid);
            break;
        }

        /* Unexpected events ?!	*/
        if ( pfd.revents & (~POLLOUT) )
            return	$LOG(STS$K_FATAL, "[#%d] CID=%d : poll() -> %d, .revents = %08x(%08x), errno = %d",
                           sd, cid, status, pfd.revents, pfd.events, errno);

        /* No needed event at all ?! */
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

    return	$LOG(STS$K_SUCCESS, "[#%d] CID=%d : Sending %d (rest %d) octets (tmo=%d), status = %d, errno = %d, exit_flag = %d", sd, cid, bufsz, len, etime - now, status, errno, exit_flag);
}


/*
 *  Description:
 *		Form playlist in the M3U8 format, send to client.
 *
 *  Input:
 *		sd	- socket descriptor
 *
 *  Returns:
 *		Condition code: SS$_NORMAL - on success
 *
 */
int	send_playlist(int clnt_sd)
{
int	status, hlen, blen;
char hdr[1024], body[1024];
static time_t	seq = 0;

	if ( !seq )
		seq = time(&seq);

	blen = sprintf(body, plist_fmt,  seq++, duration + 2, duration + 1, cid );
	hlen = sprintf(hdr, hdr_fmt, blen);

	if ( !( 1 & (__sendw(clnt_sd, hdr, hlen))) )
		status = $LOG(STS$K_ERROR, "[#%d] CID=%d : send (%d octets), errno = %d", clnt_sd, cid, hlen, errno);

	if ( !( 1 & (__sendw(clnt_sd, body, blen))) )
		status = $LOG(STS$K_ERROR, "[#%d] CID=%d : send (%d octets), errno = %d", clnt_sd, cid, blen, errno);
	else	
	{
		status = SS$_NORMAL;
		$IFTRACE(trace, __TFAC__ "[#%d] CID=%d : Sent answer[0:%d] = \n%.*s%.*s", clnt_sd, cid, hlen, hlen, hdr, blen, body);
	}

	return	status;
}


/*
 *
 * Description: 
 *		Read a has been opened data file by portion IOBUFSZ, fill busy buffers pool by ready to 
 * 		send data.
 *
 *  Input:
 *      file[in] - handle of file, which will be read
 *		fname[in] - name of current processed file
 *
 *  Output:
 *		fill busy buffers pool by ready data to send
 *
 *  Returns:
 *      status code (See StarLet.h ->STS$K Codes)
 *
 */
int read_stream_file(FILE *file, char *fname)
{
int status, i, *iptr, misscnt = 0, bcnt;
struct timespec stime = {0, 0}, etime = {0, 0}, delta = {IOTMO, 0};
struct _stm_buf *sbuf = NULL;
pthread_mutex_t __mtx = PTHREAD_MUTEX_INITIALIZER;

	for ( bcnt = 0, sbuf = NULL; !exit_flag; )
	{
		if ( !sbuf )
		{
			/* Wait and get any free buffer */
			while ( !exit_flag && !(1 & (status = $REMQHEAD(&free_bufs, &sbuf, &i))) )
			{
				/* Start waiting for <buf_delay> time interval */
				if (status = clock_gettime(CLOCK_MONOTONIC, &stime))
					$LOG(STS$K_FATAL, "[#%d] CID=%d : clock_gettime() -> %d", clnt_sd, cid, status);

				__starlet$add_time(&stime, &delta, &etime);

				pthread_mutex_lock(&__mtx);
#ifdef HAVE_PTHREAD_COND_TIMEDWAIT_MONOTONIC
				status = pthread_cond_timedwait_monotonic_np(&start_reading_sign, &__mtx, &etime);
#else
				status = pthread_cond_timedwait(&start_reading_sign, &__mtx, &etime);
#endif
				pthread_mutex_unlock(&__mtx);

				if (status && (status != ETIMEDOUT))
					return exit_flag = $LOG(STS$K_FATAL, "[#%d] CID=%d : pthread_cond_timedwait() -> %d", clnt_sd,
											cid, status);
			}
		}

		if ( exit_flag )
			break;

		if ((sbuf->len = fread(sbuf->buf, 1, IOREADSZ, file)) < 0)
			return $LOG(STS$K_ERROR, "[#%d] CID=%d : fread() error -> %d", clnt_sd, cid, errno);
		else if (sbuf->len < IOREADSZ)
		{    /* EOF */
			if ((status = $INSQTAIL( sbuf->len ? &busy_bufs : &free_bufs, sbuf, &i)) != SS$_NORMAL)
				exit_flag = $LOG(STS$K_FATAL, "[#%d] CID=%d : Insert to %s buffers pool error -> %d", clnt_sd, cid, sbuf->len ? "busy" : "free", status);
			bcnt += sbuf->len;
			break;
		}

		/*
		 * Check a data in the buffer for a consecution of zero octets (we don't expect so in the real multimedia stream),
		 * for performance reason  stepping by 4 bytes.
		 */
		for (i = MPEG2TS$K_PKTSZ, iptr = (int *) &sbuf->buf[IOREADSZ - i * sizeof(int)]; i && !(*iptr); i--, iptr++);

		if ( i )
		{
			/* Put ready buffer into the 'ready buffers pool'	*/
			if ((status = $INSQTAIL(&busy_bufs, sbuf, &i)) != SS$_NORMAL)
				return	exit_flag = $LOG(STS$K_ERROR, "[#%d] CID=%d : Insert to busy buffers pool error -> %d", clnt_sd, cid, status);

			/* Signaling to waiters, level:  25% / 50% / 75% /100%	*/
			if ((i == (IOBUFCNT / 4 - 1)) || (i == (IOBUFCNT / 2 - 1)) ||
				(i == (IOBUFCNT - IOBUFCNT / 4 - 1)) || (i == (IOBUFCNT - 1)))
			{
				if ((status = pthread_cond_signal(&start_sending_sign)))
					exit_flag = $LOG(STS$K_ERROR, "[#%d] CID=%d : pthread_cond_signal() error -> %d", clnt_sd, cid,
									 errno);
			}

			bcnt += sbuf->len;
			sbuf = NULL;
			misscnt = 0;
			continue;
		}

		/*
		 * If we have got the data from the file into the two buffer and zero-bytes was took place
		 * we have to wait some time and re-read current fragment from file - but no more then RETRYCOUNT times
		 */
		if ( ++misscnt > 2*RETRYCOUNT )
			return $LOG(STS$K_ERROR,
						"[#%d] CID=%d : '%s' - stop reading file after %d attempts (zero-blocks).", clnt_sd, cid,
						fname, 2*RETRYCOUNT);

		/*
		 * Move file pointer back to previous position (before read first buffer),
		 * wait x seconds for incoming data from a network ...
		 */
		if (status = fseek(file, -sbuf->len, SEEK_CUR))
			$LOG(STS$K_ERROR, "[#%d] CID=%d : fseek() -> %d, error -> %d", clnt_sd, cid, status, errno);

		$LOG(STS$K_WARN, "[#%d] CID=%d : '%s' - waiting %d seconds ... (%d/%d)", clnt_sd, cid, fname, IOTMO,
			 misscnt, 2*RETRYCOUNT);

		/* Sleep ... and wait that new data will be received and stored in the file ...*/
		for (i = IOTMO; i = sleep(i); );
	}

	return	$LOG(STS$K_SUCCESS, "[#%d] CID=%d : Loaded from '%s' %d octets, exit_flag = %d", clnt_sd, cid, fname, bcnt, exit_flag);
}


/*
 *
 * Description:
 *		Tranmsit a file to remonet client over TCP-connection. Thsi routine is supposed to be
 *		used in the HLS mode to performs sync I/O.
 *
 *  Input:
 *      hFile[in] - handle of file, which will be read
 *	fname[in] - name of current processed file
 *
 *  Returns:
 *      status code (See StarLet.h ->STS$K Codes)
 *
 */
int xmit_stream_file(FILE *inpf, char *fname)
{
int status = STS$K_SUCCESS, len, *iptr, i, misscnt = 0, bcnt = 0;
char buf[IOREADSZ];

	/* Expect STREAM request	*/
	//if ( !(1 & (status = read_request(clnt_sd, buf, sizeof(buf), &len))) )
	//	return	status;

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

		bcnt -= len;

		$LOG(STS$K_WARN, "[#%d] CID=%d : '%s' - waiting %d seconds ... (%d/%d)", clnt_sd, cid, fname, IOTMO, misscnt, RETRYCOUNT);

		for (i = IOTMO; i = sleep(i); ); /* Sleep ... and wait that new data will be received and stored in the file ...*/
	}

	$LOG(status , "[#%d] CID=%d : Loaded from '%s' %d from %d octets", clnt_sd, cid, fname, bcnt, chunklen);

	if ( 1 & status )
	{
		/* Expect HLS request	*/
	//	if ( !(1 & (status = read_request(clnt_sd, buf, sizeof(buf), &status))) )
	//		return	status;

		if ( !(1 & (status = send_playlist(clnt_sd))) )
			return	status;
	}

	return status;
}


/*
 *
 * Description:
 *      Read files in specified directory and sent in to stream buffer
 *          (Processed in separate thread)
 *
 *  Input:
 *      arg[in] - pointer to the name of the directory, contains files, corresponding content_id
 *
 *  Returns:
 *      always NULL
 *
 */
int	xmit_stream(void *arg)
{
DIR     *dir;
struct  dirent *dent;
char    fname[NAME_MAX], fname_old[NAME_MAX] = {0}, FileMask[NAME_MAX];
FILE    *inpf;
struct stat	sb, sb_old = {0};
int	length, fd, wd, status, i, n_sz = sizeof(struct inotify_event);
char	n_buf[n_sz + NAME_MAX + 1];
struct	inotify_event *event;
struct	pollfd pfd = {0, POLLIN, 0};
unsigned fseq = 0;

	$LOG(STS$K_SUCCESS, "[#%d] CID=%d : Start scanning thread for '%s' ...", clnt_sd, cid, $ASCPTR(&vcache));

	/*
	 * Init inotify and add watching
	 */
	if ( (fd = inotify_init()) == -1 )
		return	$LOG(exit_flag = STS$K_FATAL, "[#%d] CID=%d : inotify_init(), errno = %d", clnt_sd, cid, errno);

	if ( (wd = inotify_add_watch(fd, $ASCPTR(&vcache), IN_CREATE | IN_MODIFY)) == -1 )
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
        if ( 2 == sscanf(&fname_old[$ASCLEN(&vcache) + sizeof(__PATH_SEPARATOR_S)], "%d---%d", &fseq, &fseq) )
            $LOG(STS$K_INFO, "[#%d] CID=%d : '%s', Seq. No = %d", clnt_sd, cid, fname_old, fseq);

		$LOG(STS$K_INFO, "[#%d] CID=%d : Loading '%s' ..., idle_flag = %d", clnt_sd, cid, fname_old, idle_flag);
		idle_flag = 0;

		if ( !(1 & xmit_stream_file(inpf, fname_old)) )
			$LOG(STS$K_ERROR, "[#%d] CID=%d : Error while reading from file '%s', errno = %d", clnt_sd, cid, fname_old, errno);

		close(inpf);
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
 *
 * DESCRIPTION:
 *      Read files in specified directory and sent in to stream buffer
 *          (Processed in separate thread)
 *
 *  INPUT:
 *      arg[in] - pointer to the name of the directory, contains files, corresponding content_id
 *
 *  OUTPUT:
 *		NONE
 *
 *  RETURN VALUE:
 *      always NULL
 *
 */
void *read_stream(void *arg)
{
DIR *dir;
struct dirent *dent;
char fname[NAME_MAX], fname_old[NAME_MAX] = {0}, FileMask[NAME_MAX];
FILE *file;
struct stat sb, sb_old = {0};
int length, fd, wd, status, i, n_sz = sizeof(struct inotify_event), fseq = 0;
char n_buf[n_sz + NAME_MAX + 1];
struct inotify_event *event;
struct pollfd pfd = {0, POLLIN, 0};

	$LOG(STS$K_SUCCESS, "[#%d] CID=%d : Start scanning thread for '%s' ...", clnt_sd, cid, $ASCPTR(&vcache));

	/* Init inotify and add watching */
	if ( (fd = inotify_init()) == -1 )
	{
		exit_flag = $LOG(STS$K_FATAL, "CID=%d : inotify_init() failure -> %d", cid, errno);
		pthread_exit(0);

	}

	if ( (wd = inotify_add_watch(fd, $ASCPTR(&vcache), IN_MODIFY)) == -1 )
	{
		exit_flag = $LOG(STS$K_FATAL, "[#%d] CID=%d : inotify_add_watch() failure -> %d", clnt_sd, cid, errno);
		pthread_exit(0);
	}
	pfd.fd = fd;

	/* Save path to the directory with torrent files with specified content_id and open it */
	if ( !(dir = opendir($ASCPTR(&vcache))) )
	{
		exit_flag = $LOG(STS$K_FATAL, "[#%d] CID=%d : Opening directory '%.*s' failure -> %d", clnt_sd, cid, $ASC(&vcache), errno);
		pthread_exit(0);
	}

	sprintf(FileMask, "%d---*.dat", cid);

	/* Looking for a latest stream file for the <CID> */
	while ( dent = readdir(dir) )
	{
		/* Skip unrelated files ... */
		if ( !(1 & __starlet$pattern_match(dent->d_name, FileMask)) )
			continue;

		sprintf(fname, "%.*s" __PATH_SEPARATOR_S "%s", $ASC(&vcache), dent->d_name);

		if ( stat(fname, &sb) )
		{
			$LOG(STS$K_ERROR, "[#%d] CID=%d : stat('%s') -> %d", clnt_sd, cid, fname, errno);
			continue;
		}

		/* Is the current file oldest then previous ? */
		if ( sb.st_mtime < sb_old.st_mtime )
			continue;

		/* Store status block of the current file */
		sb_old = sb;
		strcpy(fname_old, fname);
	}

	closedir(dir);

	/* Open next file in directory */
	if ( fname_old[0] && (file = fopen(fname_old, "rb")) )
	{
		if ( 2 == sscanf(fname_old + $ASCLEN(&vcache) + strlen(__PATH_SEPARATOR_S), "%d---%d", &fseq, &fseq) )
			$LOG(STS$K_INFO, "[#%d] CID=%d : '%s', Seq. No = %d", clnt_sd, cid, fname_old, fseq);

		if ( status = stat(fname_old, &sb) )
            $LOG(STS$K_ERROR, "[#%d] CID=%d : stat('%s') -> %d", clnt_sd, cid, fname_old, errno);

		status ? 	$LOG(STS$K_INFO, "[#%d] CID=%d : Loading existing '%s', idle_flag = %d", clnt_sd, cid, fname_old, idle_flag) :
                    $LOG(STS$K_INFO, "[#%d] CID=%d : Loading existing '%s' (%d octets), idle_flag = %d", clnt_sd, cid, fname_old, sb.st_size, idle_flag);
		idle_flag = 0;

		if ( !(1 & read_stream_file(file, fname_old)) )
            $LOG(STS$K_ERROR, "[#%d] CID=%d : Error reading file '%s', errno = %d", clnt_sd, cid, fname_old, errno);

		fclose(file);
        status ? 	$LOG(STS$K_INFO, "[#%d] CID=%d : Transferring '%s' finished", clnt_sd, cid, fname_old) :
                    $LOG(STS$K_INFO, "[#%d] CID=%d : Transferring '%s' finished (%d octets)", clnt_sd, cid, fname_old, sb.st_size);
	}
	else
	{
		$LOG(STS$K_INFO, "[#%d] CID=%d : Delay %d sec ... ", clnt_sd, cid, delay);
		sleep(delay);
	}

	$LOG(STS$K_INFO, "[#%d] CID=%d : Start waiting new files ...", clnt_sd, cid);

	/* Now we start reading files by using inotify */
	while ( !exit_flag )
	{
		/* Wait for file event ... */
		if ( (status = poll(&pfd, 1, 1000)) <= 0 )
		{
			if ( status < 0 )
				$LOG(STS$K_ERROR, "[#%d] CID=%d : poll() error -> %d", clnt_sd, cid, errno);
			continue;
		}

		/* Read data from buffer, reset idle loops counter */
		length = read(fd, &n_buf[0], sizeof(n_buf));

		/* If caught few notifies */
		for (i = 0; (i < length) && !exit_flag; i += n_sz + event->len)
		{
			event = (struct inotify_event *) &n_buf[i];

			/* Skip unrelated files ...*/
			if ( !(1 & __starlet$pattern_match(event->name, FileMask)) )
				continue;

			/* Check file sequence */
			if ( (2 == sscanf(event->name, "%d---%d", &status, &status)) && !(status == fseq) )
			{
				if (!$ISINRANGE(status, fseq - MAXDEVIATION, fseq + MAXDEVIATION))
				{
					/* A sequence of the new file is out of range - we need to resynchronizing */
					$LOG(STS$K_WARN, "[#%d] CID=%d : %d out of range [%d %; %d], reset sequence %d to = %d",
						 clnt_sd, cid, status, fseq - MAXDEVIATION, fseq + MAXDEVIATION, fseq, status);

					fseq = status;
				}
				else if ( fseq > status )
				{
					$LOG (STS$K_ERROR, "[#%d] CID=%d : %d out of sequence (expected > %u)", clnt_sd, cid, status, fseq);
					continue;
				}
				else
				{
					$LOG(STS$K_INFO, "[#%d] CID=%d : Current Seq. No = %d, new Seq. No = %d", clnt_sd, cid, fseq, status);
					fseq = status;
				}
			}
			else if ( fseq == status )
				continue;

			/* Open next file in directory */
			sprintf(fname, "%.*s" __PATH_SEPARATOR_S "%s", $ASC(&vcache), event->name);
			if ( !(file = fopen(fname, "rb")) )
			{
				$LOG(STS$K_ERROR, "[#%d] CID=%d : Opening file '%s', errno = %d", clnt_sd, cid, fname, errno);
				continue;
			}

			if ( status = stat(fname, &sb) )
				$LOG(STS$K_ERROR, "[#%d] CID=%d : stat('%s') -> %d", clnt_sd, cid, fname, errno);

			/* Reading file to stream buffer */
			status ? $LOG(STS$K_INFO, "[#%d] CID=%d : Loading '%s', idle_flag = %d", clnt_sd, cid, fname, idle_flag) :
                     $LOG(STS$K_INFO, "[#%d] CID=%d : Loading '%s' (%d octets), idle_flag = %d", clnt_sd, cid, fname, sb.st_size, idle_flag);
			idle_flag = 0;
			
			if ( !(1 & read_stream_file(file, fname)) )
				$LOG(STS$K_ERROR, "[#%d] CID=%d : Error reading file '%s', errno = %d", clnt_sd, cid, fname, errno);

			fclose(file);
            status ? 	$LOG(STS$K_INFO, "[#%d] CID=%d : Transferring '%s' finished", clnt_sd, cid, fname) :
                        $LOG(STS$K_INFO, "[#%d] CID=%d : Transferring '%s' finished (%d octets)", clnt_sd, cid, fname, sb.st_size);
		}
	}

	inotify_rm_watch(fd, wd);
	close(fd);
	
	if ( (status = pthread_cond_signal(&start_sending_sign)) )
		$LOG(STS$K_FATAL, "[#%d] CID=%d : pthread_cond_signal() -> %d, errno = %d", clnt_sd, cid, status, errno);

	$LOG(exit_flag, "[#%d] CID=%d : Scanning thread for '%.*s' was stopped", clnt_sd, cid, $ASC(&vcache));
	pthread_exit(0);
}


/*
 *
 *  Description:
 *		Sending stream chunks from stream buffer to terminals
 *      (Processed in separate thread)
 *
 *  Input:
 *		arg[in] - pointer to socket descriptor of client
 *
 *  Output:
 *		NONE
 *
 *  Returns:
 *      NONE
 *
 */
void *send_stream(void *arg)
{
int status = 0, i, bcnt = 0, continuity_counter = 0;
struct timespec stime = {0, 0}, etime = {0, 0}, delta = {IOTMO, 0};
struct _stm_buf *sbuf = NULL;
pthread_mutex_t __mtx = PTHREAD_MUTEX_INITIALIZER;
char null_mpeg2ts[MPEG2TS$K_PKTSZ];

	$LOG(STS$K_SUCCESS, "[#%d] CID=%d : Start sending video data on net ...", clnt_sd, cid);

	/* Send HTTP's header of answer to client */
	i = sizeof(ans)-1;
	if ( !(1 & __sendw(clnt_sd, ans, i)) )
		exit_flag = $LOG(STS$K_ERROR, "[#%d] CID=%d : send(%d octets), errno = %d", clnt_sd, cid, i, errno);

    $IFTRACE(trace, __TFAC__ "[#%d] CID=%d : Answer[0:%d] = \n%.*s", clnt_sd, cid, i, i, ans);
    memset (null_mpeg2ts, 0xff, MPEG2TS$K_PKTSZ);

	/* Start sending video stream */
	while ( !exit_flag )
	{
		/* Wait and get chunk/portion of data from stream buffer */
		while ( !exit_flag && !(1 & ($REMQHEAD(&busy_bufs, &sbuf, &i))) )
		{
            /* Construct header of the MPEG2TS Null frame		*/
            null_mpeg2ts[0]	= MPEG2TS$K_SYNCBYTE;
            null_mpeg2ts[1]	= 0x1F;
            null_mpeg2ts[2]	= 0xFF;
            null_mpeg2ts[3]	= continuity_counter = (0x0F & (continuity_counter++));

            if ( !(1 & __sendw(clnt_sd, null_mpeg2ts, MPEG2TS$K_PKTSZ)) )
            {
                exit_flag = $LOG(STS$K_ERROR, "[#%d] CID=%d : send(%d octets), errno = %d", clnt_sd, cid, MPEG2TS$K_PKTSZ, errno);
                break;
            }

            $IFTRACE(trace, __TFAC__ "[#%d] CID=%d : Sent MPEG2TS Null frame, count #%d", clnt_sd, cid, continuity_counter);
			/* Start waiting for <buf_delay> time interval */
			if (status = clock_gettime(CLOCK_MONOTONIC, &stime))
				$LOG(STS$K_ERROR, "[#%d] CID=%d : clock_gettime() -> %d, errno = %d", clnt_sd, cid, status, errno);

			__starlet$add_time(&stime, &delta, &etime);

            pthread_mutex_lock(&__mtx);
#ifdef HAVE_PTHREAD_COND_TIMEDWAIT_MONOTONIC
			status = pthread_cond_timedwait_monotonic_np(&start_sending_sign, &__mtx, &etime);
#else
			status = pthread_cond_timedwait(&start_sending_sign, &__mtx, &etime);
#endif
			pthread_mutex_unlock(&__mtx);

			if ( status && (status != ETIMEDOUT) )
			{
				exit_flag = $LOG(STS$K_ERROR, "[#%d] CID=%d : pthread_cond_timedwait() -> %d, errno = %d", clnt_sd, cid, status, errno);
				break;
			}
		}
		
		if ( exit_flag )
            break;

        continuity_counter	= 0;

		/* Send portion to Video-Terminal	*/
		if ( !(1 & __sendw(clnt_sd, sbuf->buf, sbuf->len)) )
		{
			exit_flag = $LOG(STS$K_ERROR, "[#%d] CID=%d : send(%d octets), errno = %d", clnt_sd, cid, sbuf->len, errno);
			break;
		}

		bcnt += status;

		/* Return buffer to free buffers pool */
		if ( !(1 & (status = $INSQTAIL(&free_bufs, sbuf, &i))) )
		{
			exit_flag = $LOG(STS$K_ERROR, "[#%d] CID=%d : Insert to busy buffers pool error -> %d", clnt_sd, cid, status);
			break;
		}

		/* Number of free buffers 50% / 75% / 90% / 100% - send signal */
		if ( (i == (IOBUFCNT / 2 - 1)) || (i == (IOBUFCNT - IOBUFCNT / 4 - 1)) || (i == (IOBUFCNT - IOBUFCNT / 10 - 1)) || (i == (IOBUFCNT - 1)) )
		{
			if ( (status = pthread_cond_signal(&start_reading_sign)) )
				exit_flag = $LOG(STS$K_FATAL, "[#%d] CID=%d : pthread_cond_signal() -> %d", clnt_sd, cid, status);
		}
	}

	if ( (status = pthread_cond_signal(&start_reading_sign)) )
		$LOG(STS$K_FATAL, "[#%d] CID=%d : pthread_cond_signal() -> %d", clnt_sd, cid, status);

	$LOG(STS$K_INFO, "[#%d] CID=%d : Streaming thread has been stopped, %d octets sent", clnt_sd, cid, bcnt);
	pthread_exit(0);
}


#ifndef ANDROID
/*
 *
 */
void sig_handler (int signo)
{
	if ( signo == SIGUSR1 )
	{
		$LOG(STS$K_INFO, "Set /TRACE=%s", (trace != trace) ? "ON" : "OFF");
		return;
	}
	else if ( (signo == SIGTERM) || (signo == SIGINT) || (signo == SIGSEGV) )
		exit_flag = $LOG(STS$K_INFO, "Get the %d/%x (%s) signal, set exit_flag!", signo, signo, strsignal(signo));
	else	$LOG(STS$K_INFO, "Get the %d/%x (%s) signal, set exit_flag!", signo, signo, strsignal(signo));

	exit(signo);
}
#endif


/*
 * Entry point - start STM-Agent module
 */
#ifndef ANDROID
int main(int argc, char *argv[])
#else
int start_agent(int argc, char *argv[])
#endif
{
int status, i;
pthread_t scan_tid, strm_tid;
struct _stm_buf *sbuf = NULL;
char	sema_name [NAME_MAX];
sem_t	*sema_hnd;

	$LOG(STS$K_INFO, "Starting ... (built  at "__DATE__ " " __TIME__ " with CC " __VERSION__ ")");
	exit_flag = 0;

#ifndef ANDROID
	/* Establishning a signals handler */
	signal(SIGPIPE, SIG_IGN);	/* We don't want to crash the server due fucking unix shit */

	if ( (signal(SIGTERM, sig_handler)) == SIG_ERR )
		$LOG(STS$K_ERROR, "Error establishing singal's handler, error = %d", errno);
	if ( (signal(SIGINT, sig_handler)) == SIG_ERR )
		$LOG(STS$K_ERROR, "Error establishing singal's handler, error = %d", errno);
	if ( (signal(SIGSEGV, sig_handler)) == SIG_ERR )
		$LOG(STS$K_ERROR, "Error establishing singal's handler, error = %d", errno);
	if ( (signal(SIGUSR1, sig_handler)) == SIG_ERR )
		$LOG(STS$K_ERROR, "Error establishing singal's handler, error = %d", errno);
#endif

	/* Process command line arguments */
	__starlet$getparams(argc, argv, optstbl);
	if ( trace )
		__starlet$showparams(optstbl);

#ifndef ANDROID
	sprintf(sema_name, "/StarLet-TV-CID=%d", cid);

	if ( !(sema_hnd = sem_open(sema_name, O_CREAT)) )
		return	$LOG(STS$K_ERROR, "Create %s, errno = %d", sema_name, errno);

	$LOG(STS$K_INFO, "[#%d] CID=%d : Started, sema = %s/%08x", clnt_sd, cid, sema_name, sema_hnd);
#endif
	
	/* Allocate a big buffer for sending data and small buffer for received */
/*{
	int	val = 0;
	socklen_t len = sizeof (val);

	status = 8192;
	if ( 0 > setsockopt(clnt_sd, SOL_SOCKET, SO_RCVBUF, &status, sizeof(status)) )
		$LOG(STS$K_ERROR, "[#%d] CID=%d : setsockopt(SO_RCVBUF, %d octets), errno = %d", clnt_sd, cid, status, errno);
	else	$IFTRACE(trace, __TFAC__ "[#%d] CID=%d : RCVBUF %d octets", clnt_sd, cid, status);

	if ( 0 > getsockopt (clnt_sd, SOL_SOCKET, SO_SNDBUF, &val, &len) )
		$LOG(STS$K_ERROR, "[#%d] CID=%d : getsockopt (SO_SNDBUF), errno = %d", clnt_sd, cid, errno);
    else    $IFTRACE(trace, __TFAC__ "[#%d] CID=%d : SNDBUF %d octets",  clnt_sd, cid, val);

	status = 32 * IOREADSZ;
	if ( val < status )
	{
		if ( 0 > setsockopt(clnt_sd, SOL_SOCKET, SO_SNDBUF, &status, sizeof(status)) )
			$LOG(STS$K_ERROR, "[#%d] CID=%d : setsockopt(SO_SNDBUF, %d octets), errno = %d", clnt_sd, cid, status, errno);
		else	$IFTRACE(trace, __TFAC__ "[#%d] CID=%d : SNDBUF %d ->%d bytes", clnt_sd, cid, val, status);
	}
}
*/
	/* HLS support code */
	if ( hls )
	{
		status = send_playlist(clnt_sd);

		if ( status = pthread_create(&strm_tid, NULL, xmit_stream, NULL) )
			exit_flag = $LOG(STS$K_FATAL, "[#%d] CID=%d : Creation scanning thread was failed -> %d, errno = %d", clnt_sd, cid, status, errno);
	}
	else	
	{
		/* Free buffers pool pre initialization */
		for (i = 0; i < IOBUFCNT; i++)
		{
			// Temporary solution - remove all old stream blocks from busy queue for prevent send old stream to VT
			$REMQHEAD(&busy_bufs, &sbuf, &status);
			$INSQTAIL(&free_bufs, &_stm_buf_area[i], &status);
		}

		/* Set condition attributes */
#ifndef HAVE_PTHREAD_COND_TIMEDWAIT_MONOTONIC
		pthread_condattr_t condattr;
		if (status = pthread_condattr_init(&condattr))
			return $LOG(STS$K_FATAL, "CID=%d : pthread_condattr_init() -> %d", cid, status);
		if (status = pthread_condattr_setclock(&condattr, CLOCK_MONOTONIC))
			return $LOG(STS$K_FATAL, "CID=%d : pthread_condattr_setclock() -> %d", cid, status);
		if (status = pthread_cond_init(&start_reading_sign, &condattr))
			return $LOG(STS$K_FATAL, "CID=%d : pthread_cond_init() -> %d", cid, status);
		if (status = pthread_cond_init(&start_sending_sign, &condattr))
			return $LOG(STS$K_FATAL, "CID=%d : pthread_cond_init() -> %d", cid, status);
#endif

		/* Start dir scanning thread */
		if ( status = pthread_create(&scan_tid, NULL, read_stream, NULL) )
			exit_flag = $LOG(STS$K_FATAL, "[#%d] CID=%d : Creation scanning thread was failed -> %d, errno = %d", clnt_sd, cid, status, errno);
		/* Start streaming thread */
		else if ( status = pthread_create(&strm_tid, NULL, send_stream, NULL) )
			$LOG(STS$K_FATAL, "[#%d] CID=%d : Creation streaming thread was failed -> %d, errno = %d", clnt_sd, cid, status, errno);
	}

	/* Waiting global timeout */
	while ( !exit_flag && ((idle_flag++) < 60) )
		for (i = 2; i = sleep(i););

	exit_flag = exit_flag ? exit_flag : SS$_NORMAL;

	pthread_join(strm_tid, NULL);

	if ( !hls )
		pthread_join(scan_tid, NULL);

	close(clnt_sd);

#ifndef ANDROID
	if ( status = sem_close(sema_hnd) )
		$LOG(STS$K_ERROR, "Close %s -> %d, errno = %d", sema_name, status, errno);
#endif

	return $LOG(STS$K_INFO, "[#%d] CID=%d : Stopped, idle_flag = %d, exit_flag = %d", clnt_sd, cid, idle_flag, exit_flag);
}


/*
 * Interface for STM-Hypervisor thread
 */
void stop_agent(int code)
{
	exit_flag = code;
    $IFTRACE(trace, __TFAC__ "[#%d] CID=%d : Stopping agent, set exit_flag = %d ...", clnt_sd, cid, exit_flag);
}