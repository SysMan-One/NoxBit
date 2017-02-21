#define	__MODULE__	"STM-AGENT"
/*
 *++
 *
 *  ENVIRONMENT: 	Google Android
 *
 *  DESCRIPTION: 	STM-Agent module: contains implementation of process,
 *					which send stream from directory to VT
 *
 *  AUTHOR: 		Artem R. Laishev
 *
 *  CREATION DATE: 	19-OCT-2016
 *
 *  MODIFICATION HISTORY:
 *
 *	 				NONE
 *
 *--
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
static ASC 	dir = {$ASCINI("/sdcard/vcache")};	/* A dir to keep accumulated files			*/
static int 	trace = 0,                    		/* Produce extensible diagnostic output		*/
			chan = -1,                    		/* Descriptor of I/O network channel		*/
			cid = 0,                    		/* A channel id, used internally			*/
			delay = 5;							/* Delay in seconds before start streaming	*/

static OPTS optstbl[] =
{
		{$ASCINI("cid"), 	&cid, 	0, 					OPTS$K_INT},
		{$ASCINI("dir"), 	&dir, 	sizeof(dir.sts), 	OPTS$K_STR},
		{$ASCINI("trace"), 	&trace, 0, 					OPTS$K_OPT},
		{$ASCINI("chan"), 	&chan, 	0, 					OPTS$K_INT},
		{$ASCINI("delay"), 	&delay, 0, 					OPTS$K_INT},
		OPTS_NULL
};

/* Header of answer which will be sent to client
 */
static const char ans[] = {	"HTTP/1.1 200 OK" CRLF
							"Version: HTTP/1.1" CRLF
							"Content-Type: video/mp2t" CRLF
							"Accept-Ranges: bytes" CRLF
							"Cache-Control: no-cache, max-age=0" CRLF
							"Access-Control-Allow-Origin: *" CRLF
							"Expires: Mon, 17 Nov 1958 00:00:01" CRLF
							"Server: StarLet-TV/Peer-Agent/X.35/Build at " __DATE__ " " __TIME__
							CRLF CRLF
};

static int 		exit_flag,                	/* Global 'stop working' flag					*/
				idle_flag;             	 	/* A global idle flag							*/

#define IOBUFSZ			16384    			/* A size of single buffer						*/
#define	IOREADSZ		((IOBUFSZ/MPEG2TS$K_PKTSZ) * MPEG2TS$K_PKTSZ)
#define	IOBUFCNT		1024				/* A total number of buffers					*/
#define	IOTMO			1					/* I/O timeout in seconds						*/
#define	RETRYCOUNT		13
#define	MAXDEVIATION	120					/* A maximum deviation of the sequence number	*/

static struct _stm_buf                    	/* One item of Stream buffer					*/
{
	ENTRY links;							/* Left, right links, used by queue macros		*/
	int len;								/* Actual length of data in the buffer			*/
	char buf[IOBUFSZ];            			/* Buffer itself								*/
} _stm_buf_area[IOBUFCNT];					/* We declare a static buffers area				*/

static QUEUE	free_bufs = QUEUE_INITIALIZER,
				busy_bufs = QUEUE_INITIALIZER;

/* Primitives used to performs signaling
 */
static pthread_cond_t 	start_reading_sign = PTHREAD_COND_INITIALIZER,
						start_sending_sign = PTHREAD_COND_INITIALIZER;

static pthread_mutex_t 	read_mutex = PTHREAD_MUTEX_INITIALIZER,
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
int read_file(FILE *file, char *fname) {
	int status = STS$K_SUCCESS, i, *iptr, misscnt = 0;
	struct timespec stime = {0, 0}, etime = {0, 0}, delta = {IOTMO, 0};
	struct _stm_buf *sbuf = NULL;

	while (!exit_flag) {
		if (!sbuf) {
			/* Wait and get any free buffer */
			while (!exit_flag && !(1 & (status = $REMQHEAD(&free_bufs, &sbuf, &i)))) {
				/* Start waiting for <buf_delay> time interval */
				if (status = clock_gettime(CLOCK_MONOTONIC, &stime))
					$LOG(STS$K_FATAL, "CID=%d : clock_gettime() -> %d", cid, status);

				__starlet$add_time(&stime, &delta, &etime);

				pthread_mutex_lock(&read_mutex);
#ifdef HAVE_PTHREAD_COND_TIMEDWAIT_MONOTONIC
				status = pthread_cond_timedwait_monotonic_np(&start_reading_sign, &read_mutex,
															 &etime);
#else
				status = pthread_cond_timedwait(&start_reading_sign, &read_mutex, &etime);
#endif
				pthread_mutex_unlock(&read_mutex);

				if (status && (status != ETIMEDOUT))
					return exit_flag = $LOG(STS$K_FATAL, "CID=%d : pthread_cond_timedwait() -> %d",
											cid, status);
			}
		}

		if (exit_flag)
			break;

		if ((sbuf->len = fread(sbuf->buf, 1, IOREADSZ, file)) < 0)
			return $LOG(STS$K_ERROR, "CID=%d : fread() error -> %d", cid, errno);
		else if (sbuf->len < IOREADSZ) {    /* EOF */
			if ((status = $INSQTAIL(&busy_bufs, sbuf, &i)) != SS$_NORMAL)
				exit_flag = $LOG(STS$K_FATAL, "CID=%d : Insert to busy buffers pool error -> %d",
								 cid, status);

			return STS$K_SUCCESS;
		}

		/*
		 * Check a data in the buffer for a consecution of zero octets (we don't expect so in the real multimedia stream),
		 * for performance reason  stepping by 4 bytes.
		 */
		for (i = MPEG2TS$K_PKTSZ, iptr = (int *) &sbuf->buf[IOREADSZ - i * sizeof(int)];
			 i && !(*iptr); i--, iptr++);

		if (i) {
			/* Put ready buffer into the 'ready buffers pool'	*/
			if ((status = $INSQTAIL(&busy_bufs, sbuf, &i)) != SS$_NORMAL) {
				exit_flag = status = $LOG(STS$K_ERROR,
										  "CID=%d : Insert to busy buffers pool error -> %d", cid,
										  status);
				break;
			}

			/* Signaling to waiters, level:  25% / 50% / 75% /100%	*/
			if ((i == (IOBUFCNT / 4 - 1)) || (i == (IOBUFCNT / 2 - 1)) ||
				(i == (IOBUFCNT - IOBUFCNT / 4 - 1)) || (i == (IOBUFCNT - 1))) {
				if ((status = pthread_cond_signal(&start_sending_sign)))
					exit_flag = $LOG(STS$K_ERROR, "CID=%d : pthread_cond_signal() error -> %d", cid,
									 errno);
				else $IFTRACE(trace, __TFAC__
						"CID=%d : Start SENDing!!! Ready buffers count = %d", cid, i + 1);
			}

			sbuf = NULL;
			misscnt = 0;
			continue;
		}

		/*
		 * If we have got the data from the file into the two buffer and zero-bytes was took place
		 * we have to wait some time and re-read current fragment from file - but no more then RETRYCOUNT times
		 */
		if (++misscnt > RETRYCOUNT)
			return $LOG(STS$K_ERROR,
						"CID=%d : '%s' - stop reading file after %d attempts (zero-blocks).", cid,
						fname, RETRYCOUNT);

		/*
		 * Move file pointer back to previous position (before read first buffer),
		 * wait 0,5 seconds for incoming data from a network ...
		 */
		if (status = fseek(file, -sbuf->len, SEEK_CUR))
			$LOG(STS$K_ERROR, "CID=%d : fseek() -> %d, error -> %d", cid, status, errno);

		$LOG(STS$K_WARN, "CID=%d : '%s' - waiting %d seconds ... (%d/%d)", cid, fname, IOTMO,
			 misscnt, RETRYCOUNT);

		/* Sleep ... and wait that new data will be received and stored in the file ...*/
		for (i = IOTMO; i = sleep(i););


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
void *read_stream(void *arg)
{
DIR *dir;
struct dirent *dent;
char *dirname = (char *)arg, fname[NAME_MAX], fname2[NAME_MAX] = {0};
ASC fileMask;
FILE *file;
struct stat sb, __sb2 = {0};
int length, fd, wd, status, i, n_sz = sizeof(struct inotify_event);
char n_buf[n_sz + NAME_MAX + 1];
struct inotify_event *event;
struct pollfd pfd = {0, POLLIN, 0};
unsigned fseq = 0;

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

	/* Save path to the directory with torrent files with specified content_id and open it */
	if ( !(dir = opendir(dirname)) )
	{
		exit_flag = $LOG(STS$K_FATAL, "CID=%d : Opening directory '%s' failure -> %d", cid, dirname, errno);
		pthread_exit(0);
	}

	$ASCLEN(&fileMask) = sprintf($ASCPTR(&fileMask), "%d---", cid);

	/* Looking for a latest stream file for the <CID> */
	while ( dent = readdir(dir) )
	{
		/* Looking for <cid>*.dat files */
		if ( !strstr(dent->d_name, ".dat") || strncasecmp(dent->d_name, $ASCPTR(&fileMask), $ASCLEN(&fileMask)) )
			continue;

		sprintf(fname, "%s" __PATH_SEPARATOR_S "%s", dirname, dent->d_name);

		if ( stat(fname, &sb) )
		{
			$LOG(STS$K_ERROR, "CID=%d : stat('%s') -> %d", cid, fname, errno);
			continue;
		}

		/* Is the current file oldest then previous ? */
		if ( sb.st_mtime < __sb2.st_mtime )
			continue;

		/* Store status block of the current file */
		__sb2 = sb;
		strcpy(fname2, fname);
	}

	closedir(dir);

	/* Open next file in directory */
	if ( fname2[0] && (file = fopen(fname2, "rb")) )
	{
		if ( 2 == sscanf(fname2, "%d---%d.dat", &fseq, &fseq) )
			$LOG(STS$K_INFO, "CID=%d : '%s', Seq. No = %d", cid, fname, fseq);

		$LOG(STS$K_INFO, "CID=%d : Start transferring '%s', idle_flag = %d", cid, fname, idle_flag);
		idle_flag = 0;

		if ( (read_file(file, fname) != STS$K_SUCCESS) && errno )
			$LOG(STS$K_ERROR, "CID=%d : Error while reading from file '%s' -> %d", cid, fname, errno);

		fclose(file);
		$LOG(STS$K_INFO, "CID=%d : Transferring '%s' finished", cid, fname);
	}
	else
	{
		$LOG(STS$K_INFO, "CID=%d : Delay %d sec ... ", cid, delay);
		sleep(delay);
	}

	$LOG(STS$K_INFO, "CID=%d : Start waiting new files ...", cid);

	/* Now we start reading files by using inotify */
	while ( !exit_flag )
	{
		/* Wait for file event ... */
		if ( (status = poll(&pfd, 1, 1000)) <= 0 )
		{
			if ( status < 0 )
				$LOG(STS$K_ERROR, "CID=%d : poll() error -> %d", cid, errno);
			continue;
		}

		/* Read data from buffer, reset idle loops counter */
		length = read(fd, &n_buf[0], sizeof(n_buf));

		/* If caught few notifies */
		for (i = 0; (i < length) && !exit_flag; i += n_sz + event->len)
		{
			event = (struct inotify_event *) &n_buf[i];

			/* Skip files with another content_id`s and any types exclude *.dat */
			if ( !strstr(event->name, ".dat") || strncasecmp(event->name, $ASCPTR(&fileMask), $ASCLEN(&fileMask)) )
				continue;

			/* Check file sequence */
			if ( (2 == sscanf(event->name, "%d---%d", &status, &status)) && !(status == fseq) )
			{
				if (!$ISINRANGE(status, fseq - MAXDEVIATION, fseq + MAXDEVIATION))
				{
					/* A sequence of the new file is out of range - we need to resynchronizing */
					$LOG(STS$K_WARN, "CID=%d : %d out of range [%d %; %d], reset sequence %d to = %d",
						 cid, status, fseq - MAXDEVIATION, fseq + MAXDEVIATION, fseq, status);

					fseq = status;
				}
				else if ( fseq > status )
				{
					$LOG (STS$K_ERROR, "CID=%d : %d out of sequence (expected > %u)", cid, status, fseq);
					continue;
				}
				else
				{
					$LOG(STS$K_INFO, "CID=%d : Current Seq. No = %d, new Seq. No = %d", cid, fseq, status);
					fseq = status;
				}
			}
			else if ( fseq == status )
				continue;

			/* Open next file in directory */
			sprintf(fname, "%s" __PATH_SEPARATOR_S "%s", dirname, event->name);
			if ( !(file = fopen(fname, "rb")) )
			{
				$LOG(STS$K_ERROR, "CID=%d : Opening file '%s' failure -> %d", cid, fname, errno);
				continue;
			}

			/* Reading file to stream buffer */
			$LOG(STS$K_INFO, "CID=%d : Start transferring '%s', idle_flag = %d", cid, fname, idle_flag);
			idle_flag = 0;
			if ( (read_file(file, fname) != STS$K_SUCCESS) && errno )
				$LOG(STS$K_ERROR, "CID=%d : Reading from file '%s' failure -> %d", cid, fname, errno);

			fclose(file);
			$LOG(STS$K_INFO, "CID=%d : Transferring '%s' finished.", cid, fname);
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
void *send_stream(void *arg)
{
int status = 0, i, client_sock = *(int *) arg;
struct timespec stime = {0, 0}, etime = {0, 0}, delta = {IOTMO, 0};
struct _stm_buf *sbuf = NULL;
struct pollfd pfd = {client_sock, POLLOUT, 0};

	$LOG(STS$K_SUCCESS, "CID=%d : Start sending video data on net I/O chan = %d ...", cid, client_sock);

	/* Send HTTP's header of answer to client */
	if ( send(client_sock, ans, sizeof(ans) - 1, 0) != (sizeof(ans) - 1 ) )
	{
		exit_flag = $LOG(STS$K_ERROR, "CID=%d : Error while sending answer header to client -> %d", cid, errno);
		pthread_exit(0);
	}

	/* Start sending video stream */
	while ( !exit_flag )
	{
		/* Wait and get chunk/portion of data from stream buffer */
		while ( !exit_flag && ($REMQHEAD(&busy_bufs, &sbuf, &i) != SS$_NORMAL) )
		{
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
int start_agent(int argc, char *argv[])
{
int status, i;
pthread_t scan_tid, strm_tid;
struct _stm_buf *sbuf = NULL;

	/* Process command line arguments */
	__starlet$getparams(argc, argv, optstbl);
	if ( trace )
		__starlet$showparams(optstbl);

	$LOG(STS$K_INFO, "CID=%d : Started, net I/O chan = %d", cid, chan);
	exit_flag = 0;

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
	if ( pthread_create(&scan_tid, NULL, read_stream, (void *) $ASCPTR(&dir)) )
		exit_flag = $LOG(STS$K_FATAL, "CID=%d : Creation scanning thread was failed -> %d", cid, errno);

	/* Start streaming thread */
	if ( !exit_flag && pthread_create(&strm_tid, NULL, send_stream, (void *) &chan) )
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
void stop_agent(int code)
{
	exit_flag = code;
}