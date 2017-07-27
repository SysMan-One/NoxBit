/*
 * ++
 *
 *  ENVIRONMENT: MS Windows
 *
 *  ABSTRACT: STM-Movie module: contains implementation of process which 
 *				read files in dir and send stream to client
 *
 *  AUTHOR: Artem R. Laishev
 *
 *  CREATION DATE: 11-FEB-2016
 *
 *  MODIFICATION HISTORY:
 *		
 *	14-MAR-2016	ARL	Realized start reading file after first written portion to disk
 *	17-MAR-2016	ARL	ReadDirectoryChangesW changed to FindNextNotification + FindFirstFile, realized timeout of waiting files
 * --
 */
#include 	<errno.h>
#include	<sys/socket.h>
#include	<sys/inotify.h>
#include	<unistd.h>
#include	<stdio.h>
#include	<dirent.h>
#include	<pthread.h>
#include	<poll.h>
#include	<sys/stat.h>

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
static ASC 	dir = {$ASCINI("/sdcard/vcache")},	/* A dir to keep accumulated files			*/
			fname = {0};						/* Target file								*/
static int 	trace = 0,                    		/* Produce extensible diagnostic output		*/
			chan = -1,                    		/* Descriptor of I/O network channel		*/
			cid = 0,                    		/* A channel id, used internally			*/
			start_pos = 0,						/* Start reading file position				*/
			delay = 5;							/* Delay in seconds before start streaming	*/

static OPTS optstbl[] =
{
		{$ASCINI("cid"), 		&cid, 		0, 					OPTS$K_INT},
		{$ASCINI("dir"), 		&dir, 		sizeof(dir.sts), 	OPTS$K_STR},
		{$ASCINI("file"), 		&fname, 	sizeof(fname.sts), 	OPTS$K_STR},
		{$ASCINI("start_pos"), 	&start_pos, 0, 					OPTS$K_INT},
		{$ASCINI("trace"), 		&trace, 	0, 					OPTS$K_OPT},
		{$ASCINI("chan"), 		&chan, 		0, 					OPTS$K_INT},
		{$ASCINI("delay"), 		&delay, 	0, 					OPTS$K_INT},
		OPTS_NULL
};

static int 	exit_flag,                		/* Global 'stop working' flag					*/
			idle_flag,             	 		/* A global idle flag							*/
			read_finished,					/* Reading file finished flag					*/
			file_sz;						/* Size of target file in bytes					*/

#define IOBUFSZ			16384    			/* A size of single buffer						*/
#define	IOREADSZ		((IOBUFSZ/MPEG2TS$K_PKTSZ) * MPEG2TS$K_PKTSZ)
#define	IOBUFCNT		1024				/* A total number of buffers					*/
#define	IOTMO			1					/* I/O timeout in milliseconds					*/
#define	RETRYCOUNT		3

static struct _stm_buf                    	/* One item of Stream buffer					*/
{
	ENTRY links;							/* Left, right links, used by queue macros		*/
	int len;								/* Actual length of data in the buffer			*/
	char buf[IOBUFSZ];            			/* Buffer itself								*/
} _stm_buf_area[IOBUFCNT];					/* We declare a static buffers area				*/

static 	QUEUE	free_bufs = QUEUE_INITIALIZER,
				busy_bufs = QUEUE_INITIALIZER;

/* Primitives used to performs signaling
 */
static 	pthread_cond_t 	start_reading_sign = PTHREAD_COND_INITIALIZER,
						start_sending_sign = PTHREAD_COND_INITIALIZER;

static 	pthread_mutex_t 	read_mutex = PTHREAD_MUTEX_INITIALIZER,
		send_mutex = PTHREAD_MUTEX_INITIALIZER;

/*
 *++
 *
 * DESCRIPTION: Read a has been opened data file by portion IOBUFSZ, fill busy buffers pool by ready to send data.
 *
 *  INPUT:
 *      file[in] - handle of file, which will be read
 *		fname[in] - name of current processed file
 *
 *  OUTPUT:
 *		fill busy buffers pool by ready data to send
 *
 *  RETURN VALUE:
 *      status code (See StarLet.h ->STS$K Codes)
 *
 *--
 */
int m_read_file(FILE *file, char *fname)
{
int status = STS$K_SUCCESS, i, *iptr, misscnt = 0;
struct timespec stime = {0, 0}, etime = {0, 0}, delta = {IOTMO, 0};
struct _stm_buf *sbuf = NULL;

	while ( !exit_flag )
	{
		if ( !sbuf )
		{
			/* Wait and get any free buffer */
			while ( !exit_flag && !(1 & (status = $REMQHEAD(&free_bufs, &sbuf, &i))) )
			{
				/* Start waiting for <buf_delay> time interval */
				if ( status = clock_gettime(CLOCK_MONOTONIC, &stime) )
					$LOG(STS$K_FATAL, "CID=%d : clock_gettime() -> %d", cid, status);

				__starlet$add_time(&stime, &delta, &etime);

				pthread_mutex_lock(&read_mutex);
#ifdef HAVE_PTHREAD_COND_TIMEDWAIT_MONOTONIC
				status = pthread_cond_timedwait_monotonic_np(&start_reading_sign, &read_mutex, &etime);
#else
				status = pthread_cond_timedwait(&start_reading_sign, &read_mutex, &etime);
#endif
				pthread_mutex_unlock(&read_mutex);

				if (status && (status != ETIMEDOUT))
					return exit_flag = $LOG(STS$K_FATAL, "CID=%d : pthread_cond_timedwait() -> %d", cid, status);
			}
		}

		if ( exit_flag )
			break;

		if ( (sbuf->len = fread(sbuf->buf, 1, IOREADSZ, file)) < 0 )
			return $LOG(STS$K_ERROR, "CID=%d : fread() error -> %d", cid, errno);
		else if (sbuf->len < IOREADSZ)
		{    /* EOF */
			if ((status = $INSQTAIL(&busy_bufs, sbuf, &i)) != SS$_NORMAL)
				exit_flag = $LOG(STS$K_FATAL, "CID=%d : Insert to busy buffers pool error -> %d", cid, status);

			return STS$K_SUCCESS;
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
			{
				exit_flag = status = $LOG(STS$K_ERROR, "CID=%d : Insert to busy buffers pool error -> %d", cid, status);
				break;
			}

			/* Signaling to waiters, level:  25% / 50% / 75% /100%	*/
			if ( (i == (IOBUFCNT / 4 - 1)) || (i == (IOBUFCNT / 2 - 1)) ||	(i == (IOBUFCNT - IOBUFCNT / 4 - 1)) || (i == (IOBUFCNT - 1)))
			{
				if ((status = pthread_cond_signal(&start_sending_sign)))
					exit_flag = $LOG(STS$K_ERROR, "CID=%d : pthread_cond_signal() error -> %d", cid, errno);
				else $IFTRACE(trace, __TFAC__ "CID=%d : Start SENDing!!! Ready buffers count = %d", cid, i + 1);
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
		{
			$LOG(STS$K_ERROR, "CID=%d : '%s' - skip block after %d attempts.", cid, fname, misscnt);
			misscnt = 0;
			continue;
		}

		/*
		 * Move file pointer back to previous position (before read first buffer),
		 * wait 0,5 seconds for incoming data from a network ...
		 */
		if (status = fseek(file, -sbuf->len, SEEK_CUR))
			$LOG(STS$K_ERROR, "CID=%d : fseek() -> %d, error -> %d", cid, status, errno);

		$LOG(STS$K_WARN, "CID=%d : '%s' - waiting %d seconds ... (%d/%d)", cid, fname, IOTMO, misscnt, RETRYCOUNT);

		/* Sleep ... and wait that new data will be received and stored in the file ...*/
		for (i = IOTMO; i = sleep(i); );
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
 *		NONE
 *
 *  RETURN VALUE:
 *      always NULL
 *
 *--
 */
void *m_read_stream(void *arg)
{
char *dirname = (char *)arg, filename[PATH_MAX];
FILE *file;
int length, fd, wd, status, i, n_sz = sizeof(struct inotify_event);
char n_buf[n_sz + NAME_MAX + 1];
struct stat sb;
struct inotify_event *event;
struct pollfd pfd = {0, POLLIN, 0};

	$LOG(STS$K_SUCCESS, "CID=%d : Start scanning thread for '%s' ...", cid, dirname);

	/* Init inotify and add watching */
	if ( (fd = inotify_init()) == -1 )
	{
		exit_flag = $LOG(STS$K_FATAL, "CID=%d : inotify_init() failure -> %d", cid, errno);
		pthread_exit(0);

	}
	$IFTRACE(trace, __TFAC__ "CID=%d : Inotify initialized, fd = %d", cid, fd);

	if ( (wd = inotify_add_watch(fd, dirname, /*IN_CREATE | */ IN_MODIFY | IN_CLOSE_WRITE)) == -1 )
	{
		exit_flag = $LOG(STS$K_FATAL, "CID=%d : inotify_add_watch() failure -> %d", cid, errno);
		pthread_exit(0);
	}
	pfd.fd = fd;
	$IFTRACE(trace, __TFAC__ "CID=%d : Inotify registered, pfd.fd = %d", cid, pfd.fd);

	sprintf(filename, "%.*s/%.*s", $ASC(&dir), $ASC(&fname));
	$IFTRACE(trace, "CID=%d : Full file name %s", cid, filename);

	/* Open next file in directory */
	if ( (file = fopen(filename, "rb")) )
	{
		fseek(file, start_pos, SEEK_SET);
		stat(filename, &sb);
		file_sz = sb.st_size;
		$LOG(STS$K_INFO, "CID=%d : Start transferring '%s', pos = %d, idle_flag = %d", cid, filename, start_pos, idle_flag);
		idle_flag = 0;

		if ( (status = m_read_file(file, filename) != STS$K_SUCCESS) && errno )
			$LOG(STS$K_ERROR, "CID=%d : Error while reading from file '%s' -> %d", cid, filename, errno);

		fclose(file);
		$LOG(STS$K_INFO, "CID=%d : Transferring '%s' finished", cid, filename);
		read_finished = status;
	}
	else {
		$LOG(STS$K_INFO, "CID=%d : Delay %d sec ... ", cid, delay);
		sleep(delay);

		$LOG(STS$K_INFO, "CID=%d : Start waiting new files ...", cid);

		/* Now we start reading files by using inotify */
		while (!exit_flag) {
			/* Wait for file event ... */
			if ((status = poll(&pfd, 1, 1000)) <= 0) {
				if (status < 0)
					$LOG(STS$K_ERROR, "CID=%d : poll() error -> %d", cid, errno);
				continue;
			}

			/* Read data from buffer, reset idle loops counter */
			length = read(fd, &n_buf[0], sizeof(n_buf));

			/* If caught few notifies */
			for (i = 0; (i < length) && !exit_flag; i += n_sz + event->len) {
				event = (struct inotify_event *) &n_buf[i];

				/* Skip files with another content_id`s and any types exclude *.dat */
				if (strncmp(event->name, $ASCPTR(&fname), $ASCLEN(&fname))) {
					$IFTRACE(trace, "CID=%d : event->name = %s", cid, event->name);
					continue;
				}

				if (!(file = fopen(filename, "rb"))) {
					exit_flag = $LOG(STS$K_ERROR, "CID=%d : Opening file '%s' failure -> %d", cid,
									 filename, errno);
					continue;
				}

				/* Reading file to stream buffer */
				fseek(file, start_pos, SEEK_SET);
				stat(filename, &sb);
				file_sz = sb.st_size;
				$LOG(STS$K_INFO, "CID=%d : Start transferring '%s', idle_flag = %d", cid, filename,
					 idle_flag);
				idle_flag = 0;
				if ((status = m_read_file(file, filename) != STS$K_SUCCESS) && errno)
					$LOG(STS$K_ERROR, "CID=%d : Reading from file '%s' failure -> %d", cid,
						 filename, errno);

				fclose(file);
				$LOG(STS$K_INFO, "CID=%d : Transferring '%s' finished.", cid, filename);
				read_finished = status;
			}
		}
	}

	inotify_rm_watch(fd, wd);
	close(fd);
	if ( (status = pthread_cond_signal(&start_sending_sign)) )
		$LOG(STS$K_FATAL, "CID=%d : pthread_cond_signal() -> %d", cid, status);

	$LOG(exit_flag, "CID=%d : Scanning thread for '%s' was stopped", cid, dirname);
	pthread_exit(0);
}

/*
 *++
 *
 *  DESCRIPTION:
 *	Sending stream chunks from stream buffer to terminals
 *      (Processed in separate thread)
 *
 *  INPUT:
 *		arg[in] - pointer to socket descriptor of client
 *
 *  OUTPUT:
 *		NONE
 *
 *  RETURN VALUE:
 *      NONE
 *
 *--
 */
void *m_send_stream(void *arg)
{
int status = 0, i, client_sock = *(int *) arg, ans_sz;
char ans[1024];
struct timespec stime = {0, 0}, etime = {0, 0}, delta = {IOTMO, 0};
struct _stm_buf *sbuf = NULL;
struct pollfd pfd = {client_sock, POLLOUT, 0};

	$LOG(STS$K_SUCCESS, "CID=%d : Start sending video data on net I/O chan = %d ...", cid, client_sock);

	/* Start waiting for <buf_delay> time interval */
	if (status = clock_gettime(CLOCK_MONOTONIC, &stime))
		$LOG(STS$K_ERROR, "CID=%d : clock_gettime() -> %d", cid, status);

	__starlet$add_time(&stime, &delta, &etime);

	pthread_mutex_lock(&send_mutex);
#ifdef HAVE_PTHREAD_COND_TIMEDWAIT_MONOTONIC
	status = pthread_cond_timedwait_monotonic_np(&start_sending_sign, &send_mutex, &etime);
#else
	status = pthread_cond_timedwait(&start_sending_sign, &send_mutex, &etime);
#endif
	pthread_mutex_unlock(&send_mutex);

	if ( status && (status != ETIMEDOUT) )
	{
		exit_flag = $LOG(STS$K_ERROR, "CID=%d : pthread_cond_timedwait() -> %d", cid, status);
		pthread_exit(0);
	}

	/*
	 * Prepare HTTP answer for client
	 */
	ans_sz = sprintf(ans,   "HTTP/1.1 206 Partial Content\r\n"
				"Version: HTTP/1.1\r\n"
				"Content-Type:  video/mp2t\r\n"
				"Server: StarLet-TV/Peer-Agent/X.01/Build at " __DATE__ " " __TIME__ "\r\n"
		 		"Content-Length: %d\r\n"
		 		"Content-Range: bytes %d-%d/%d\r\n"
				"Connection: close\r\n"
		 		"\r\n", file_sz-start_pos, start_pos, file_sz-1, file_sz);

	/*HTTP/1.1 206 Partial Content
	Server: nginx
	Date: Fri, 27 Jan 2017 10:31:59 GMT
	Content-Type: video/x-msvideo
	Content-Length: 294526496
	Last-Modified: Thu, 21 Jan 2016 10:10:43 GMT
	Connection: close
	Expires: Thu, 01 Jan 1970 00:00:01 GMT
	Cache-Control: no-cache
	Content-Range: bytes 0-294526495/294526496*/


	$IFTRACE(trace, "CID=%d : file_sz=%d, start_pos=%d", cid, file_sz, start_pos);
	$IFTRACE(trace, "CID=%d : Answer for client ans[0:%u]\n%.*s", cid, ans_sz, ans_sz, ans);

	/* Send HTTP's header of answer to client */
	if ( send(client_sock, ans, ans_sz, 0) != ans_sz )
	{
		exit_flag = $LOG(STS$K_ERROR, "CID=%d : [#%d] Error while sending answer header to client -> %d", cid, client_sock, errno);
		pthread_exit(0);
	}

	/* Start sending video stream */
	while ( !exit_flag )
	{
		/* Wait and get chunk/portion of data from stream buffer */
		while ( !exit_flag && ($REMQHEAD(&busy_bufs, &sbuf, &i) != SS$_NORMAL) )
		{
			/* Stop waiting new data and exit thread if file was finished reading */
			if ( read_finished )
			{
				exit_flag = STS$K_SUCCESS;
				break;
			}

			/* Start waiting for <buf_delay> time interval */
			if (status = clock_gettime(CLOCK_MONOTONIC, &stime))
				$LOG(STS$K_ERROR, "CID=%d : clock_gettime() -> %d", cid, status);

			__starlet$add_time(&stime, &delta, &etime);

			pthread_mutex_lock(&send_mutex);
#ifdef HAVE_PTHREAD_COND_TIMEDWAIT_MONOTONIC
			status = pthread_cond_timedwait_monotonic_np(&start_sending_sign, &send_mutex, &etime);
#else
			status = pthread_cond_timedwait(&start_sending_sign, &send_mutex, &etime);
#endif
			pthread_mutex_unlock(&send_mutex);

			if ( status && (status != ETIMEDOUT) )
			{
				exit_flag = $LOG(STS$K_ERROR, "CID=%d : pthread_cond_timedwait() -> %d", cid, status);
				pthread_exit(0);
			}
		}

		/* Wait for client is ready to receive stream... */
		while ( !exit_flag )
		{
			if ( poll(&pfd, 1, 1000) < 0 )
			{
				exit_flag = $LOG(STS$K_ERROR, "poll() -> %d", errno);
				break;
			}
			else if ( !pfd.revents )
				continue;
			else if ( !(pfd.revents & POLLOUT) )
			{
				$LOG(STS$K_ERROR, "pool() -> .revents = %08x", pfd.revents);
				continue;
			}
			else break;
		}

		if ( exit_flag )
			break;

		/* Send buffer to Video terminal */
		if ( sbuf->len != send(client_sock, sbuf->buf, sbuf->len, 0) )
		{
			exit_flag = $LOG(STS$K_INFO, "CID=%d : Stream sending stopped -> %d", cid, errno);
			break;
		}

		/* Return buffer to free buffers pool */
		if ( (status = $INSQTAIL(&free_bufs, sbuf, &i)) != SS$_NORMAL )
		{
			exit_flag = $LOG(STS$K_ERROR, "CID=%d : Insert to busy buffers pool error -> %d", cid, status);
			break;
		}

		/* Number of free buffers 50% / 75% / 90% / 100% - send signal */
		if ( (i == (IOBUFCNT / 2 - 1)) || (i == (IOBUFCNT - IOBUFCNT / 4 - 1)) || (i == (IOBUFCNT - IOBUFCNT / 10 - 1)) || (i == (IOBUFCNT - 1)) )
		{
			if ( (status = pthread_cond_signal(&start_reading_sign)) )
				exit_flag = $LOG(STS$K_FATAL, "CID=%d : pthread_cond_signal() -> %d", cid, status);
			else $IFTRACE(trace, __TFAC__ "CID=%d : Start READing!!! Ready buffers count = %d", cid, i + 1);
		}
	}

	if ( (status = pthread_cond_signal(&start_reading_sign)) )
		$LOG(STS$K_FATAL, "CID=%d : pthread_cond_signal() -> %d", cid, status);

	$LOG(exit_flag, "CID=%d : Streaming thread %d was stopped", cid, client_sock);
	pthread_exit(0);
}


/*
 * Entry point - start STM-Agent module
 */
int start_movie(int argc, char *argv[])
{
int status, i;
pthread_t scan_tid, strm_tid;
struct _stm_buf *sbuf = NULL;

	/* Process command line arguments */
	__starlet$getparams(argc, argv, optstbl);
	if ( trace )
		__starlet$showparams(optstbl);

	$LOG(STS$K_INFO, "CID=%d : Started, net I/O chan = %d", cid, chan);
	read_finished = exit_flag = 0;

	/* Free buffers pool pre initialization */
	for (i = 0; i < IOBUFCNT; i++)
	{
		//Temporary solution - remove all old stream blocks from busy queue for prevent send old stream to VT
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
	if ( pthread_create(&scan_tid, NULL, m_read_stream, (void *) $ASCPTR(&dir)) )
		exit_flag = $LOG(STS$K_FATAL, "CID=%d : Creation scanning thread was failed -> %d", cid, errno);

	/* Start streaming thread */
	if ( !exit_flag && pthread_create(&strm_tid, NULL, m_send_stream, (void *) &chan) )
		$LOG(STS$K_FATAL, "CID=%d : Creation streaming thread was failed -> %d", cid, errno);

	/* Looping ... waiting for something ... */
	while ( !exit_flag && ((idle_flag++) < 60) )
		for (i = 2; i = sleep(i););

	exit_flag = exit_flag ? exit_flag : STS$K_ERROR;

	status = close(chan);
	pthread_join(scan_tid, NULL);
	pthread_join(strm_tid, NULL);

	return $LOG(exit_flag, "CID=%d : Stopped, net I/O chan = %d, closesocket status = %d, idle_flag = %d", cid, chan, status, idle_flag);
}


/*
 * Interface for Hypervisor
 */
void stop_movie(int code)
{
	exit_flag = code;
}