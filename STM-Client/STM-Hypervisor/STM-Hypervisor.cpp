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
 *	27-OCT-2015	RRL	Some cosmetic changes.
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
#include <pthread.h>
#include <list>
#include <iterator>

/*
 * Defines and icnludes for enable extend trace and logging
 */
#define		__TRACE__			/* Enable $TRACE facility macro				*/
#define		_DEBUG				/* Turn ON additional debuging output of the $LOG	*/
#define		__FAC__	"HPVISOR"		/* Faclitity prefix for the $LOG stuff			*/
#define		__TFAC__ "HPVISOR:"		/* Special prefix for $TRACE				*/
#include	"StarLet.h"			/* Trace and logging utils				*/
#include	"STM-RPC/STM_Reqs.h"

#define RPC_HOST	"r_h="			/* Name of param that contains address of rpc host	*/
#define RSTCOUNT	5			/* Count of trying of restarting Downloader		*/


/*
 * Declarations for use command line arguments
 */
struct	_runparams			/* Configuration vector */
{
	int		port;		/* Port for accept local connections			*/
	ASC		host,		/* A host address for RPC communication			*/
			dir,		/* A directory root to keep accumulated files		*/
			cid,		/* A channel id string, used internaly			*/
			pipe_name;	/* Name of the Named pipe				*/
	time_t		keep;		/* A time to keep torrent/*.dat files in seconds	*/
	unsigned int	trace,		/* Produce extensible diagnostic output			*/
			port_min,	/* Bottom border of rang listen ports for libTorrent	*/
			port_max,	/* Top border of rang listen ports for libTorrent	*/
			time_update;	/* Interval for update torrent files on RPC		*/
}
runparams =
{
		6689,
		{$ASCINI("185.74.220.78")},
		{$ASCINI("/tmp/torrent")},
		{$ASCINI("mtv1hd")},
		{$ASCINI("/tmp/dwnldr-pipe")},
		60,
		1,
		6881,
		6889,
		5,
};

OPTS optstbl [] =
{
		{$ASCINI("port"),	&runparams.port,	sizeof(runparams.port),		OPTS$K_INT},
		{$ASCINI("host"),	&runparams.host,	sizeof(runparams.host.sts),	OPTS$K_STR},
		{$ASCINI("dir"),	&runparams.dir,		sizeof(runparams.dir.sts),	OPTS$K_STR},
		{$ASCINI("cid"),	&runparams.cid,		sizeof(runparams.cid.sts),	OPTS$K_STR},
		{$ASCINI("pipe_name"),	&runparams.pipe_name,	sizeof(runparams.pipe_name.sts),OPTS$K_STR},
		{$ASCINI("keep"),	&runparams.keep,	sizeof(runparams.keep),		OPTS$K_INT},
		{$ASCINI("trace"),	&runparams.trace,	sizeof(runparams.trace),	OPTS$K_OPT},
		{$ASCINI("port_min"),	&runparams.port_min,	sizeof(runparams.port_min),	OPTS$K_INT},
		{$ASCINI("port_max"),	&runparams.port_max,	sizeof(runparams.port_max),	OPTS$K_INT},
		{$ASCINI("time_update"),&runparams.time_update,	sizeof(runparams.time_update),	OPTS$K_INT},
		OPTS_NULL
};

const int optslen = sizeof(optstbl) / sizeof(optstbl[0]);
/*
 * Array for send params to child processes
 */
char args[optslen][255];


const char _usage [] =
{
	"STM-Client	<options list>\n"
	"  options:	-port		- local port for accept connections\n"
	"		-host		- address of host for update torrents\n"
	"		-dir		- where were store temp files\n"
//	"		-cid		- for internal use\n"
//	"		-pipe_name	- for internal use\n"
	"		-keep		- time to keep files before delete\n"
	"		-trace		- additional tracing\n"
	"		-port_min	- bottom border of range ports for torrent engine\n"
	"		-port_max	- top border of range pors for torrent engine\n"
	"		-time_update	- interval in seconds for update torrents\n\n"
	"example:	-port=6689\n"
	"		-keep=60 -port=6689 -host=192.168.1.1\n"
};


/*
 * Contains process information
 */
typedef struct proc_info
{
    pid_t pid, ppid;						/* pid of process and parent pid				*/
    int fd;							/* store descriptor of named pipe for Downloader or
								socket descriptor for Agents					*/
    char content_id[STMS_K_MAXCIDLEN],				/* content_id							*/
	 mbz;							/* Must Be Zero							*/
} PROC_INFO;

PROC_INFO downloader;						/* Contains information about STM-Downloader process		*/
pthread_cond_t	rest_dloader_sign = PTHREAD_COND_INITIALIZER;	/* For sent signal to restart Downloader			*/
pthread_mutex_t rest_mutex = PTHREAD_MUTEX_INITIALIZER;		/* Sinchronize monitor and main thread				*/
int exit_flag = 0;						/* Flag to allow working Downloader monitor thread		*/

std::list<PROC_INFO*> agents;					/* Contains list of child Agent processes and its content_id	*/


/*
 * Output usage sintaxis
 */
int usage ()
{
	puts(_usage);
	return STS$K_WARN;
}


/*
 * Signal handler for catching finish signal from childs
 */
void signal_handler(int sig, siginfo_t *siginfo, void *context)
{
int status = 0;
char cid[STMS_K_MAXCIDLEN];

	$TRACE(__TFAC__ "Signal received, sending PID -- %d, processing...", siginfo->si_pid);

	/*
	 * Check which child process finished
	 */
	if ( siginfo->si_pid == downloader.pid )
	{
		/*
		 * Destroy zombi Downloader process and wait until it will be stopped
		 */
		downloader.pid = 0;
		waitpid(siginfo->si_pid, &status, 0);

		/*
		 * Send signal to downloader monitor
		 */
		pthread_cond_signal(&rest_dloader_sign);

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
				 * Destroy zombi process
				 */
				waitpid((*it)->pid, &status, WNOHANG);

				/*
				 * Delete process info about agent from list
				 */
				strncpy(cid, (*it)->content_id, STMS_K_MAXCIDLEN);
				agents.remove(*it);
				free(*it);

				/*
				 * Find another agents with same content_id
				 */
				status = 0;
				for (std::list<PROC_INFO*>::iterator itc = agents.begin(); itc != agents.end(); ++itc)
				{
					if ( status = !strncmp((*itc)->content_id, cid, STMS_K_MAXCIDLEN) )
						break;
				}

				/*
				 * Before sending content_id to Downloader check if it was not broken or Agents with the same id exist
				 */
				if ( !downloader.pid || status )
					break;

				/*
				 * Send content id to Downloader for stop downloading
				 */
				if ( (status = write(downloader.fd, (*it)->content_id, STMS_K_MAXCIDLEN)) != STMS_K_MAXCIDLEN )
				{
					close(downloader.fd);
					remove($ASCPTR(&runparams.pipe_name));
					$LOG(STS$K_ERROR, "Writing %u(%d) octets to Named pipe  '%.*s' : %s",
								STMS_K_MAXCIDLEN, status, $ASC(&runparams.pipe_name), strerror(errno));
					break;
				}

				$TRACE(__TFAC__ "Wrote cid[0:%u]='%.*s' to Named pipe '%.*s'", status, status,
				       (*it)->content_id, $ASC(&runparams.pipe_name));

				break;
			}
		}
	}

	$TRACE(__TFAC__ "Signal (PID -- %d) processing finished", siginfo->si_pid);
}


/*
 *++
 *
 *  DESCRIPTION:
 *	Create a TCP server socket, bind it to specific port number
 *      and start listening for incomming TCP-connection request.
 *
 *  INPUT:
 *      port[in]	-	number of local port to which bind socket
 *
 *  OUTPUT:
 *      sock[out]	-	pointer to variable, which store socket descriptor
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
		return $LOG(STS$K_FATAL, "socket() :  %s", strerror(errno));

	$TRACE(__TFAC__ "TCP Socket %d was created", *sock);

	if ( setsockopt(*sock, SOL_SOCKET, SO_REUSEADDR, &on, sizeof(on)) == -1 )
		$LOG(STS$K_WARN, "setsockopt(%d, SO_REUSEADDR) : %s", *sock, strerror(errno));
	else $TRACE(__TFAC__ "setsockopt(%d, SO_REUSEADDR) :  SUCCESS", *sock);

#ifdef SO_REUSEPORT
	if ( setsockopt(*sock, SOL_SOCKET, SO_REUSEPORT, &on, sizeof(on)) == -1 )
		$LOG(STS$K_WARN, "setsockopt(%d, SO_REUSEPORT) : %s", *sock, strerror(errno));
	else $TRACE(__TFAC__  "setsockopt(%d, SO_REUSEPORT) :  SUCCESS", *sock);
#endif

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
		return $LOG(STS$K_FATAL,"bind(%d, port = %d) : %s", *sock, port , strerror(errno));

	$TRACE(__TFAC__ "Socket %d was bound to port %d, start listening ...", *sock, port);

	/*
	 * Switching socket to listening mode
	 */
	if( listen(*sock, 1) == -1 )
		return $LOG(STS$K_FATAL, "listen(%d, 1) : %s", *sock, strerror(errno));

	return $LOG(STS$K_SUCCESS, "Passive socket %d has been initialized on port %d", *sock, port);
}


/*
 *++
 *
 *  DESCRIPTION:
 *	Check if STM-Downloader process is stared and add new content_id to queue (using Named Pipe)
 *      otherwise lauch child process STM-Downloader (using fork())
 *
 *  INPUT:
 *      NONE
 *
 *  OUTPUT:
 *	NONE
 *
 *  RETURN VALUE:
 *	Status code (See StarLet.h -> Logging facility (STS$K codes)
 *
 *--
 */
int start_downloader_process()
{
int status;

	/*
	 * Start STM-Downloader process if not exist and send content_id to it
	 */
	if ( downloader.pid )
		return STS$K_SUCCESS;

	/*
	 * Create named pipe for sending content_id`s to STM-Downloader
	 */
	remove($ASCPTR(&runparams.pipe_name));
	$TRACE(__TFAC__ "Named pipe '%.*s' removing status : %s", $ASC(&runparams.pipe_name), strerror(errno));

	if ( (status = mkfifo($ASCPTR(&runparams.pipe_name), 0777)) && status != EEXIST )
		return $LOG(STS$K_FATAL, "Named pipe '%.*s' creation failed : %s",
				$ASC(&runparams.pipe_name), strerror(errno));

	$TRACE(__TFAC__ "Named pipe '%.*s' is created", $ASC(&runparams.pipe_name));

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
			sprintf(args[0], "STM-Downloader");
			sprintf(args[1], "-host=%.*s", $ASC(&runparams.host));
			sprintf(args[2], "-dir=%.*s", $ASC(&runparams.dir));
			sprintf(args[3], "-pipe_name=%.*s", $ASC(&runparams.pipe_name));
			sprintf(args[4], "-keep=%d", runparams.keep);
			sprintf(args[5], "-trace=%d", runparams.trace);
			sprintf(args[6], "-port_min=%d", runparams.port_min);
			sprintf(args[7], "-port_max=%d", runparams.port_max);
			sprintf(args[8], "-time_update=%d", runparams.time_update);

			if ( execl("../build-STM-Downloader-Desktop-Debug/STM-Downloader",
			//if ( execlp("./STM-Downloader",
				   args[0], args[1], args[2], args[3], args[4],
				   args[5], args[6], args[7], args[8], NULL) == -1 )
				return $LOG(STS$K_FATAL, "Starting STM-Downloader failure : %s", strerror(errno));

		/* Parent (continue after switch) branch */
		default:
			/*
			 * Open Named Pipe for sending content_id
			 */
			$TRACE(__TFAC__ "Downloader forked with PID=%d", downloader.pid);
			downloader.ppid = getpid();

			if ( (downloader.fd = open($ASCPTR(&runparams.pipe_name), O_WRONLY)) == -1 )
				return $LOG(STS$K_FATAL, "open('%.*s') : %s",
					    $ASC(&runparams.pipe_name), strerror(errno));
	}
	return STS$K_SUCCESS;
}


/*
 *++
 *
 *  DESCRIPTION:
 *	Monitor for Downloader proceess - restart Downloader if it was broken/stopped
 *	(processed in separate thread)
 *
 *  INPUT:
 *      NONE
 *
 *  OUTPUT:
 *	NONE
 *
 *  RETURN VALUE:
 *	always NULL
 *
 *--
 */
void* downloader_monitor (void *arg)
{
int status = STS$K_SUCCESS, i = 0;
pthread_condattr_t condattr;	/* Attributes for monitor condition */
struct	timespec stime = {0, 0}, etime = {0, 0}, delta = {15, 0};

	$LOG(STS$K_SUCCESS, "Downloader monitor was started");

	/*
	 * Set condition attributes
	 */
	if ( status = pthread_condattr_init (&condattr) )
		exit_flag = $LOG(STS$K_ERROR, "Monitor pthread_condattr_init() -> %d", status);
	else if ( status = pthread_condattr_setclock(&condattr, CLOCK_MONOTONIC) )
		exit_flag = $LOG(STS$K_ERROR, "Monitor pthread_condattr_setclock() -> %d", status);
	else if ( status = pthread_cond_init(&rest_dloader_sign, &condattr) )
		exit_flag = $LOG(STS$K_ERROR, "Monitor pthread_cond_init() -> %d", status);
	else $TRACE(__TFAC__ "Monitor condition attributes were set");

	while ( !exit_flag && i <= RSTCOUNT )
	{
		/*
		 * Waiting timeout or signal for stopping
		 */
		if ( status = clock_gettime(CLOCK_MONOTONIC, &stime) )
		{
			exit_flag = $LOG(STS$K_ERROR, "Monitor clock_gettime -> %d", status);
			break;
		}

		__starlet$add_time (&stime, &delta, &etime);

		pthread_mutex_lock(&rest_mutex);
		if ( (status = pthread_cond_timedwait(&rest_dloader_sign, &rest_mutex, &etime)) && (status != ETIMEDOUT) )
			exit_flag = $LOG(STS$K_ERROR, "Monitor pthread_cond_timedwait() -> %d", status);
		else
		{
			/*
			 * Check downloader pid and restart if nessesary
			 */
			if ( !downloader.pid )
			{
				close(downloader.fd);
				remove($ASCPTR(&runparams.pipe_name));
				$TRACE(__TFAC__ "Named pipe '%.*s' removing status : %s", $ASC(&runparams.pipe_name), strerror(errno));

				if ( (status = start_downloader_process()) != STS$K_SUCCESS )
				{

					$LOG(STS$K_FATAL, "Failed to restart STM-Downloader");
					i++;
				}
				else
				{
					$TRACE(__TFAC__ "Downloader was restarted");
					i = 0;				

					/*
					* Send all requested content_ids (existing Agents)
					*/
					for (std::list<PROC_INFO*>::iterator it = agents.begin(); it != agents.end(); ++it)
					{
						if ( (status = write(downloader.fd, (*it)->content_id, STMS_K_MAXCIDLEN)) != STMS_K_MAXCIDLEN )
						{
							$LOG(STS$K_ERROR, "Error while writing to Named pipe  '%.*s' : %s",
									$ASC(&runparams.pipe_name), strerror(errno));
							break;
						}
						$TRACE(__TFAC__ "Wrote cid[0:%u]='%.*s' to Named pipe '%.*s'", status, status,
						       (*it)->content_id, $ASC(&runparams.pipe_name));
					}
				}
			}
		}
		pthread_mutex_unlock(&rest_mutex);
	}

	if ( i == RSTCOUNT )
		exit_flag = $LOG(status = STS$K_ERROR, "Cannot start Downloader %d times, aborting", RSTCOUNT);

	$LOG(status, "Downloader monitor was stopped, exit_flag = %d", exit_flag);
	return NULL;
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
PROC_INFO *agent;

	/*
	 *  Is downloader started successfully?
	 */
	if ( !downloader.pid )
		return $LOG(STS$K_FATAL, "Failed to start Agent because Downloader was not started");

	/*
	 * Allocate amd zeroing memory for process's info area
	 */
	if ( !(agent = (PROC_INFO*) malloc(sizeof(PROC_INFO))) )
		return $LOG(STS$K_FATAL, "malloc(%d) : %s", sizeof(PROC_INFO), strerror(errno));

	memset(agent, 0, sizeof(PROC_INFO));

	/*
	 * Save content_id of Agent
	 */
	strncpy(agent->content_id, content_id, STMS_K_MAXCIDLEN);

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
			//sprintf(&args[0][0], "%s", "STM-Agent");
			sprintf(args[0], "%d", client_sock);
			sprintf(args[1], "-cid=%.*s", $ASC(&runparams.cid));
			sprintf(args[2], "-dir=%.*s", $ASC(&runparams.dir));
			sprintf(args[3], "-trace=%d", runparams.trace);

			if ( execl("../build-STM-Agent-Desktop-Debug/STM-Agent", &args[0][0], &args[1][0],
			//if ( execlp("./STM-Agent", args[0], args[1],
				    args[2], args[3], NULL) == -1 )
			return $LOG(STS$K_FATAL, "Starting STM-Agent failure : %s", strerror(errno));

			/* Main branch */
			default:
				$TRACE(__TFAC__ "STM-Agent forked with PID = %d", agent->pid);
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
int sock, client_sock = 0, i, status = 0;
struct sigaction act;			/* struct for redefine signal handler   */
struct sockaddr_in remote;		/* client socket address structure      */
socklen_t len = sizeof(remote);		/* length of adress structure           */
char buf[1024], *tmp;
pthread_t dwnldr_tid;			/* Monitor of Downloader process	*/

	/*
	 * Parse arguments
	 */
	if ( argc < 2 )
		return usage();

	/*
	 * Process command line arguments
	 */
	if ( ! (1 & (status = __starlet$getparams(argc, argv, optstbl))) )
		return status;

	/*
	 * Check for presence mandatory parameters, validate & compute run params
	 *
	if ( ! (1 & (status = chkparams())) )
		return	status;

	/*
	 * Print out run params to the sys$output
	 *
	outparams ();*/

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
	 * Create a passive TCP-socket
	 */
	if ( create_and_listen(&sock, runparams.port) != STS$K_SUCCESS )
		return $LOG(STS$K_FATAL, "Error creation passsive socket on port %d", runparams.port);

	/*
	 * Start downloader process and its monitor
	 */
	if ( start_downloader_process() != STS$K_SUCCESS )
		return $LOG(STS$K_FATAL, "Failed to start STM-Downloader");

	if ( pthread_create(&dwnldr_tid, NULL, downloader_monitor, NULL) )
		return $LOG(STS$K_FATAL, "Starting downloader monitor failure : %s", strerror(errno));

	/*
	 * Main cycle of waiting incoming connection and send answer
	 */
	for ( ; !exit_flag ; )
	{
		/*
		 * Wait and accept incoming connections requests
		 */
		if ( ( client_sock = accept(sock, (sockaddr*)&remote, &len) ) == -1 )
			return $LOG(STS$K_FATAL, "Accepting connection failure : %s", strerror(errno));

		$TRACE(__TFAC__ "Accepted new connection on port %d from %s:%d", runparams.port,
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

		$TRACE(__TFAC__ "Received from client buf[0:%u]\n%.*s", i, i, buf);

		/*
		 * Any error while reading header - it is not fatal, skip request
		 */
		if ( status == STS$K_ERROR )
		{
			close(client_sock);
			continue;
		}

		/*
		 * Parse HTTP-request for get content_id of channel and RPC host
		 *
		 * Structure of request:
		 *	GET /<content_id>?r_h=192.168.1.1 HTTP/1.1 ...
		 *	1. Cut and parse first line of request
		 *	2. Find param r_h and get it value
		 *	3. Get content_id
		 */
		if ( (tmp = strstr(buf, " HTTP/")) == NULL )
		{
			$LOG(STS$K_ERROR, "Illformed request URL '%s'", buf);
			close(client_sock);
			continue;
		}
		*tmp = '\0';

		if ( (tmp = strstr(buf, "GET /")) == NULL )
		{
			$LOG(STS$K_ERROR, "Non-supported method in the URL '%s'", buf);
			close(client_sock);
			continue;
		}

		/*
		 * Try to find params section
		 */
		if ( tmp = strchr(buf, '?') )
		{
			if ( tmp = strstr(buf, RPC_HOST) )
			{
				tmp = strstr(tmp, "=");
				$ASCLEN(&runparams.host) = sprintf($ASCPTR(&runparams.host), "%s", tmp+1);
			}
			else $LOG(STS$K_WARN, "Unknown parameter name");

			tmp = strchr(buf, '?');
			*tmp = '\0';
		}

		tmp = strchr(buf, '/');
		$ASCLEN(&runparams.cid) = sprintf($ASCPTR(&runparams.cid), "%s", tmp+1);

		$TRACE(__TFAC__ "Requested CID = '%.*s', host = '%.*s'", $ASC(&runparams.cid), $ASC(&runparams.host));

		/*
		 * If this content_id already downloading - just start Agent
		 */
		status = 0;
		for (std::list<PROC_INFO*>::iterator it = agents.begin(); it != agents.end(); ++it)
			if ( status = !strncmp((*it)->content_id, $ASCPTR(&runparams.cid), STMS_K_MAXCIDLEN) )
			{
				$TRACE(__TFAC__ "CID '%.*s' has been already downloading", $ASC(&runparams.cid));
			}

		/*
		 * Else add new content_id to Downloader before starting Agent
		 *	Here we block the mutex for make sure that Downloader not restarting
		 *	while we are trying to send content_id to it via Named Pipe
		 */
		if ( !status )
		{
			pthread_mutex_lock(&rest_mutex);
				status = write(downloader.fd, $ASCPTR(&runparams.cid), STMS_K_MAXCIDLEN);
			pthread_mutex_unlock(&rest_mutex);

			if ( status != STMS_K_MAXCIDLEN )
			{
				close(downloader.fd);
				remove($ASCPTR(&runparams.pipe_name));
				return $LOG(STS$K_FATAL, "Error while writing to Named pipe  '%.*s' : %s",
								$ASC(&runparams.pipe_name), strerror(errno));
			}

			$TRACE(__TFAC__ "Wrote CID '%.*s' to Named pipe '%.*s'", $ASC(&runparams.cid), $ASC(&runparams.pipe_name));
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

