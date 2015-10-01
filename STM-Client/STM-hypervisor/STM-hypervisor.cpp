/*
 * ++
 *
 * ENVIRONMENT: Linux
 *
 * ABSTRACT: Main hypervisor module, which accept TCP-connections on specific port and
 *		launch components:
 *			STM-Downloader  - download TV stream using bittorrent protocol
 *			STM-Agent       - send TV stream to any terminals in LAN
 *
 * AUTHOR: Artem R. Laishev
 *
 * CREATION DATE: 31-AUG-2015
 *
 * MODIFICATION HISTORY:
 *
 *	NONE
 *
 * --
 */
#include <stdio.h>
#include <stdlib.h>
#include <errno.h>
#include <fcntl.h>
#include <sys/wait.h>
#include <sys/stat.h>
#include <sys/prctl.h>
#include <unistd.h>
#include <arpa/inet.h>
#include <list>

/*
 * Defines and icnludes for enable extend trace and logging
 */
#define		__TRACE__						/* Enable $TRACE facility macro				*/
#define		_DEBUG							/* Turn ON additional debuging output of the $LOG	*/
#define		__FAC__	"STM-Hypervisor"				/* Enable empty FAC prefix				*/
#include	"StarLet.h"						/* Trace and logging utils				*/
#include	"STM-defines.h"


/*
 * Global declarations
 */
PROC_INFO downloader;		/* Contains information about STM-Downloader process                    */
std::list<PROC_INFO*> agents;   /* Contains list of child STM-Agent processes and its content_id	*/


/*
 * Signal handler for catching finish signal from childs
 */
void signal_handler(int sig, siginfo_t *siginfo, void *context)
{
int status = 0;

	$TRACE("STM-Hypervisor-Signal handled, sending PID -- %d", siginfo->si_pid);

	/*
	** Check which child process finished
	*/
	if ( siginfo->si_pid == downloader.pid )
	{
		/*
		** Close and remove named pipe and erase Downloader pid
		*/
		close(downloader.fd);
		downloader.pid = 0;

		/*
		** Kill all Agents if Downloader process was broken
		*/
		for (std::list<PROC_INFO*>::iterator it = agents.begin(); it != agents.end(); ++it)
		{
			kill((*it)->pid, SIGKILL);
			waitpid((*it)->pid, &status, WNOHANG);
		}
	}
	else /* One of STM-Agents processes finished */
	{
		/*
		** Find process with 'content_id' in list and close named pipe and delete info from memory
		*/
		for (std::list<PROC_INFO*>::iterator it = agents.begin(); it != agents.end(); ++it)
		{			
			if ( (*it)->pid == siginfo->si_pid )
			{
				/*
				** Close IPC Unix socket and delete process information about agent from memory
				*/
				close((*it)->fd);
				free(*it);
				agents.remove(*it);

				/*
				 * Before sending content_id to DOwnloader check if in was not broken
				 */
				if ( !downloader.pid )
					break;

				/*
				** Send content id to Downloader for stop downloading
				*/
				if ( (status = write(downloader.fd, &(*it)->content_id[0], strlen(&(*it)->content_id[0]))) == -1 )
				{
					close(downloader.fd);
					remove(DWN_NP_NAME);
					$LOG(STS$K_ERROR, "Error while writing to Named pipe  \"%s\" : %s",	DWN_NP_NAME,
															strerror(errno));
					break;
				}
				$TRACE("STM-Hypervisor-Message to Named pipe  \"%s\" : %.*s",	DWN_NP_NAME,
												status,
												&(*it)->content_id[0]);
				$TRACE("STM-Hypervisor-Written %d bytes to Named pipe \"%s\"",	status,
												DWN_NP_NAME);

				break;
			}
		}
	}

	/*
	** Destroy zombi child process
	*/
	waitpid(siginfo->si_pid, &status, WNOHANG);

	/*
	** If All agents stopped - kill Downloader
	*/
	if ( agents.empty() && downloader.pid )
	{
		kill(downloader.pid, SIGUSR1);
		waitpid(siginfo->si_pid, &status, WNOHANG);
	}

	$TRACE("STM-Hypervisor-%s", "Signal processing finished");
}


/*
 * Prints usage syntaxis (more setting will be added)
 */
void print_usage()
{
	fprintf(stdout, "Usage: <STM-hypervisor> <port>\n\n");

	//TODO add host addr for ONC RPS
	//TODO add size of buffer for reading from file/sending to socket
	//TODO add size of pool of buffers for reading from file/sending to socket
}


/*
 *++
 *
 *  DESCRIPTION:
 *	Create a TCP server socket, bind it to specific port number
 *      and start listen
 *
 *  INPUT:
 *      sock[out]	-	pointer to variable, which store socket descriptor
 *      port[in]	-	number of local port to which bind socket
 *
 *  OUTPUT:
 *	descriptor of socket
 *
 *  RETURN VALUE:
 *	Status code (See StarLet.h -> Logging facility (STS$K codes)
 *
 *--
 */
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
	if ( bind(*sock, (sockaddr*)&local, sizeof(local)) == -1 )
		return $LOG(STS$K_FATAL,"Binding socket to port %d failure : %s", port , strerror(errno));

	$TRACE("STM-Hypervisor-Socket has binded to port %d", port);

	/*
	 * Switching socket to listening mode
	 */
	if( listen(*sock, 1) == -1 )
		return $LOG(STS$K_FATAL, "Start listening is failed : %s", strerror(errno));

	return $LOG(STS$K_SUCCESS, "Socket is listening port %d now", port);
}


/*
 *++
 *
 *  DESCRIPTION:
 *	Send new client socket descriptor to STM-agent by use Unix Domain Sockets
 *
 *  INPUT:
 *      ipc_sock[in]	-	descriptor of Unix socket
 *      *content_id[in]	-	string with content_id on channel
 *	client_sock[in]	-	new connected client socket descriptor
 *
 *  OUTPUT:
 *	NONE
 *
 *  RETURN VALUE:
 *	Status code (See StarLet.h -> Logging facility (STS$K codes)
 *
 *--
 */
int send_sock_descriptor(int ipc_sock, char *content_id, int client_sock)
{
struct iovec vector;    /* store content_id		*/
struct msghdr msg;      /* the complete message		*/
struct cmsghdr cmsg;	/* the control message, which will include the socket descriptor */

	/*
	 * Save the content_id for sending to STM-Agent
	 */
	vector.iov_base = content_id;
	vector.iov_len = strlen(content_id) + 1;

	/*
	 * Put together the first part of the message. Include the content_id to iovec
	 */
	msg.msg_name = NULL;
	msg.msg_namelen = 0;
	msg.msg_iov = &vector;
	msg.msg_iovlen = 1;

	/*
	 * Now form the control message
	 */
	cmsg.cmsg_len = sizeof(struct cmsghdr) + sizeof(client_sock);
	cmsg.cmsg_level = SOL_SOCKET;
	cmsg.cmsg_type = SCM_RIGHTS;

	/*
	 * Copy the socket descriptor into the end of the control message
	 */
	memcpy(CMSG_DATA(&cmsg), &client_sock, sizeof(client_sock));
	msg.msg_control = &cmsg;
	msg.msg_controllen = cmsg.cmsg_len;

	/*
	 * Send control message via Unix Domain sockets
	 */
	if ( sendmsg(ipc_sock, &msg, 0) != vector.iov_len )
		return $LOG(STS$K_FATAL, "Cannot send socket descriptor to STM-agent via IPC socket : %s", strerror(errno));

	$TRACE("STM-Hypervisor-New socket descriptor was sent to agent with content_id \"%s\"", content_id);
	return STS$K_SUCCESS;
}


/*
 *++
 *
 *  DESCRIPTION:
 *	Check if STM-Downloader process is stared and add new content_id to queue (using Named Pipe)
 *      otherwise lauch child process STM-Downloader (using fork())
 *
 *  INPUT:
 *      content_id[in]  -	pointer to string contains requested content_id (channel id)
 *
 *  OUTPUT:
 *	NONE
 *
 *  RETURN VALUE:
 *	Status code (See StarLet.h -> Logging facility (STS$K codes)
 *
 *--
 */
int start_downloader_process(char* content_id)
{
int sent_bytes = 0;

	/*
	 * Start STM-Downloader process if not exist and send content_id to it
	 */
	if ( !downloader.pid )
	{
		/*
		 * Save initial startingcontent_id (Maybe will useful in the future, now it is not nessessary)
		 */
		strcpy(&downloader.content_id[0], content_id);

		/*
		 * Create named pipe for sending content_id`s to STM-Downloader
		 */
		remove(DWN_NP_NAME);
		if ( mkfifo(DWN_NP_NAME, 0777) )
			return $LOG(STS$K_FATAL, "Named pipe \"%s\" creation failed : %s", DWN_NP_NAME,
											   strerror(errno));

		$TRACE("STM-Hypervisor-Named pipe \"%s\" is created", DWN_NP_NAME);

		/*
		 * Create child STM-Downloader process
		 */
		switch ( downloader.pid = fork() )
		{
			/* On any error */
			case -1:
				return $LOG(STS$K_FATAL, "Forking STM-Downloader failure : %s", strerror(errno));

			/* Child process branch (entry point) */
			case 0:
				/*
				 * Change name of process
				 */
				prctl(PR_SET_NAME, "STM-Downloader");
				char *arg[2];
				arg[0] = "STM-Downloader";
				arg[1] = NULL;
				if ( execve("../build-STM-Downloader-Desktop-Debug/STM-Downloader", arg, NULL) == -1)
					return $LOG(STS$K_FATAL, "Starting STM-Downloader failure : %s", strerror(errno));

			/* Parent (continue after switch) branch */
			default:

				/*
				 * Open Named Pipe for sending content_ids
				 */
				$TRACE("STM-Hypervisor-STM-Downloader forked with PID -- %d (%08x)", downloader.pid, downloader.pid);
				downloader.ppid = getpid();
				if ( (downloader.fd = open(DWN_NP_NAME, O_WRONLY)) == -1 )
					return $LOG(STS$K_FATAL, "Cannot open Named pipe  \"%s\" : %s",	DWN_NP_NAME,
													strerror(errno));
		}
	}

	/*
	 * If agent with content id already started - don`t do anything
	 */
	for (std::list<PROC_INFO*>::iterator it = agents.begin(); it != agents.end(); ++it)
		if ( !strcmp(&(*it)->content_id[0], content_id) )
			return STS$K_SUCCESS;

	/*
	 * Add new content_id
	 */
	if ( (sent_bytes = write(downloader.fd, content_id, strlen(content_id))) == -1 )
	{
		close(downloader.fd);
		remove(DWN_NP_NAME);
		return $LOG(STS$K_FATAL, "Error while writing to Named pipe  \"%s\" : %s",	DWN_NP_NAME,
												strerror(errno));
	}
	$TRACE("STM-Hypervisor-Message to Named pipe  \"%s\" : %.*s",	DWN_NP_NAME,
									sent_bytes,
									content_id);
	$TRACE("STM-Hypervisor-Written %d bytes to Named pipe \"%s\"",	sent_bytes,
									DWN_NP_NAME);
	return STS$K_SUCCESS;
}


/*
 *++
 *
 *  DESCRIPTION:
 *      Check if STM-Agent process with specific content_id is stared and add new content_id to queue (using Named Pipe)
 *      otherwise lauch child process STM-Agent with specific content_id (channel id) (using fork())
 *
 *  INPUT:
 *      content_id[in]  -	pointer to string contains content_id (channel id)
 *      client_sock[in]	-	socket descriptor of new connected client
 *
 *  OUTPUT:
 *	NONE
 *
 *  RETURN VALUE:
 *	Status code (See StarLet.h -> Logging facility (STS$K codes)
 *
 *--
 */
int start_streamer_process(char* content_id, int client_sock)
{
int socks[2];
PROC_INFO *agent = (PROC_INFO*)malloc(sizeof(PROC_INFO));

	/*
	 * Erase agent structure for prevent any trash in fields
	 */
	memset(agent, 0, sizeof(PROC_INFO));

	/*
	 * Find already started process with 'content_id'
	 */
/*	for (std::list<PROC_INFO*>::iterator it = agents.begin(); it != agents.end(); ++it)
	{
		if ( !strcmp(&(*it)->content_id[0], content_id) )
		{
			agent = *it;
			break;
		}
	}*/

	/*
	 * If agent not found - start new child STM-agent process
	 */
	if ( !agent->pid )
	{
		/*
		 * Save content_id of Agent
		 */
		strcpy(&agent->content_id[0], content_id);

		/*
		 * Create IPC socket
		 */
		if ( socketpair(PF_UNIX, SOCK_STREAM, 0, socks) == -1 )
			return $LOG(STS$K_FATAL, "IPC socket creation failed : %s", strerror(errno));
		agent->fd = socks[0];

		/*
		 * Temp arguments for STM-agent
		 */
		char arg1[] = {"STM-Agent"};
		char arg2[4];
		char *arg3 = NULL;
		sprintf(&arg2[0], "%d", socks[1]);

		/*
		 * Create new child process "STM-agent" with 'content_id' or add new client socket descriptor to it
		 */
		switch ( agent->pid = fork() )
		{
			/* On any error */
			case -1:
				return $LOG(STS$K_FATAL, "Forking Streaming agent failure : %s", strerror(errno));

			/* STM-agent branch (entry point) */
			case 0:
				prctl(PR_SET_NAME, "STM-Agent");				
				close(socks[0]);
				if ( execl("../build-STM-Agent-Desktop-Debug/STM-Agent", &arg1[0], &arg2[0], arg3) == -1 )
					return $LOG(STS$K_FATAL, "Starting STM-Agent failure : %s", strerror(errno));
				//if ( execve("../build-STM-Agent-Desktop-Debug/STM-Agent", &arg, NULL) == -1)

			/* Main branch */
			default:
				$TRACE("STM-Hypervisor-STM-Agent forked with PID -- %d (%08x)", agent->pid, agent->pid);
				agents.push_back(agent);
				close(socks[1]);
		}
	}

	/*
	 * Send new client socket descriptor to STM-Agent
	 */
	if ( send_sock_descriptor(agent->fd, content_id, client_sock) != STS$K_SUCCESS )
	{
		close(agent->fd);
		return $LOG(STS$K_FATAL, "Error while writing to IPC socket : %s", strerror(errno));
	}

	return STS$K_SUCCESS;
}


/*
 *++
 *
 *  DESCRIPTION:
 *      Main funtion, start hypervisor and accept TCP connections
 *
 *  INPUT:
 *      Command line arguments
 *
 *  OUTPUT:
 *	NONE
 *
 *  RETURN VALUE:
 *	Status code (not from StarLet.h)
 *
 *--
 */
int main(int argc, char* argv[])
{
int sock, client_sock = 0;
unsigned int port;
struct sigaction act;               /* struct for redefine signal handler   */
struct sockaddr_in remote;          /* client socket address structure      */
socklen_t len = sizeof(remote);     /* length of adress structure           */
BUFFER buf;
char *tmp, content_id[STMS_K_MAXCIDLEN];

	/*
	 * Register own signal handler for recieving SIGCHLD signal form STM-Downloader and STM-Agents
	 *  Use the sa_sigaction field because the handles has two additional parameters
	 *  The SA_SIGINFO flag tells sigaction() to use the sa_sigaction field, not sa_handler
	 *  The SA_RESTART flag tells sigaction() to recall interrupted system call after process signal
	 */
	memset (&act, 0, sizeof(act));
	act.sa_sigaction = &signal_handler;
	act.sa_flags = SA_SIGINFO | SA_RESTART;
	if ( sigaction(SIGCHLD, &act, NULL) == -1 )
	{
		$LOG(STS$K_FATAL, "Registering signal handler failure : %s", strerror(errno));
		exit(EXIT_FAILURE);
	}

	/*
	 * Initialize 'downloader' structure
	 */
	memset(&downloader, 0, sizeof(PROC_INFO));	

	/*
	 * Parse arguments
	 */
	if ( argc < 2 )
	{
		print_usage();
		exit(EXIT_SUCCESS);
	}

	port = atoi(argv[1]);

	/*
	 * Create, open and start listening TCP socket
	 */
	if ( create_and_listen(&sock, port) != STS$K_SUCCESS )
		exit(EXIT_FAILURE);

	/*
	 * Main cycle of waiting incoming connection and send answer
	 */
	for ( ; ; )
	{
		/*
		 * Accept incomming connection
		 */
		if ( ( client_sock = accept(sock, (sockaddr*)&remote, &len) ) == -1 )
		{
			$LOG(STS$K_FATAL, "Accepting connection failure : %s", strerror(errno));
			exit(EXIT_FAILURE);
		}
		$TRACE("STM-Hypervisor-Accepted new connection on port %d from %s:%d",	port,
											inet_ntoa(remote.sin_addr),
											ntohs(remote.sin_port));

		/*
		 * Reading byte-by-byte HTTP's header up to termination sequence: <CR><LF><CR><LF>
		 */
		for (int i = 0; i < MAX_BUF_SZ; i++ )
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

		$TRACE("STM-Hypervisor-Client request:\n%.*s\n", buf.len, &buf.data[0]);

		/*
		 * Parse HTTP-request for get content_id of channel
		 */
		tmp = strchr(&buf.data[0], '/');
		tmp = strtok(tmp, " ");		
		sprintf(&content_id[0], "%s\0", tmp+1);
		$TRACE("STM-hypervisor-requested content_id : \"%s\"", &content_id[0]);

		/*
		 * Start torrent downloader or add received cointent_id to exist process
		 */
		if ( start_downloader_process(&content_id[0]) != STS$K_SUCCESS )
			exit(EXIT_FAILURE);

		/*
		 * Start streaming process or add received cointent_id to exist process
		 */
		if ( start_streamer_process(&content_id[0], client_sock) != STS$K_SUCCESS )
			exit(EXIT_FAILURE);
	}

	close(sock);
	exit(EXIT_SUCCESS);
}

