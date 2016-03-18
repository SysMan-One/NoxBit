/*
 * ++
 *
 * ENVIRONMENT: Linux
 *
 * ABSTRACT: Main Hypervisor module, which accept TCP-connections on specific port and
 *		launch components:
 *			STM-Downloader  - download TV stream using bit torrent protocol
 *			STM-Agent       - send TV stream to any terminals in LAN
 *			STM-Movie       - send any archive/movie stream to any terminals in LAN
 *
 * AUTHOR: Artem R. Laishev
 *
 * CREATION DATE: 31-AUG-2015
 *
 * MODIFICATION HISTORY:
 *
 *	25-NOV-2015	ARL	Fully realized child process monitor
 *	27-NOV-2015	ARL	Add getting path of system %TEMP% folder if it exist
 *	27-NOV-2015	ARL	Fixed incorrect index 'i' in child_monitor()
 *	01-DEC-2015	ARL	Added getting directory of Binary file and launching of childes from gotten dir
 *	08-DEC-2015	ARL	Added creation of Job object for terminating all child process if STM-Hypervisor was stopped/get killed/broken
 *	15-MAR-2016	ARL	Realized starting STM-Movie if user request archive/movie
 *	16-MAR-2016	ARL	Added parsing field 'User-Agent' from every HTTP request
 *	16-MAR-2016	ARL	Added parsing parameters in GET request
 *
 * --
 */
#include <stdio.h>
#include <stdlib.h>
#include <WinSock2.h>
#include <list>

/*
 * Defines and includes for enable extend trace and logging
 */
//#define		__TRACE__			/* Enable $TRACE facility macro				*/
#define		__FAC__	"VISOR"			/* Faclitity prefix for the $LOG stuff			*/
#define		__TFAC__ "VISOR:"		/* Special prefix for $TRACE				*/
#include	"StarLet.h"			/* Trace and logging utils				*/
#define		STMS_K_MAXCIDLEN 64

/*
 * Name of HTTP request params
 */
#define RPC_HOST	"r_h"			/* address of RPC host					*/
#define STM_TYPE_STR	"stream"		/* type of requested content is TV stream 		*/
#define STM_TYPE_MOV	"movie"			/* type of requested content is movie or TV archive	*/

#define RSTCOUNT	13			/* Count of trying of restarting Downloader		*/
#define BUFSIZE		512			/* Size of buffer in Named Pipe				*/
#define CHLD_COUNT	256

#define STM_Agent	0
#define STM_Movie	1	

/*
 * Declarations for use command line arguments
 */
struct	_runp					/* Configuration vector					*/
{
	int		port;			/* Port for accept local connections			*/
	ASC		host,			/* A host address for RPC communication			*/
			dir,			/* A directory root to keep accumulated files		*/
			cid,			/* A channel id string, used internally			*/
			pipe_name;		/* Name of the Named pipe				*/
	time_t		keep;			/* A time to keep torrent/*.dat files in seconds	*/
	unsigned int	trace,			/* Produce extensible diagnostic output			*/
			port_min,		/* Bottom border of rang listen ports for libTorrent	*/
			port_max,		/* Top border of rang listen ports for libTorrent	*/
			time_update;		/* Interval for update torrent files on RPC		*/
}
runp =
{
		6689,
		{$ASCINI("185.74.220.78")},
		{$ASCINI("")},
		{$ASCINI("")},
		{$ASCINI("\\\\.\\pipe\\dwnldr-pipe")},
		120,
		1,
		6881,
		6889,
		3,
};

OPTS optstbl [] =
{
		{$ASCINI("port"),	&runp.port,		sizeof(runp.port),		OPTS$K_INT},
		{$ASCINI("host"),	&runp.host,		sizeof(runp.host.sts),		OPTS$K_STR},
		{$ASCINI("dir"),	&runp.dir,		sizeof(runp.dir.sts),		OPTS$K_STR},
		{$ASCINI("cid"),	&runp.cid,		sizeof(runp.cid.sts),		OPTS$K_STR},
		{$ASCINI("pipe_name"),	&runp.pipe_name,	sizeof(runp.pipe_name.sts),	OPTS$K_STR},
		{$ASCINI("keep"),	&runp.keep,		sizeof(runp.keep),		OPTS$K_INT},
		{$ASCINI("trace"),	&runp.trace,		sizeof(runp.trace),		OPTS$K_OPT},
		{$ASCINI("port_min"),	&runp.port_min,		sizeof(runp.port_min),		OPTS$K_INT},
		{$ASCINI("port_max"),	&runp.port_max,		sizeof(runp.port_max),		OPTS$K_INT},
		{$ASCINI("time_update"),&runp.time_update,	sizeof(runp.time_update),	OPTS$K_INT},
		OPTS_NULL
};

const int optslen = sizeof(optstbl) / sizeof(optstbl[0]);

/*
 * Array for send params to child processes
 */
char	args[MAX_PATH],
	path[MAX_PATH];

const char _usage [] =
{
	"STM-Client	<options list>\n"
	"  options:	-port		- local port for accept connections\n"
//	"		-host		- address of host for update stream-files\n"
	"		-dir		- where were store temp files\n"
//	"		-cid		- for internal use\n"
//	"		-pipe_name	- for internal use\n"
	"		-keep		- time to keep files before delete\n"
	"		-trace		- additional tracing\n"
//	"		-port_min	- bottom border of range ports for download-engine\n"
//	"		-port_max	- top border of range ports for download-engine\n"
//	"		-time_update	- interval in seconds for update stream-files\n\n"
	"example:	-port=6689\n"
	"		-keep=60 -port=6689 -trace=1\n"
};


/*
 * HTTP response for crossdomain.xml request from Flash Player
 */
char crossdomain_ans [] = {	"HTTP/1.1 200 OK\r\n"
				"Version: HTTP/1.1\r\n"
				"Cache-Control: max-age=1209600\r\n"
				"Connection: keep-alive\r\n"
				"Content-Type: text/xml\r\n"
				"Server: StarLet-TV/Peer-Agent/X.01/Build at " __DATE__ " " __TIME__ "\r\n"
				"\r\n"
				"<?xml version=\"1.0\"?>\r\n"
				"<!DOCTYPE cross-domain-policy SYSTEM \"http://www.adobe.com/xml/dtds/cross-domain-policy.dtd\">\r\n"
				"<cross-domain-policy>\r\n"
				"<allow-access-from domain=\"*\"/>\r\n"
				"</cross-domain-policy>"};

char crossdomain_xml [] = { "crossdomain.xml" };

char ans_404 [] = {	"HTTP/1.1 404 NOT FOUND\r\n"
			"Version: HTTP/1.1\r\n"
			"\r\n"};


/*
 * Contains process information
 */
typedef struct proc_info
{
    DWORD	pid;				/* pid of process						*/
    HANDLE	hProc;				/* Handle of process						*/
    
    union					/* store descriptor of named pipe for Downloader or
						network I/O channel for STM-Agent				*/
    {
	    int chan;
	    HANDLE hPipe;
    };

    char content_id[STMS_K_MAXCIDLEN+1];	/* content_id							*/
} PROC_INFO;

PROC_INFO downloader;				/* Contains information about STM-Downloader process		*/
CRITICAL_SECTION	crsec_monitor;		/* Synchronize monitor and main thread				*/

HANDLE			hchld_proc[CHLD_COUNT];	/* Array for save handles of all child processes		*/
DWORD			hchl_count = 1;
HANDLE			hJob;

int exit_flag = 0;				/* Global working flag						*/

std::list<PROC_INFO> agents;			/* Contains list of child Agent processes and its content_id	*/


/*
 * Output usage syntactics
 */
int usage ()
{
	puts(_usage);
	return STS$K_WARN;
}

		
/*
 *++
 *
 *  DESCRIPTION:
 *	Create a TCP server socket, bind it to specific port number
 *      and start listening for incoming TCP-connection requests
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
char dwnld_path[MAX_PATH];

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
		(LPCSTR)&runp.pipe_name.sts[0], 	// pipe name 
		PIPE_ACCESS_OUTBOUND,			// only write access 
		PIPE_TYPE_MESSAGE |			// message type pipe 
		PIPE_READMODE_MESSAGE |			// message-read mode 
		PIPE_WAIT,				// blocking mode 
		1,					// max. instances  
		BUFSIZE,				// output buffer size 
		BUFSIZE,				// input buffer size 
		10000,					// client time-out 
		NULL))					// default security attribute 
		== INVALID_HANDLE_VALUE )
		return $LOG(STS$K_FATAL, "Named pipe '%.*s' creation failed : %d", $ASC(&runp.pipe_name), GetLastError());

	$TRACE(__TFAC__ "Named pipe '%.*s' is created", $ASC(&runp.pipe_name));

	/*
	 * Prepare command line arguments
	 */
	sprintf(dwnld_path, "%s" __PATH_SEPARATOR_S "STM-Downloader.exe", path);
	sprintf(args, "STM-Downloader.exe -host=%.*s -dir=%.*s -pipe_name=%.*s -keep=%I64d -trace=%d -port_min=%d -port_max=%d -time_update=%d",
			  $ASC(&runp.host), $ASC(&runp.dir), $ASC(&runp.pipe_name), runp.keep, 
			  runp.trace, runp.port_min, runp.port_max, runp.time_update);
	$TRACE(__TFAC__ "Command Line for STM-Downloader: %s", args);	

	/*
	 * Start child process STM-Downloader
	 */
	if ( !CreateProcessA(
		//(LPTSTR)dwnld_path,
		(LPTSTR)TEXT("..\\..\\STM-Downloader\\x64\\Release\\STM-Downloader.exe"),	// application name
		(LPSTR)&args[0],		// command Line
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
		return $LOG(STS$K_FATAL, "CreateProcess('STM-Downloader.exe') : %d", GetLastError());	
	}
	//CREATE_BREAKAWAY_FROM_JOB

	downloader.pid = pi.dwProcessId;
	downloader.hProc = pi.hProcess;
	hchld_proc[0] = pi.hProcess;

/*	if ( !AssignProcessToJobObject(hJob, pi.hProcess))
	{
		CloseHandle(downloader.hPipe);
		return $LOG(STS$K_FATAL, "AssignProcessToJobObject() -> %d", GetLastError());
	}
*/
	$LOG(STS$K_SUCCESS, "Downloader was started with PID = %d", downloader.pid);
			
	/*
	 * Wait until STM-Downloader open Named Pipe
	 */
	if ( !ConnectNamedPipe(downloader.hPipe, NULL) && ( (status = GetLastError()) != ERROR_PIPE_CONNECTED ) && (status != ERROR_PIPE_LISTENING) )
	{
		CloseHandle(downloader.hPipe);
		return $LOG(STS$K_FATAL, "ConnectNamedPipe('%.*s') : %d", $ASC(&runp.pipe_name), GetLastError());
	}

	return $LOG(STS$K_SUCCESS, "Downloader connected to Hypervisor");
}


/*
 *++
 *
 *  DESCRIPTION:
 *	Monitor for child processes -	restart Downloader if it was broken/stopped,
 *	sent stop download content_id to Downloader if one of Agent processes was stopped
 *	(processed in separate thread)
 *
 *  INPUT:
 *      NONE
 *
 *  OUTPUT:
 *	NONE
 *
 *  RETURN VALUE:
 *	always STS$K_INFO
 *
 *--
 */
DWORD WINAPI child_monitor (void *arg)
{
DWORD dTimeout = 1000, status = 0;
int i;
char cid[STMS_K_MAXCIDLEN + 1];

	$LOG(STS$K_SUCCESS, "Starting Child processes monitor...");

	while ( !exit_flag )
	{
		if ( (status = WaitForMultipleObjects(hchl_count, hchld_proc, FALSE, dTimeout)) == WAIT_FAILED ) 		
		{
			exit_flag = $LOG(STS$K_FATAL, "WaitForMultipleObject() failure : %d", GetLastError());
			continue;
		}
		else if ( status == WAIT_TIMEOUT )
			continue;

		/*
		 * Get index of signaled handle in process handles array
		 */
		for (i = 0; i < hchl_count; i++)
			if ( status == (WAIT_OBJECT_0 + i) )
				break;
		
		if ( !i )
		{
			$LOG(STS$K_ERROR, "Downloader was unexpectedly stopped, trying to restart...");

			/*
			 * Downloader was stopped, trying to restart
			 */
			EnterCriticalSection(&crsec_monitor);
			downloader.pid = 0;
			CloseHandle(downloader.hPipe);
			for (i = 0; i < 13; i++)
			{
				if ( start_downloader_process() == STS$K_SUCCESS )
				{
					/*
					 * Send all content_ids via Named Pipe
					 */					
					for (std::list<PROC_INFO>::iterator it = agents.begin(); it != agents.end(); ++it)
					{
						WriteFile(downloader.hPipe, it->content_id, STMS_K_MAXCIDLEN, &status, NULL);

						if ( status != STMS_K_MAXCIDLEN )
						{
							CloseHandle(downloader.hPipe);				
							exit_flag = $LOG(STS$K_FATAL, "Error while writing to Named pipe  '%.*s' : %d", $ASC(&runp.pipe_name), GetLastError());
							break;
						}

						$LOG(STS$K_INFO, "Sent 'start downloading' CID[0:%u]='%.*s'", status, status, it->content_id);
					}					
					break;
				}

				$LOG(STS$K_ERROR, "Failed to restart STM-Downloader, retry in 1 seconds (%d/13)", i+1);
				Sleep(1000);
			}			
			LeaveCriticalSection(&crsec_monitor);
			if ( i >= 13 )
				exit_flag = $LOG(STS$K_ERROR, "Failed to restart STM-Downloader %d times, aborting...", i);
		}
		else /* One of STM-Agents/STM-Movies stopped */
		{
			/*
			 * Find process with specific Handle in list and delete
			 */
			EnterCriticalSection(&crsec_monitor);
			for (std::list<PROC_INFO>::iterator it = agents.begin(); it != agents.end(); ++it)
			{
				if ( it->hProc == hchld_proc[i] )
				{
					$LOG(STS$K_INFO, "STM-Agent/STM-Movie has stopped with PID = %d, sd = %d", it->pid, it->chan);
	
					/*
					 * Close network channel I/O (socket descriptor)
					 */	
					if ( closesocket(it->chan) )
						$LOG(STS$K_ERROR, "closesocket(%d) -> %d", it->chan, GetLastError());				

					/*
					 * Delete process info about agent from list
					 */
					strncpy(cid, it->content_id, STMS_K_MAXCIDLEN);						
					agents.erase(it);

					/*
					 * Reorganize handles array
					 */
					hchl_count--;
					if ( i < hchl_count )
					{	
						hchld_proc[i] = hchld_proc[hchl_count];						
						hchld_proc[hchl_count] = NULL;
					}
					else hchld_proc[i] = NULL;

					/*
					 * Find another agents with same content_id
					 */
					status = 0;
					for (std::list<PROC_INFO>::iterator itc = agents.begin(); itc != agents.end(); ++itc)
					{
						if ( status = !strncmp(itc->content_id, cid, STMS_K_MAXCIDLEN) )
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
					WriteFile(downloader.hPipe, cid, STMS_K_MAXCIDLEN, &status, NULL);
				
					if ( status != STMS_K_MAXCIDLEN )
					{
						CloseHandle(downloader.hPipe);				
						exit_flag = $LOG(STS$K_FATAL, "Error while writing to Named pipe  '%.*s' : %d", $ASC(&runp.pipe_name), GetLastError());
						break;
					}

					$LOG(STS$K_INFO, "Sent 'stop downloading' CID[0:%u]='%.*s'", status, status, cid);
	
					break;
				}
			}
			LeaveCriticalSection(&crsec_monitor);
	  	}		
	}	
		
	return $LOG(STS$K_INFO, "Child processes monitor was stopped");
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
 *	remote		-	contains IP and port of connected VT
 *	agent_type	-	STM-Agent for TV streams, STM-Movie - for archive/movie stream
 *	start_pos	-	start file reading position
 *
 *  OUTPUT:
 *	NONE
 *
 *  RETURN VALUE:
 *	Status code (See StarLet.h -> Logging facility (STS$K codes)
 *
 *--
 */
int start_streamer_process(char* content_id, int client_sock, struct sockaddr_in remote, int agent_type, int start_pos)
{
PROC_INFO agent = {0};
STARTUPINFO si;
PROCESS_INFORMATION pi;
char agent_path[MAX_PATH];

	/*
	 *  Is downloader started successfully?
	 */
	if ( !downloader.pid )
		return $LOG(STS$K_FATAL, "Failed to start agent because Downloader was not started");

	if ( hchl_count >= CHLD_COUNT )
		return $LOG(STS$K_SUCCESS, "Failed to start agent, process count limit %d", CHLD_COUNT);

	memset(&si, 0, sizeof(si));
	si.cb = sizeof(si);
	memset(&pi, 0, sizeof(pi));
	
	/*
	 * Save content_id of Agent/movie
	 */
	strncpy(agent.content_id, content_id, STMS_K_MAXCIDLEN);
	
	/*
	 * Prepare params for STM-Agent/STM-Movie
	 */
	if ( agent_type == STM_Agent ) 
	{
		sprintf(agent_path, "%s\\STM-Agent.exe", "..\\..\\STM-Agent\\x64\\Debug");
		//sprintf(agent_path, "%s" __PATH_SEPARATOR_S "STM-Agent.exe", path);
		sprintf(args, "STM-Agent.exe -chan=%d -cid=%.*s -dir=%.*s -trace=%d", client_sock, $ASC(&runp.cid), $ASC(&runp.dir), runp.trace);
	}
	else /* agent_type == STM_Movie */
	{
		sprintf(agent_path, "%s\\STM-Movie.exe", "..\\..\\STM-Movie\\x64\\Debug");
		//sprintf(agent_path, "%s" __PATH_SEPARATOR_S "STM-Movie.exe", path);
		sprintf(args, "STM-Movie.exe -chan=%d -cid=%.*s -pos=%d -dir=%.*s -trace=%d", client_sock, $ASC(&runp.cid), start_pos, $ASC(&runp.dir), runp.trace);
	}
	
	$TRACE(__TFAC__ "Command Line for %s: %s", ((agent_type == STM_Agent) ? "STM-Agent" : "STM-Movie"), args);

	/*
	 * Start child process STM-Agent/STM-Movie
	 */
	if ( !CreateProcess(
		(LPTSTR)agent_path,
		(LPTSTR)&args[0],		// command Line
		NULL,				// process handle not inheritable
		NULL,				// thread handle not inheritable
		TRUE,				// set handle inheritance to FALSE
		NORMAL_PRIORITY_CLASS,		// default priority class
		NULL,				// use parent's environment block
		NULL,				// use parent's starting directory 
		&si,				// pointer to STARTUPINFO structure
		&pi) )				// pointer to PROCESS_INFORMATION structure
		return $LOG(STS$K_FATAL, "Starting %s process failure : %d", ((agent_type == STM_Agent) ? "STM-Agent" : "STM-Movie"), GetLastError());	

	agent.pid = pi.dwProcessId;
	agent.chan = client_sock;
	agent.hProc = pi.hProcess;	
	hchld_proc[hchl_count++] = pi.hProcess;
	agents.push_back(agent);

/*	if ( !AssignProcessToJobObject(hJob, pi.hProcess))
		return $LOG(STS$K_FATAL, "AssignProcessToJobObject() -> %d", GetLastError());
*/
	return $LOG(STS$K_SUCCESS, "%s was started with PID = %d, sd = %d, remote address %s:%d", 
					((agent_type == STM_Agent) ? "STM-Agent" : "STM-Movie"), 
					agent.pid, client_sock, inet_ntoa(remote.sin_addr), ntohs(remote.sin_port));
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
struct sockaddr_in remote;				/* client socket address structure      */
int	len = sizeof(remote),				/* length of address structure          */
	sock, client_sock = 0, i, status = 0, 
	agent_type = STM_Agent, start_pos = 0;
char	buf[1024], params[255] = {0}, type[24], *tmp, 
	user_agent[255];			
HANDLE	monitor_tid;					/* Monitor of child processes		*/
JOBOBJECT_EXTENDED_LIMIT_INFORMATION jeli = {0};	/* Extend info about Job		*/
	
	/*
	 * Process command line arguments
	 */
	__starlet$getparams(argc, argv, optstbl);

	/*
	 * Create Job for kill all child process if Hypervisor will be killed/stopped/broken
	 */
	if ( (hJob = CreateJobObject(NULL, NULL)) == NULL )
		return $LOG(STS$K_FATAL, "CreateJobObject() failure -> %d", GetLastError());

	/*
	 * Set object flag for killing all process if job closed
	 */
	jeli.BasicLimitInformation.LimitFlags = JOB_OBJECT_LIMIT_KILL_ON_JOB_CLOSE;
	
	if ( !SetInformationJobObject(hJob, JOBOBJECTINFOCLASS::JobObjectExtendedLimitInformation, &jeli, sizeof(jeli)) )
		return $LOG(STS$K_FATAL, "SetInformationJobObject() failure -> %d", GetLastError());	
	
	/*
	 * Initialization of STM_Downloader control objects and child monitor Event
	 */
	memset(&downloader, 0, sizeof(PROC_INFO));	
	InitializeCriticalSection (&crsec_monitor);	
	
	/*
	 * Create a passive TCP-socket
	 */
	if ( create_and_listen(&sock, runp.port) != STS$K_SUCCESS )
		return $LOG(STS$K_FATAL, "Error creation passive socket on port %d", runp.port);

	/*
	 * Get Path for current module
	 */
	if ( !GetModuleFileName(0, path, MAX_PATH))
		return $LOG(STS$K_FATAL, "GetModuleFileName() error -> %d", GetLastError());

	$LOG(STS$K_INFO, "Path to module : %s", path);

	if ( tmp = strrchr(path, '\\') )
		*tmp = '\0';
	else path[0] = '\0';

	/*
	 * Construct a path for directory
	 */
	if ( !$ASCLEN(&runp.dir) )
	{
		/*
		 * Get %TEMP%/%TMP% variable environment path if exist or create local folder
		 */
		if ( (tmp = getenv("TEMP")) || (tmp = getenv("TMP")) )
			$ASCLEN(&runp.dir) = sprintf($ASCPTR(&runp.dir), "%s" __PATH_SEPARATOR_S "vcache", tmp);
		else	$ASCLEN(&runp.dir) = sprintf($ASCPTR(&runp.dir), "%s" __PATH_SEPARATOR_S "vcache", path);
	}	

	$LOG(STS$K_INFO, "Cache dir path : %.*s", $ASC(&runp.dir));

	/*
	 * Create directory for store *.dat files
	 */
	if ( !CreateDirectoryA((LPCSTR)$ASCPTR(&runp.dir), NULL) )
		if ( (status = GetLastError()) != ERROR_ALREADY_EXISTS ) 
			return $LOG(STS$K_FATAL, "Creation dir '%.*s' failure : %d", $ASC(&runp.dir), GetLastError());

	$TRACE(__TFAC__ "Directory %.*s was created", $ASC(&runp.dir));
	
	/*
	 * Start downloader process
	 */
	if ( start_downloader_process() != STS$K_SUCCESS )
		return $LOG(STS$K_FATAL, "Failed to start STM-Downloader");

	/*
	 * Start monitor of child processes
	 */
	if ( (monitor_tid = CreateThread(NULL, 0, child_monitor, NULL, 0, NULL)) == NULL )
		return $LOG(STS$K_FATAL, "Starting process monitor failure : %d", GetLastError());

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

		$LOG(STS$K_INFO, "Accepted new connection on port %d from %s:%d", runp.port, inet_ntoa(remote.sin_addr), ntohs(remote.sin_port));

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

		/*
		 * Any error while reading header - it is not fatal, skip request
		 */
		if ( status == STS$K_ERROR )
		{
			closesocket(client_sock);
			continue;
		}
		$TRACE(__TFAC__ "Received from client buf[0:%u]\n%.*s", i, i, buf);

		/*
		 * Get User-Agent of VT
		 */
		if ( tmp = strstr(buf, "User-Agent:") )
		{
			if ( !(status = sscanf(tmp, "User-Agent: %s[^\n ]",  user_agent)) )
			{
				$LOG(STS$K_ERROR, "Incorrect request URL '%s'", buf);

				if ( (status = send(client_sock, ans_404, sizeof(ans_404)-1, 0)) != (sizeof(ans_404)-1) )
					$LOG(STS$K_ERROR, "Send 404 NOT FOUND failure -> %d", GetLastError());
				else $TRACE(__TFAC__ "Answer\n%.*s", status, ans_404);

				closesocket(client_sock);
				continue;
			}
		}		

		/*
		 * PARSING HTTP HEADER BLOCK
		 * Possible variants
		 *	1. HTTP without params - crossdomain.xml request:
		 *		GET /crossdomain.xml HTTP/1.1 ...
		 *	2. HTTP TV stream request:	
		 *		GET /<content_id>?stream HTTP/1.1 ... or
		 *		GET /<content_id>?stream&rpc_host=<ip_addr> HTTP/1.1 ...
		 *	3. HTTP archive/movie request:
		 *		GET /<content_id>?movie HTTP/1.1 ... or
		 *		GET /<content_id>?movie&rpc_host=<ip_addr> HTTP/1.1 ...
		 *
		 *	crossdomain.xml - request from Flash-player before request content_id	
		 *
		 *	param stream/movie - necessary parameter, type of content - TV stream or movie/archive 
		 *	param rpc_host=<ip_addr> - Registry IP address, unnecessary
		 *
		 *	if client request crossdomain.xml - Send 200 OK status with xml-file
		 *	else get content_id, get type of request (stream or archive/movie) and check other params
		 */
		if ( (status = sscanf(buf, "GET /%64[^?\n ]?%255[^\n ]",  $ASCPTR(&runp.cid), params)) == 2 )
			$ASCLEN(&runp.cid) = (unsigned char) strnlen($ASCPTR(&runp.cid), STMS_K_MAXCIDLEN);
		else
		{
			$LOG(STS$K_ERROR, "Incorrect request URL '%s'", buf);

			if ( (status = send(client_sock, ans_404, sizeof(ans_404)-1, 0)) != (sizeof(ans_404)-1) )
				$LOG(STS$K_ERROR, "Send 404 NOT FOUND failure -> %d", GetLastError());
			else $TRACE(__TFAC__ "Answer\n%.*s", status, ans_404);

			closesocket(client_sock);
			continue;
		}	

		/*
		 * If client is Flash player, at first its request crossdomain.xml and will close connection after receiving
		 */
		if ( !strnicmp($ASCPTR(&runp.cid), crossdomain_xml, (sizeof(crossdomain_xml)-1)) )
		{
			$TRACE(__TFAC__ "Client requested crossdomain.xml");

			if ( (status = send(client_sock, crossdomain_ans, sizeof(crossdomain_ans)-1, 0)) != (sizeof(crossdomain_ans)-1) )
				$LOG(STS$K_ERROR, "Send crossdomain.xml failure -> %d", GetLastError());
			else $TRACE(__TFAC__ "Answer\n%.*s", status, crossdomain_ans);

			closesocket(client_sock);
			continue;
		}

		/*
		 * Client request content_id
		 */
		$LOG(STS$K_INFO, "Requested CID[0:%u] = '%.*s'", $ASCLEN(&runp.cid), $ASC(&runp.cid));

		/*
		 * Check type of content_id (stream or movie)
		 */
		if	( tmp = strstr(params, STM_TYPE_STR) )
			agent_type = STM_Agent;
		else if	( tmp = strstr(params, STM_TYPE_MOV) )
			agent_type = STM_Movie;
		else
		{
			$LOG(STS$K_ERROR, "Incorrect request URL '%s'", buf);

			if ( (status = send(client_sock, ans_404, sizeof(ans_404)-1, 0)) != (sizeof(ans_404)-1) )
				$LOG(STS$K_ERROR, "Send 404 NOT FOUND failure -> %d", GetLastError());
			else $TRACE(__TFAC__ "Answer\n%.*s", status, ans_404);

			closesocket(client_sock);
			continue;
		}

		/*
		 * Check Registry ip address
		 */
		if ( tmp = strstr(params, RPC_HOST) )
		{
			if ( status = sscanf(tmp, RPC_HOST"=%255[^&\n ]",  $ASCPTR(&runp.host)) )		
				$ASCLEN(&runp.host) = (unsigned char) strnlen($ASCPTR(&runp.host), ASC$K_SZ);
			else
			{
				$LOG(STS$K_ERROR, "Incorrect request URL '%s'", buf);

				if ( (status = send(client_sock, ans_404, sizeof(ans_404)-1, 0)) != (sizeof(ans_404)-1) )
					$LOG(STS$K_ERROR, "Send 404 NOT FOUND failure -> %d", GetLastError());
				else $TRACE(__TFAC__ "Answer\n%.*s", status, ans_404);

				closesocket(client_sock);
				continue;
			}
		}

		/* We can add here another parameters in the future */

		/*
		 * Get start position Range: bytes=<start_position>-
		 * If field Range is not found - it is not error, its maybe Flash Player
		 */
		if ( tmp = strstr(buf, "Range: bytes=") )
		{
			if ( status = sscanf(tmp, "Range: bytes=%d[^-]",  &start_pos) )
				{$TRACE(__TFAC__ "Start reading pos - %d", start_pos);}
			else
			{
				$LOG(STS$K_ERROR, "Incorrect request URL '%s'", buf);

				if ( (status = send(client_sock, ans_404, sizeof(ans_404)-1, 0)) != (sizeof(ans_404)-1) )
					$LOG(STS$K_ERROR, "Send 404 NOT FOUND failure -> %d", GetLastError());
				else $TRACE(__TFAC__ "Answer\n%.*s", status, ans_404);

				closesocket(client_sock);
				continue;
			}
		}
		else start_pos = 0;

		/*
		 * Find content_id in list and if it exist (already downloading) - just start Agent or Movie
		 *	Here we use critical section for make sure that child_monitor not editing list of agents 
		 *	or restarting downloader process while we are trying to find requested content_id and starting Agent/Movie
		 */
		status = 0;
		EnterCriticalSection(&crsec_monitor);
		for (std::list<PROC_INFO>::iterator it = agents.begin(); it != agents.end(); ++it)
		{
			if ( status = !strncmp(it->content_id, $ASCPTR(&runp.cid), STMS_K_MAXCIDLEN) )
			{
				$LOG(STS$K_INFO, "CID '%.*s' has been already downloading", $ASC(&runp.cid));
				break;
			}
		}

		/*
		 * Start streaming process and add content_id to Downloader if it has not been downloading yet
		 */
		if ( start_streamer_process($ASCPTR(&runp.cid), client_sock, remote, agent_type, start_pos) != STS$K_SUCCESS )
			exit_flag = STS$K_FATAL;
		else if ( !status )
		{
			WriteFile(downloader.hPipe, $ASCPTR(&runp.cid), STMS_K_MAXCIDLEN, (LPDWORD)&status, NULL);
	
			if ( status != STMS_K_MAXCIDLEN )
			{
				CloseHandle(downloader.hPipe);				
				exit_flag = $LOG(STS$K_FATAL, "Error while writing to Named pipe  '%.*s' : %d", $ASC(&runp.cid), GetLastError());
			}
		
			$LOG(STS$K_INFO, "Sent 'start downloading' CID[0:%u]='%.*s'", $ASCLEN(&runp.cid), $ASC(&runp.cid));
		}
		LeaveCriticalSection(&crsec_monitor);	
	}

	WaitForSingleObject(monitor_tid, 1000);
	CloseHandle(downloader.hPipe);
	CloseHandle(hJob);		
	closesocket(sock);
	DeleteCriticalSection(&crsec_monitor);
	return exit_flag;
}

