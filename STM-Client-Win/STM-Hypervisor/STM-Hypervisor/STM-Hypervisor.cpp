/*
 * ++
 *
 * ENVIRONMENT: Linux
 *
 * ABSTRACT: Main Hypervisor module, which accept TCP-connections on specific port and
 *		launch components:
 *			STM-Downloader  - download TV stream using bit torrent protocol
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
#include "stdafx.h"
#include <stdio.h>
#include <stdlib.h>
#include <WinSock2.h>
#include <list>

/*
 * Defines and includes for enable extend trace and logging
 */
#define		__TRACE__			/* Enable $TRACE facility macro				*/
//#define		_DEBUG			/* Turn ON additional debugging output of the $LOG	*/
#define		__FAC__	"HPVISOR"		/* Faclitity prefix for the $LOG stuff			*/
#define		__TFAC__ "HPVISOR:"		/* Special prefix for $TRACE				*/
#include	"StarLet.h"			/* Trace and logging utils				*/

// TEMPORARY exclusion of ONC RPC
//#include	"STM-RPC/STM_Reqs.h"
#define STMS_K_MAXCIDLEN 64

#define RPC_HOST	"r_h="			/* Name of param that contains address of RPC host	*/
#define RSTCOUNT	13			/* Count of trying of restarting Downloader		*/
#define BUFSIZE		512			/* Size of buffer in Named Pipe				*/


/*
 * Declarations for use command line arguments
 */
struct	_runparams			/* Configuration vector */
{
	int		port;		/* Port for accept local connections			*/
	ASC		host,		/* A host address for RPC communication			*/
			dir,		/* A directory root to keep accumulated files		*/
			cid,		/* A channel id string, used internally			*/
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
		{$ASCINI("C:\\torrent")},
		{$ASCINI("mtv1hd")},
		{$ASCINI("\\\\.\\pipe\\dwnldr-pipe")},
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
char args[MAX_PATH];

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
    DWORD	pid;						/* pid of process						*/
    HANDLE	hPipe;						/* store descriptor of named pipe for Downloader/Agents		*/
    char	content_id[STMS_K_MAXCIDLEN],			/* content_id							*/
		mbz;						/* Must Be Zero							*/
} PROC_INFO;

PROC_INFO downloader;						/* Contains information about STM-Downloader process		*/
CONDITION_VARIABLE restart_dloader_sign;			/* For sent signal to restart Downloader			*/
CRITICAL_SECTION   dloader_start;				/* Synchronize monitor and main thread				*/

int exit_flag = 0;						/* Global working flag						*/

std::list<PROC_INFO> agents;					/* Contains list of child Agent processes and its content_id	*/


/*
 * Output usage syntactics
 */
int usage ()
{
	puts(_usage);
	return STS$K_WARN;
}


/*
 * Signal handler for catching finish signal from childes
 *
void signal_handler(int sig, siginfo_t *siginfo, void *context)
{
int status = 0;
char cid[STMS_K_MAXCIDLEN];

	$TRACE(__TFAC__ "Signal received, sending PID -- %d, processing...", siginfo->si_pid);

	/*
	 * Check which child process finished
	 *
	if ( siginfo->si_pid == downloader.pid )
	{
		/*
		 * Destroy zombie Downloader process and wait until it will be stopped
		 *
		downloader.pid = 0;
		waitpid(siginfo->si_pid, &status, 0);

		/*
		 * Send signal to downloader monitor
		 *
		pthread_cond_signal(&rest_dloader_sign);

	}
	else /* One of STM-Agents processes finished 
	{
		/*
		 * Find process with si_pid in list and delete
		 *
		for (std::list<PROC_INFO*>::iterator it = agents.begin(); it != agents.end(); ++it)
		{
			if ( (*it)->pid == siginfo->si_pid )
			{
				/*
				 * Destroy zombi process
				 *
				waitpid((*it)->pid, &status, WNOHANG);

				/*
				 * Delete process info about agent from list
				 *
				strncpy(cid, (*it)->content_id, STMS_K_MAXCIDLEN);
				agents.remove(*it);
				free(*it);

				/*
				 * Find another agents with same content_id
				 *
				status = 0;
				for (std::list<PROC_INFO*>::iterator itc = agents.begin(); itc != agents.end(); ++itc)
				{
					if ( status = !strncmp((*itc)->content_id, cid, STMS_K_MAXCIDLEN) )
						break;
				}

				/*
				 * Before sending content_id to Downloader check if it was not broken or Agents with the same id exist
				 *
				if ( !downloader.pid || status )
					break;

				/*
				 * Send content id to Downloader for stop downloading
				 *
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
*/
		
/*
 *++
 *
 *  DESCRIPTION:
 *	Create a TCP server socket, bind it to specific port number
 *      and start listening for incoming TCP-connection request.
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
char on = '1';
WSADATA WsaData;

	/*
	 * Initialize WSA
	 */
	if ( WSAStartup(MAKEWORD(2, 2), &WsaData) != NO_ERROR )
		return $LOG(STS$K_FATAL, "WSAStartup(2.2) :  %d", GetLastError());

	$TRACE(__TFAC__ "WSAStartup(2.2) : SUCCESS");

	/*
	 * Create an TCP socket and checking that creation is success,
	 *	otherwise return bad status and save error code
	 */
	if ( ( *sock = socket(AF_INET, SOCK_STREAM, 0) ) == -1 )
		return $LOG(STS$K_FATAL, "socket() :  %d", GetLastError());

	$TRACE(__TFAC__ "TCP Socket %d was created", *sock);

	if ( setsockopt(*sock, SOL_SOCKET, SO_REUSEADDR, &on, sizeof(on)) == -1 )
		$LOG(STS$K_ERROR, "setsockopt(%d, SO_REUSEADDR) : %d", *sock, GetLastError());
	else $TRACE(__TFAC__ "setsockopt(%d, SO_REUSEADDR) :  SUCCESS", *sock);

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
		return $LOG(STS$K_FATAL,"bind(%d, port = %d) : %d", *sock, port , GetLastError());

	$TRACE(__TFAC__ "Socket %d was bound to port %d, start listening ...", *sock, port);

	/*
	 * Switching socket to listening mode
	 */
	if( listen(*sock, 1) == -1 )
		return $LOG(STS$K_FATAL, "listen(%d, 1) : %d", *sock, GetLastError());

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
STARTUPINFO si;
PROCESS_INFORMATION pi;

	/*
	 * Start STM-Downloader process if not exist
	 */
	if ( downloader.pid )
		return STS$K_SUCCESS;

	memset(&si, 0, sizeof(si));
	si.cb = sizeof(si);
	memset(&pi, 0, sizeof(pi));
	
	/*
	 * Create named pipe for sending content_id`s to STM-Downloader
	 */		
	if ( (downloader.hPipe = CreateNamedPipeA(
		(LPCSTR)&runparams.pipe_name.sts[0], 	// pipe name 
		PIPE_ACCESS_OUTBOUND,			// only write access 
		PIPE_TYPE_MESSAGE |			// message type pipe 
		PIPE_READMODE_MESSAGE |			// message-read mode 
		PIPE_WAIT,				// blocking mode 
		1,					// max. instances  
		BUFSIZE,				// output buffer size 
		BUFSIZE,				// input buffer size 
		0,					// client time-out 
		NULL))					// default security attribute 
		== INVALID_HANDLE_VALUE )
		return $LOG(STS$K_FATAL, "Named pipe '%.*s' creation failed : %d", $ASC(&runparams.pipe_name), GetLastError());

	$TRACE(__TFAC__ "Named pipe '%.*s' is created", $ASC(&runparams.pipe_name));

	/*
	 * Prepare command line arguments
	 */
	sprintf(&args[0], "-host=%.*s -dir=%.*s -pipe_name=%.*s -keep=%I64d -trace=%d -port_min=%d -port_max=%d -time_update=%d",
			  $ASC(&runparams.host), $ASC(&runparams.dir), $ASC(&runparams.pipe_name), runparams.keep, 
			  runparams.trace, runparams.port_min, runparams.port_max, runparams.time_update);

	$TRACE(__TFAC__ "Command Line for STM-Downloader: %s", args);

	/*
	 * Start child process STM-Downloader
	 */
	if ( !CreateProcess(
		(LPTSTR)"STM-Downloader.exe",	// application name
		(LPTSTR)&args[0],		// command Line
		NULL,				// process handle not inheritable
		NULL,				// thread handle not inheritable
		FALSE,				// set handle inheritance to FALSE
		NORMAL_PRIORITY_CLASS,		// default priority class
		NULL,				// use parent's environment block
		NULL,				// use parent's starting directory 
		&si,				// pointer to STARTUPINFO structure
		&pi) )				// pointer to PROCESS_INFORMATION structure
	{
		CloseHandle(downloader.hPipe);
		return $LOG(STS$K_FATAL, "Starting STM-Downloader process failure : %d", GetLastError());	
	}

	downloader.pid = pi.dwProcessId;
			
	/*
	 * Wait until STM-Downloader open Named Pipe
	 */
	if ( !ConnectNamedPipe(downloader.hPipe, NULL) && ( (status = (int)GetLastError) != ERROR_PIPE_CONNECTED ) )
	{
		CloseHandle(downloader.hPipe);
		return $LOG(STS$K_FATAL, "ConnectNamedPipe('%.*s') : %d", $ASC(&runparams.pipe_name), strerror(status));
	}

	return $LOG(STS$K_SUCCESS, "Downloader connected via Named Pipe '%.*s'", $ASC(&runparams.pipe_name));
}


/*
 *++
 *
 *  DESCRIPTION:
 *	Monitor for Downloader process - restart Downloader if it was broken/stopped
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
DWORD WINAPI child_monitor (void *arg)
{
int status = STS$K_SUCCESS, i = 0;
DWORD dTimeout = 15000;

	$LOG(STS$K_SUCCESS, "Downloader monitor was started");

	/*
	 * Set condition attributes
	 */
	while ( !exit_flag && i <= RSTCOUNT )
	{
		EnterCriticalSection(&dloader_start);		
		if ( !SleepConditionVariableCS(&restart_dloader_sign, &dloader_start, dTimeout) && ((status = GetLastError()) != ERROR_TIMEOUT) )
			exit_flag = $LOG(STS$K_ERROR, "Monitor pthread_cond_timedwait() -> %d", status);
		else
		{
			/*
			 * Check downloader pid and restart if necessary
			 */
			if ( !downloader.pid )
			{
				CloseHandle(downloader.hPipe);			
				$TRACE (__TFAC__ "Removing Named Pipe '%.*s' status: %d", $ASC(&runparams.pipe_name), GetLastError());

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
					for (std::list<PROC_INFO>::iterator it = agents.begin(); it != agents.end(); ++it)
					{
						WriteFile(downloader.hPipe, it->content_id, STMS_K_MAXCIDLEN, (LPDWORD)&status, NULL);
						if ( status != STMS_K_MAXCIDLEN )
						{
							exit_flag = $LOG(STS$K_ERROR, "Error while writing to Named pipe  '%.*s' : %d",
									$ASC(&runparams.pipe_name), GetLastError());
							break;
						}
						$TRACE(__TFAC__ "Wrote cid[0:%u]='%.*s' to Named pipe '%.*s'", status, status,
						it->content_id, $ASC(&runparams.pipe_name));
					}
				
				}
			}
		}
		LeaveCriticalSection(&dloader_start);
	}

	if ( i == RSTCOUNT )
		exit_flag = $LOG(STS$K_ERROR, "Cannot start Downloader %d times, aborting", RSTCOUNT);

	$LOG(exit_flag, "Downloader monitor was stopped");
	return 0;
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
PROC_INFO agent;
STARTUPINFO si;
PROCESS_INFORMATION pi;

	/*
	 *  Is downloader started successfully?
	 */
	if ( !downloader.pid )
		return $LOG(STS$K_FATAL, "Failed to start Agent because Downloader was not started");
	
	/*
	 * Save content_id of Agent
	 */
	memset(&agent, 0, sizeof(PROC_INFO));
	strncpy(agent.content_id, content_id, STMS_K_MAXCIDLEN);
	
	/*
	 * Prepare params for STM-Agent
	 */
	sprintf(&args[0], " %d -cid=%.*s -dir=%.*s -trace=%d", client_sock, $ASC(&runparams.cid), $ASC(&runparams.dir), runparams.trace);

	/*
	 * Start child process STM-Downloader
	 */
	if ( !CreateProcess(
		(LPTSTR)"STM-Agent.exe",	// application name
		(LPTSTR)&args[0],		// command Line
		NULL,				// process handle not inheritable
		NULL,				// thread handle not inheritable
		FALSE,				// set handle inheritance to FALSE
		NORMAL_PRIORITY_CLASS,		// default priority class
		NULL,				// use parent's environment block
		NULL,				// use parent's starting directory 
		&si,				// pointer to STARTUPINFO structure
		&pi) )				// pointer to PROCESS_INFORMATION structure
		return $LOG(STS$K_FATAL, "Starting STM-Agent process failure : %d", GetLastError());	

	agent.pid = pi.dwProcessId;	
	agents.push_back(agent);

	return $LOG(STS$K_SUCCESS, "STM-Agent forked with PID = %d", agent.pid);
}


/*
 *++
 *
 *  DESCRIPTION:
 *      Main function, start Hypervisor and accept TCP connections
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
struct sockaddr_in remote;		/* client socket address structure      */
int	len = sizeof(remote),		/* length of address structure          */
	sock, client_sock = 0, i, status = 0;
char	buf[1024], *tmp;
HANDLE	dwnldr_tid;			/* Monitor of Downloader process	*/

	/*
	 * Parse arguments
	 */
	if ( argc < 2 )
		return usage();

	/*
	 * Process command line arguments
	 */
	__starlet$getparams(argc, argv, optstbl);

	/*
	 * Check for presence mandatory parameters, validate & compute run params
	 */
/*	if ( ! (1 & (status = chkparams())) )
		return	status;

	/*
	 * Print out run params to the sys$output
	 *
	outparams ();
*/
	/*
	 * Initialization of STM_Downloader control objects
	 */
	memset(&downloader, 0, sizeof(PROC_INFO));	
	InitializeConditionVariable(&restart_dloader_sign);
	InitializeCriticalSection (&dloader_start);

	/*
	 * Create a passive TCP-socket
	 */
	if ( create_and_listen(&sock, runparams.port) != STS$K_SUCCESS )
		return $LOG(STS$K_FATAL, "Error creation passive socket on port %d", runparams.port);

	/*
	 * Create directory for store *.dat files
	 */
	if ( !CreateDirectoryA((LPCSTR)$ASCPTR(&runparams.dir), NULL) )
		if ( (status = GetLastError()) != ERROR_ALREADY_EXISTS ) 
			return $LOG(STS$K_FATAL, "Creation dir '%.*s' failure : %d", $ASC(&runparams.dir), strerror(status));

	$TRACE(__TFAC__ "Directory %.*s was created", $ASC(&runparams.dir));
	
	/*
	 * Start downloader process
	 */
	if ( start_downloader_process() != STS$K_SUCCESS )
		return $LOG(STS$K_FATAL, "Failed to start STM-Downloader");

	/*
	 * Start monitor of child processes
	 */
	if ( (dwnldr_tid = CreateThread(NULL, 0, child_monitor, NULL, 0, NULL)) == NULL )
		return $LOG(STS$K_FATAL, "Starting downloader monitor failure : %d", GetLastError());

	/*
	 * Main cycle of waiting incoming connection and send answer
	 */
	for ( ; !exit_flag; )
	{
		/*
		 * Wait and accept incoming connections requests
		 */
		if ( ( client_sock = accept(sock, (sockaddr*)&remote, &len) ) == -1 )
			return $LOG(STS$K_FATAL, "Accepting connection failure : %d", GetLastError());

		$TRACE(__TFAC__ "Accepted new connection on port %d from %s:%d", runparams.port, inet_ntoa(remote.sin_addr), ntohs(remote.sin_port));

		/*
		 * Reading byte-by-byte HTTP's header up to termination sequence: <CR><LF><CR><LF>
		 */
		for (i = 0; i < sizeof(buf); i++ )
		{
			if ( (status = recv(client_sock, &buf[i], 1, 0)) != 1 )
			{
				closesocket(client_sock);
				status = $LOG(STS$K_ERROR, "Receiving header from client %s:%d failure : %d",
					    inet_ntoa(remote.sin_addr), ntohs(remote.sin_port), GetLastError());
				break;
			}

			if ( ( i >= 4 ) && ( buf[i-3] == '\r' ) && ( buf[i-2] == '\n' )
					&& ( buf[i-1] == '\r' ) && ( buf[i] == '\n' ) )
			{
				buf[i] = '\0';
				break;
			}
		}

		$TRACE(__TFAC__ "Received from client buf[0:%u]\n%.*s", i, buf);

		/*
		 * Any error while reading header - it is not fatal, skip request
		 */
		if ( status == STS$K_ERROR )
		{
			closesocket(client_sock);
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
			$LOG(STS$K_ERROR, "Ill formed request URL '%s'", buf);
			closesocket(client_sock);
			continue;
		}
		*tmp = '\0';

		if ( (tmp = strstr(buf, "GET /")) == NULL )
		{
			$LOG(STS$K_ERROR, "Non-supported method in the URL '%s'", buf);
			closesocket(client_sock);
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
		for (std::list<PROC_INFO>::iterator it = agents.begin(); it != agents.end(); ++it)
			if ( status = !strncmp(it->content_id, $ASCPTR(&runparams.cid), STMS_K_MAXCIDLEN) )
				$TRACE(__TFAC__ "CID '%.*s' has been already downloading", $ASC(&runparams.cid));

		/*
		 * Else add new content_id to Downloader before starting Agent
		 *	Here we block the mutex for make sure that Downloader not restarting
		 *	while we are trying to send content_id to it via Named Pipe
		 */
		if ( !status )
		{
			EnterCriticalSection(&dloader_start);				
				WriteFile(downloader.hPipe, $ASCPTR(&runparams.cid), STMS_K_MAXCIDLEN, (LPDWORD)&status, NULL);
			LeaveCriticalSection(&dloader_start);

			if ( status != STMS_K_MAXCIDLEN )
			{
				CloseHandle(downloader.hPipe);				
				return $LOG(STS$K_FATAL, "Error while writing to Named pipe  '%.*s' : %d", $ASC(&runparams.pipe_name), GetLastError());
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

	closesocket(sock);
	return 0;
}

