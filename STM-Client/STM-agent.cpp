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
#include "STM-defines.h"


PROC_INFO agent;            /* process information                          */

STM_BUFFER stm;             /* stream buffer for synchronize threads data   */
int exit_flag,              /* flag for wprking/stoping scanning thread     */
    stm_count;              /* surrent count of streaming threads           */

SOCK_LIST *top, *end;       /* list of socket descriptors                   */

pthread_mutex_t mutex,       /* mutex for block stream buffer               */
                list_mutex;  /* mutex for block list of queues              */
pthread_cond_t condition;


/*
** Add new socket descriptor to the list
*/
void add_item(int client_sock)
{
SOCK_LIST *new_item;

    /*
    ** Create and initialize new item with specific socket descriptor
    */
    new_item = (SOCK_LIST*)malloc(sizeof(SOCK_LIST));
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
    stm_count++;

    $LOG(STS$K_SUCCESS, "STM-agent (PID %d) : item %d was added, stm_count %d", agent.pid, client_sock, stm_count);
}


/*
** Remove list item with specific socket descriptor
*/
void rem_item(SOCK_LIST *curr)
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

        delete curr;
    }
    pthread_mutex_unlock(&list_mutex);
    stm_count--;

    $LOG(STS$K_SUCCESS, "STM-agent (PID %d) : item %d was removed, stm_count %d", agent.pid, client_sock, stm_count);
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
void put_chunk(CHUNK buf)
{
    pthread_mutex_lock(&mutex);
    {
        if ( stm.count == MAX_CHUNK_COUNT )
            pthread_cond_wait(&condition, &mutex);

        if ( !exit_flag )
        {
            memcpy(&stm.chunks[stm.end++ % MAX_CHUNK_COUNT], &buf, sizeof(chunk));
            stm.count++;
            stm.count %= MAX_CHUNK_COUNT + 1;
        }
    }
    pthread_mutex_unlock(&mutex);
    pthread_cond_signal(&condition);
}


/*
** Get chunk to stream buffer
*/
void get_chunk(CHUNK *buf)
{
    pthread_mutex_lock(&mutex);
    {
        if ( !stm.count )
            pthread_cond_wait(&condition, &mutex);

        if ( !exit_flag )
        {
            memcpy(buf, &stm.chunks[stm.top++ % MAX_CHUNK_COUNT], sizeof(chunk));
            stm.count--;
            stm.count %= MAX_CHUNK_COUNT + 1;
        }
    }
    pthread_mutex_unlock(&mutex);
    pthread_cond_signal(&condition);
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
char    filename[ARR_MAX_SIZE], dir_name[ARR_MAX_SIZE];

DIR     *dir;
struct  dirent *dent;

FILE    *file;
CHUNK   buf;


    $LOG(STS$K_SUCCESS, "STM-agent (PID %d): %s", agent.pid, "Scanning thread was started");

    /*
    ** Save path to the directory with torrent files with specified content_id and open it
    */
    strcpy(&dir_name[0], (char*)arg);
    if ( (dir = opendir(&dir_name[0])) == NULL )
    {        
        $LOG(STS$K_ERROR, "STM-agent (PID %d) : Opening directory %s failure : %s", agent.pid, &dir_name[0], strerror(errno));
        exit_flag = 1;
        return NULL;
    }

    /*
    ** Main loop of reading files from dir and sending video stream
    */
    while ( !exit_flag )
    {
        /*
        ** We skip files '.' and '..'
        */
        dent = readdir(dir);
        dent = readdir(dir);

        /*
        ** Now we are waiting until directory wont`be empty
        */
        for ( dent = readdir(dir) ; (dent == NULL) & !exit_flag ; dent = readdir(dir) )
        {
            sleep(1);

            /*
            ** Reopen dir for updating directory info
            */
            closedir(dir);
            dir  = opendir(&dir_name[0]);

            /*
            ** Skip '.' and '..' again
            */
            dent = readdir(dir);
            dent = readdir(dir);
        }

        /*
        ** Directory contains any files: read it and copy to stream buffer
        */
        while ( (dent != NULL)  & !exit_flag )
        {
            /*
            ** Open next file in directory
            */
            sprintf(filename, "%s/%s", &dir_name[0], &dent->d_name[0]);
            if ( (file = fopen(&filename[0], "rb")) == NULL )
            {
                $LOG(STS$K_ERROR, "PID %d : Opening file %s failure : %s", agent.pid, filename, strerror(errno));
                break;
            }

            /*
            ** Read chunks from file and put it to stream buffer
            */
            while ( ((buf.size = fread(&buf.data[0], 1, MAX_CHUNK_SZ, file)) > 0) & !exit_flag )
                put_chunk(buf);

            fclose(file);
            dent = readdir(dir);
        }

        /*
        ** Reopen dir for next iteration of reading files loop
        */
        closedir(dir);
        dir = opendir(&dir_name[0]);

    }

    closedir(dir);
    exit_flag = 1;

    $LOG(STS$K_SUCCESS, "PID %d : %s", agent.pid, "Scanning thread was stopped");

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
CHUNK buf;
SOCK_LIST *curr, *tmp;
int client_sock = *(int*)arg;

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
            if ( send(curr->client_sock, &buf.data[0], buf.size, 0) == -1 )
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
    $LOG(STS$K_SUCCESS, "STM-agent (PID %d) : Streaming thread %d was stopped", agent.pid, client_sock);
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
//void* start_stream_agent(void *arg)
{
int received_bytes, status = 0;
fd_set read_s;
struct timeval time_out;
pthread_t scan_thrd, stm_thrd;
char dir_name[ARR_MAX_SIZE];
CHUNK buf;

/*
**-----------------------------------------------------------------------------------------
**                      TEMPORARY BLOCK FOR DEBUGGING
*
struct tempor
{
    int sock;
    char*content_id;
};

struct tempor tmp = *((struct tempor*)arg);

int client_sock = tmp.sock;
char *content_id = tmp.content_id;
/*
**-----------------------------------------------------------------------------------------
*/

    $LOG(STS$K_SUCCESS, "STM-agent (PID %d) : %s", agent.pid, "Streaming agent was started");

    /*
    ** Initialize variables
    */
    exit_flag = 0;
    stm_count = 0;
    top = end = NULL;
    pthread_mutex_init(&mutex, NULL);
    pthread_cond_init(&condition, NULL);

    /*
    ** Save process information
    */
    agent.pid = getpid();
    agent.ppid = getppid();
    strcpy(&agent.content_id[0], content_id);
    sprintf(&agent.pipe_name[0], "/tmp/%s", content_id);

    /*
    ** Open Named pipe
    */
    if ( (agent.fd = open(&agent.pipe_name[0], O_RDONLY | O_NONBLOCK)) == -1 )
    {
        $LOG(STS$K_ERROR, "STM-agent (PID %d) : Cannot open Named pipe  \"%s\" : %s", agent.pid, &agent.pipe_name[0], strerror(errno));
        return -1;
    }
    $LOG(STS$K_SUCCESS, "STM-agent (PID %d) : Named pipe \"%s\" is opened", agent.pid, &agent.pipe_name[0]);

    /*
    ** Create and launch scanning directory thread
    */
    sprintf(&dir_name[0], "torrent/%s", content_id);
    if ( pthread_create(&scan_thrd, NULL, scan_dir, (void*)&dir_name[0]) != 0 )
    {
        $LOG(STS$K_ERROR, "STM-agent (PID %d) : Creation scanning thread was failed : %s", agent.pid, strerror(errno));
        close(client_sock);
        return -1;
    }

    /*
    ** Prepare header of answer
    */
    buf.size = sprintf(&buf.data[0],    "HTTP/1.1 200 OK\r\n"
                                        "Version: HTTP/1.1\r\n"
                                        "Content-Type: application/octet-stream\r\n"
                                        "\r\n");
    /*
    ** Send header to client
    */
    if ( send(client_sock, &buf.data[0], buf.size, 0) !=  buf.size )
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
        FD_ZERO(&read_s);
        FD_SET(agent.fd, &read_s);
        time_out.tv_sec = 1 ; //one second for select() timeout;

        if ( (status = select(agent.fd + 1, &read_s, NULL, NULL, &time_out)) > 0 )
        {
            if ( (received_bytes = read(agent.fd, (void*)&client_sock, sizeof(int))) == -1 )
            {
                $LOG(STS$K_ERROR, "STM-agent (PID %d) : Error while reading from Named pipe  \"%s\" : %s", agent.pid, &agent.pipe_name[0], strerror(errno));
                continue;
                close(agent.fd);
                remove(&agent.pipe_name[0]);
                status = -1;
                break;
            }
            else if ( received_bytes )
            {
                $LOG(STS$K_SUCCESS, "STM-agent (PID %d) : Read %d bytes from Named pipe  \"%s\"", agent.pid, received_bytes, &agent.pipe_name[0]);
                $LOG(STS$K_INFO, "STM-agent (PID %d) : Message from Named pipe  \"%s\" : %d", agent.pid, &agent.pipe_name[0], client_sock);

                /*
                ** Prepare header of answer
                */
                buf.size = sprintf(&buf.data[0],    "HTTP/1.1 200 OK\r\n"
                                                    "Version: HTTP/1.1\r\n"
                                                    "Content-Type: application/octet-stream\r\n"
                                                    "\r\n");
                /*
                ** Send header to client
                */
                if ( send(client_sock, &buf.data[0], buf.size, 0) !=  buf.size )
                {
                    $LOG(STS$K_ERROR, "STM-agent (PID %d) : Error while sending answer header to client : %s", agent.pid, strerror(errno));
                    close(client_sock);
                    status = -1;
                    break;
                }

                /*
                ** Add socket descriptor to the list
                */
                add_item(client_sock);
            }
        }
        else if ( status == -1 )
        {
            $LOG(STS$K_ERROR, "STM-agent (PID %d) : Error while use 'select()' to Named pipe  \"%s\" : %s", agent.pid, &agent.pipe_name[0], strerror(errno));
            close(agent.fd);
            remove(&agent.pipe_name[0]);
            status = -1;
            break;
        }
    }

    pthread_join(scan_thrd, NULL);
    pthread_join(stm_thrd, NULL);

    $LOG(STS$K_SUCCESS, "STM-agent (PID %d) : %s", agent.pid, "Streaming agent was stopped");

    return 0;
}
