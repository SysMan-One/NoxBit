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
 *
 *	NONE
 *
 * --
 */
#include	<sys/socket.h>
#include	<sys/inotify.h>
#include	<stdio.h>
#include	<errno.h>
#include	<string.h>
#include	<dirent.h>
#include	<pthread.h>
#include	<time.h>
#include	<sys/types.h>
#include	<unistd.h>

/*
 * Defines and includes for enable extend trace and logging
 */
#define		__TRACE__		/* Enable $TRACE facility macro		*/
#define		_DEBUG			/* Turn ON additional debuging output of the $LOG	*/
#define		__FAC__	"%STMAGNT"	/* Enable empty FAC prefix		*/
#include	"StarLet.h"		/* Trace and logging utils		*/
#include	"STM-RPC/STM_Reqs.h"

/*
 * Header of answer which will be sent to client
 */
static const char ans[] = {	"HTTP/1.1 200 OK\r\n"
				"Version: HTTP/1.1\r\n"
				"Content-Type: application/octet-stream\r\n"
				"\r\n"
			  };

pid_t	pid, ppid;			/* pid of process and parent pid	*/
char	content_id[STMS_K_MAXCIDLEN];	/* content_id				*/


int	exit_flag,		/* Global 'stop working' flag			*/
	vtsd;			/* VT socket descriptor				*/
FILE	*sfd;			/* A file descriptor for .DAT file		*/

#define	IOBUFSZ		4096	/* A size of single buffer			*/
#define	IOBUFCNT	256	/* A total number of buffers			*/

struct _stm_buf {
	ENTRY	links;		/* Left, right links, used by queue macros	*/
	size_t	len;		/* Actual length of data in the buffer		*/
	char buf[IOBUFSZ];	/* Buffer itself				*/
} _stm_buf_area[IOBUFCNT];	/* We declare a static buffers area		*/

QUEUE	free_bufs = QUEUE_INITIALIZER,
	busy_bufs = QUEUE_INITIALIZER;

				/* Primitives used to performs signaling	*/
pthread_cond_t	start_reading_sign	= PTHREAD_COND_INITIALIZER,
		start_sending_sign	= PTHREAD_COND_INITIALIZER,
		start_scanning_sign	= PTHREAD_COND_INITIALIZER;


/*
 *++
 *
 *  DESCRIPTION: Process busy buffers pool, get a ready to send buffer, send over network,
 *		return sent buffer into the free buffers pool
 *
 *  INPUT:
 *	NONE
 *
 *  OUTPUT:
 *	NONE
 *
 *  RETURN VALUE:
 *      NONE
 *
 *--
 */
void *	send_stream2vt	(void * arg)
{
int	status, count;
struct	timespec stime = {0, 0}, etime = {0, 0}, delta = { 5, 0} ;
struct _stm_buf	*sbuf;
pthread_mutex_t dummy_mutex = PTHREAD_MUTEX_INITIALIZER;

	$LOG(STS$K_INFO, "%d (%08x) : start %s()",  __FUNCTION__, pid, pid);

	/*
	 * Send header to client
	 */
	if ( send(vtsd, ans, sizeof(ans) - 1, 0) !=  (sizeof(ans) - 1) )
		{
		close(vtsd);
		return $LOG(STS$K_FATAL, "%d (%08x) : Error while sending answer header to client : %s",
			pid, pid, strerror(errno));
		}

	/*
	 * Main loop of waiting ready to send buffer, get the buffer , send it to the VT
	 */
	while ( !exit_flag )
		{
		/*
		 * Is there ready buffer with data to send ?
		 */
		if ( 1 & (status = $REMQHEAD(&busy_bufs, &sbuf, &count)) )
			{
			/*
			 * Drop a next multimedia stream shit-portion to VT
			 */
			if ( sbuf->len != send(vtsd, sbuf->buf, sbuf->len, 0) )
				{
				/*
				 * In case of any error - set exit_flag
				 */
				$LOG(STS$K_ERROR, "%d (%08x) : send() -> %d", pid, pid, exit_flag = errno);
				break;
				}

			/*
			 * Return a buffer in the free buffers pool, and signaling if it the pool was empty!
			 */
			$INSQHEAD(&free_bufs, sbuf, &count);

			if ( (count < 3) && (status  = pthread_cond_signal(&start_reading_sign)) )
				$LOG(STS$K_ERROR, "%d (%08x) : pthread_cond_signal() -> %d", pid, pid, status);
			}

		/*
		** Prepary to wait a signaling by condition
		*/
		if ( status = pthread_mutex_lock (&dummy_mutex) )
			$LOG(STS$K_ERROR, "pthread_mutex_lock() -> %d", status );

		/*
		** Start waiting for <buf_delay> time interval.
		*/
		if ( status = clock_gettime(CLOCK_MONOTONIC, &stime) )
			$LOG(STS$K_ERROR, "clock_gettime -> %d", status );

		__starlet$add_time (&stime, &delta, &etime);

		if ( status = pthread_cond_timedwait(&start_sending_sign, &dummy_mutex, &etime) )
			if ( status != ETIMEDOUT )
				$LOG(STS$K_ERROR, "pthread_cond_timedwait() -> %d", status);

		if ( status = pthread_mutex_unlock (&dummy_mutex) )
			$LOG(STS$K_ERROR, "pthread_mutex_unlock() -> %d", status);
		}

	$LOG(STS$K_INFO, "%d (%08x) : end %s(), status = %d, exit_flag = %d",  __FUNCTION__, pid, pid, status, exit_flag);

	return	NULL;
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
void *	read_stream4dat	(void *arg)
{
int	status, count;
struct	timespec stime = {0, 0}, etime = {0, 0}, delta = { 0, 300 * 1000} ; /* 300 millisecs */
struct _stm_buf	*sbuf;
pthread_mutex_t dummy_mutex = PTHREAD_MUTEX_INITIALIZER;

	$LOG(STS$K_INFO, "%d (%08x) : start %s()",  __FUNCTION__, pid, pid);

	/*
	 * Main loop of reading data from stream file ...
	 */
	while ( !exit_flag )
		{
		/*
		 * Is there free buffer ?
		 */
		while (1 & (status = $REMQHEAD(&free_bufs, &sbuf, &count)) )
			{
			/*
			* Try to read a next portion into the buffer
			*/
			if ( 0 > (sbuf->len = fread(sfd, sbuf->buf, IOBUFSZ, 0)) )
				{
				$LOG(STS$K_ERROR, "%d (%08x) : read() -> %d", pid, pid, exit_flag = errno);

				$INSQHEAD(&free_bufs, sbuf, &count);
				break;
				}
			else if ( !sbuf->len )
				{
				/* EOF ? Return buffer into the pool */
				$INSQHEAD(&free_bufs, sbuf, &count);
				break;
				}

			/*
			 * Insert buffer with data into the busy buffers pool, send signal if it was a first buffer
			 */
			$INSQTAIL(&busy_bufs, sbuf, &count);

			if ( (count > (IOBUFCNT-3)) && (status  = pthread_cond_signal(&start_sending_sign)) )
				$LOG(STS$K_ERROR, "%d (%08x) : pthread_cond_signal() -> %d", pid, pid, status);
			}

		/*
		** Prepary to wait a signaling by condition
		*/
		if ( status = pthread_mutex_lock (&dummy_mutex) )
			$LOG(STS$K_ERROR, "pthread_mutex_lock() -> %d", status );

		/*
		** Start waiting for <buf_delay> time interval.
		*/
		if ( status = clock_gettime(CLOCK_MONOTONIC, &stime) )
			$LOG(STS$K_ERROR, "clock_gettime -> %d", status );

		__starlet$add_time (&stime, &delta, &etime);

		if ( status = pthread_cond_timedwait(&start_reading_sign, &dummy_mutex, &etime) )
			if ( status != ETIMEDOUT )
				$LOG(STS$K_ERROR, "pthread_cond_timedwait() -> %d", status);

		if ( status = pthread_mutex_unlock (&dummy_mutex) )
			$LOG(STS$K_ERROR, "pthread_mutex_unlock() -> %d", status);
		}

	$LOG(STS$K_INFO, "%d (%08x) : end %s(), status = %d, exit_flag = %d",  __FUNCTION__, pid, pid, status, exit_flag);

	return	NULL;
}


/*
 *++
 *
 * DESCRIPTION:
 *      Cyclically read files in specified directory and sent in to stream buffer
 *          (Processed in separate thread)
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
void* scan_dir (void *arg)
{
DIR     *dir;
struct  dirent *dent;
char    *dirname = (char*)arg, filename[NAME_MAX];

int	length, fd, wd, status;
char	n_buf [sizeof(struct inotify_event) + NAME_MAX + 1];
struct	inotify_event *event = (struct inotify_event *) &n_buf;
pthread_mutex_t dummy_mutex = PTHREAD_MUTEX_INITIALIZER;

	$LOG(STS$K_INFO, "%d (%08x) : Scanning thread for '%s' was started", pid, pid, dirname);

	/*
	 * Init inotify and add watching
	 */
	if ( (fd = inotify_init()) == -1 )
	{
		exit_flag = $LOG(STS$K_FATAL, "%d (%08x) : initialization inotify %s failure : %s", pid, pid, dirname, strerror(errno));
		return NULL;

	}

	if ( 0 > (wd = inotify_add_watch(fd, dirname, IN_CLOSE_WRITE)))
		{
		exit_flag = $LOG(STS$K_FATAL, "inotify_add_watch -> %d", errno);
		return	NULL;
		}

	$TRACE("%d (%08x) : Inotify for '%s' registered", pid, pid, dirname);

	/*
	 * Save path to the directory with torrent files with specified content_id and open it
	 */
	if ( (dir = opendir(dirname)) == NULL )
		{
		exit_flag = $LOG(STS$K_FATAL, "%d (%08x) : Opening directory %s failure : %s", pid, pid, dirname, strerror(errno));
		return NULL;
		}
	else	$TRACE("%d (%08x) : %s is opened", pid, pid, dirname);

	/*
	 * Scan directory for files, pattern '*.dat'
	 */
	while ( !exit_flag && (dent = readdir(dir)) )
		{
		if ( !strstr(&dent->d_name[0], ".dat") )
			continue;

		/*
		 * Open next file in directory
		 */
		sprintf(filename, "%s/%s", dirname, &dent->d_name[0]);
		if ( !(sfd = fopen(&filename[0], "rb")) )
			$LOG(STS$K_ERROR, "%d (%08x) : Opening file %s failure : %s", pid, pid, filename, strerror(errno));
		else	$TRACE("%d (%08x) : File %s is opened", pid, pid,  filename);

		/*
		 * Send signal to read_stream4dat ()
		 */
		if ( status = pthread_cond_signal(&start_reading_sign) )
			$LOG(STS$K_ERROR, "%d (%08x) : pthread_cond_signal() -> %d", pid, pid, status);

		/*
		** Prepary to wait a signaling by condition
		*/
		if ( status = pthread_mutex_lock (&dummy_mutex) )
			$LOG(STS$K_ERROR, "pthread_mutex_lock() -> %d", status );

		if ( status = pthread_cond_wait(&start_reading_sign, &dummy_mutex) )
			$LOG(STS$K_ERROR, "pthread_cond_wait() -> %d", status);

		if ( status = pthread_mutex_unlock (&dummy_mutex) )
			$LOG(STS$K_ERROR, "pthread_mutex_unlock() -> %d", status);

		fclose(sfd);
		$LOG(STS$K_SUCCESS, "%d (%08x) : File %s is closed", pid, pid, &filename[0]);
		}

	closedir(dir);
	$TRACE("%d (%08x) : Dir %s is closed", pid, pid, dirname);

	/*
	 * Now we start reading files by using inotify
	 */
	while ( !exit_flag )
		{
		/*
		 * Get one file
		 */
		$TRACE("%d (%08x) : Waiting notify", pid, pid);

		if( 0 >  (status = poll(&fd, 1, 13 * 1000)) )
			{
			if ( errno != EAGAIN )
				$LOG(STS$K_ERROR, "poll() -> %d", errno);

			continue;
			}

		$TRACE("%d (%08x) : Notify gotten", pid, pid);

		length = read(fd, &n_buf[0], sizeof(n_buf));

		/*
		 * Open next file in directory
		 */
		sprintf(&filename[0], "%s/%s", dirname, &event->name[0]);
		if ( (sfd = fopen(&filename[0], "rb")) == NULL )
		{
			$LOG(STS$K_ERROR, "%d (%08x) : Opening file %s failure : %s", pid, pid, filename, strerror(errno));
			exit_flag = 1;
			break;
		}
		$LOG(STS$K_SUCCESS, "%d (%08x) : File %s is opened", pid, pid, &filename[0]);


		/*
		 * Send signal to read_stream4dat ()
		 */
		if ( status = pthread_cond_signal(&start_reading_sign) )
			$LOG(STS$K_ERROR, "%d (%08x) : pthread_cond_signal() -> %d", pid, pid, status);

		/*
		** Prepary to wait a signaling by condition
		*/
		if ( status = pthread_mutex_lock (&dummy_mutex) )
			$LOG(STS$K_ERROR, "pthread_mutex_lock() -> %d", status );

		if ( status = pthread_cond_wait(&start_reading_sign, &dummy_mutex) )
			$LOG(STS$K_ERROR, "pthread_cond_wait() -> %d", status);

		if ( status = pthread_mutex_unlock (&dummy_mutex) )
			$LOG(STS$K_ERROR, "pthread_mutex_unlock() -> %d", status);

		fclose(sfd);
		$LOG(STS$K_SUCCESS, "%d (%08x) : File %s is closed", pid, pid, filename);
	}

	inotify_rm_watch(fd, wd);
	close(fd);

	$LOG(STS$K_SUCCESS, "%d (%08x) : Scanning thread was stopped", pid, pid);
}



/*
 *++
 *
 *  DESCRIPTION:
 *      Start scanning directory thread and sending stream to client
 *
 *  INPUT:
 *      client_sock[in] -   socket descriptor of connected client
 *
 *  OUTPUT:
 *	NONE
 *
 *  RETURN VALUE:
 *	Status code (See StarLet.h -> Logging facility (STS$K codes)
 *
 *--
 */
int start_stream_agent(char* content_id, int _vtsd)
{
pthread_t stream2vt_tid, stream4dat_tid, scanner_tid;
char dir_name[PATH_MAX];
int status = 0, i, count;

	$LOG(STS$K_SUCCESS, "%d (%08x) : Streaming agent was started", getpid(), getpid());

	/*
	 * Initialize variables
	 */
	exit_flag = 0;

	/*
	 * Save process information
	 */
	pid = getpid();
	ppid = getppid();

	strcpy(content_id, content_id);
	vtsd = _vtsd;

	/*
	 * Free buffer pool preinitialization
	 */
	for (i = 0; i < IOBUFCNT; i++)
		$INSQTAIL(&free_bufs, &_stm_buf_area[i], &count);


	/*
	 * Create and launch scanning directory thread
	 */
	sprintf(dir_name, "../torrent/%s", content_id);
	if ( pthread_create(&scanner_tid, NULL, scan_dir, (void*) dir_name) )
		{
		close(vtsd);
		return $LOG(STS$K_ERROR, "%d (%08x) : Creation scanning thread was failed : %s", pid, pid, strerror(errno));
		}

	/*
	 * Start streaming thread
	 */
	if ( pthread_create(&stream2vt_tid, NULL, send_stream2vt, NULL) )
		{
		close(vtsd);
		return $LOG(STS$K_ERROR, "%d (%08x) : Creation streaming thread was failed : %s", pid, pid, strerror(errno));
		}

	status = pthread_join(scanner_tid, NULL);
	status = pthread_join(stream2vt_tid, NULL);
	status = pthread_join(stream4dat_tid, NULL);

	return $LOG(status, "%d (%08x) : Streaming agent was stopped", pid, pid);
}

// TEMP, ONLY FOR DEBUG!!!!!
int create_and_listen(int *sock, unsigned int port)
{
struct sockaddr_in local;       /* server socket address structure  */

	/*
	 * Create an TCP socket and checking that creation is success,
	 *	otherwise return bad status and save error code
	 */
	if ( ( *sock = socket(AF_INET, SOCK_STREAM, 0) ) == -1 )
		return $LOG(STS$K_FATAL, "Socket creation failure : %s", strerror(errno));

	$TRACE("STM-Hypervisor-%s", "TCP Socket was created");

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

	$TRACE("STM-Hypervisor-Socket has binded to port %d", port);

	/*
	 * Switching socket to listening mode
	 */
	if( listen(*sock, 1) == -1 )
		return $LOG(STS$K_FATAL, "Start listening is failed : %s", strerror(errno));

	return $LOG(STS$K_SUCCESS, "Socket is listening port %d now", port);
}

void	main	()
{
int sock, client_sock = 0;
unsigned int port = 6689, i = 0;
struct sockaddr_in remote;          /* client socket address structure      */
socklen_t len = sizeof(remote);     /* length of adress structure           */
struct buffer
{
    unsigned int len;
    char data[4096];
}
buf;

char *tmp, content_id[STMS_K_MAXCIDLEN];


	/*
	 * Create, open and start listening TCP socket
	 */
	if ( create_and_listen(&sock, port) != STS$K_SUCCESS )
		exit(EXIT_FAILURE);

	/*
	 * Accept incomming connection
	 */
	if ( ( client_sock = accept(sock, (struct sockaddr*)&remote, &len) ) == -1 )
	{
		$LOG(STS$K_FATAL, "Accepting connection failure : %s", strerror(errno));
		exit(EXIT_FAILURE);
	}
	$TRACE("Accepted new connection on port %d from %s:%d",	port,
								inet_ntoa(remote.sin_addr),
								ntohs(remote.sin_port));

	/*
	 * Reading byte-by-byte HTTP's header up to termination sequence: <CR><LF><CR><LF>
	 */
	for (i = 0; i < 4096; i++ )
	{
		if ( recv(client_sock, &buf.data[i], 1, 0) != 1 )
		{
			close(client_sock);
			$LOG(STS$K_FATAL, "Receiving header from client %s:%d failure : %s",	inet_ntoa(remote.sin_addr),
												ntohs(remote.sin_port),
												strerror(errno));
			exit(EXIT_FAILURE);
		}

		if ( ( i >= 4 ) && ( buf.data[i-3] == '\r' ) && ( buf.data[i-2] == '\n' ) &&
			   ( buf.data[i-1] == '\r' ) && ( buf.data[i] == '\n' ) )
		{
			buf.len = i-3;
			break;
		}
	}

	$TRACE("Client request:\n%.*s\n", buf.len, &buf.data[0]);

	/*
	 * Parse HTTP-request for get content_id of channel
	 */
	tmp = strchr(&buf.data[0], '/');
	tmp = strtok(tmp, " ");
	sprintf(&content_id[0], "%s\0", tmp+1);
	$TRACE("Requested content_id : \"%s\"", &content_id[0]);

	start_stream_agent(&content_id[0], client_sock);



}
