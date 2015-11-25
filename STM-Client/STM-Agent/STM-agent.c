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
 *	24-NOV-2015	ARL	scan_dir() -> idleloops = 0 move inside notifies processing loop,
 *				because we catch all notifies and some of them could be unwanted
 *	25-NOV-2015	RRL	Corrected buffers counter computation in the "ready buffers count" trace messages;
 *				added -log=<logfile> option.
 *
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
 * Defines and icnludes for enable extend trace and logging
 */
#define		__TRACE__		/* Enable $TRACE facility macro				*/
#define		_DEBUG			/* Turn ON additional debuging output of the $LOG	*/
#define		__FAC__	"AGENT"		/* Enable empty FAC prefix				*/
#define		__TFAC__ "AGENT: "	/* Special prefix for $TRACE				*/
#include	"StarLet.h"		/* Trace and logging utils				*/
#include	"STM-RPC/STM_Reqs.h"

/*
 * Declarations for use command line arguments
 */
struct	_runp				/* Configuration vector */
{
	ASC		log,		/* Log file name					*/
			cid,		/* A channel id string, used internaly			*/
			dir;		/* A directory root to keep accumulated files		*/
	unsigned int	trace;		/* Produce extensible diagnostic output			*/
	int		sd;		/* Socket descriptor					*/
}
runp =
{
		{0},			/* STDOUT is default output device			*/
		{$ASCINI("StarLet")},
		{$ASCINI("/tmp/torrent")},
		0,
		-1
};

OPTS optstbl [] =
{
	{$ASCINI("log"),	&runp.log,	sizeof(runp.log.sts),	OPTS$K_STR},
	{$ASCINI("cid"),	&runp.cid,	sizeof(runp.cid.sts),	OPTS$K_STR},
	{$ASCINI("dir"),	&runp.dir,	sizeof(runp.dir.sts),	OPTS$K_STR},
	{$ASCINI("trace"),	&runp.trace,	sizeof(runp.trace),	OPTS$K_OPT},
	{$ASCINI("chan"),	&runp.sd,	sizeof(runp.sd),	OPTS$K_INT},
	OPTS_NULL
};

const int optslen = sizeof(optstbl) / sizeof(optstbl[0]);

const char _usage [] =
{
	"STM-Agent	<options list>\n"
	"  options:	-dir		- where were store temp files\n"
//	"		-cid		- for internal use\n"
	"		-trace		- additional tracing\n"
	"		-sd=<sd>	"
	"example:	-dir=/tmp -trace=1\n"


};

/*
 * Header of answer which will be sent to client
 */
static const char ans[] = {	"HTTP/1.1 200 OK\r\n"
				"Version: HTTP/1.1\r\n"
				"Content-Type: application/octet-stream\r\n"
				"\r\n"
			  };

pid_t	pid, ppid;			/* pid of process and parent pid		*/
char	content_id[STMS_K_MAXCIDLEN];	/* content_id					*/

int	exit_flag;			/* Global 'stop working' flag			*/

#define	IOBUFSZ		4096		/* A size of single buffer			*/
#define	IOBUFCNT	4096		/* A total number of buffers			*/
#define NBUFCNT		128		/* A total number of network output buffers	*/
#define	IOTMO		1		/* I/O timeout in seconds			*/

struct _stm_buf				/* One item of Stream buffer			*/
{
	ENTRY	links;			/* Left, right links, used by queue macros	*/
	int	len;			/* Actual length of data in the buffer		*/
	int	ref;			/* Count of reference				*/
	char buf[IOBUFSZ];		/* Buffer itself				*/
} _stm_buf_area[IOBUFCNT];		/* We declare a static buffers area		*/

QUEUE	free_bufs = QUEUE_INITIALIZER,
	busy_bufs = QUEUE_INITIALIZER;

		/* Primitives used to performs signaling	*/
pthread_cond_t	start_reading_sign,
		start_sending_sign;

/*
 * Output usage sintaxis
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
int read_stream(FILE *file)
{
int	status = 0, count;
struct	timespec stime = {0, 0}, etime = {0, 0}, delta = {IOTMO, 0};
struct _stm_buf	*sbuf;
pthread_mutex_t read_mutex = PTHREAD_MUTEX_INITIALIZER;

	while ( !exit_flag )
	{
		/*
		* Wait and get any free buffer
		*/
		while ( $REMQHEAD(&free_bufs, &sbuf, &count) != SS$_NORMAL )
		{
			/*
			 * Start waiting for <buf_delay> time interval.
			 */
			if ( status = clock_gettime(CLOCK_MONOTONIC, &stime) )
				$LOG(STS$K_ERROR, "clock_gettime -> %d", status);

			__starlet$add_time (&stime, &delta, &etime);

			pthread_mutex_lock(&read_mutex);
			status = pthread_cond_timedwait(&start_reading_sign, &read_mutex, &etime);
			pthread_mutex_unlock(&read_mutex);

			if ( status && (status != ETIMEDOUT) )
			{
				status = $LOG( STS$K_ERROR, "pthread_cond_timedwait() -> %d", status);
				break;
			}
			else if ( status != ETIMEDOUT )
				$TRACE(__TFAC__ "[%d/%s] : Wake-up on 'start READing!!!' signal", pid, $ASCPTR(&runp.cid));
		}

		/*
		 * Try to read a next portion into the buffer
		 */
		if ( (sbuf->len = fread(sbuf->buf, 1, IOBUFSZ, file)) < 0 )
		{
			$INSQHEAD(&free_bufs, sbuf, &count);
			status = $LOG(STS$K_ERROR, "[%d/%s] : fread() error : %s", pid, $ASCPTR(&runp.cid), strerror(errno));
			break;
		}
		else if ( !sbuf->len ) /* EOF ? Return buffer into the pool */
		{
			$INSQHEAD(&free_bufs, sbuf, &count);
			status = STS$K_SUCCESS;
			break;
		}
		else /* Data read, copy to busy buffers pool */
		{
			if ( (status = $INSQTAIL(&busy_bufs, sbuf, &count)) != SS$_NORMAL )
			{
				status = $LOG( STS$K_ERROR, "[%d/%s] : Insert to busy buffers pool error : %d", pid, $ASCPTR(&runp.cid), status);
				break;
			}

			/*
			 * Number of busy buffers is 12.5% / 25% / 50% / 75% / 100%
			 */
			if ( (count == IOBUFCNT/8) || (count == IOBUFCNT/4) || (count == IOBUFCNT/2) || (count == (IOBUFCNT - 1)) )
			{
				if ( (status = pthread_cond_signal(&start_sending_sign)) )
				{
					status = $LOG( STS$K_ERROR, "[%d/%s] : pthread_cond_signal() error : %d", pid, $ASCPTR(&runp.cid), status);
					break;
				}
				else $TRACE(__TFAC__ "[%d/%s] : Start SENDing!!! Ready buffers count  = %d.",
							pid, $ASCPTR(&runp.cid), count);
			}
		}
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
void* scan_dir (void *arg)
{
DIR     *dir;
struct  dirent *dent;
char    *dirname = (char*)arg, fname[NAME_MAX], fname2[NAME_MAX] = {0};
FILE    *file;
struct stat	sb, __sb2 = {0};
int	length, fd, wd, status, i, n_sz = sizeof(struct inotify_event);
char	n_buf[n_sz + NAME_MAX + 1], buf [32], *cp;
struct	inotify_event *event;
struct	pollfd pfd = {0, POLLIN, 0};
unsigned fseq = 0, idleloops;

	$LOG(STS$K_SUCCESS, "[%d/%s] : Starting scanning for dir '%s' ...", pid, $ASCPTR(&runp.cid), $ASCPTR(&runp.dir));

	/*
	 * Init inotify and add watching
	 */
	if ( (fd = inotify_init()) == -1 )
	{
		$LOG(exit_flag = STS$K_ERROR, "[%d/%s] : inotify_init() failure : %s", pid, $ASCPTR(&runp.cid), dirname, strerror(errno));
		return NULL;

	}
	$TRACE(__TFAC__ "[%d/%s] : Inotify initialized, fd = %d", pid, $ASCPTR(&runp.cid), fd);

	if ( (wd = inotify_add_watch(fd, dirname, /*IN_CREATE | IN_MOVED_TO |*/ IN_CLOSE_WRITE)) == -1 )
	{
		$LOG(exit_flag = STS$K_FATAL, "[%d/%s] : inotify_add_watch() failure -> %s", pid, $ASCPTR(&runp.cid), strerror(errno));
		return	NULL;
	}
	pfd.fd = fd;
	$TRACE(__TFAC__ "[%d/%s] : Inotify registered, pfd.fd = %d", pid, $ASCPTR(&runp.cid), pfd.fd);

	/* Save path to the directory with torrent files with specified content_id and open it */
	if ( !(dir = opendir(dirname))  )
	{
		$LOG(exit_flag = STS$K_ERROR, "[%d/%s] : Opening directory '%s' failure : %s", pid, $ASCPTR(&runp.cid), dirname, strerror(errno));
		return NULL;
	}

	/* Looking for a latest stream file for the <CID> */
	while ( dent = readdir(dir) )
	{
		/* Looking for <cid>*.dat files */
		if ( !strstr(dent->d_name, ".dat") || strncasecmp(dent->d_name, $ASCPTR(&runp.cid), $ASCLEN(&runp.cid)) )
			continue;

		sprintf(fname, "%s" __PATH_SEPARATOR_S "%s", dirname, dent->d_name);

		if ( stat(fname, &sb) )
		{
			$LOG(STS$K_ERROR, "[%d/%s] : stat('%s') -> %d", pid, $ASCPTR(&runp.cid), fname, errno);
			continue;
		}

		/* * Is the current file oldest then previous ? */
		if (  sb.st_mtime < __sb2.st_mtime )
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
	if ( fname2[0] )
	{

		if ( cp = strstr(fname2, "---") )
		{
			if ( sscanf(cp, "---%08[^\n.]", buf) )
				fseq = atoi(buf);

			$TRACE(__TFAC__ "[%d/%s] : '%s', Seq. No = %d", pid, $ASCPTR(&runp.cid), fname2, fseq);
		}

		if ( !(file = fopen(fname2, "rb"))  )
			$LOG(STS$K_ERROR, "[%d/%s] : Opening file '%s' failure : %s", pid, $ASCPTR(&runp.cid), fname2, strerror(errno));
		else
		{
			$TRACE(__TFAC__ "[%d/%s] : Opened '%s'", pid, $ASCPTR(&runp.cid),  fname2);

			if ( read_stream(file) == STS$K_ERROR )
				$LOG(STS$K_ERROR, "[%d/%s] : Error while reading from file '%s' : %s", pid, $ASCPTR(&runp.cid), fname2, strerror(errno));

			fclose(file);
			$TRACE(__TFAC__ "[%d/%s] : Closed '%s'", pid, $ASCPTR(&runp.cid), fname2);
		}
	}

	/*
	 * Now we start reading files by using inotify
	 */
	for (idleloops = 0; !exit_flag && (idleloops < 13); )
	{
		/* Wait for file event ... */
		if( (status = poll(&pfd, 1, 13 * 1000)) <= 0 )
		{
			if ( status < 0 )
				$LOG(STS$K_ERROR, "[%d/%s] : poll() error : %s", pid, $ASCPTR(&runp.cid), strerror(errno));


			idleloops++;


			continue;
		}

		/*
		 * Read data from buffer, reset idle loops counter
		 */
		length = read(fd, &n_buf[0], sizeof(n_buf));

		/*
		 * If cought few notifies
		 */
		for (i = 0; (i < length) && !exit_flag; i += n_sz + event->len)
		{
			event = (struct inotify_event*)&n_buf[i];

			/*
			 * Skip files with another content_id`s and any types exclude *.dat
			 */
			if ( !strstr(event->name, ".dat") || strncasecmp(event->name, $ASCPTR(&runp.cid), $ASCLEN(&runp.cid)) )
				continue;

			idleloops = 0;

			if ( cp = strstr(event->name, "---") )
			{
				if ( sscanf(cp, "---%08[^\n.]", buf) )
				{
					$TRACE(__TFAC__ "[%d/%s] : Current Seq. No = %d, new Seq. No = %s", pid, $ASCPTR(&runp.cid), fseq, buf);

					if ( fseq > atoi(buf) )
					{
						$LOG (STS$K_ERROR, "[%d/%s] : '%s' out of sequence (expected > %u)", pid, $ASCPTR(&runp.cid), buf, fseq);
						continue;
					}
					else	fseq = atoi(buf);
				}
			}

			/*
			 * Open next file in directory
			 */
			sprintf(fname, "%s" __PATH_SEPARATOR_S "%s", dirname, event->name);
			if ( !(file = fopen(fname, "rb")) )
			{
				$LOG(STS$K_ERROR, "[%d/%s] : Opening file '%s' failure : %s", pid, $ASCPTR(&runp.cid), fname, strerror(errno));
				continue;
			}

			/*
			 *  Reading file to stream buffer
			 */
			$TRACE(__TFAC__ "[%d/%s] : File '%s' is opened.", pid, $ASCPTR(&runp.cid), fname);
			if ( read_stream(file) == STS$K_ERROR )
				$LOG(STS$K_ERROR, "[%d/%s] : Reading from file '%s' failure : %s", pid, $ASCPTR(&runp.cid), fname, strerror(errno));

			fclose(file);
			$TRACE(__TFAC__ "[%d/%s] : File '%s' is closed.", pid, $ASCPTR(&runp.cid), fname);
		}
	}

	inotify_rm_watch(fd, wd);
	close(fd);

	exit_flag = $LOG(STS$K_INFO, "[%d/%s] : Scanning thread for '%s' was stopped, status = %d, exit_flag = %d, after %d idle loops",
		pid, $ASCPTR(&runp.cid), dirname, status, exit_flag, idleloops);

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
 *	arg - pointer to socket descriptor of client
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
int status, count;
struct	timespec stime = {0, 0}, etime = {0, 0}, delta = {IOTMO, 0};
pthread_mutex_t read_mutex = PTHREAD_MUTEX_INITIALIZER;
struct _stm_buf	*sbuf;

	$LOG(STS$K_SUCCESS, "[%d/%s] : Start sending videodata on net I/O chan=%d ...", pid, $ASCPTR(&runp.cid), runp.sd);

	/*
	 * Set netwotk buffer size, keep-alive
	 */
	count = IOBUFSZ * NBUFCNT;
	if ( setsockopt(runp.sd, SOL_SOCKET, SO_SNDBUF, &count, sizeof(count)) == -1 )
		$LOG(STS$K_ERROR, "[%d/%s] : Set option SO_SNDBUF failed : %s", pid, $ASCPTR(&runp.cid), strerror(errno));

	if ( setsockopt(runp.sd, SOL_SOCKET, SO_KEEPALIVE, &count, sizeof(count)) == -1 )
		$LOG(STS$K_ERROR, "[%d/%s] : Set option SO_KEEPALIVE failed : %s", pid, $ASCPTR(&runp.cid), strerror(errno));

	/*
	 * Send HTTP's header of answer to client
	 */
	if ( send(runp.sd, ans, sizeof(ans), 0) !=  sizeof(ans) )
	{
		close(runp.sd);
		exit_flag = $LOG(STS$K_ERROR, "[%d/%s] : Error while sending answer header to client : %s", pid, $ASCPTR(&runp.cid), strerror(errno));
	}

	/*
	 * Start sending video stream
	 */
	while ( !exit_flag )
	{
		/*
		 * Wait and get chunk/portion of data from stream buffer
		 */
		while ( ($REMQHEAD(&busy_bufs, &sbuf, &count) != SS$_NORMAL) && !exit_flag )
		{
			/*
			 * Start waiting for <buf_delay> time interval.
			 */
			if ( status = clock_gettime(CLOCK_MONOTONIC, &stime) )
				$LOG(STS$K_ERROR, "clock_gettime -> %d", status );

			__starlet$add_time (&stime, &delta, &etime);

			pthread_mutex_lock(&read_mutex);
				status = pthread_cond_timedwait(&start_sending_sign, &read_mutex, &etime);
			pthread_mutex_unlock(&read_mutex);

			if ( status && (status != ETIMEDOUT) )
			{
				exit_flag = $LOG(STS$K_ERROR, "pthread_cond_timedwait() -> %d", status);
				break;
			}
			else if ( status != ETIMEDOUT )
				$TRACE(__TFAC__ "[%d/%s] : Wake-up on 'start SENDing' signal", pid, $ASCPTR(&runp.cid));
		}

		/*
		 * Send buffer to Video terminal
		 */
		if ( sbuf->len != (status = send(runp.sd, sbuf->buf, sbuf->len, 0)) )
		{
			exit_flag = ( (errno != ECONNRESET ) ?
				$LOG(STS$K_ERROR, "[%d/%s] : Stream sending failure : %s", pid, $ASCPTR(&runp.cid), strerror(errno)) :
				$LOG(STS$K_SUCCESS, "[%d/%s] : Stream sending aborted : %s", pid, $ASCPTR(&runp.cid), strerror(errno)));
		}

		/*
		 * Return buffer to free buffers pool
		 */
		if ( (status = $INSQTAIL(&free_bufs, sbuf, &count)) != SS$_NORMAL )
		{
			status = $LOG(STS$K_ERROR, "[%d/%s] : Insert to busy buffers pool error : %d", pid, $ASCPTR(&runp.cid), status);
			break;
		}

		/*
		 * Number of free bufs 100% / 90% / 75% / 50% - send signal
		 */
		if ( (count == (IOBUFCNT - 1)) || (count == (IOBUFCNT-IOBUFCNT/10)) || (count == (IOBUFCNT-IOBUFCNT/4)) || (count == IOBUFCNT/2) )
		{
			if ( (status = pthread_cond_signal(&start_reading_sign)) )
			{
				status = $LOG(STS$K_ERROR, "[%d/%s] : pthread_cond_signal() error : %d", pid, $ASCPTR(&runp.cid), status);
				break;
			}
			else $TRACE(__TFAC__ "[%d/%s] : Start READing!!! Ready buffers count = %d.", pid, $ASCPTR(&runp.cid), IOBUFCNT - count);
		}
	}

	$LOG(STS$K_INFO, "[%d/%s] : Streaming thread %d was stopped, status = %d, exit_flag = %d",
		pid, $ASCPTR(&runp.cid), runp.sd, status, exit_flag);

	return	NULL;
}


/*
 *
 */
int main (int argc, char *argv[])
{
int count, status, i;
pthread_t scan_tid, strm_tid;
pthread_condattr_t condattr;

	pid = getpid();
	ppid = getppid();

	/*
	 * Process command line arguments
	 */
	__starlet$getparams(argc, argv, optstbl);

	if ( $ASCLEN(&runp.log) )
		__starlet$setlogfile($ASCPTR(&runp.log));

	$LOG(STS$K_INFO, "Starting agent, pid = %d, ppid = %d, net I/O chan = %d, CID[0:%u] = '%.*s'", pid, ppid, runp.sd,
		$ASCLEN(&runp.cid), $ASC(&runp.cid));

	/*
	 * Free buffer pool preinitialization
	 */
	exit_flag = 0;
	for (i = 0; i < IOBUFCNT; i++)
		$INSQTAIL(&free_bufs, &_stm_buf_area[i], &count);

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
	if ( pthread_create(&scan_tid, NULL, scan_dir, (void*)$ASCPTR(&runp.dir)) )
	{
		close(runp.sd);
		return $LOG(STS$K_ERROR, "[%d/%s] : Creation streaming thread was failed : %s", pid, $ASCPTR(&runp.cid), strerror(errno));
	}

	/*
	 * Start streaming thread
	 */
	if ( pthread_create(&strm_tid, NULL, send_stream, (void*)&runp.sd) )
	{
		close(runp.sd);
		return $LOG(STS$K_ERROR, "[%d/%s] : Creation streaming thread was failed : %s", pid, $ASCPTR(&runp.cid), strerror(errno));
	}

	pthread_join(strm_tid, NULL);
	pthread_join(scan_tid, NULL);

	close(runp.sd);

	return STS$K_SUCCESS;
}
