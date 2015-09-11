#include "STM-defines.h"

pid_t torrent_pid, stm_pid;

int stm_downloader_started = 0,     /* flag for STM-Downloader process                              */
    torrent_fd = 0;

std::list<char*> content_ids;       /* List of channels (content_ids) which already streaming       */

/*
** Prints usage syntaxis
*/
void print_usage()
{
    fprintf(stdout, "Usage: <STM-hypervisor> <port>\n\n");
}


/*
**++
**
**  FUNCTIONAL DESCRIPTION:
**
**      Create a TCP server socket, bind it to specific port number
**      and start listen
**
**  FORMAL PARAMETERS:
**
**      sock[out]	-	pointer to socket descriptor
**      port[in]	-	number of local port to which bind socket
**
**  RETURN VALUE:
**
**      0		-	if all operation success
**     -1		-	otherwise
**
**--
*/
int create_and_listen(int *sock, int port)
{
struct sockaddr_in local;       /* server socket address structure                          */
int status = 0;

    /*
    ** Create an TCP socket and checking that creation is success,
    **	otherwise return bad status and save error code
    */
    *sock = socket(AF_INET, SOCK_STREAM, 0);
    if ( ( status = *sock ) < 0 )
    {
        $LOG(STS$K_ERROR, "Socket creation failure : %s", strerror(errno));
        return status;
    }
    $LOG(STS$K_SUCCESS, "%s", "TCP Socket was created");

    /*
    ** Filling local address structure
    */
    memset(&local, 0, sizeof(local));
    local.sin_family = AF_INET;
    local.sin_addr.s_addr = INADDR_ANY;
    local.sin_port = htons(port);

    /*
    ** Trying to bind created TCP socket to specific port
    **	if bind fails - save error code and return bad status
    */
    if ( ( status = bind(*sock, (sockaddr*)&local, sizeof(local)) ) < 0 )
    {
        $LOG(STS$K_ERROR,"Binding socket to port %d failure : %s", port , strerror(errno));
        return status;
    }
    $LOG(STS$K_SUCCESS, "Socket has binded to port %d", port);

    /*
    ** Switching socket to listening mode
    */
    if( (status = listen(*sock, 1)) == - 1 )
    {
        $LOG(STS$K_ERROR, "Start listening is failed : %s", strerror(errno));
        return status;
    }
    $LOG(STS$K_SUCCESS, "Socket is listening port %d now", port);

    return status;
}


/*
**++
**
**  FUNCTIONAL DESCRIPTION:
**
**      Check if STM-Downloader process is stared and add new content_id to queue
**      otherwise lauch child process STM-Downloader
**
**  FORMAL PARAMETERS:
**
**      content_id[in]  -	pointer to string contain content_id (channel id)
**
**  RETURN VALUE:
**
**      0		-	if all operation success
**     -1		-	otherwise
**
**--
*/
int start_downloader_process(char* content_id)
{
int sent_bytes = 0, rv = 0;

    /*
    ** Create STM-Downloader if not exist and send content_id to it
    */
    if ( !stm_downloader_started )
    {
        /*
        ** Create named pipe for sending content_id`s to STM-Downloader
        */
        if ( mkfifo(NAMEDPIPE_NAME, 0777) )
        {
                $LOG(STS$K_ERROR, "Main : Named pipe \"%s\" creation failed : %s", NAMEDPIPE_NAME, strerror(errno));
                return -1;
        }

        $LOG(STS$K_SUCCESS, "Main : Named pipe \"%s\" is created", NAMEDPIPE_NAME);

        switch ( torrent_pid = fork() )
        {
            case -1:
                $LOG(STS$K_ERROR, "Main : Forking STM-Downloader failure : %s", strerror(errno));
                return -1;

            case 0:
                prctl(PR_SET_NAME, "STM-Downloader");
                $LOG(STS$K_SUCCESS, "STM-Downloader : PID -- %d", getpid());

                if ( start_downloader(content_id) == -1 )
                    rv = 1;
                exit(rv);

            default:
                stm_downloader_started = 1;
                $LOG(STS$K_SUCCESS, "Main : STM-Downloader forked with PID -- %d", torrent_pid);

                if ( (torrent_fd = open(NAMEDPIPE_NAME, O_WRONLY)) == -1 )
                {
                    $LOG(STS$K_ERROR, "Main : Cannot open Named pipe  \"%s\" : %s", NAMEDPIPE_NAME, strerror(errno));
                    return -1;
                }
                $LOG(STS$K_SUCCESS, "Main : Named pipe \"%s\" is opened", NAMEDPIPE_NAME);
        }
    }
    else
    {
        if ( (sent_bytes = write(torrent_fd, content_id, strlen(content_id))) == -1 )
        {
            $LOG(STS$K_ERROR, "Main : Error while writing to Named pipe  \"%s\" : %s", NAMEDPIPE_NAME, strerror(errno));
            close(torrent_fd);
            remove(NAMEDPIPE_NAME);
            return -1;
        }
        $LOG(STS$K_SUCCESS, "Main : Written %d bytes to Named pipe \"%s\"", sent_bytes, NAMEDPIPE_NAME);
        $LOG(STS$K_INFO, "Main : Message to Named pipe  \"%s\" : %.*s", NAMEDPIPE_NAME, sent_bytes, content_id);
    }

    return 0;
}


/*
**++
**
**  FUNCTIONAL DESCRIPTION:
**
**      Check if STM-Agent process with specific content_id is stared and add new content_id to queue
**      otherwise lauch child process STM-Agent with cpecific content_id (channel id)
**
**
**  FORMAL PARAMETERS:
**
**      content_id[in]  -	pointer to string contain content_id (channel id)
**      client_sock[in]	-	socket descriptor of new connected client
**
**  RETURN VALUE:
**
**      0		-	if all operation success
**     -1		-	otherwise
**
**--
*/
int start_streamer_process(char* content_id, int client_sock)
{
int stm_agent_exist = 0, rv = 0;
pid_t stm_pid;
char *tmp;

    /*
    ** Check if STM-agent with content_id already started and send it socket descriptor or start it
    */
    for (std::list<char*>::iterator it = content_ids.begin(); it != content_ids.end(); ++it)
    {
        if ( !strcmp(*it, content_id) )
        {
            stm_agent_exist = 1;
            break;
        }
    }

    if ( !stm_agent_exist )
    {
        /*
        ** Create new child process "STM-agent" with 'content_id' or add new client socket descriptor to it
        */
        switch ( stm_pid = fork() )
        {
            case -1:
                $LOG(STS$K_ERROR, "Main : Forking Streaming agent failure : %s", strerror(errno));
                return -1;

            case 0:
                prctl(PR_SET_NAME, "STM-Agent");
                $LOG(STS$K_SUCCESS, "STM-Agent : PID -- %d", getpid());

                if ( start_stream_agent(content_id, client_sock) == -1)
                    rv = 1;
                exit(rv);

            default:
                $LOG(STS$K_SUCCESS, "Main : STM-Agent forked with PID -- %d", stm_pid);
                tmp = (char*)malloc(sizeof(strlen(content_id)));
                strcpy(tmp, content_id);
                content_ids.push_back(tmp);
         }
    }
    else
    {
        $LOG(STS$K_SUCCESS, "Main : STM-agent with content_id \"%s\" exist", content_id);
        //TODO fifo: Send client socket descriptor to STM-Agent
        //fwrite(fifo, content_id, client_sock);
    }
    stm_agent_exist = 0;

    return 0;
}

/*
**++
**
**  FUNCTIONAL DESCRIPTION:
**
**      Main funtion, start hypervisor and accept TCP connections
**
**  FORMAL PARAMETERS:
**
**      Command line arguments
**
**  RETURN VALUE:
**
**      0		-	if all operation success
**     -1		-	any error occured
**
**--
*/
int main(int argc, char* argv[])
{
int stm_agent_exist = 0;            /* flag for check if STM-agent with specific content_id exist   */

struct sockaddr_in remote;          /* client socket address structure                              */
socklen_t len = sizeof(remote);

int sock, client_sock, rv = 0;
unsigned int port;

pid_t stm_pid;

CHUNK buf;

char *tmp, content_id[256];

    remove(NAMEDPIPE_NAME);

    /*
    ** Parse arguments
    */
    if ( argc < 2 )
    {
        print_usage();
        exit(0);
    }

    port = atoi(argv[1]);

    /*
    ** Create, open and start listening TCP socket
    */
    if ( create_and_listen(&sock, port) == -1 )
        exit(1);

    /*
    ** Main cycle of waiting incoming connection and send answer
    */
    for ( ; ; )
    {
        /*
        ** Accept incomming connection
        */
        if ( ( client_sock = accept(sock, (sockaddr*)&remote, &len) ) < 0 )
        {
            $LOG(STS$K_ERROR, "Main : Accepting connection failure : %s", strerror(errno));
            exit(1);
        }
        $LOG(STS$K_SUCCESS, "Main : Accepted new connection on port %d from %s:%d", port, inet_ntoa(remote.sin_addr), ntohs(remote.sin_port));

        /*
        ** Reading byte-by-byte HTTP's header up to termination sequence: <CR><LF><CR><LF>
        */
        for (int i = 0; i < MAX_CHUNK_SZ; i++ )
        {
            if ( recv(client_sock, &buf.data[i], 1, 0) != 1 )
            {
                $LOG(STS$K_ERROR, "Main : Receiving header from client %s:%d failure : %s", inet_ntoa(remote.sin_addr),
                                                                                            ntohs(remote.sin_port), strerror(errno));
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
        tmp = strtok(tmp, " ");
        strcpy(&content_id[0], tmp+1);

        /*
        ** Start torrent downloader or add received cointent_id to exist process
        */
        if ( start_downloader_process(&content_id[0]) == -1 )
            exit(1);


        /*
        ** Start streaming process or add received cointent_id to exist process
        */
        if ( start_streamer_process(&content_id[0], client_sock) == -1 )
            exit(1);

        //TODO open pipe and receive messages

    }

    /*
    ** Close socket
    */
    close(sock);
    exit(0);
}

