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
#define		__FAC__	"STM-Agent"		/* Enable empty FAC prefix				*/
#define		__TFAC__ "STM-Agent-"		/* Special prefix for $TRACE				*/
#include	"StarLet.h"			/* Trace and logging utils				*/
#include	"STM-RPC/STM_Reqs.h"


/*
 * Declarations for use command line arguments
 */
struct	_runparams			/* Configuration vector */
{
	ASC		cid,		/* A channel id string, used internaly			*/
			dir;		/* A directory root to keep accumulated files		*/
	time_t		keep;		/* A time to keep dat files in seconds			*/
	unsigned int	trace;		/* Produce extensible diagnostic output			*/
}
runparams =
{
		{$ASCINI("test_id")},
		{$ASCINI("/tmp/torrent")},
		40,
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
	{"keep",	&runparams.keep,	sizeof(runparams.keep),		OPTS$K_INT},
	{"trace",	&runparams.trace,	sizeof(runparams.trace),	OPTS$K_INT},
};

const int optslen = sizeof(optstbl) / sizeof(optstbl[0]);

const char _usage [] =
{
	"STM-Downloader	<options list>\n"
	"  options:	-cid\n"
	"		-dir\n"
	"		-keep\n"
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
#define	IOBUFCNT	256		/* A total number of buffers			*/
#define NBUFCNT		128		/* A total number of network output buffers	*/

#define	IOTMO		5000		/* I/O timeout in milliseconds			*/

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
		$TRACE(__TFAC__ "%d (%08x) : Processing argument #%u/%u = '%s'", pid, pid, i, argc, argv[i]);

		if ( *(argp = argv[i]) != '-')
		{
			$LOG(STS$K_ERROR, "Option must be started with a '-', skip : '%s'", argv[i]);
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
			$LOG(STS$K_ERROR, "Skip unrecognized option: %s", argv[i]);
			continue;
		}

		switch ( optstbl[j].type )
		{
			case OPTS$K_INT:
				*((int *)optstbl[j].ptr) = atoi(valp);
				$TRACE(__TFAC__ "%d (%08x) : %s=%d", pid, pid, optstbl[j].name, * ((int *) optstbl[j].ptr));
				break;

			case OPTS$K_STR:
				((ASC *)optstbl[j].ptr)->len  = (unsigned char) strlen(valp);
				strncpy( ((ASC *)optstbl[j].ptr)->sts, valp, ((ASC *)optstbl[j].ptr)->len);
				$TRACE(__TFAC__ "%d (%08x) : %s='%s'", pid, pid, optstbl[j].name, $ASCPTR(optstbl[j].ptr));
				break;

			case OPTS$K_OPT:
				* ((int *)optstbl[j].ptr) = 1;
				$TRACE(__TFAC__ "%d (%08x) : %s=%s", pid, pid, optstbl[j].name, "ON");
				break;

			default:
				$LOG(STS$K_ERROR, "Skip unrecognized option's internal type : %x", optstbl[j].type);
		}
	}
	return	STS$K_SUCCESS;
}


/*
 *
 *  DESCRIPTION:
 *      Remove old *.dat files (Processed in separate thread)
 *
 *  INPUT:
 *	NONE
 *
 *  OUTPUT:
 *	NONE
 *
 *  RETURN VALUE:
 *	NONE
 *
 */
void*	purger (void *arg)
{
DIR	*dir;
struct dirent *dent;
struct stat	sb;
time_t	now, past;
char	buf[NAME_MAX], *dir_name = (char*)arg;

	$TRACE(__TFAC__ "%d (%08x) : Purge thread for \"%s\" was started", pid, pid, dir_name);

	while ( !exit_flag )
	{
		/*
		 * Try to open a spool's directory structure to reading
		 */
		dir = opendir(dir_name);
		if ( dir )
		{
			time(&now);
			past = now - runparams.keep;

			while ( (dent = readdir(dir)) && !exit_flag )
			{
				if ( !strstr(dent->d_name, ".dat") )
					continue;

				/*
				 * Construct a full file specification
				 */
				sprintf(buf, "%s/%s", dir_name, dent->d_name);

				if ( stat(buf, &sb) )
					$LOG (STS$K_ERROR, "stat('%s') ->%d", buf, errno);
				else
				{
					if ( (sb.st_mtime < past) )
					{
						if ( unlink(buf) )
							$LOG (STS$K_ERROR, "%d (%08x) : unlink('%s') : %s", pid, pid, buf, strerror(errno));
						else	$TRACE(__TFAC__ "%d (%08x) : Deleted : '%s'", pid, pid, buf);
					}
				}
			}

			closedir (dir);
		}
		else
		{
			$LOG(STS$K_WARN, "%d (%08x) : opendir (\"%s\") : %s", pid, pid, dir_name, strerror(errno));
			break;
		}

		/*
		 * Sleep for chunk delta time
		 */
		sleep(5);
	}

	$TRACE(__TFAC__ "%d (%08x) : Purge thread for \"%s\" was stopped", pid, pid, dir_name);

	return	NULL;
}


/*
 *
 *  DESCRIPTION:
 *      Check if any new data available on UNIX socket and read it
 *
 *  INPUT:
 *	ipc_sock	- descriptor of UNIX Domain Socket
 *	client_sock	- pointer in which wil be stored new client socket descriptor
 *
 *  OUTPUT:
 *	Fills the client_sock by new client socket descriptor
 *
 *  RETURN VALUE:
 *	Status code (See StarLet.h -> Logging facility (STS$K codes)
 *	(return Warning on no new data in the pipe)
 *
 */
int read_from_ipc_socket(int ipc_sock, int *client_sock)
{
int bytes, status;
char cid[STMS_K_MAXCIDLEN];
struct pollfd pfd = {ipc_sock, POLLIN, 0};

	/*
	 * Wait for a new data in the IPC socket ...
	 */
	if ( (status = poll(&pfd, 1, IOTMO)) > 0 )
	{
		/*
		 * Read it
		 */
		if ( (bytes = recv_sock_descriptor(ipc_sock, cid, client_sock)) == -1 )
		{
			/*
			 * Close named pipe and remove it
			 */
			close(ipc_sock);
			return $LOG(STS$K_FATAL, "%d (%08x) : Error while reading from ipc socket : %s", pid, pid, strerror(errno));
		}
		else if ( bytes )
			return $LOG(STS$K_SUCCESS, "%d (%08x) : Received new socket descriptor", pid, pid);
	}
	else if ( status == -1 )
	{
		close(ipc_sock);
		return $LOG(STS$K_FATAL, "%d (%08x) : Error while using 'select()' to IPC socket : %s", pid, pid, strerror(errno));
	}

	/*
	 * No data available but all good, return status - Warning
	 */
	return STS$K_WARN; //$LOG(STS$K_WARN, "%s", "No new data available from Named pipe");
}


/*
 *
 *  DESCRIPTION:
 *      Get new client socket descriptor from control message came from IPC socket
 *
 *  INPUT:
 *	ipc_sock	- descriptor of UNIX Domain Socket
 *	cid		- pointer to array where store received content_id
 *	client_sock	- pointer in which wil be stored new client socket descriptor
 *
 *  OUTPUT:
 *	Fills the client_sock by new client socket descriptor
 *	Fills the array by new new content_id (not used in this project)
 *
 *  RETURN VALUE:
 *	Status code (See StarLet.h -> Logging facility (STS$K codes)
 *	(return Warning on no new data in the pipe)
 *
 */
int recv_sock_descriptor(int ipc_sock, char *cid, int *client_sock)
{
struct iovec vector;	/* file name from the child */
struct msghdr msg;	/* full message */
struct cmsghdr cmsg;	/* control message with the fd */

	/*
	 * Set up the iovec for the content_id
	 */
	vector.iov_base = cid;
	vector.iov_len = STMS_K_MAXCIDLEN;

	/*
	 * The message we're expecting to receive
	 */
	msg.msg_name = NULL;
	msg.msg_namelen = 0;
	msg.msg_iov = &vector;
	msg.msg_iovlen = 1;

	/*
	 * Prepare control message
	 */
	cmsg.cmsg_len = sizeof(struct cmsghdr) + sizeof(*client_sock);
	msg.msg_control = &cmsg;
	msg.msg_controllen = cmsg.cmsg_len;

	/*
	 * Get message from STM-Hypervisor
	 */
	if ( !recvmsg(ipc_sock, &msg, 0) )
		return $LOG(STS$K_ERROR, "%d (%08x) : Error while receiving socket descriptor via IPC socket : %s", pid, pid, strerror(errno));

	/*
	 * Grab the file descriptor from the control structure
	 */
	memcpy(client_sock, CMSG_DATA(&cmsg), sizeof(*client_sock));

	return $LOG(STS$K_SUCCESS, "%d (%08x) : New socket descriptor was received with content_id \"%s\"", pid, pid, cid);
}


/*
 *++
 *
 * DESCRIPTION: Read a has been opened data file by portion IOBUFSZ, fill busy buffers pool by ready to send data.
 *
 *  INPUT:
 *      arg[in] -	pointer to the name of the directory, contains files, corresponding content_id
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
int	status, count;
struct	timespec stime = {0, 0}, etime = {0, 0}, delta = {5, 0} ; /* 5 secs */
struct _stm_buf	*sbuf;
pthread_mutex_t read_mutex = PTHREAD_MUTEX_INITIALIZER;

	while ( !exit_flag )
	{
		/*
		* Wait and get any free buffer
		*/
		while ( $REMQHEAD(&free_bufs, &sbuf, &count) != SS$_NORMAL )
		{
		/*	if ( (status = pthread_cond_signal(&start_sending_sign)) )
			{
				status = $LOG( STS$K_ERROR, "%d (%08x) : pthread_cond_signal() error : %d", pid, pid, status);
				break;
			}
			else	$TRACE(__TFAC__ "%d (%08x) : Send 'start sending' signal, free buffers pool count %d", pid, pid, count);

			$TRACE(__TFAC__ "%d (%08x) : No ready buffer to read, start waiting", pid, pid);
		*/
			/*
			 * Start waiting for <buf_delay> time interval.
			 */
			if ( status = clock_gettime(CLOCK_MONOTONIC, &stime) )
				$LOG(STS$K_ERROR, "clock_gettime -> %d", status );

			__starlet$add_time (&stime, &delta, &etime);

			pthread_mutex_lock(&read_mutex);
				status = pthread_cond_timedwait(&start_reading_sign, &read_mutex, &etime);
			pthread_mutex_unlock(&read_mutex);

			if ( status && (status != ETIMEDOUT) )
			{
				status = $LOG( STS$K_ERROR, "pthread_cond_timedwait() -> %d", status);
				break;
			}
			//else	$TRACE(__TFAC__ "%d (%08x) : Wake-up on 'start reading' signal", pid, pid);
		}

		/*
		* Try to read a next portion into the buffer
		*/
		if ( (sbuf->len = fread(&sbuf->buf[0], 1, IOBUFSZ, file)) < 0 )
		{
			$INSQHEAD(&free_bufs, sbuf, &count);
			status = $LOG( STS$K_ERROR, "%d (%08x) : fread() error : %s", pid, pid, strerror(errno));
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
			/*
			* Insert buffer with data into the busy buffers pool, send signal if it was a first buffer
			*/
			if ( (status = $INSQTAIL(&busy_bufs, sbuf, &count)) != SS$_NORMAL )
			{
				status = $LOG( STS$K_ERROR, "%d (%08x) : Insert to busy buffers pool error : %d", pid, pid, status);
				break;
			}

			if ( count == (IOBUFCNT/10) )
			{
				if ( (status = pthread_cond_signal(&start_sending_sign)) )
				{
					status = $LOG( STS$K_ERROR, "%d (%08x) : pthread_cond_signal() error : %d", pid, pid, status);
					break;
				}
				//else	$TRACE(__TFAC__ "%d (%08x) : Send 'start sending' signal, busy buffers pool count %d", pid, pid, count);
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
char    *dirname = (char*)arg, filename[NAME_MAX];
FILE    *file;

int	length, fd, wd, status, i, n_sz = sizeof(struct inotify_event);
char	n_buf[n_sz + NAME_MAX + 1];
struct	inotify_event *event;
struct	pollfd pfd = {0, POLLIN, 0};

	$TRACE(__TFAC__ "%d (%08x) : Scanning thread for dir \"%s\" was started", pid, pid, dirname);

	/*
	 * Init inotify and add watching
	 */
	if ( (fd = inotify_init()) == -1 )
	{
		$LOG(exit_flag = STS$K_ERROR, "%d (%08x) : inotify_init() failure : %s", pid, pid, dirname, strerror(errno));
		return NULL;

	}

	if ( (wd = inotify_add_watch(fd, dirname, /*IN_CREATE | IN_MOVED_TO |*/ IN_CLOSE_WRITE)) == -1 )
	{
		$LOG(exit_flag = STS$K_FATAL, "%d (%08x) : inotify_add_watch() failure -> %s", pid, pid, strerror(errno));
		return	NULL;
	}
	pfd.fd = fd;
	$TRACE(__TFAC__ "%d (%08x) : Inotify registered, pfd.fd = %d", pid, pid, pfd.fd);

	/*
	 * Save path to the directory with torrent files with specified content_id and open it
	 */
	if ( (dir = opendir(dirname)) == NULL )
	{
		$LOG(exit_flag = STS$K_ERROR, "%d (%08x) : Opening directory \"%s\" failure : %s", pid, pid, dirname, strerror(errno));
		return NULL;
	}

	$TRACE(__TFAC__ "%d (%08x) : Dir \"%s\" is opened", pid, pid, dirname);

	/*
	 * Read files in directory and copy to stream buffer
	 */
	while ( (dent = readdir(dir)) && !exit_flag )
	{
		if ( !strstr(&dent->d_name[0], ".dat") )
			continue;

		/*
		 * Open next file in directory
		 */
		sprintf(filename, "%s/%s", dirname, dent->d_name);
		if ( (file = fopen(filename, "rb")) == NULL )
		{
			$LOG(STS$K_ERROR, "%d (%08x) : Opening file \"%s\" failure : %s", pid, pid, filename, strerror(errno));
			continue;
		}
		$TRACE(__TFAC__ "%d (%08x) : File \"%s\" is opened", pid, pid,  filename);

		/*
		 *  Reading file to stream buffer
		 */
		if ( read_stream4dat(file) == STS$K_ERROR )
		{
			$LOG(STS$K_ERROR, "%d (%08x) : Error while reading from file \"%s\" : %s", pid, pid, filename, strerror(errno));
			continue;
		}

		/*
		 * Close file
		 */
		fclose(file);
		$TRACE(__TFAC__ "%d (%08x) : File \"%s\" is closed", pid, pid, filename);
	}
	closedir(dir);

	/*
	 * Now we start reading files by using inotify
	 */
	while ( !exit_flag )
	{
		/*
		 * Get new file
		 */
		$TRACE(__TFAC__ "%d (%08x) : Waiting notify...", pid, pid);
		if( (status = poll(&pfd, 1, IOTMO)) <= 0 )
		{
			if ( status < 0 )
				$LOG(STS$K_ERROR, "%d (%08x) : poll() error : %s", pid, pid, strerror(errno));
			continue;
		}
		length = read(fd, &n_buf[0], sizeof(n_buf));
		$TRACE(__TFAC__ "%d (%08x) : Notify gotten, length %d", pid, pid, length);

		/*
		 * If cought few notifies
		 */
		for (i = 0; (i < length) && !exit_flag; i += n_sz + event->len)
		{
			event = (struct inotify_event*)&n_buf[i];

			/*
			* Open next file in directory
			*/
			sprintf(filename, "%s/%s", dirname, event->name);
			if ( !(file = fopen(filename, "rb")) )
			{
				$LOG(STS$K_ERROR, "%d (%08x) : Opening file \"%s\" failure : %s", pid, pid, filename, strerror(errno));
				continue;
			}
			$TRACE(__TFAC__ "%d (%08x) : File \"%s\" is opened", pid, pid, filename);

			/*
			 *  Reading file to stream buffer
			 */
			if ( read_stream4dat(file) == STS$K_ERROR )
			{
				$LOG(STS$K_ERROR, "%d (%08x) : Reading from file \"%s\" failure : %s", pid, pid, filename, strerror(errno));
				continue;
			}

			/*
			 * Close file
			 */
			fclose(file);
			$TRACE(__TFAC__ "%d (%08x) : File \"%s\" is closed", pid, pid, filename);
		}
	}

	inotify_rm_watch(fd, wd);
	close(fd);
	$TRACE(__TFAC__ "%d (%08x) : Dir \"%s\" is closed", pid, pid, dirname);
	$TRACE(__TFAC__ "%d (%08x) : Scanning thread for \"%s\" was stopped", pid, pid, dirname);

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
int status, count, i, client_sock = *(int*)arg;
struct	timespec stime = {0, 0}, etime = {0, 0}, delta = {5, 0} ; /* 5 secs */
pthread_mutex_t read_mutex = PTHREAD_MUTEX_INITIALIZER;
struct _stm_buf	*sbuf;

	$LOG(STS$K_SUCCESS, "%d (%08x) : Streaming thread %d was started", pid, pid, client_sock);

	/*
	 * Set netwotk buffer size
	 */
	i = IOBUFSZ * NBUFCNT;
	if ( setsockopt(client_sock, SOL_SOCKET, SO_SNDBUF, &i, sizeof(i)) == -1 )
		$LOG(STS$K_ERROR, "%d (%08x) : Set option SO_SNDBUF failed : %s", pid, pid, strerror(errno));

	/*
	 * Send HTTP's header of answer to client
	 */
	if ( send(client_sock, ans, sizeof(ans), 0) !=  sizeof(ans) )
	{
		close(client_sock);
		return $LOG(STS$K_ERROR, "%d (%08x) : Error while sending answer header to client : %s", pid, pid, strerror(errno));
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
		/*	if ( (status = pthread_cond_signal(&start_reading_sign)) )
			{
				status = $LOG( STS$K_ERROR, "%d (%08x) : pthread_cond_signal() error : %d", pid, pid, status);
				break;
			}
			else	$TRACE(__TFAC__ "%d (%08x) : Send 'start reading' signal, busy buffers pool count %d", pid, pid, count);

			$TRACE(__TFAC__ "%d (%08x) : No ready buffer to send, start waiting", pid, pid);
		*/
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
				status = $LOG(STS$K_ERROR, "pthread_cond_timedwait() -> %d", status);
				break;
			}
			//else	$TRACE(__TFAC__ "%d (%08x) : Wake-up on 'start sending' signal", pid, pid);
		}

		/*
		 * Send portion to terminal
		 */
		if ( sbuf->len != send(client_sock, &sbuf->buf[0], sbuf->len, 0) )
		{
			exit_flag = 1;
			// DOEST NOT WORK, CHANGE
			//if ( errno == ECONNRESET )
				$LOG(STS$K_WARN, "%d (%08x) : Stream sending aborted : %s", pid, pid, strerror(errno));
			//else $LOG(STS$K_ERROR, "%d (%08x) : Stream sending failure : %s", pid, pid, strerror(errno));
		}

		/*
		 * Return buffer to free buffers pool
		 */
		if ( (status = $INSQTAIL(&free_bufs, sbuf, &count)) != SS$_NORMAL )
		{
			status = $LOG(STS$K_ERROR, "%d (%08x) : Insert to busy buffers pool error : %d", pid, pid, status);
			break;
		}

		if ( count <= (IOBUFCNT - IOBUFCNT/10) )
		{
			if ( (status = pthread_cond_signal(&start_reading_sign)) )
			{
				status = $LOG(STS$K_ERROR, "%d (%08x) : pthread_cond_signal() error : %d", pid, pid, status);
				break;
			}
			//else	$TRACE(__TFAC__ "%d (%08x) : Send 'start reading' signal, free buffers pool count %d", pid, pid, count);
		}
	}

	$LOG(status, "%d (%08x) : Streaming thread %d was stopped", pid, pid, client_sock);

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

	if ( setsockopt(*sock, SOL_SOCKET, SO_REUSEPORT, &one, sizeof(one)) )
		$LOG(STS$K_ERROR, "setsockopt() -> %d", errno);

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
pthread_t scan_tid, strm_tid, purg_tid;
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
	sprintf(dir_name, "%s/%s", $ASCPTR(&runparams.dir), $ASCPTR(&runparams.cid));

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
		return $LOG(STS$K_ERROR, "%d (%08x) : Creation streaming thread was failed : %s", pid, pid, strerror(errno));
	}

	/*
	 * Start streaming thread
	 */
	if ( pthread_create(&strm_tid, NULL, send_stream, (void*)&client_sock) )
	{
		close(client_sock);
		return $LOG(STS$K_ERROR, "%d (%08x) : Creation streaming thread was failed : %s", pid, pid, strerror(errno));
	}

	/*
	 * Start purger thread
	 */
	if ( pthread_create(&purg_tid, NULL, purger, (void*)dir_name) )
	{
		close(client_sock);
		return $LOG(STS$K_ERROR, "%d (%08x) : Creation streaming thread was failed : %s", pid, pid, strerror(errno));
	}

	pthread_join(scan_tid, NULL);
	pthread_join(strm_tid, NULL);
	pthread_join(purg_tid, NULL);

	close(client_sock);

	return STS$K_SUCCESS;
}
