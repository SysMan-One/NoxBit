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
 *	 8-OCT-2015	RRL	Some cosmetic changes.
 *	19-NOV-2015	RRL	Socket decsriptor now is -chan=<socket descriptor>;
 *				some code cleanuping and reorganizing.
 *	21-NOV-2015	RRL	Stop process execution in case of 13 idle loops.
 *	25-NOV-2015	RRL	Corrected buffers counter computation in the "ready buffers count" trace messages;
 *				added -log=<logfile> option.
 *	27-SEP-2016	ARL	Back port from Windows
 *
 *--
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


/*
 * Defines and includes for enable extend trace and logging
 */
#define		__TRACE__		/* Enable $TRACE facility macro				*/
#define		_DEBUG			/* Turn ON additional debuging output of the $LOG	*/

#define		__FAC__	"AGENT"		/* Enable empty FAC prefix				*/
#define		__TFAC__ "AGENT: "	/* Special prefix for $TRACE				*/
#include	"StarLet.h"		/* Trace and logging utils				*/

/* Global configuration parameters  */
ASC	dir = {$ASCINI("/tmp/vcache")}; /* A directory to keep accumulated files	*/
int	trace = 0,			/* Produce extensible diagnostic output		*/
	chan = -1,			/* Descriptor of I/O network channel		*/
	cid = 0,			/* A channel id, used internally		*/
	delay = 0;			/* Delay in seconds before start streaming	*/

OPTS optstbl [] =
{
	{$ASCINI("cid"),	&cid,	0,			OPTS$K_INT},
	{$ASCINI("dir"),	&dir,	sizeof(dir.sts),	OPTS$K_STR},
	{$ASCINI("trace"),	&trace,	0,			OPTS$K_INT},
	{$ASCINI("chan"),	&chan,	0,			OPTS$K_INT},
	{$ASCINI("delay"),	&delay,	0,			OPTS$K_INT},

	OPTS_NULL
};

const int optslen = sizeof(optstbl) / sizeof(optstbl[0]);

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
 * Header of answer which will be sent to client
 */
static const char ans[] = {	"HTTP/1.1 200 OK\r\n"
				"Version: HTTP/1.1\r\n"
				//"Content-Type: application/octet-stream\r\n"
				"Content-Type: video/mp2t\r\n"
				"Accept-Ranges: bytes\r\n"
				"Cache-Control: no-cache, max-age=0\r\n"
				"Expires: Mon, 17 Nov 1958 00:00:01\r\n"
				"Server: StarLet-TV/Peer-Agent/X.01/Build at " __DATE__ " " __TIME__ "\r\n"
				"\r\n"
			  };

pid_t	pid;				/* pid of process				*/
int	exit_flag, 			/* Global 'stop working' flag			*/
	idle_flag;			/* A global idle flag				*/

#define	IOBUFSZ		4096		/* A size of single buffer			*/
#define	IOBUFCNT	1024		/* A total number of buffers			*/
#define	IOTMO		1		/* I/O timeout in milliseconds			*/
#define	RETRYCOUNT	3
#define	MAXDEVIATION	120		/* A maximum deviation of the sequence number	*/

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

pthread_mutex_t read_mutex = PTHREAD_MUTEX_INITIALIZER,
		send_mutex = PTHREAD_MUTEX_INITIALIZER;

/*
 * Output usage syntax
 */
int usage ()
{
	puts(_usage);
	return STS$K_WARN;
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
int read_stream_file(FILE *file, char *fname)
{
int status = STS$K_SUCCESS, i, *iptr, misscnt = 0;
struct	timespec stime = {0, 0}, etime = {0, 0}, delta = {IOTMO, 0};
struct _stm_buf	*sbuf = NULL;

	while ( !exit_flag )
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
					$LOG(STS$K_FATAL, "CID=%d : clock_gettime() -> %d", cid, status);

				__starlet$add_time (&stime, &delta, &etime);

				pthread_mutex_lock(&read_mutex);
				status = pthread_cond_timedwait(&start_reading_sign, &read_mutex, &etime);
				pthread_mutex_unlock(&read_mutex);

				if ( status && (status != ETIMEDOUT) )
					return exit_flag = $LOG(STS$K_FATAL, "CID=%d : pthread_cond_timedwait() -> %d", cid, status);
			}
		}

		if ( exit_flag )
			break;


		if ( (sbuf->len = fread(sbuf->buf, 1, IOBUFSZ, file)) < 0 )
			return $LOG(STS$K_ERROR, "CID=%d : fread() error -> %d", cid, errno);
		else if ( sbuf->len < IOBUFSZ )
		{	/* EOF */
			if ( (status = $INSQTAIL(&busy_bufs, sbuf, &i)) != SS$_NORMAL )
				exit_flag = $LOG(STS$K_FATAL, "CID=%d : Insert to busy buffers pool error -> %d", cid, status);

			return STS$K_SUCCESS;
		}

		/*
		 * Check a data in the buffer for a consecution of zero octets (we don't expect so in the real multimedia stream),
		 * for performance reason  stepping by 4 bytes.
		 */
		for (i = 64, iptr = (int *) &sbuf->buf[IOBUFSZ - i*sizeof(int)]; i && !(*iptr); i--, iptr++);

		if ( i )
		{
			/* Put ready buffer into the 'ready buffers pool'	*/
			if ( (status = $INSQTAIL(&busy_bufs, sbuf, &i)) != SS$_NORMAL )
			{
				exit_flag = status = $LOG(STS$K_ERROR, "CID=%d : Insert to busy buffers pool error -> %d", cid, status);
				break;
			}

			/* Signaling to waiters, level: 1 / 25% / 50% / 75% /100%	*/
			if ( !i || (i == (IOBUFCNT/4-1)) || (i == (IOBUFCNT/2-1)) || (i == (IOBUFCNT-IOBUFCNT/4-1)) || (i == (IOBUFCNT-1)) )
			{
				if ( (status = pthread_cond_signal(&start_sending_sign)) )
					exit_flag = $LOG(STS$K_ERROR, "CID=%d : pthread_cond_signal() error -> %d", cid, errno);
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
		if ( status = fseek(file, -sbuf->len, SEEK_CUR) )
			$LOG(STS$K_ERROR, "CID=%d : fseek() -> %d, error -> %d", cid, status, errno);

		$LOG(STS$K_WARN, "CID=%d : '%s' - waiting %d seconds ... (%d/%d)", cid, fname, IOTMO, misscnt, RETRYCOUNT);

		for ( i = IOTMO; i = sleep(i);  ); /* Sleep ... and wait that new data will be received and stored in the file ...*/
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
void* read_stream(void *arg)
{
DIR     *dir;
struct  dirent *dent;
char    *dirname = (char*)arg, fname[NAME_MAX], fname2[NAME_MAX] = {0};
ASC	fileMask;
FILE    *file;
struct stat	sb, __sb2 = {0};
int	length, fd, wd, status, i, n_sz = sizeof(struct inotify_event);
char	n_buf[n_sz + NAME_MAX + 1];
struct	inotify_event *event;
struct	pollfd pfd = {0, POLLIN, 0};
unsigned fseq = 0;

	$LOG(STS$K_SUCCESS, "CID=%d : Start scanning thread for '%s' ...", cid, $ASCPTR(&dir));

	/*
	 * Init inotify and add watching
	 */
	if ( (fd = inotify_init()) == -1 )
	{
		$LOG(exit_flag = STS$K_FATAL, "CID=%d : inotify_init() failure -> %d", cid, errno);
		return NULL;

	}
	$IFTRACE(trace, __TFAC__ "CID=%d : Inotify initialized, fd = %d", cid, fd);

	if ( (wd = inotify_add_watch(fd, dirname, /*IN_CREATE | IN_MOVED_TO |*/ IN_CLOSE_WRITE)) == -1 )
	{
		$LOG(exit_flag = STS$K_FATAL, "CID=%d : inotify_add_watch() failure -> %d", cid, errno);
		return	NULL;
	}
	pfd.fd = fd;
	$IFTRACE(trace, __TFAC__ "CID=%d : Inotify registered, pfd.fd = %d", cid, pfd.fd);

	/* Save path to the directory with torrent files with specified content_id and open it */
	if ( !(dir = opendir(dirname))  )
	{
		$LOG(exit_flag = STS$K_FATAL, "CID=%d : Opening directory '%s' failure -> %d", cid, dirname, errno);
		return NULL;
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
	if ( fname2[0] && (file = fopen(fname2, "rb")) )
	{
		if ( 2 == sscanf(fname[2], "%d---%d.dat", &fseq, &fseq) )
			$LOG(STS$K_INFO, "CID=%d : '%s', Seq. No = %d", cid, fname, fseq);

		$LOG(STS$K_INFO, "CID=%d : Start transferring '%s', idle_flag = %d", cid, fname, idle_flag);
		idle_flag = 0;

		if ( read_stream_file(file, fname) != STS$K_SUCCESS )
			$LOG(STS$K_ERROR, "CID=%d : Error while reading from file '%s' -> %d", cid, fname, errno);

		fclose(file);
		$LOG(STS$K_INFO, "CID=%d : Transferring '%s' finished", cid, fname);
	}

	else
	{
		$LOG(STS$K_INFO, "CID=%d : Delay %d sec ... ", cid, delay);
		sleep(delay * 1000);
	}

	$LOG(STS$K_INFO, "CID=%d : Start waiting new files ...", cid);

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

			/*
			 * Skip files with another content_id`s and any types exclude *.dat
			 */
			if ( !strstr(event->name, ".dat") || strncasecmp(event->name, $ASCPTR(&fileMask), $ASCLEN(&fileMask)) )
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

			/*
			 * Open next file in directory
			 */
			sprintf(fname, "%s" __PATH_SEPARATOR_S "%s", dirname, event->name);
			if ( !(file = fopen(fname, "rb")) )
			{
				$LOG(STS$K_ERROR, "CID=%d : Opening file '%s' failure -> %d", cid, fname, errno);
				continue;
			}

			/*
			 *  Reading file to stream buffer
			 */
			$LOG(STS$K_INFO, "CID=%d : Start transferring '%s', idle_flag = %d", cid,  fname, idle_flag);
			idle_flag = 0;
			if ( read_stream_file(file, fname) == STS$K_ERROR )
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

	return	NULL;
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
void* send_stream(void *arg)
{
int status = 0, i, client_sock = *(int*)arg;
struct	timespec stime = {0, 0}, etime = {0, 0}, delta = {IOTMO, 0};
struct _stm_buf	*sbuf = NULL;

	$LOG(STS$K_SUCCESS, "CID=%d : Start sending video data on net I/O chan = %d ...", cid, client_sock);

	/*
	 * Send HTTP's header of answer to client
	 */
	if ( (status = send(client_sock, ans, sizeof(ans)-1, 0)) != (sizeof(ans)-1) )
	{
		exit_flag = $LOG(STS$K_ERROR, "CID=%d : Error while sending answer header to client -> %d", cid, errno);
		return NULL;
	}

	/*
	 * Start sending video stream
	 */
	while ( !exit_flag )
	{
		/*
		 * Wait and get chunk/portion of data from stream buffer
		 */
		while ( !exit_flag && ($REMQHEAD(&busy_bufs, &sbuf, &i) != SS$_NORMAL) )
		{
			/*
			 * Start waiting for <buf_delay> time interval.
			 */
			if ( status = clock_gettime(CLOCK_MONOTONIC, &stime) )
				$LOG(STS$K_ERROR, "CID=%d : clock_gettime() -> %d", cid, status);

			__starlet$add_time(&stime, &delta, &etime);

			pthread_mutex_lock(&send_mutex);
			status = pthread_cond_timedwait(&start_sending_sign, &send_mutex, &etime);
			pthread_mutex_unlock(&send_mutex);

			if ( status && (status != ETIMEDOUT) )
			{
				exit_flag = $LOG(STS$K_ERROR, "CID=%d : pthread_cond_timedwait() -> %d", cid, status);
				return NULL;
			}
		}

		if ( exit_flag )
			break;

		/*
		 * Send buffer to Video terminal
		 */
		if ( sbuf->len != (status = send(client_sock, sbuf->buf, sbuf->len, 0)) )
		{
			$LOG(STS$K_INFO, "CID=%d : Stream sending stopped, error code -> %d", cid, (status = errno));
			( !errno ) ? (exit_flag = STS$K_SUCCESS) : (exit_flag = STS$K_ERROR);
			break;
		}

		/*
		 * Return buffer to free buffers pool
		 */
		if ( (status = $INSQTAIL(&free_bufs, sbuf, &i)) != SS$_NORMAL )
		{
			exit_flag = $LOG(STS$K_ERROR, "CID=%d : Insert to busy buffers pool error -> %d", cid, status);
			break;
		}

		/*
		 * Number of free buffers 50% / 75% / 90% / 100% - send signal
		 */
		if ( (i == (IOBUFCNT/2-1)) || (i == (IOBUFCNT-IOBUFCNT/4-1)) || (i == (IOBUFCNT-IOBUFCNT/10-1)) || (i == (IOBUFCNT-1)) )
		{
			if ( (status = pthread_cond_signal(&start_reading_sign)) )
				exit_flag = $LOG(STS$K_FATAL, "CID=%d : pthread_cond_signal() -> %d", cid, status);
			else $IFTRACE(trace, __TFAC__ "CID=%d : Start READing!!! Ready buffers count = %d", cid, i+1);
		}
	}

	if ( (status = pthread_cond_signal(&start_reading_sign)) )
		$LOG(STS$K_FATAL, "CID=%d : pthread_cond_signal() -> %d", cid, status);

	$LOG(exit_flag, "CID=%d : Streaming thread %d was stopped", cid, client_sock);
	return	NULL;
}


/*
 * Main function: start scanning and streaming threads
 */
int main (int argc, char *argv[])
{
int status, i;
pthread_t scan_tid, strm_tid;
pthread_condattr_t condattr;

	/*
	 * Parse arguments
	 */
	if ( argc < 2 )
		return usage();

	/*
	 * Process command line arguments
	 */
	__starlet$getparams(argc, argv, optstbl);
	__starlet$showparams(optstbl);

	$LOG(STS$K_INFO, "CID=%d : Started, net I/O chan = %d", cid, chan);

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
	if ( status = pthread_create(&scan_tid, NULL, read_stream, (void*)$ASCPTR(&dir)) )
	{
		close(chan);
		return $LOG(STS$K_FATAL, "CID=%d : Creation scanning thread was failed -> %d, errno = %d", cid, status, errno);
	}

	/*
	 * Start streaming thread
	 */
	if ( status = pthread_create(&strm_tid, NULL, send_stream, (void*)&chan) )
	{
		close(chan);
		return $LOG(STS$K_FATAL, "CID=%d : Creation streaming thread was failed -> %d, errno = %d", cid, status, errno);
	}

	/* Looping ... waiting for something ... */
	while ( !exit_flag && ((idle_flag++)  < 60) )
		for (i = 3; i = sleep(i); );

	exit_flag = exit_flag ? exit_flag : idle_flag;

	pthread_join(strm_tid, NULL);
	pthread_join(scan_tid, NULL);

	status = close(chan);

	return $LOG(STS$K_INFO,  "CID=%d : Stopped, net I/O chan = %d, closesocket status = %d, exit_flag = %d", cid, chan, status, exit_flag);
}
