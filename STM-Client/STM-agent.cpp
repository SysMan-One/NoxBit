/*
** ++
**
**	ENVIRONMENT: Linux
**
**	ABSTRACT:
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


STM_BUFFER stm;             /* stream buffer for synchronize threads data   */
int exit_flag;              /* flag for wprking/stoping scanning thread     */
pthread_mutex_t mutex;
pthread_cond_t condition;


/*
** Put chunk to stream buffer
*/
void stm_put(CHUNK buf)
{
    pthread_mutex_lock(&mutex);

    if ( stm.count == MAX_CHUNK_COUNT )
        pthread_cond_wait(&condition, &mutex);

    if ( !exit_flag )
    {
        memcpy(&stm.chunks[stm.end++ % MAX_CHUNK_COUNT], &buf, sizeof(chunk));
        stm.count++;
        stm.count %= MAX_CHUNK_COUNT + 1;
    }

    pthread_mutex_unlock(&mutex);
    pthread_cond_signal(&condition);
}


/*
** Get chunk to stream buffer
*/
void stm_get(CHUNK *buf)
{
    pthread_mutex_lock(&mutex);

    if ( !stm.count )
        pthread_cond_wait(&condition, &mutex);

    if ( !exit_flag )
    {
        memcpy(buf, &stm.chunks[stm.top++ % MAX_CHUNK_COUNT], sizeof(chunk));
        stm.count--;
        stm.count %= MAX_CHUNK_COUNT + 1;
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
**      arg[in] -	pointer to string, contains name of the directory
**
**  RETURN VALUE:
**
**      NONE
**
**--
*/
void* scan_dir (void *arg)
{
char *dir_name = (char*)arg;
char filename[256];
DIR *dir;
struct dirent *dent;
FILE *file;
CHUNK buf;
__pid_t pid = getpid();

    $LOG(STS$K_SUCCESS, "PID %d : %s", pid, "Scanning thread was started successfully");

    /*
    ** Open dir with torrent files with specified content_id
    */
    if ( (dir = opendir(dir_name)) == NULL )
    {        
        $LOG(STS$K_ERROR, "PID %d : Opening directory %s failure : %s", pid, dir_name, strerror(errno));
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
            dir  = opendir(dir_name);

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
            ** Open file and start reading bytes stream
            */
            sprintf(filename, "%s/%s", dir_name, &dent->d_name[0]);

            if ( (file = fopen(&filename[0], "rb")) == NULL )
            {
                $LOG(STS$K_ERROR, "PID %d : Opening file %s failure : %s", pid, filename, strerror(errno));
                break;
            }

            while ( ((buf.size = fread(&buf.data[0], 1, MAX_CHUNK_SZ, file)) > 0) & !exit_flag )
            {
                /*
                ** Put chunk from file to shared memory buffer
                */
                stm_put(buf);
            }

            fclose(file);
            dent = readdir(dir);
        }

        /*
        ** Reopen dir for next iteration of reading files loop
        */
        closedir(dir);
        dir = opendir(dir_name);

    }

    closedir(dir);

    $LOG(STS$K_SUCCESS, "PID %d : %s", pid, "Scanning thread was stopped successfully");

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
int start_stream_agent(int client_sock)
{
pthread_t scan_thrd;
char dir_name[256], *tmp;
chunk buf;
__pid_t pid = getpid();

    $LOG(STS$K_SUCCESS, "PID %d : %s", pid, "Streaming agent was started");

    /*
    ** Cleanup stream buffer
    */
    exit_flag = 0;
    memset(&stm, '\0', sizeof(stm));

    /*
	** Reading byte-by-byte HTTP's header up to termination sequence: <CR><LF><CR><LF>
	*/
    for (int i = 0; i < MAX_CHUNK_SZ; i++ )
	{
        if ( recv(client_sock, &buf.data[i], 1, 0) != 1 )
		{			
            $LOG(STS$K_ERROR, "PID %d : Receiving data failure : %s", pid, strerror(errno));
            close(client_sock);
			return -1;
		}

        if ( ( i >= 4 ) && ( buf.data[i-3] == '\r' ) && ( buf.data[i-2] == '\n' ) &&
                           ( buf.data[i-1] == '\r' ) && ( buf.data[i] == '\n' ) )
        {
            buf.size = i-3;
            break;
        }
	}

    $LOG(STS$K_INFO, "\n%.*s\n", buf.size, &buf.data[0]);

    /*
    ** Parse HTTP-request for get content_id of channel
    */
    tmp = strchr(&buf.data[0], '/');
    tmp = strtok(tmp," ");
    memcpy(&dir_name[0], tmp, strlen(tmp));

    /*
    ** Send content_id and dir_path to STM-downloader process and start streaming
    */
    //TODO

	/*
	** Prepare header of answer
	*/
    buf.size = sprintf(&buf.data[0],    "HTTP/1.1 200 OK\r\n"
                                        "Version: HTTP/1.1\r\n"
                                        "Content-Type: application/octet-stream\r\n"
                                        "\r\n");

    /*
    ** Create and launch scanning directory thread
    */
    if ( pthread_create(&scan_thrd, NULL, scan_dir, (void*)&dir_name[1]) != 0 )
    {        
        $LOG(STS$K_ERROR, "PID %d : Creation scanning thread was failed : %s", pid, strerror(errno));
        close(client_sock);
        return -1;
    }

	/*
	** Send header to client
	*/
    if ( send(client_sock, &buf.data[0], buf.size, 0) !=  buf.size )
	{
        $LOG(STS$K_ERROR, "PID %d : Error while sending answer header to client : %s", pid, strerror(errno));
        close(client_sock);
        exit_flag = 1;
		return -1;
	}

    /*
    ** Start sending video stream
    */
    while ( 1 )
    {
        /*
        ** Get chunk from stream buffer
        */
        stm_get(&buf);

        /*
        ** Send chunk to client
        */
        if ( send(client_sock, &buf.data[0], buf.size, 0) == -1 )
        {            
            if ( errno == ECONNRESET )
                $LOG(STS$K_WARN, "PID %d : Stream sending aborted : %s", pid, strerror(errno));
            else
                $LOG(STS$K_ERROR, "PID %d : Stream sending failure : %s", pid, strerror(errno));

            exit_flag = 1;
            break;
        }
    }

	/*
    ** Close client connection and stop scanning thread
	*/
    close(client_sock);

    pthread_cond_broadcast(&condition);
    pthread_join(scan_thrd, NULL);

    $LOG(STS$K_SUCCESS, "PID %d : %s", pid, "Streaming agent was stopped");

    return 0;
}
