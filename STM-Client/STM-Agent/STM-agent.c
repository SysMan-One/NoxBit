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
#include <sys/socket.h>
#include <sys/inotify.h>
#include <stdio.h>
#include <errno.h>
#include <string.h>
#include <dirent.h>
#include <pthread.h>

/*
 * Defines and icnludes for enable extend trace and logging
 */
#define		__TRACE__						/* Enable $TRACE facility macro				*/
#define		_DEBUG							/* Turn ON additional debuging output of the $LOG	*/
#define		__FAC__	"STM-agent"					/* Enable empty FAC prefix				*/
#include	"/media/sf_Works/Demos/Streaming-System/StarLet.h"	/* Trace and logging utils				*/
#include	"/media/sf_Works/Demos/Streaming-System/STM-defines.h"

/*
 * Header of answer which will be sent to client
 */
static const char ans[] = {
				"HTTP/1.1 200 OK\r\n"
				"Version: HTTP/1.1\r\n"
				"Content-Type: application/octet-stream\r\n"
				"\r\n"
			  };

PROC_INFO agent;		/* process information                          */

STM_BUFFER stm;			/* stream buffer for synchronize threads data	*/
int exit_flag;			/* flag for wprking/stoping scanning thread     */

SOCK_LIST *head, *tail;		/* list of socket descriptors                   */

pthread_mutex_t pool_mutex,	/* mutex for block stream buffer		*/
		list_mutex;	/* mutex for block list of queues		*/
pthread_cond_t condition;


/* //TEMP
 * Add new socket descriptor to the list
 */
int add_item(int client_sock)
{
SOCK_LIST *new_item;

	/*
	 * Create and initialize new item with specific socket descriptor
	 */
	if ( (new_item = (SOCK_LIST*)malloc(sizeof(SOCK_LIST))) == NULL )
		return $LOG(STS$K_ERROR, "%d (%08x) : Cannot alocate memory for new socket descriptor %d", agent.pid, agent.pid, client_sock);

	new_item->client_sock = client_sock;
	new_item->next = new_item->prev = NULL;

	/*
	 * Block list for preventing add/remove items
	 */
	pthread_mutex_lock(&list_mutex);
	{
		/*
		 * Add created item to the end of list
		 */
		if ( head == NULL )
			head = new_item;
		else
		{
			new_item->prev = tail;
			tail->next = new_item;
		}
		tail = new_item;

	}
	pthread_mutex_unlock(&list_mutex);

	return $LOG(STS$K_SUCCESS, "%d (%08x) : item %d was added", agent.pid, agent.pid, client_sock);
}


/* //TEMP
 * Remove list item with specific socket descriptor
 */
int rem_item(SOCK_LIST *curr)
{
int client_sock = curr->client_sock;

	/*
	 * Block list for preventing add/remove items
	 */
	pthread_mutex_lock(&list_mutex);
	{
		if ( (curr == head) && (curr == tail) )
			head = tail = NULL;
		else if ( curr == head )
		{
			curr->next->prev = NULL;
			head = head->next;
		}
		else if ( curr == tail )
		{
			curr->prev->next = NULL;
			tail = tail->prev;
		}
		else
		{
			curr->prev->next = curr->next;
			curr->next->prev = curr->prev;
		}

		free(curr);
	}
	pthread_mutex_unlock(&list_mutex);

	return $LOG(STS$K_SUCCESS, "%d (%08x) : item %d was removed", agent.pid, agent.pid, client_sock);
}


/* //TEMP
 * Check if list of clients is not empty (any termninals connected)
 */
int clients()
{
int status = 0;

	pthread_mutex_lock(&list_mutex);
	{
		if ( head != NULL )
			status = 1;
	}
	pthread_mutex_unlock(&list_mutex);

	return status;
}


/* //TEMP
 * Put chunk to stream buffer
 */
void put_chunk(BUFFER buf)
{
	pthread_mutex_lock(&pool_mutex);
	{
		if ( stm.count == MAX_BUF_COUNT )
			pthread_cond_wait(&condition, &pool_mutex);

		if ( !exit_flag )
		{
			memcpy(&stm.chunks[stm.end++ % MAX_BUF_COUNT], &buf, sizeof(BUFFER));
			stm.count++;
			stm.count %= MAX_BUF_COUNT + 1;
		}
	}
	pthread_mutex_unlock(&pool_mutex);
	pthread_cond_signal(&condition);
}


/* //TEMP
 * Get chunk to stream buffer
 */
void get_chunk(BUFFER *buf)
{
	pthread_mutex_lock(&pool_mutex);
	{
		if ( !stm.count )
			pthread_cond_wait(&condition, &pool_mutex);

		if ( !exit_flag )
		{
			memcpy(buf, &stm.chunks[stm.top++ % MAX_BUF_COUNT], sizeof(BUFFER));
			stm.count--;
			stm.count %= MAX_BUF_COUNT + 1;
		}
	}
	pthread_mutex_unlock(&pool_mutex);
	pthread_cond_signal(&condition);
}

/*
 *
 *  DESCRIPTION:
 *      Check if any new data available on named pipe and read it
 *
 *  INPUT:
 *	content_id[out]	- array, where will be saved received content_id
 *
 *  OUTPUT:
 *	Fills the array by new new content_id
 *
 *  RETURN VALUE:
 *	Status code (See StarLet.h -> Logging facility (STS$K codes)
 *	(return Warning on no new data in the pipe)
 *
 *
 */
int read_from_ipc_socket(int *client_sock)
{
fd_set read_s;
struct timeval time_out;
int bytes, status;
char content_id[STMS_K_MAXCIDLEN];

	FD_ZERO(&read_s);
	FD_SET(agent.fd, &read_s);
	time_out.tv_sec = 5;		// one second for select
	time_out.tv_usec = 0;		//

	/*
	 * Check if new socket descriptor in ipc socket
	 */
	if ( (status = select(agent.fd + 1, &read_s, NULL, NULL, &time_out)) > 0 )
	{
		/*
		 * Read it
		 */
		if ( (bytes = recv_sock_descriptor(agent.fd, &content_id[0], client_sock)) == -1 )
		{
			/*
			 * Close named pipe and remove it
			 */
			close(agent.fd);
			return $LOG(STS$K_FATAL, "%d (%08x) : Error while reading from ipc socket : %s", agent.pid, agent.pid, strerror(errno));
		}
		else if ( bytes )
			return $LOG(STS$K_SUCCESS, "%d (%08x) : Received new socket descriptor", agent.pid, agent.pid);
	}
	else if ( status == -1 )
	{
		close(agent.fd);
		return $LOG(STS$K_FATAL, "%d (%08x) : Error while using 'select()' to IPC socket : %s", agent.pid, agent.pid, strerror(errno));
	}

	/*
	 * No data available but all good, return status - Warning
	 */
	return STS$K_WARN; //$LOG(STS$K_WARN, "%s", "No new data available from Named pipe");
}


/*
 * Receieve new client socket descriptor to STM-agent
 */
int recv_sock_descriptor(int ipc_sock, char *content_id, int *client_sock)
{
struct iovec vector;	/* file name from the child */
struct msghdr msg;	/* full message */
struct cmsghdr cmsg;	/* control message with the fd */

	/*
	 * Set up the iovec for the content_id
	 */
	vector.iov_base = content_id;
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
		return $LOG(STS$K_ERROR, "%d (%08x) : Error while receiving socket descriptor via IPC socket : %s", agent.pid, agent.pid, strerror(errno));

	/*
	 * Grab the file descriptor from the control structure
	 */
	memcpy(client_sock, CMSG_DATA(&cmsg), sizeof(*client_sock));

	return $LOG(STS$K_SUCCESS, "%d (%08x) : New socket descriptor was received with content_id \"%s\"", agent.pid, agent.pid, content_id);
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
char    *dirname = (char*)arg,
	filename[NAME_MAX];
FILE    *file;

BUFFER   buf;

int	length, fd, wd;
char	n_buf [sizeof(struct inotify_event) + NAME_MAX + 1];
struct	inotify_event *event = (struct inotify_event *) &n_buf;

	$LOG(STS$K_SUCCESS, "%d (%08x) : Scanning thread was started", agent.pid, agent.pid);

	/*
	 * Init inotify and add watching
	 */
	if ( (fd = inotify_init()) == -1 )
	{
		$LOG(STS$K_ERROR, "%d (%08x) : initialization inotify %s failure : %s", agent.pid, agent.pid, dirname, strerror(errno));
		exit_flag = 1;
		return NULL;

	}
	wd = inotify_add_watch(fd, dirname, IN_CLOSE_WRITE);

	$LOG(STS$K_SUCCESS, "%d (%08x) : Inotify registered", agent.pid, agent.pid);

	/*
	 * Save path to the directory with torrent files with specified content_id and open it
	 */
	if ( (dir = opendir(dirname)) == NULL )
	{
		$LOG(STS$K_ERROR, "%d (%08x) : Opening directory %s failure : %s", agent.pid, agent.pid, dirname, strerror(errno));
		exit_flag = 1;
		return NULL;
	}

	$LOG(STS$K_SUCCESS, "%d (%08x) : Dir %s is opened", agent.pid, agent.pid, dirname);

	/*
	 * Read files in directory and copy to stream buffer
	 */
	for ( dent = readdir(dir); (dent != NULL) & !exit_flag ; dent = readdir(dir) )
	{		
		if ( !strstr(&dent->d_name[0], ".dat") )
			continue;

		/*
		 * Open next file in directory
		 */
		sprintf(&filename[0], "%s/%s", dirname, &dent->d_name[0]);
		if ( (file = fopen(&filename[0], "rb")) == NULL )
		{
			$LOG(STS$K_ERROR, "%d (%08x) : Opening file %s failure : %s", agent.pid, agent.pid, filename, strerror(errno));
			exit_flag = 1;
			break;
		}

		$LOG(STS$K_SUCCESS, "%d (%08x) : File %s is opened", agent.pid, agent.pid,  &filename[0]);

		/*
		 * Read chunks from file and put it to stream buffer
		 */
		while ( ((buf.len = fread(&buf.data[0], 1, MAX_BUF_SZ, file)) > 0) & !exit_flag )
			put_chunk(buf);

		fclose(file);
		$LOG(STS$K_SUCCESS, "%d (%08x) : File %s is closed", agent.pid, agent.pid, &filename[0]);
	}
	closedir(dir);
	$LOG(STS$K_SUCCESS, "%d (%08x) : Dir %s is closed", agent.pid, agent.pid, dirname);

	/*
	 * Now we start reading files by using inotify
	 */
	while ( !exit_flag )
	{		
		/*
		 * Get one file
		 */
		//TODO add select/poll
		$LOG(STS$K_SUCCESS, "%d (%08x) : Waiting notify", agent.pid, agent.pid);
		length = read(fd, &n_buf[0], sizeof(n_buf));
		$LOG(STS$K_SUCCESS, "%d (%08x) : Notify gotten", agent.pid, agent.pid);

		/*
		 * Open next file in directory
		 */
		sprintf(&filename[0], "%s/%s", dirname, &event->name[0]);
		if ( (file = fopen(&filename[0], "rb")) == NULL )
		{
			$LOG(STS$K_ERROR, "%d (%08x) : Opening file %s failure : %s", agent.pid, agent.pid, filename, strerror(errno));
			exit_flag = 1;
			break;
		}
		$LOG(STS$K_SUCCESS, "%d (%08x) : File %s is opened", agent.pid, agent.pid, &filename[0]);

		/*
		 * Read chunks from file and put it to stream buffer
		 */
		while ( ((buf.len = fread(&buf.data[0], 1, MAX_BUF_SZ, file)) > 0) & !exit_flag )
			put_chunk(buf);

		fclose(file);
		$LOG(STS$K_SUCCESS, "%d (%08x) : File %s is closed", agent.pid, agent.pid, &filename[0]);
	}

	inotify_rm_watch(fd, wd);
	close(fd);

	$LOG(STS$K_SUCCESS, "%d (%08x) : Scanning thread was stopped", agent.pid, agent.pid);
}


/*
 *++
 *
 *  DESCRIPTION:
 *	Sending stream chunks from stream buffer to terminals
 *      (Processed in separate thread)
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
void* send_stream(void *arg)
{
BUFFER buf;
SOCK_LIST *curr, *tmp;

	$LOG(STS$K_SUCCESS, "%d (%08x) : Streaming thread was started", agent.pid, agent.pid);

	/*
	 * Start sending video stream
	 */
	while ( head != NULL )
	{
		/*
		 * Get chunk from streaming queue
		 */
		get_chunk(&buf);

		/*
		 * Main loop of sending chunk to every socket descriptor in the list
		 */
		for (curr = head; curr; curr = curr->next )
		{
			/*
			 * Send chunk to client
			 */
			if ( send(curr->client_sock, &buf.data[0], buf.len, 0) == -1 )
			{
				(errno == ECONNRESET) ?
					$LOG(STS$K_WARN, "%d (%08x) : Stream sending aborted : %s", agent.pid, agent.pid, strerror(errno)) :
					$LOG(STS$K_ERROR, "%d (%08x) : Stream sending failure : %s", agent.pid, agent.pid, strerror(errno));

				/*
				 * Save pointer to current item, then shift to the next item and delete current
				 */
				tmp = curr;
				rem_item(tmp);
			}
		}
	}

	$LOG((exit_flag = STS$K_SUCCESS), "%d (%08x) : Streaming thread was stopped", agent.pid, agent.pid);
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
int start_stream_agent(char* content_id, int client_sock)
{
pthread_t scan_thrd, stm_thrd;
char dir_name[PATH_MAX];
BUFFER buf;
int status = 0;

	$LOG(STS$K_SUCCESS, "%d (%08x) : Streaming agent was started", getpid(), getpid());

	/*
	 * Initialize variables
	 */
	exit_flag = 0;
	head = tail = NULL;
	pthread_mutex_init(&pool_mutex, NULL);
	pthread_cond_init(&condition, NULL);

	/*
	 * Save process information
	 */
	agent.pid = getpid();
	agent.ppid = getppid();
	strcpy(&agent.content_id[0], content_id);

	/*
	 * Create and launch scanning directory thread
	 */
	sprintf(&dir_name[0], "../torrent/%s", content_id);
	if ( pthread_create(&scan_thrd, NULL, scan_dir, (void*)&dir_name[0]) != 0 )
	{
		close(client_sock);
		return $LOG(STS$K_ERROR, "%d (%08x) : Creation scanning thread was failed : %s",	agent.pid,
													agent.pid,
													strerror(errno));
	}

	/*
	 * Send header to client
	 */
	if ( send(client_sock, &ans[0], sizeof(ans), 0) !=  sizeof(ans) )
	{
		close(client_sock);
		return $LOG(STS$K_ERROR, "%d (%08x) : Error while sending answer header to client : %s",	agent.pid,
														strerror(errno));
	}
	add_item(client_sock);

	/*
	 * Start streaming thread
	 */
	if ( pthread_create(&stm_thrd, NULL, send_stream, (void*)&client_sock) != 0 )
	{
		close(client_sock);
		return $LOG(STS$K_ERROR, "%d (%08x) : Creation streaming thread was failed : %s",	agent.pid,
													agent.pid,
													strerror(errno));
	}

	/*
	 * Main loop of waiting new socket descriptors and launching streaming threads
	 */
	while ( !exit_flag )
	{

		if ( (status = read_from_ipc_socket(&client_sock)) == STS$K_FATAL )
		{
			exit_flag = 1;
			break;
		}
		else if ( status == STS$K_WARN )
			continue;

		/*
		 * Send header to client
		 */
		if ( send(client_sock, &ans[0], sizeof(ans), 0) !=  sizeof(ans) )
		{
			close(client_sock);
			return $LOG(STS$K_ERROR, "%d (%08x) : Error while sending answer header to client : %s",	agent.pid,
															agent.pid,
															strerror(errno));
		}
		add_item(client_sock);
	}

	pthread_cond_broadcast(&condition);
	pthread_join(scan_thrd, NULL);
	pthread_join(stm_thrd, NULL);

	return $LOG(status, "%d (%08x) : Streaming agent was stopped", agent.pid, agent.pid);
}



/*
 * Main function - parse command line arguments and start STM-Downloader
 */
int main (int argc, char *argv[])
{
int client_sock = 0;
char content_id[STMS_K_MAXCIDLEN];

	agent.fd = atoi(argv[1]);

	if ( recv_sock_descriptor(agent.fd, &content_id[0], &client_sock) != STS$K_SUCCESS )
		exit(1);

/*	pthread_t thrd;
	char dir_name[] = "../torrent/channel01";

	pthread_create(&thrd, NULL, scan_dir, (void*)&dir_name[0]);

	pthread_join(thrd, NULL);
*/
	start_stream_agent(&content_id[0], client_sock);

	exit(0);
}
