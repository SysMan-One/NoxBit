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
#define		__TRACE__			/* Enable $TRACE facility macro				*/
#define		_DEBUG				/* Turn ON additional debuging output of the $LOG	*/
#define		__FAC__	"VISOR"			/* Enable empty FAC prefix				*/
#define		__TFAC__ "VISOR:"		/* Special prefix for $TRACE				*/
#include	"StarLet.h"			/* Trace and logging utils				*/
#include	"STM-RPC/STM_Reqs.h"

#define RPC_HOST	"r_h"			/* Name of param that contains address of rpc host	*/


/*
 * Declarations for use command line arguments
 */
struct	_runparams			/* Configuration vector */
{
	ASC		host,		/* A host address for RPC communication			*/
			dir,		/* A directory root to keep accumulated files		*/
			cid,		/* A channel id string, used internaly			*/
			pipe_name;	/* Name of the Named pipe				*/
	time_t		keep_tor,	/* A time to keep torrent files in seconds		*/
			keep_dat;	/* A time to keep dat files in seconds			*/
	unsigned int	trace,		/* Produce extensible diagnostic output			*/
			port_min,	/* Bottom border of rang listen ports for libTorrent	*/
			port_max,	/* Top border of rang listen ports for libTorrent	*/
			time_update;	/* Interval for update torrent files on RPC		*/

}
runparams =
{
		{$ASCINI("192.168.2.166")},
		{$ASCINI("../torrent")},
		{$ASCINI("mtv1hd")},
		{$ASCINI("/tmp/stm-dwnldr-pipe")},
		60,
		11,
		1,
		7881,
		7889,
		10,
};

#define OPTS$K_INT	0		/* Integer parameter type		*/
#define OPTS$K_STR	1		/* Parameter is string			*/
#define OPTS$K_OPT	2		/* Presence - is ON, missing - OFF	*/

struct opts
{
		char	name[16];	/* Options name							*/
		void	*ptr;		/* A pointer to buffer which will accept an option's value	*/
		size_t	sz;		/* A size of target buffer					*/
		int	type;		/* Value type, see OPTS$K_* constants				*/
} optstbl [] =
{
		{"host",	&runparams.host,	sizeof(runparams.host.sts),	OPTS$K_STR},
		{"dir",		&runparams.dir,		sizeof(runparams.dir.sts),	OPTS$K_STR},
		{"cid",		&runparams.cid,		sizeof(runparams.cid.sts),	OPTS$K_STR},
		{"pipe_name",	&runparams.pipe_name,	sizeof(runparams.pipe_name.sts),OPTS$K_STR},
		{"keep_tor",	&runparams.keep_tor,	sizeof(runparams.keep_tor),	OPTS$K_INT},
		{"keep_dat",	&runparams.keep_dat,	sizeof(runparams.keep_dat),	OPTS$K_INT},
		{"trace",	&runparams.trace,	sizeof(runparams.trace),	OPTS$K_INT},
		{"port_min",	&runparams.port_min,	sizeof(runparams.port_min),	OPTS$K_INT},
		{"port_max",	&runparams.port_max,	sizeof(runparams.port_max),	OPTS$K_INT},
		{"time_update",	&runparams.time_update,	sizeof(runparams.time_update),	OPTS$K_INT},
};

const int optslen = sizeof(optstbl) / sizeof(optstbl[0]);

const char _usage [] =
{
	"STM-Client	<options list>\n"
	"  options:	-host\n"
	"		-dir\n"
	"		-cid\n"
	"		-pipe_name\n"
	"		-keep_tor\n"
	"		-keep_dat\n"
	"		-trace\n"
	"		-port_min\n"
	"		-port_max\n"
	"		-time_update\n"
};

/*
 * Array for send params to child processes
 */
char args[optslen][255];

/*
 * Contains process information
 */
typedef struct proc_info
{
    pid_t pid, ppid;			/* pid of process and parent pid                        */
    int fd;				/* store descriptor of named pipe for Downloader or
					socket descriptor for Agents				*/
    char content_id[STMS_K_MAXCIDLEN];	/* content_id                                           */
} PROC_INFO;

PROC_INFO downloader;			/* Contains information about STM-Downloader process                    */
std::list<PROC_INFO*> agents;		/* Contains list of child STM-Agent processes and its content_id	*/


/*
 * Output usage sintaxis
 */
void usage ()
{
	puts(_usage);
}


/*
 * Signal handler for catching finish signal from childs
 */
void signal_handler(int sig, siginfo_t *siginfo, void *context)
{
int status = 0;

	$TRACE(__TFAC__"Signal received, sending PID -- %d, processing...", siginfo->si_pid);

	/*
	 * Check which child process finished
	 */
	if ( siginfo->si_pid == downloader.pid )
	{
		/*
		 * Close and remove named pipe and erase Downloader pid
		 */
		close(downloader.fd);
		remove($ASCPTR(&runparams.pipe_name));
		downloader.pid = 0;

		/*
		 * Kill all Agents if Downloader process was broken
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
		 * Find process with si_pid in list and delete
		 */
		for (std::list<PROC_INFO*>::iterator it = agents.begin(); it != agents.end(); ++it)
		{
			if ( (*it)->pid == siginfo->si_pid )
			{
				/*
				 * Find another agents with same content_id
				 */
				status = 0;
				for (std::list<PROC_INFO*>::iterator itc = agents.begin(); itc != agents.end(); ++itc)
				{
					if ( !strcmp(&(*itc)->content_id[0], &(*it)->content_id[0]) )
					{
						status = 1;
						break;
					}
				}

				/*
				 * Delete process information about agent from memory
				 */
				free(*it);
				agents.remove(*it);

				/*
				 * Before sending content_id to Downloader check if it was not broken or Agents with the same id exist
				 */
				if ( !downloader.pid || status )
					break;

				/*
				 * Send content id to Downloader for stop downloading
				 */
				if ( (status = write(downloader.fd, &(*it)->content_id[0], strlen(&(*it)->content_id[0]))) == -1 )
				{
					close(downloader.fd);
					remove($ASCPTR(&runparams.pipe_name));
					$LOG(STS$K_ERROR, "Error while writing to Named pipe  '%s' : %s",
								$ASCPTR(&runparams.pipe_name), strerror(errno));
					break;
				}
				$TRACE(__TFAC__ "Write '%s' (%d bytes) to Named pipe '%s'",
				       &(*it)->content_id[0], status, $ASCPTR(&runparams.pipe_name));

				break;
			}
		}
	}

	/*
	 * Destroy zombi child process
	 */
	waitpid(siginfo->si_pid, &status, WNOHANG);

	/*
	 * If All agents stopped - kill Downloader
	 */
	if ( agents.empty() && downloader.pid )
	{
		kill(downloader.pid, SIGUSR1);
		waitpid(siginfo->si_pid, &status, WNOHANG);
	}

	$TRACE(__TFAC__ "Signal (PID -- %d) processing finished", siginfo->si_pid);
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
int on = 1;

	/*
	 * Create an TCP socket and checking that creation is success,
	 *	otherwise return bad status and save error code
	 */
	if ( ( *sock = socket(AF_INET, SOCK_STREAM, 0) ) == -1 )
		return $LOG(STS$K_FATAL, "Socket creation failure : %s", strerror(errno));

	$TRACE(__TFAC__ "TCP Socket was created");

	if ( setsockopt(*sock, SOL_SOCKET, SO_REUSEADDR, &on, sizeof(on)) == -1 )
		$LOG(STS$K_WARN, "Set Socket option 'REUSE_ADDR' failure : %s", strerror(errno));
	else $TRACE(__TFAC__ "Option 'REUSE_ARRD'' was set");

	if ( setsockopt(*sock, SOL_SOCKET, SO_REUSEPORT, &on, sizeof(on)) == -1 )
		$LOG(STS$K_WARN, "Set Socket option 'REUSE_PORT' failure : %s", strerror(errno));
	else $TRACE(__TFAC__ "Option 'REUSE_PORT'' was set");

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

	$TRACE(__TFAC__ "Socket was binded to port %d", port);

	/*
	 * Switching socket to listening mode
	 */
	if( listen(*sock, 1) == -1 )
		return $LOG(STS$K_FATAL, "Start listening is failed : %s", strerror(errno));

	return $LOG(STS$K_SUCCESS, "Socket is listening port %d now", port);
}


/*
 *++
 *	!!!!NOT USED NOW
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
struct iovec vector;    /* store content_id						*/
struct msghdr msg;      /* the complete message						*/
struct cmsghdr cmsg;	/* the control message, which will include the socket descriptor*/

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

	$TRACE(__TFAC__ "New socket descriptor was sent to agent with content_id '%s'", content_id);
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
		 * Save initial starting content_id (Maybe will useful in the future, now it is not nessessary)
		 */
		strcpy(&downloader.content_id[0], content_id);

		/*
		 * Create named pipe for sending content_id`s to STM-Downloader
		 */
		remove($ASCPTR(&runparams.pipe_name));

		if ( mkfifo($ASCPTR(&runparams.pipe_name), 0777) )
			return $LOG(STS$K_FATAL, "Named pipe '%s' creation failed : %s",
				    $ASCPTR(&runparams.pipe_name), strerror(errno));

		$TRACE(__TFAC__ "Named pipe '%s' is created", $ASCPTR(&runparams.pipe_name));

		/*
		 * Create child STM-Downloader process
		 */
		switch ( downloader.pid = fork() )
		{
			/* On any error */
			case -1:
				return $LOG(STS$K_FATAL, "Forking Downloader failure : %s", strerror(errno));

			/* Child process branch (entry point) */
			case 0:
				/*
				 * Change name of process
				 */
				prctl(PR_SET_NAME, "STM-Downloader");

				/*
				 * Form params for STM-Downloader
				 */
				sprintf(&args[0][0], "%s", "STM-Downloader");
				sprintf(&args[1][0], "-host=%s", $ASCPTR(&runparams.host));
				sprintf(&args[2][0], "-dir=%s", $ASCPTR(&runparams.dir));
				sprintf(&args[3][0], "-pipe_name=%s", $ASCPTR(&runparams.pipe_name));
				sprintf(&args[4][0], "-keep=%d", runparams.keep_tor);
				sprintf(&args[5][0], "-trace=%d", runparams.trace);
				sprintf(&args[6][0], "-port_min=%d", runparams.port_min);
				sprintf(&args[7][0], "-port_max=%d", runparams.port_max);
				sprintf(&args[8][0], "-time_update=%d", runparams.time_update);

				if ( execl("../build-STM-Downloader-Desktop-Debug/STM-Downloader",
					   &args[0][0], &args[1][0], &args[2][0], &args[3][0], &args[4][0],
					   &args[5][0], &args[6][0], &args[7][0], &args[8][0], NULL) == -1 )
					return $LOG(STS$K_FATAL, "Starting STM-Downloader failure : %s", strerror(errno));

			/* Parent (continue after switch) branch */
			default:
				/*
				 * Open Named Pipe for sending content_ids
				 */
				$TRACE(__TFAC__ "Downloader forked with PID %d", downloader.pid);
				downloader.ppid = getpid();

				if ( (downloader.fd = open($ASCPTR(&runparams.pipe_name), O_WRONLY)) == -1 )
					return $LOG(STS$K_FATAL, "Cannot open Named pipe  '%s' : %s",
						    $ASCPTR(&runparams.pipe_name), strerror(errno));
		}
	}

	/*
	 * If this content_id already downloading - don`t do anything
	 */
	for (std::list<PROC_INFO*>::iterator it = agents.begin(); it != agents.end(); ++it)
		if ( !strcmp(&(*it)->content_id[0], content_id) )
		{
			$TRACE(__TFAC__ "Content_id '%s' has been already downloading", content_id);
			return STS$K_SUCCESS;
		}

	/*
	 * Add new content_id
	 */
	if ( (sent_bytes = write(downloader.fd, content_id, strlen(content_id))) == -1 )
	{
		close(downloader.fd);
		remove($ASCPTR(&runparams.pipe_name));
		return $LOG(STS$K_FATAL, "Error while writing to Named pipe  '%s' : %s",
			    $ASCPTR(&runparams.pipe_name), strerror(errno));
	}
	$TRACE(__TFAC__ "Write '%s' (%d bytes) to Named pipe '%s'", content_id, sent_bytes, $ASCPTR(&runparams.pipe_name));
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
PROC_INFO *agent = (PROC_INFO*)malloc(sizeof(PROC_INFO));

	if (  agent == NULL )
		return $LOG(STS$K_FATAL, "malloc() error : %s", strerror(errno));

	/*
	 *  Is downloader started successfully?
	 */
	if ( !downloader.pid )
		return $LOG(STS$K_FATAL, "Cannot start Agent '%s' because Downloader was not started", content_id);

	/*
	 * Erase agent structure for prevent any trash in fields
	 */
	memset(agent, 0, sizeof(PROC_INFO));

	/*
	 * Save content_id of Agent
	 */
	strcpy(&agent->content_id[0], content_id);

	/*
	 * Create new child process "STM-agent" with 'content_id' or add new client socket descriptor to it
	 */
	switch ( agent->pid = fork() )
	{
		/* On any error */
		case -1:
			return $LOG(STS$K_FATAL, "Forking Agent failure : %s", strerror(errno));

		/* STM-agent branch (entry point) */
		case 0:
			prctl(PR_SET_NAME, "STM-Agent");

			/*
			 * Form params for STM-Agent
			 */
			sprintf(&args[0][0], "%d", client_sock);
			sprintf(&args[1][0], "-cid=%s", $ASCPTR(&runparams.cid));
			sprintf(&args[2][0], "-dir=%s", $ASCPTR(&runparams.dir));
			sprintf(&args[3][0], "-keep=%d", runparams.keep_dat);
			sprintf(&args[4][0], "-trace=%d", runparams.trace);

			if ( execl("../build-STM-Agent-Desktop-Debug/STM-Agent", &args[0][0], &args[1][0],
				   &args[2][0], &args[3][0], &args[4][0], NULL) == -1 )
			return $LOG(STS$K_FATAL, "Starting STM-Agent failure : %s", strerror(errno));

			/* Main branch */
			default:
				$TRACE(__TFAC__ "STM-Agent forked with PID %d", agent->pid);
				agents.push_back(agent);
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
int sock, client_sock = 0, i, port = 0, status = 0;
struct sigaction act;               /* struct for redefine signal handler   */
struct sockaddr_in remote;          /* client socket address structure      */
socklen_t len = sizeof(remote);     /* length of adress structure           */
char buf[1024], *tmp;

	/*
	 * Parse arguments
	 */
	if ( argc < 2 )
	{
		usage();
		return STS$K_WARN;
	}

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
		return $LOG(STS$K_FATAL, "Registering signal handler failure : %s", strerror(errno));

	$TRACE(__TFAC__ "Signal handler registered");

	/*
	 * Initialize 'downloader' structure
	 */
	memset(&downloader, 0, sizeof(PROC_INFO));

	/*
	 * Create, open and start listening TCP socket
	 */
	port = atoi(argv[1]);
	if ( create_and_listen(&sock, port) != STS$K_SUCCESS )
		return STS$K_FATAL;

	/*
	 * Main cycle of waiting incoming connection and send answer
	 */
	for ( ; ; )
	{
		/*
		 * Accept incomming connection
		 */
		if ( ( client_sock = accept(sock, (sockaddr*)&remote, &len) ) == -1 )
			return $LOG(STS$K_FATAL, "Accepting connection failure : %s", strerror(errno));

		$TRACE(__TFAC__ "Accepted new connection on port %d from %s:%d", port,
				inet_ntoa(remote.sin_addr), ntohs(remote.sin_port));

		/*
		 * Reading byte-by-byte HTTP's header up to termination sequence: <CR><LF><CR><LF>
		 */
		for (i = 0; i < sizeof(buf); i++ )
		{
			if ( (status = recv(client_sock, &buf[i], 1, 0)) != 1 )
			{
				close(client_sock);
				status = $LOG(STS$K_ERROR, "Receiving header from client %s:%d failure : %s",
					    inet_ntoa(remote.sin_addr), ntohs(remote.sin_port), strerror(errno));
				break;
			}

			if ( ( i >= 4 ) && ( buf[i-3] == '\r' ) && ( buf[i-2] == '\n' )
					&& ( buf[i-1] == '\r' ) && ( buf[i] == '\n' ) )
			{
				buf[i] = '\0';
				break;
			}
		}

		/*
		 * Any error while reading header - it is not fatal
		 */
		if ( status == STS$K_ERROR )
			continue;

		$TRACE(__TFAC__ "Client request: \n%s", &buf[0]);

		/*
		 * Parse HTTP-request for get content_id of channel and RPC host
		 *
		 * Structure of request:
		 *	GET /content_id?r_h=192.168.1.1 HTTP/1.1 ...
		 *	1. Cut and parse first line of request
		 *	2. Find param r_h and get it value
		 *	3. Get content_id
		 */
		if ( (tmp = strstr(buf, " HTTP/")) == NULL )
		{
			$LOG(STS$K_ERROR, "Incorrect request");
			close(client_sock);
			continue;
		}
		*tmp = '\0';

		if ( (tmp = strstr(buf, "GET /")) == NULL )
		{
			$LOG(STS$K_ERROR, "Incorrect request");
			close(client_sock);
			continue;
		}

		/*
		 * Try to find param
		 */
		if ( tmp = strchr(buf, '?') )
		{
			if ( tmp = strstr(buf, RPC_HOST) )
			{
				if ( tmp = strstr(tmp, "=") )
					$ASCLEN(&runparams.host) = sprintf($ASCPTR(&runparams.host), "%s", tmp+1);
			}
			tmp = strchr(buf, '?');
			*tmp = '\0';
		}

		if ( tmp = strchr(buf, '/') )
			$ASCLEN(&runparams.cid) = sprintf($ASCPTR(&runparams.cid), "%s", tmp+1);

		$TRACE(__TFAC__ "Requested content_id: '%.*s', %s: '%.*s'", $ASC(&runparams.cid), RPC_HOST, $ASC(&runparams.host));

		/*
		 * Start torrent downloader or add received cointent_id to exist process
		 */
		if ( start_downloader_process($ASCPTR(&runparams.cid)) != STS$K_SUCCESS )
		{
			status = STS$K_FATAL;
			break;
		}

		/*
		 * Start streaming process or add received cointent_id to exist process
		 */
		if ( start_streamer_process($ASCPTR(&runparams.cid), client_sock) != STS$K_SUCCESS )
		{
			status = STS$K_FATAL;
			break;
		}
	}

	close(sock);
	return status;
}

