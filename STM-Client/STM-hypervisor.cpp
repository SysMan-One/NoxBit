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
        perror("[ERROR] Socket creation failure");
        return status;
    }

    #if DEBUG_MODE
        fprintf(stdout, "[OK] Socket was created\n");
    #endif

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
        perror("[ERROR] Binding of socket is failure");
        return status;
    }

    port = ntohs(local.sin_port);

    #if DEBUG_MODE
        fprintf(stdout, "[OK] Socket has binded to port number %d\n", port);
    #endif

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
int sock, client_sock;
unsigned int port;
pid_t pid;
int rv = 0;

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
        perror("[ERROR] Start listening is failed");
        exit(1);
    }

    #if DEBUG_MODE
        fprintf(stdout, "[OK] Socket (port %d) is listening now...\n", port);
    #endif

    socklen_t len = sizeof(remote);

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
            perror("[ERROR] Accepting connection failure");
            exit(1);
        }

        #if DEBUG_MODE
            fprintf(stdout, "[OK] Socket (port %d) accepted connection from %s, %d\n", port, inet_ntoa(remote.sin_addr), ntohs(remote.sin_port));
        #endif

        start_stream_agent(client_sock);
        continue;

        /*
        ** After accepting connection create new child process "STM-agent"
        */
        switch ( pid=fork() )
        {
            case -1:
                perror("fork");
                exit(1);        /* exit from main process */

            case 0:
                printf(" CHILD: PID -- %d\n", getpid());
                printf(" CHILD: parent PID -- %d\n", getppid());

                start_stream_agent(client_sock);

                exit(rv);

            default:
                printf("PARENT: PID -- %d\n", getpid());
                printf("PARENT: child PID -- %d\n",pid);
          }
    }

    /*
    ** Close socket
    */
    close(sock);
    exit(0);
}

