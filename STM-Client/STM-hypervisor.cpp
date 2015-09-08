#include "STM-defines.h"

struct sockaddr_in local;	/* server socket address structure  */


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
**      Create a TCP server socket and bind it to specific port number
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
int create_socket(int *sock, int port)
{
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

    return status;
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
**	sock[out]	-	pointer to socket descriptor
**	port[in]	-	number of local port to which bind socket
**
**  RETURN VALUE:
**
**	0		-	if all operation success
** -1		-	otherwise
**
**--
*/
int main(int argc, char* argv[])
{
struct sockaddr_in remote;	/* client socket address structure  */
socklen_t len = sizeof(remote);
int sock, client_sock, rv = 0;
unsigned int port;
pid_t pid;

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
    ** Create and open TCP socket
    */
    if ( create_socket(&sock, port) == -1 )
        exit(1);

    /*
    ** Switching socket to listening mode
    */
    if( listen(sock, 1) == - 1 )
    {
        $LOG(STS$K_ERROR, "Start listening is failed : %s", strerror(errno));
        exit(1);
    }
    $LOG(STS$K_SUCCESS, "Socket is listening port %d now", port);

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
            $LOG(STS$K_ERROR, "Accepting connection failure : %s", strerror(errno));
            exit(1);
        }
        $LOG(STS$K_SUCCESS, "Accepted new connection on port %d from %s:%d", port, inet_ntoa(remote.sin_addr), ntohs(remote.sin_port));

        //TEMPORARY FOR DEBUGING
        start_stream_agent(client_sock);
        continue;
        //------------

        /*
        ** After accepting connection create new child process "STM-agent"
        */
        switch ( pid = fork() )
        {
            case -1:
                $LOG(STS$K_ERROR, "Forking failure : %s", strerror(errno));
                exit(1);

            case 0:
                $LOG(STS$K_SUCCESS, "  CHILD: PID -- %d", getpid());
                $LOG(STS$K_SUCCESS, "  CHILD: parent PID -- %d", getppid());

                if ( start_stream_agent(client_sock) == -1 )
                    exit(rv);

            default:
                $LOG(STS$K_SUCCESS, "  PARENT: PID -- %d", getpid());
                $LOG(STS$K_SUCCESS, "  PARENT: child PID -- %d", pid);
          }
    }

    /*
    ** Close socket
    */
    close(sock);
    exit(0);
}

