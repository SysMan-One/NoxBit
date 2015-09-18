/*
** ++
**
**	ENVIRONMENT: Linux
**
**	ABSTRACT: Main hypervisor module, which accept TCP-connections on specific port and
**              launch components:
**                          STM-Downloader  - download TV stream using torrent bitprotocol
**                          STM-Agent       - stream TV stream to any terminals in LAN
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

PROC_INFO downloader;               /* Contains information about STM-Downloader process                        */
std::list<PROC_INFO*> agents;       /* Contains list of child STM-Agent processes and its content_id            */


/*
** Signal handler
*/
void signal_handler(int sig, siginfo_t *siginfo, void *context)
{
int status = 0;

    if ( sig != SIGCHLD)
        return;

    $LOG(STS$K_SUCCESS, "Main : Signal handled, sending PID -- %d", siginfo->si_pid);

    /*
    ** Check which child process finished
    */
    if ( siginfo->si_pid == downloader.pid )
    {
        /*
        ** Close named pipe and erase Downloader process information structure
        */
        close(downloader.fd);
        remove(&downloader.pipe_name[0]);
        downloader.pid = 0;
    }
    else /* One of STM-Agents processes finished */
    {
        /*
        ** Find process with 'content_id' in list close named pipe and delete info from memory
        */
        for (std::list<PROC_INFO*>::iterator it = agents.begin(); it != agents.end(); ++it)
        {
            if ( (*it)->pid == siginfo->si_pid )
            {
                close((*it)->fd);
                remove(&(*it)->pipe_name[0]);
                delete (*it);
                break;
            }
        }
    }

    /*
    ** Destroy zombi child process
    */
    waitpid(siginfo->si_pid, &status, WNOHANG);

    $LOG(STS$K_SUCCESS, "Main : %s", "Signal processing finished");
}


/*
** Prints usage syntaxis (more setting will be added)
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
**      sock[out]	-	pointer to variable, which store socket descriptor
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
struct sockaddr_in local;       /* server socket address structure  */
int status = 0;                 /* store status code of system call */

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
    ** Set to NonBlocking mode
    */
/*  if ( ( status = fcntl(*sock, F_SETFL, O_NONBLOCK, 1) ) == -1 )
    {
        $LOG(STS$K_ERROR,"Switching to non-blocked mode failure : %s", port , strerror(errno));
        return status;
    }
*/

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
**      Check if STM-Downloader process is stared and add new content_id to queue (using Named Pipe)
**      otherwise lauch child process STM-Downloader (using fork())
**
**  FORMAL PARAMETERS:
**
**      content_id[in]  -	pointer to string contains requested content_id (channel id)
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
    ** Start STM-Downloader process if not exist and/or send content_id to it
    */

    if ( !downloader.pid )
    {
        /*
        ** Save initial startingcontent_id (Maybe will useful in the future, now it is not nessessary)
        */
        strcpy(&downloader.content_id[0], content_id);

        /*
        ** Create named pipe for sending content_id`s to STM-Downloader
        */
        remove(&downloader.pipe_name[0]);
        if ( mkfifo(&downloader.pipe_name[0], 0777) )
        {
                $LOG(STS$K_ERROR, "Main : Named pipe \"%s\" creation failed : %s", &downloader.pipe_name[0], strerror(errno));
                return -1;
        }
        $LOG(STS$K_SUCCESS, "Main : Named pipe \"%s\" is created", &downloader.pipe_name[0]);

        /*
        ** Create child STM-Downloader process
        */
        switch ( downloader.pid = fork() )
        {
            /* On any error */
            case -1:
                $LOG(STS$K_ERROR, "Main : Forking STM-Downloader failure : %s", strerror(errno));
                return -1;

            /* Child process branch (entry point) */
            case 0:
                /*
                ** Change name of process
                */
                prctl(PR_SET_NAME, "STM-Downloader");
                $LOG(STS$K_SUCCESS, "STM-Downloader : PID -- %d", getpid());

                if ( start_downloader(content_id) == -1 )
                    rv = 1;
                exit(rv);

            /* Parent (continue after switch) bransh */
            default:
                /*
                ** Open Named Pipe for sending future requested content_ids
                */
                $LOG(STS$K_SUCCESS, "Main : STM-Downloader forked with PID -- %d", downloader.pid);
                downloader.ppid = getpid();
                if ( (downloader.fd = open(&downloader.pipe_name[0], O_WRONLY)) == -1 )
                {
                    $LOG(STS$K_ERROR, "Main : Cannot open Named pipe  \"%s\" : %s", &downloader.pipe_name[0], strerror(errno));
                    return -1;
                }
                $LOG(STS$K_SUCCESS, "Main : Named pipe \"%s\" is opened", &downloader.pipe_name[0]);
        }
    }
    else
    {
        /*
        ** STM-Downloader already started, add new content_id
        */
        if ( (sent_bytes = write(downloader.fd, content_id, strlen(content_id))) == -1 )
        {
            $LOG(STS$K_ERROR, "Main : Error while writing to Named pipe  \"%s\" : %s", &downloader.pipe_name[0], strerror(errno));
            close(downloader.fd);
            remove(&downloader.pipe_name[0]);
            return -1;
        }
        $LOG(STS$K_SUCCESS, "Main : Written %d bytes to Named pipe \"%s\"", sent_bytes, &downloader.pipe_name[0]);
        $LOG(STS$K_INFO, "Main : Message to Named pipe  \"%s\" : %.*s", &downloader.pipe_name[0], sent_bytes, content_id);
    }

    return 0;
}


/*
**++
**
**  FUNCTIONAL DESCRIPTION:
**
**      Check if STM-Agent process with specific content_id is stared and add new content_id to queue (using Named Pipe)
**      otherwise lauch child process STM-Agent with specific content_id (channel id) (using fork())
**
**  FORMAL PARAMETERS:
**
**      content_id[in]  -	pointer to string contains content_id (channel id)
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
PROC_INFO *agent = (PROC_INFO*)malloc(sizeof(PROC_INFO));
int rv = 0, sent_bytes = 0;
//pthread_t thrd;

    /*
    ** Erase agent structure for prevent any trash in fields
    */
    memset(agent, '\0', sizeof(PROC_INFO));

    /*
    ** Find already started process with 'content_id'
    */
    for (std::list<PROC_INFO*>::iterator it = agents.begin(); it != agents.end(); ++it)
    {
        if ( !strcmp(&(*it)->content_id[0], content_id) )
        {
            agent = *it;
            break;
        }
    }    

    /*
    ** If agent not found - start new child STM-agent process
    */
    if ( !agent->pid )
    {
        /*
        ** Save Name of named pipe and content_id of Agent
        */
        sprintf(&agent->pipe_name[0], "/tmp/%s", content_id);
        strcpy(&agent->content_id[0], content_id);

        /*
        ** Create named pipe for sending future requested content_id`s to STM-Agent
        */        
        remove(&agent->pipe_name[0]);
        if ( mkfifo(&agent->pipe_name[0], 0777) )
        {
                $LOG(STS$K_ERROR, "Main : Named pipe \"%s\" creation failed : %s", &agent->pipe_name[0], strerror(errno));
                return -1;
        }

        /*
        ** Create new child process "STM-agent" with 'content_id' or add new client socket descriptor to it
        */
        switch ( agent->pid = fork() )
        {
            /* On any error */
            case -1:
                $LOG(STS$K_ERROR, "Main : Forking Streaming agent failure : %s", strerror(errno));
                return -1;

            /* STM-agent branch (entry point) */
            case 0:
                prctl(PR_SET_NAME, "STM-Agent");
                $LOG(STS$K_SUCCESS, "STM-Agent : PID -- %d", getpid());

                if ( start_stream_agent(content_id, client_sock) == -1)
                    rv = 1;
                exit(rv);

           /* Main branch */
           default:

/*
**-------------------------------------------------------------------------------
**                          TEMPORARY BLOCK FOR DEBUGGING
*
struct tempor
{
    int sock;
    char*content_id;
};
struct tempor tmp;

    tmp.sock = client_sock;
    tmp.content_id = content_id;

    pthread_create(&thrd, NULL, start_stream_agent, (void*)&tmp);
    agent->pid = 1;

/*
**                              END OF TEMPORARY BLOCK
**------------------------------------------------------------------------------
*/
                $LOG(STS$K_SUCCESS, "Main : STM-Agent forked with PID -- %d", agent->pid);
                if ( (agent->fd = open(&agent->pipe_name[0], O_WRONLY)) == -1 )
                {
                    $LOG(STS$K_ERROR, "Main : Cannot open Named pipe  \"%s\" : %s", &agent->pipe_name[0], strerror(errno));
                    return -1;
                }
                $LOG(STS$K_SUCCESS, "Main : Named pipe \"%s\" is opened", &agent->pipe_name[0]);
                agents.push_back(agent);
        }
    }
    else
    {
        /*
        ** Send new client socket descriptor to STM-Agent
        */
        if ( (sent_bytes = write(agent->fd, (void*)&client_sock, sizeof(int))) == -1 )
        {
            $LOG(STS$K_ERROR, "Main : Error while writing to Named pipe  \"%s\" : %s", &agent->pipe_name[0], strerror(errno));
            close(agent->fd);
            remove(&agent->pipe_name[0]);
            return -1;
        }
        $LOG(STS$K_SUCCESS, "Main : Written %d bytes to Named pipe \"%s\"", sent_bytes, &agent->pipe_name[0]);
        $LOG(STS$K_INFO, "Main : Message to Named pipe  \"%s\" : %d", &agent->pipe_name[0], client_sock);
    }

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
int sock, client_sock = 0;
unsigned int port;

struct sigaction act;               /* struct for redefine signal handler   */
struct sockaddr_in remote;          /* client socket address structure      */
socklen_t len = sizeof(remote);     /* length of adress structure           */
CHUNK buf;

char *tmp, content_id[256];

    /*
    ** Register own signal handler for recieving SIGCHLD signal form STM-Downloader and STM-Agents
    **  Use the sa_sigaction field because the handles has two additional parameters
    **  The SA_SIGINFO flag tells sigaction() to use the sa_sigaction field, not sa_handler
    **  The SA_RESTART flag tells sigaction() to recall interrupted system call after process signal
    */
    memset (&act, '\0', sizeof(act));
    act.sa_sigaction = &signal_handler;
    act.sa_flags = SA_SIGINFO | SA_RESTART;
    if ( sigaction(SIGCHLD, &act, NULL) == -1 )
    {
        $LOG(STS$K_ERROR, "Main : Registering signal handler failure : %s", strerror(errno));
        exit(1);
    }

    /*
    ** Initialize 'downloader' structure
    */
    memset(&downloader, '\0', sizeof(PROC_INFO));
    sprintf(&downloader.pipe_name[0], "/tmp/%s", TORRENT_NP_NAME);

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
    }

    /*
    ** Close socket
    */
    close(sock);
    exit(0);
}

