/*
** ++
**
**	ENVIRONMENT: Linux
**
**	ABSTRACT: STM-Downloader module: contains implementation of downloader,
**              which using libTorrent for download TV stream using bittorrent protocol
**
**	AUTHOR: Artem R. Laishev
**
**	CREATION DATE: 31-AUG-2015
**
**	MODIFICATION HISTORY:
**
**		NONE
**
** --
**/
#include <sys/socket.h>
#include <sys/inotify.h>
#include <stdio.h>
#include <errno.h>
#include <string.h>
#include <dirent.h>
#include <pthread.h>

/*
** Defines and icnludes for enable extend trace and logging
*/
#define		__TRACE__		/* Enable $TRACE facility macro				*/
#define		_DEBUG			/* Turn ON additional debuging output of the $LOG	*/
#define		__FAC__	"STM-agent"	/* Enable empty FAC prefix				*/
#include	"../../StarLet.h"	/* Trace and logging utils				*/
#include	"../../STM-defines.h"


PROC_INFO agent;		/* process information                          */

STM_BUFFER stm;			/* stream buffer for synchronize threads data	*/
int exit_flag;			/* flag for wprking/stoping scanning thread     */

SOCK_LIST *top, *end;		/* list of socket descriptors                   */

pthread_mutex_t pool_mutex,	/* mutex for block stream buffer		*/
		list_mutex;	/* mutex for block list of queues		*/
pthread_cond_t condition;


/*
** Add new socket descriptor to the list
*/
int add_item(int client_sock)
{
SOCK_LIST *new_item;

	/*
	** Create and initialize new item with specific socket descriptor
	*/
	if ( (new_item = (SOCK_LIST*)malloc(sizeof(SOCK_LIST))) == NULL )
		return $LOG(STS$K_ERROR, "STM-agent (PID %d) : Cannot alocate memory for new socket descriptor %d", agent.pid, client_sock);

	new_item->client_sock = client_sock;
	new_item->next = new_item->prev = NULL;

	/*
	** Block list for preventing add/remove items
	*/
	pthread_mutex_lock(&list_mutex);
	{
		/*
		** Add created item to the end of list
		*/
		if ( top == NULL )
			top = new_item;
		else
		{
			new_item->prev = end;
			end->next = new_item;
		}
		end = new_item;

	}
	pthread_mutex_unlock(&list_mutex);

	return $LOG(STS$K_SUCCESS, "STM-agent (PID %d) : item %d was added", agent.pid, client_sock);
}


/*
** Remove list item with specific socket descriptor
*/
int rem_item(SOCK_LIST *curr)
{
int client_sock = curr->client_sock;

	/*
	** Block list for preventing add/remove items
	*/
	pthread_mutex_lock(&list_mutex);
	{
		if ( (curr == top) && (curr == end) )
			top = end = NULL;
		else if ( curr == top )
		{
			curr->next->prev = NULL;
			top = top->next;
		}
		else if ( curr == end )
		{
			curr->prev->next = NULL;
			end = end->prev;
		}
		else
		{
			curr->prev->next = curr->next;
			curr->next->prev = curr->prev;
		}

		free(curr);
	}
	pthread_mutex_unlock(&list_mutex);

	return $LOG(STS$K_SUCCESS, "STM-agent (PID %d) : item %d was removed", agent.pid, client_sock);
}


/*
** Check if list of clients is not empty (any termninals connected)
*/
int clients()
{
int status = 0;

	pthread_mutex_lock(&list_mutex);
	{
		if ( top != NULL )
			status = 1;
	}
	pthread_mutex_unlock(&list_mutex);

	return status;
}


/*
** Put chunk to stream buffer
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


/*
** Get chunk to stream buffer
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
char *content_id[STMS_K_MAXCIDLEN];

	FD_ZERO(&read_s);
	FD_SET(agent.fd, &read_s);
	time_out.tv_sec = 5;		// one second for select
	time_out.tv_usec = 0;		//

	/*
	** Check if new socket descriptor in ipc socket
	*/
	if ( (status = select(agent.fd + 1, &read_s, NULL, NULL, &time_out)) > 0 )
	{
		/*
		** Read it
		*/
		if ( (bytes = recv_sock_descriptor(agent.fd, &content_id[0], client_sock)) == -1 )
		{
			/*
			** Close named pipe and remove it
			*/
			close(agent.fd);
			return $LOG(STS$K_FATAL, "Error while reading from ipc socket : %s", strerror(errno));
		}
		else if ( bytes )
			return $LOG(STS$K_SUCCESS, "%s", "Received new socket descriptor");
	}
	else if ( status == -1 )
	{
		close(agent.fd);
		return $LOG(STS$K_FATAL, "Error while using 'select()' to IPC socket : %s", strerror(errno));
	}

	/*
	** No data available but all good, return status - Warning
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
struct cmsghdr *cmsg;	/* control message with the fd */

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
	 * Allocate memory in stack for receive control message
	 */
	cmsg = (struct cmsghdr*)alloca(sizeof(struct cmsghdr) + sizeof(*client_sock));
	cmsg->cmsg_len = sizeof(struct cmsghdr) + sizeof(*client_sock);
	msg.msg_control = cmsg;
	msg.msg_controllen = cmsg->cmsg_len;

	/*
	 * Get message from STM-Hypervisor
	 */
	if ( !recvmsg(ipc_sock, &msg, 0) )
		return $LOG(STS$K_ERROR, "Error while receiving socket descriptor via IPC socket : %s", strerror(errno));

	/*
	 * Grab the file descriptor from the control structure
	 */
	memcpy(client_sock, CMSG_DATA(cmsg), sizeof(*client_sock));

	return $LOG(STS$K_SUCCESS, "New socket descriptor was received with content_id \"%s\"", content_id);
}


/*
**++
**
**  FUNCTIONAL DESCRIPTION:
**
**      Cyclically read files in specified directory and sent in to stream buffer
**          (Processed in separate thread)
**
**  FORMAL PARAMETERS:
**
**      arg[in] -	pointer to the name of the directory, contains files, corresponding content_id
**
**  RETURN VALUE:
**
**      always NULL
**
**--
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

	$LOG(STS$K_SUCCESS, "%d : %s", agent.pid, "Scanning thread was started");

	/*
	 * Init inotify and add watching
	 */
	if ( (fd = inotify_init()) == -1 )
	{
		$LOG(STS$K_ERROR, "%d : initialization inotify %s failure : %s", agent.pid, dirname, strerror(errno));
		exit_flag = 1;
		return NULL;

	}
	wd = inotify_add_watch(fd, dirname, IN_CLOSE_WRITE);

	$LOG(STS$K_SUCCESS, "%d : %s", agent.pid, "Inotify registered");

	/*
	** Save path to the directory with torrent files with specified content_id and open it
	*/
	if ( (dir = opendir(dirname)) == NULL )
	{
		$LOG(STS$K_ERROR, "%d : Opening directory %s failure : %s", agent.pid, dirname, strerror(errno));
		exit_flag = 1;
		return NULL;
	}

	$LOG(STS$K_SUCCESS, "%d : Dir %s is opened", agent.pid, dirname);

	/*
	 * Skip files "." and ".." if existing
	 */
	//while ( ( (dent = readdir(dir)) != NULL ) && ( !strcmp(dent->d_name[0], ".") ) && ( !strcmp(dent->d_name[0], ".") ) && !exit_flag );
	//TEMP
	dent = readdir(dir);
	dent = readdir(dir);
	dent = readdir(dir);

	/*
	 * Read files in directory and copy to stream buffer
	 */
	for ( dent; (dent != NULL) & !exit_flag ; dent = readdir(dir) )
	{
		/*
		** Open next file in directory
		*/
		sprintf(&filename[0], "%s/%s", dirname, &dent->d_name[0]);
		if ( (file = fopen(&filename[0], "rb")) == NULL )
		{
			$LOG(STS$K_ERROR, "PID %d : Opening file %s failure : %s", agent.pid, filename, strerror(errno));
			exit_flag = 1;
			break;
		}

		$LOG(STS$K_SUCCESS, "%d : File %s is opened", agent.pid, &filename[0]);

		/*
		** Read chunks from file and put it to stream buffer
		*/
		while ( ((buf.len = fread(&buf.data[0], 1, MAX_BUF_SZ, file)) > 0) & !exit_flag )
			put_chunk(buf);

		fclose(file);
		$LOG(STS$K_SUCCESS, "%d : File %s is closed", agent.pid, &filename[0]);
	}
	closedir(dir);
	$LOG(STS$K_SUCCESS, "%d : Dir %s is closed", agent.pid, dirname);

	/*
	 * Now we start reading files by using inotify
	 */
	while ( !exit_flag )
	{		
		/*
		 * Get one file
		 */
		$LOG(STS$K_SUCCESS, "%d : Waiting notify", agent.pid);
		length = read(fd, &n_buf[0], sizeof(n_buf));
		$LOG(STS$K_SUCCESS, "%d : Notify gotten", agent.pid);

		/*
		** Open next file in directory
		*/
		sprintf(&filename[0], "%s/%s", dirname, &event->name[0]);
		if ( (file = fopen(&filename[0], "rb")) == NULL )
		{
			$LOG(STS$K_ERROR, "PID %d : Opening file %s failure : %s", agent.pid, filename, strerror(errno));
			exit_flag = 1;
			break;
		}
		$LOG(STS$K_SUCCESS, "%d : File %s is opened", agent.pid, &filename[0]);

		/*
		** Read chunks from file and put it to stream buffer
		*/
		while ( ((buf.len = fread(&buf.data[0], 1, MAX_BUF_SZ, file)) > 0) & !exit_flag )
			put_chunk(buf);

		fclose(file);
		$LOG(STS$K_SUCCESS, "%d : File %s is closed", agent.pid, &filename[0]);
	}

	inotify_rm_watch(fd, wd);
	close(fd);

	$LOG(STS$K_SUCCESS, "%d : %s", agent.pid, "Scanning thread was stopped");
	return NULL;
}


/*
**++
**
**  FUNCTIONAL DESCRIPTION:
**
**
**
**  FORMAL PARAMETERS:
**
**      arg[in] -
**
**  RETURN VALUE:
**
**      NONE
**
**--
*/
void* send_stream(void *arg)
{
BUFFER buf;
SOCK_LIST *curr, *tmp;

	$LOG(STS$K_SUCCESS, "STM-agent (PID %d) : Streaming thread was started", agent.pid);

	/*
	** Start sending video stream
	*/
	while ( clients() )
	{
		/*
		** Get chunk from streaming queue
		*/
		get_chunk(&buf);

		/*
		** Get head of list
		*/
		pthread_mutex_lock(&list_mutex);
		{
			curr = top;
		}
		pthread_mutex_unlock(&list_mutex);

		/*
		** Main loop of sending chunk to every socket descriptor in the list
		*/
		while ( curr != NULL )
		{
			/*
			** Send chunk to client
			*/
			if ( send(curr->client_sock, &buf.data[0], buf.len, 0) == -1 )
			{
				if ( errno == ECONNRESET )
					$LOG(STS$K_WARN, "STM-agent (PID %d) : Stream sending aborted : %s", agent.pid, strerror(errno));
				else
					$LOG(STS$K_ERROR, "STM-agent (PID %d) : Stream sending failure : %s", agent.pid, strerror(errno));

				/*
				** Save pointer to current item, then shift to the next item and delete current
				*/
				tmp = curr;
				curr = curr->next;
				rem_item(tmp);
			}
			else
				curr = curr->next;
		}
	}

	exit_flag = 1;
	$LOG(STS$K_SUCCESS, "STM-agent (PID %d) : Streaming thread was stopped", agent.pid);
	return NULL;
}


/*
**++
**
**  FUNCTIONAL DESCRIPTION:
**
**      Start scanning directory thread and sending stream to client
**
**  FORMAL PARAMETERS:
**
**      client_sock[in] -   socket descriptor of connected client
**
**  RETURN VALUE:
**
**     -1		-	any error occurs
**      0		-	stream finished (client closed connection)
**
**--
*/
int start_stream_agent(char* content_id, int client_sock)
{
pthread_t scan_thrd, stm_thrd;
char dir_name[PATH_MAX];
BUFFER buf;
int status = 0;

	$TRACE("STM-agent (PID %d) : %s", getpid(), "Streaming agent was started");

	/*
	** Initialize variables
	*/
	exit_flag = 0;
	top = end = NULL;
	pthread_mutex_init(&pool_mutex, NULL);
	pthread_cond_init(&condition, NULL);

	/*
	** Save process information
	*/
	agent.pid = getpid();
	agent.ppid = getppid();
	strcpy(&agent.content_id[0], content_id);

	/*
	** Create and launch scanning directory thread
	*/
	sprintf(&dir_name[0], "../torrent/%s", content_id);
	if ( pthread_create(&scan_thrd, NULL, scan_dir, (void*)&dir_name[0]) != 0 )
	{
		close(client_sock);
		return $LOG(STS$K_ERROR, "STM-agent (PID %d) : Creation scanning thread was failed : %s",	agent.pid,
														strerror(errno));
	}

	/*
	** Prepare header of answer
	*/
	buf.len = sprintf(&buf.data[0],	"HTTP/1.1 200 OK\r\n"
					"Version: HTTP/1.1\r\n"
					"Content-Type: application/octet-stream\r\n"
                                        "\r\n");
	/*
	** Send header to client
	*/
	if ( send(client_sock, &buf.data[0], buf.len, 0) !=  buf.len )
	{
		$LOG(STS$K_ERROR, "STM-agent (PID %d) : Error while sending answer header to client : %s", agent.pid, strerror(errno));
		close(client_sock);
		return -1;
	}
	add_item(client_sock);

	/*
	** Start streaming thread
	*/
	if ( pthread_create(&stm_thrd, NULL, send_stream, (void*)&client_sock) != 0 )
	{
		$LOG(STS$K_ERROR, "STM-agent (PID %d) : Creation streaming thread was failed : %s", agent.pid, strerror(errno));
		close(client_sock);
		return -1;
	}

	/*
	** Main loop of waiting new socket descriptors and launching streaming threads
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
		** Prepare header of answer
		*/
		buf.len = sprintf(&buf.data[0],	"HTTP/1.1 200 OK\r\n"
						"Version: HTTP/1.1\r\n"
						"Content-Type: application/octet-stream\r\n"
						"\r\n");
		/*
		** Send header to client
		*/
		if ( send(client_sock, &buf.data[0], buf.len, 0) !=  buf.len )
		{
			$LOG(STS$K_ERROR, "STM-agent (PID %d) : Error while sending answer header to client : %s", agent.pid, strerror(errno));
			close(client_sock);
			return -1;
		}
		add_item(client_sock);
	}

	pthread_join(scan_thrd, NULL);
	pthread_join(stm_thrd, NULL);

	$LOG(STS$K_SUCCESS, "STM-agent (PID %d) : %s", agent.pid, "Streaming agent was stopped");

	return 0;
}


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
