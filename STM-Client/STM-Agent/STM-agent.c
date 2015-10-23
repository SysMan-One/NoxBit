/*
 * ++
 *
 *  ENVIRONMENT: Linux
 *
 *  ABSTRACT: STM-Downloader module: contains implementation of downloader,
 *		which using libTorrent for download TV stream using bittorrent protocol
 *
 *  AUTHOR: Artem R. Laishev
 *
 *  CREATION DATE: 31-AUG-2015
 *
 *  MODIFICATION HISTORY:
 *	 8-OCT-2015	RRL	Some cosmetic changes.
 *
 *	NONE
 *
 * --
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
#define		__TRACE__			/* Enable $TRACE facility macro				*/
#define		_DEBUG				/* Turn ON additional debuging output of the $LOG	*/
#define		__FAC__	"AGNT"			/* Enable empty FAC prefix				*/
#define		__TFAC__ "AGNT-pid "		/* Special prefix for $TRACE				*/
#include	"StarLet.h"			/* Trace and logging utils				*/
#include	"STM-RPC/STM_Reqs.h"


/*
 * Declarations for use command line arguments
 */
struct	_runparams			/* Configuration vector */
{
	ASC		cid,		/* A channel id string, used internaly			*/
			dir;		/* A directory root to keep accumulated files		*/
	unsigned int	trace;		/* Produce extensible diagnostic output			*/
}
runparams =
{
		{$ASCINI("StarLet")},
		{$ASCINI("../torrent")},
		1
};

#define OPTS$K_INT	0		/* Integer parameter type		*/
#define OPTS$K_STR	1		/* Parameter is string			*/
#define OPTS$K_OPT	2		/* Presence - is ON, missing - OFF	*/

struct opts
{
	char	name[16];	/* Options name							*/
	void	*ptr;		/* A pointer to buffer which will accept an option's value	*/
	size_t	sz;		/* A size of target buffer					*/
	int	type;		/* Value type, see OPTS$K_* constants				*/
} optstbl [] =
{
	{"cid",		&runparams.cid,		sizeof(runparams.cid.sts),	OPTS$K_STR},
	{"dir",		&runparams.dir,		sizeof(runparams.dir.sts),	OPTS$K_STR},
	{"trace",	&runparams.trace,	sizeof(runparams.trace),	OPTS$K_INT},
};

const int optslen = sizeof(optstbl) / sizeof(optstbl[0]);

const char _usage [] =
{
	"STM-Downloader	<options list>\n"
	"  options:	-cid\n"
	"		-dir\n"
	"		-trace\n"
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
#define	IOBUFCNT	16192		/* A total number of buffers			*/
#define NBUFCNT		128		/* A total number of network output buffers	*/
#define	IOTMO		1		/* I/O timeout in seconds			*/
#define VTTMO		15		/* Timeout for Video Terminal			*/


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
 *
 *  DESCRIPTION:
 *	Processing command line arguments to extract parameters according of options table;
 *	performs basic syntax checking, copy options values to local storage for using at run-time.
 *
 *  INPUT:
 *	argc[in] - an argument count
 *	argv[in] - an array of command line options
 *
 *  OUTPUT:
 * 	Fills the 'runparams' vector by option
 *
 *  RETURN VALUE:
 *	Always STS$K_SUCCESS (see StarLet.h)
 *
 */
int getparams (int argc, char *argv[])
{
int	i, j, argslen, status;
char	*argp, *valp;

	/*
	 * We expect to see options in form: -<options_name>=<options_value>
	 */
	for (i = 1; i < argc; i++)
	{
		$TRACE(__TFAC__ "%d : Processing argument #%u/%u = '%s'", pid, i, argc, argv[i]);

		if ( *(argp = argv[i]) != '-')
		{
			$LOG(STS$K_ERROR, "pid %d : Option must be started with a '-', skip : '%s'", pid, argv[i]);
			continue;
		}

		if ( valp = strchr(++argp, '=') )
		{
			argslen = valp - argp;
			valp++;
		}
		else
		{
			argslen = strlen(argp);
			valp = NULL;
		}

		/*
		 * Get value of option
		 */
		for (j = 0; j < optslen; j++)
		{
			if ( !(status = strncasecmp (argp, optstbl[j].name, argslen)) )
				break;
		}

		if ( !(j < optslen) )
		{
			$LOG(STS$K_ERROR, "pid %d : Skip unrecognized option: %s", pid, argv[i]);
			continue;
		}

		switch ( optstbl[j].type )
		{
			case OPTS$K_INT:
				*((int *)optstbl[j].ptr) = atoi(valp);
				$TRACE(__TFAC__ "%d : %s=%d", pid, optstbl[j].name, * ((int *) optstbl[j].ptr));
				break;

			case OPTS$K_STR:
				((ASC *)optstbl[j].ptr)->len  = (unsigned char) strlen(valp);
				strncpy( ((ASC *)optstbl[j].ptr)->sts, valp, ((ASC *)optstbl[j].ptr)->len);
				$TRACE(__TFAC__ "%d : %s='%s'", pid, optstbl[j].name, $ASCPTR(optstbl[j].ptr));
				break;

			case OPTS$K_OPT:
				* ((int *)optstbl[j].ptr) = 1;
				$TRACE(__TFAC__ "%d : %s=%s", pid, optstbl[j].name, "ON");
				break;

			default:
				$LOG(STS$K_ERROR, "pid %d : Skip unrecognized option's internal type : %x", pid, optstbl[j].type);
		}
	}
	return	STS$K_SUCCESS;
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
int read_stream4dat(FILE *file)
{
int	status, count, trace_flag;
struct	timespec stime = {0, 0}, etime = {0, 0}, delta = {IOTMO, 0};
struct _stm_buf	*sbuf;
pthread_mutex_t read_mutex = PTHREAD_MUTEX_INITIALIZER;

	while ( !exit_flag )
	{
		/*
		* Wait and get any free buffer
		*/
		//trace_flag = 1;
		while ( $REMQHEAD(&free_bufs, &sbuf, &count) != SS$_NORMAL )
		{			
			//$TRACE(__TFAC__ "%d (cid %s) : No free buffer to read, waiting", pid, $ASCPTR(&runparams.cid));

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
			//else if ( status != ETIMEDOUT )
			//	$TRACE(__TFAC__ "%d (cid %s) : Wake-up on 'start reading' signal", pid, $ASCPTR(&runparams.cid));
			//trace_flag = 0;
		}
		//$TRACE(__TFAC__ "%d (cid %s) : Free buffer gotten, free bufs count %d", pid, $ASCPTR(&runparams.cid), count);

		/*
		* Try to read a next portion into the buffer
		*/
		if ( (sbuf->len = fread(&sbuf->buf[0], 1, IOBUFSZ, file)) < 0 )
		{
			$INSQHEAD(&free_bufs, sbuf, &count);
			status = $LOG(STS$K_ERROR, "%d (cid %s) : fread() error : %s", pid, $ASCPTR(&runparams.cid), strerror(errno));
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
			//$TRACE(__TFAC__ "%d (cid %s) : Read %d bytes", pid, $ASCPTR(&runparams.cid), sbuf->len);
			/*
			* Insert buffer with data into the busy buffers pool, send signal if it was a first buffer
			*/
			if ( (status = $INSQTAIL(&busy_bufs, sbuf, &count)) != SS$_NORMAL )
			{
				status = $LOG( STS$K_ERROR, "%d (cid %s) : Insert to busy buffers pool error : %d", pid, $ASCPTR(&runparams.cid), status);
				break;
			}
			//$TRACE(__TFAC__ "%d (cid %s) : Buffer inserted, busy bufs count %d", pid, $ASCPTR(&runparams.cid), count);

			/*
			 * Number of busy bufs is / 50% / 75% / 90% - send signal
			 */
			if ( (count == IOBUFCNT/8) || (count == IOBUFCNT/4) || (count == IOBUFCNT/2) /*|| (count == (IOBUFCNT-IOBUFCNT/4)) || (count == (IOBUFCNT-IOBUFCNT/10))*/ )
			{
				if ( (status = pthread_cond_signal(&start_sending_sign)) )
				{
					status = $LOG( STS$K_ERROR, "%d (cid %s) : pthread_cond_signal() error : %d", pid, $ASCPTR(&runparams.cid), status);
					break;
				}
				else $TRACE(__TFAC__ "%d (cid %s) : Send 'start sending' signal, busy bufs pool count %d",
							pid, $ASCPTR(&runparams.cid), count);
			}
			//else $TRACE(__TFAC__ "%d (cid %s) : Busy bufs count %d", pid, $ASCPTR(&runparams.cid), count);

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
char    *dirname = (char*)arg, filename[NAME_MAX];
FILE    *file;

int	length, fd, wd, status, i, n_sz = sizeof(struct inotify_event);
char	n_buf[n_sz + NAME_MAX + 1];
struct	inotify_event *event;
struct	pollfd pfd = {0, POLLIN, 0};

	$LOG(STS$K_SUCCESS, "%d (cid %s) : Scanning thread for dir '%s' was started", pid, $ASCPTR(&runparams.cid), $ASCPTR(&runparams.dir));


	dir = opendir(dirname);
	while ( dent = readdir(dir) )
	{
		$TRACE(__TFAC__ "%s/%s", dirname, dent->d_name);
	}


	/*
	 * Init inotify and add watching
	 */
	if ( (fd = inotify_init()) == -1 )
	{
		$LOG(exit_flag = STS$K_ERROR, "%d (cid %s) : inotify_init() failure : %s", pid, $ASCPTR(&runparams.cid), dirname, strerror(errno));
		return NULL;

	}
	$TRACE(__TFAC__ "%d (cid %s) : Inotify initialized, fd = %d", pid, $ASCPTR(&runparams.cid), fd);

	if ( (wd = inotify_add_watch(fd, dirname, /*IN_CREATE | IN_MOVED_TO |*/ IN_CLOSE_WRITE)) == -1 )
	{
		$LOG(exit_flag = STS$K_FATAL, "%d (cid %s) : inotify_add_watch() failure -> %s", pid, $ASCPTR(&runparams.cid), strerror(errno));
		return	NULL;
	}
	pfd.fd = fd;
	$TRACE(__TFAC__ "%d (cid %s) : Inotify registered, pfd.fd = %d", pid, $ASCPTR(&runparams.cid), pfd.fd);

	/*
	 * Save path to the directory with torrent files with specified content_id and open it
	 */
	if ( (dir = opendir(dirname)) == NULL )
	{
		$LOG(exit_flag = STS$K_ERROR, "%d (cid %s) : Opening directory \"%s\" failure : %s", pid, $ASCPTR(&runparams.cid), dirname, strerror(errno));
		return NULL;
	}

	$TRACE(__TFAC__ "%d (cid %s) : Dir \"%s\" is opened", pid, $ASCPTR(&runparams.cid), dirname);

	/* //TODO GET the newest file in dir
	 * Read files in directory and copy to stream buffer
	 */
	while ( (dent = readdir(dir)) && !exit_flag )
	{
		/*
		 * Skip files with another content_id`s and any types exclude *.dat
		 */
		if ( !strstr(&dent->d_name[0], ".dat") || strncasecmp(dent->d_name, $ASCPTR(&runparams.cid), $ASCLEN(&runparams.cid)) )
			continue;

		/*
		 * Open next file in directory
		 */
		sprintf(filename, "%s/%s", dirname, dent->d_name);		
		if ( (file = fopen(filename, "rb")) == NULL )
		{
			$LOG(STS$K_ERROR, "%d (cid %s) : Opening file \"%s\" failure : %s", pid, $ASCPTR(&runparams.cid), filename, strerror(errno));
			continue;
		}
		$TRACE(__TFAC__ "%d (cid %s) : File \"%s\" is opened", pid, $ASCPTR(&runparams.cid),  filename);

		/*
		 *  Reading file to stream buffer
		 */
		if ( read_stream4dat(file) == STS$K_ERROR )
		{
			$LOG(STS$K_ERROR, "%d (cid %s) : Error while reading from file \"%s\" : %s", pid, $ASCPTR(&runparams.cid), filename, strerror(errno));
			continue;
		}

		/*
		 * Close file
		 */
		fclose(file);
		$TRACE(__TFAC__ "%d (cid %s) : File \"%s\" is closed", pid, $ASCPTR(&runparams.cid), filename);
	}
	closedir(dir);

	/*
	 * Now we start reading files by using inotify
	 */
	while ( !exit_flag )
	{
		/*
		 * Receive notify about new file written
		 */
		$TRACE(__TFAC__ "%d (cid %s) : Waiting notify about new downloaded file...", pid, $ASCPTR(&runparams.cid));
		if( (status = poll(&pfd, 1, 5000)) <= 0 )
		{
			if ( status < 0 )
				$LOG(STS$K_ERROR, "%d (cid %s) : poll() error : %s", pid, $ASCPTR(&runparams.cid), strerror(errno));
			continue;
		}
		length = read(fd, &n_buf[0], sizeof(n_buf));

		$TRACE(__TFAC__ "%d (cid %s) : Notify gotten, length %d", pid, $ASCPTR(&runparams.cid), length);

		/*
		 * If cought few notifies
		 */
		for (i = 0; (i < length) && !exit_flag; i += n_sz + event->len)
		{
			event = (struct inotify_event*)&n_buf[i];

			/*
			 * Skip files with another content_id`s and any types exclude *.dat
			 */
			if ( !strstr(event->name, ".dat") || strncasecmp(event->name, $ASCPTR(&runparams.cid), $ASCLEN(&runparams.cid)) )
				continue;

			/*
			 * Open next file in directory
			 */
			sprintf(filename, "%s/%s", dirname, event->name);
			if ( !(file = fopen(filename, "rb")) )
			{
				$LOG(STS$K_ERROR, "%d (cid %s) : Opening file \"%s\" failure : %s", pid, $ASCPTR(&runparams.cid), filename, strerror(errno));
				continue;
			}
			$TRACE(__TFAC__ "%d (cid %s) : File \"%s\" is opened", pid, $ASCPTR(&runparams.cid), filename);

			/*
			 *  Reading file to stream buffer
			 */
			if ( read_stream4dat(file) == STS$K_ERROR )
			{
				$LOG(STS$K_ERROR, "%d (cid %s) : Reading from file \"%s\" failure : %s", pid, $ASCPTR(&runparams.cid), filename, strerror(errno));
				continue;
			}

			/*
			 * Close file
			 */
			fclose(file);
			$TRACE(__TFAC__ "%d (cid %s) : File \"%s\" is closed", pid, $ASCPTR(&runparams.cid), filename);
		}
	}

	inotify_rm_watch(fd, wd);
	close(fd);
	$TRACE(__TFAC__ "%d (cid %s) : Dir \"%s\" is closed", pid, $ASCPTR(&runparams.cid), dirname);
	$TRACE(__TFAC__ "%d (cid %s) : Scanning thread for \"%s\" was stopped", pid, $ASCPTR(&runparams.cid), dirname);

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
int status, count, i, client_sock = *(int*)arg, trace_flag;
struct	timespec stime = {0, 0}, etime = {0, 0}, delta = {IOTMO, 0};
pthread_mutex_t read_mutex = PTHREAD_MUTEX_INITIALIZER;
struct _stm_buf	*sbuf;
//struct pollfd rfd = {client_sock, POLLIN, 0};
//struct pollfd wfd = {client_sock, POLLIN, 0};

	$LOG(STS$K_SUCCESS, "%d (cid %s) : Streaming thread %d was started", pid, $ASCPTR(&runparams.cid), client_sock);

	/*
	 * Set netwotk buffer size
	 */
/*	i = IOBUFSZ * NBUFCNT;
	if ( setsockopt(client_sock, SOL_SOCKET, SO_SNDBUF, &i, sizeof(i)) == -1 )
		$LOG(STS$K_ERROR, "%d (cid %s) : Set option SO_SNDBUF failed : %s", pid, $ASCPTR(&runparams.cid), strerror(errno));

	$TRACE(__TFAC__ "Option SO_SNDBUF set");

	if ( setsockopt(client_sock, SOL_SOCKET, SO_KEEPALIVE, &i, sizeof(i)) == -1 )
		$LOG(STS$K_ERROR, "%d (cid %s) : Set option SO_KEEPALIVE failed : %s", pid, $ASCPTR(&runparams.cid), strerror(errno));

	$TRACE(__TFAC__ "Option SO_KEEPALIVE set");
*/
	/*
	 * Send HTTP's header of answer to client
	 */
	if ( send(client_sock, ans, sizeof(ans), 0) !=  sizeof(ans) )
	{
		close(client_sock);
		exit_flag = $LOG(STS$K_ERROR, "%d (cid %s) : Error while sending answer header to client : %s", pid, $ASCPTR(&runparams.cid), strerror(errno));
	}

	/*
	 * Start sending video stream
	 */
	while ( !exit_flag )
	{
		/*
		 * Check socket ready for send or close it on timeout (for example terminal paused)
		 */
/*		if ( (status = poll(&rfd, 1, VTTMO * 1000)) > 0 )
		{
			/*
			 * It means that terminal close connection or
			 *
			if ( !(rfd.revents & POLLIN) )
			{
				exit_flag = $LOG(STS$K_FATAL, "Terminal disconnected");
				break;
			}

		}
		else exit_flag = $LOG(STS$K_SUCCESS, "%d (cid %s) : Stream sending timeout", pid, $ASCPTR(&runparams.cid));
		continue;
*/
		/*
		 * Wait and get chunk/portion of data from stream buffer
		 */
		//trace_flag = 1;
		while ( ($REMQHEAD(&busy_bufs, &sbuf, &count) != SS$_NORMAL) && !exit_flag )
		{
			//$TRACE(__TFAC__ "%d (cid %s) : No ready buffer to send, waiting", pid, $ASCPTR(&runparams.cid));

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
			//else if ( status != ETIMEDOUT )
			//	$TRACE(__TFAC__ "%d (cid %s) : Wake-up on 'start sending' signal", pid, $ASCPTR(&runparams.cid));
			//trace_flag = 0;
		}
		//$TRACE(__TFAC__ "%d (cid %s) : Busy buffer gotten, busy bufs count %d", pid, $ASCPTR(&runparams.cid), count);

		/*
		 * Send portion to terminal
		 */
		//$TRACE(__TFAC__ "%d (cid %s) : Send packet", pid, $ASCPTR(&runparams.cid));
		if ( sbuf->len != (status = send(client_sock, sbuf->buf, sbuf->len, 0)) )
		{
			exit_flag = ( (errno != ECONNRESET ) ?
				$LOG(STS$K_ERROR, "%d (cid %s) : Stream sending failure : %s", pid, $ASCPTR(&runparams.cid), strerror(errno)) :
				$LOG(STS$K_SUCCESS, "%d (cid %s) : Stream sending aborted : %s", pid, $ASCPTR(&runparams.cid), strerror(errno)));
		}
		//$TRACE(__TFAC__ "%d (cid %s) : Packet sent", pid, $ASCPTR(&runparams.cid));

		/*
		 * Return buffer to free buffers pool
		 */
		if ( (status = $INSQTAIL(&free_bufs, sbuf, &count)) != SS$_NORMAL )
		{
			status = $LOG(STS$K_ERROR, "%d (cid %s) : Insert to busy buffers pool error : %d", pid, $ASCPTR(&runparams.cid), status);
			break;
		}
		//$TRACE(__TFAC__ "%d (cid %s) : Buffer inserted, free bufs count %d", pid, $ASCPTR(&runparams.cid), count);

		/*
		 * Number of free bufs more is 50% / 75% / 90% - send signal
		 */
		if ( (count == IOBUFCNT/2) /*|| (count == (IOBUFCNT-IOBUFCNT/4)) || (count == (IOBUFCNT-IOBUFCNT/10)) */)
		{
			if ( (status = pthread_cond_signal(&start_reading_sign)) )
			{
				status = $LOG(STS$K_ERROR, "%d (cid %s) : pthread_cond_signal() error : %d", pid, $ASCPTR(&runparams.cid), status);
				break;
			}
			else $TRACE(__TFAC__ "%d (cid %s) : Send 'start reading' signal, free bufs pool count %d",
						pid, $ASCPTR(&runparams.cid), count);
		}
		//else $TRACE(__TFAC__ "%d (cid %s) : Busy bufs count %d", pid, $ASCPTR(&runparams.cid), count);
	}

	$LOG(exit_flag, "%d (cid %s) : Streaming thread %d was stopped", pid, $ASCPTR(&runparams.cid), client_sock);

	return	NULL;
}




/*
 *  TEMP, ONLY FOR DEBUG!!!!!
 */
int create_and_listen(int *sock, unsigned int port)
{
struct sockaddr_in local;       /* server socket address structure  */
unsigned one = 1;

	/*
	 * Create an TCP socket and checking that creation is success,
	 *	otherwise return bad status and save error code
	 */
	if ( ( *sock = socket(AF_INET, SOCK_STREAM, 0) ) == -1 )
		return $LOG(STS$K_FATAL, "Socket creation failure : %s", strerror(errno));


	if ( setsockopt(*sock, SOL_SOCKET, SO_REUSEADDR, &one, sizeof(one)) )
			 $LOG(STS$K_ERROR, "setsockopt() -> %d", errno);

//	if ( setsockopt(*sock, SOL_SOCKET, SO_REUSEPORT, &one, sizeof(one)) )
//		$LOG(STS$K_ERROR, "setsockopt() -> %d", errno);

	$TRACE(__TFAC__ "TCP Socket was created");

	/*
	 * Filling local address structure
	 */
	memset(&local, 0, sizeof(local));
	local.sin_family = AF_INET;
	local.sin_addr.s_addr = INADDR_ANY;
	local.sin_port = htons(port);

	/*
	 * Trying to bind created TCP socket to specific port
	 *	if bind fails - save error code and return bad status
	 */
	if ( bind(*sock, (struct sockaddr*)&local, sizeof(local)) == -1 )
		return $LOG(STS$K_FATAL,"Binding socket to port %d failure : %s", port , strerror(errno));

	$TRACE(__TFAC__ "has binded to port %d", port);

	/*
	 * Switching socket to listening mode
	 */
	if( listen(*sock, 1) == -1 )
		return $LOG(STS$K_FATAL, "Start listening is failed : %s", strerror(errno));

	return $LOG(STS$K_SUCCESS, "Socket is listening port %d now", port);
}


/*
 *
 */
int main (int argc, char *argv[])
{
int count, status, i, client_sock;
pthread_t scan_tid, strm_tid;
pthread_condattr_t condattr;
char dir_name[PATH_MAX];

	pid = getpid();
	ppid = getppid();

	/*
	 * Is there a minimum arguments?
	 */
	if ( argc < 2 )
	{
		//usage();
		printf("Used default parameters\n");
	}
	else
	{
		/*
		 * Process command line arguments
		 */
		memset(&runparams, '\0', sizeof(runparams));
		getparams(argc, argv);
	}

	/*
	 * Get client socket descriptor, form directory
	 */
	client_sock = atoi(argv[0]);
	sprintf(dir_name, "%s", $ASCPTR(&runparams.dir));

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


#if	0

/*-----------------------ONLY FOR DEBUG----------------------------------
 * Create, open and start listening TCP socket
 */
int sock;
unsigned int port = 6689;
struct sockaddr_in remote;
socklen_t len = sizeof(remote);
char buf[IOBUFSZ]; int buf_len;

if ( create_and_listen(&sock, port) != STS$K_SUCCESS )
	return STS$K_FATAL;

/*
* Accept incomming connection
*/
if ( ( client_sock = accept(sock, (struct sockaddr*)&remote, &len) ) == -1 )
	return $LOG(STS$K_FATAL, "Accepting connection failure : %s", strerror(errno));

//$TRACE("Accepted new connection on port %d from %s:%d",	port,
//							inet_ntoa(remote.sin_addr),
//							ntohs(remote.sin_port));

/*
* Reading byte-by-byte HTTP's header up to termination sequence: <CR><LF><CR><LF>
*/
for (i = 0; i < IOBUFSZ; i++ )
{
	if ( recv(client_sock, &buf[i], 1, 0) != 1 )
	{
		close(client_sock);
		return $LOG(STS$K_FATAL, "Receiving header from client %s:%d failure : %s",	inet_ntoa(remote.sin_addr),
											ntohs(remote.sin_port),
											strerror(errno));
	}
	if ( ( i >= 4 ) && ( buf[i-3] == '\r' ) && ( buf[i-2] == '\n' )
			&& ( buf[i-1] == '\r' ) && ( buf[i] == '\n' ) )
	{
		buf_len = i-3;
		break;
	}
}

$TRACE("Client request:\n%.*s\n", buf_len, &buf[0]);
/*
 *--------------------END OF DEBUG BLOCK---------------------------------
 */

#endif

	/*
	 * Start dir scanning thread
	 */
	if ( pthread_create(&scan_tid, NULL, scan_dir, (void*)dir_name) )
	{
		close(client_sock);
		return $LOG(STS$K_ERROR, "%d (cid %s) : Creation streaming thread was failed : %s", pid, $ASCPTR(&runparams.cid), strerror(errno));
	}

	/*
	 * Start streaming thread
	 */
	if ( pthread_create(&strm_tid, NULL, send_stream, (void*)&client_sock) )
	{
		close(client_sock);
		return $LOG(STS$K_ERROR, "%d (cid %s) : Creation streaming thread was failed : %s", pid, $ASCPTR(&runparams.cid), strerror(errno));
	}

	pthread_join(strm_tid, NULL);
	pthread_join(scan_tid, NULL);	

	close(client_sock);

	return STS$K_SUCCESS;
}
