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
#include	<stdio.h>
#include	<stdlib.h>
#include	<WinSock2.h>
#include	<list>
#include	<openssl/sha.h>

/*
 * Defines and includes for enable extend trace and logging
 */
#define		__TRACE__			/* Enable $TRACE facility macro		*/
#define		__FAC__	"VISOR"			/* Faclitity prefix for the $LOG stuff	*/
#define		__TFAC__ "VISOR:"		/* Special prefix for $TRACE		*/
#include	"StarLet.h"			/* Trace and logging utils		*/
#include	"STM-QInfo.h"			/* Query TI module			*/
#define		STMS_K_MAXCIDLEN 64

/*
 * Which registry key in HKLM should we get config info from?
 */
#define REG_KEY		"SOFTWARE\\StarLet-TV"
#define REG_UID		"UserName"
#define REG_PWD		"Password"
#define REG_VER		"Version"
#define REG_GUID	"GUID"
#define REG_TU		"TimeUpdate"

/*
 * Name of HTTP request params
 */
#define REQ_TYPE_START	"start"			/* Request cid with m3u8 answer		 		*/
#define REQ_TYPE_PLAY	"play"			/* Start play cid immediately				*/
#define REQ_TYPE_LINK	"link"			/* Link user NoxBit UID with user Broadcaster UID	*/
#define STM_TYPE_STR	"stream"		/* Type of requested content is TV stream 		*/
#define STM_TYPE_MOV	"movie"			/* Type of requested content is movie or TV archive	*/
#define QI_HOST		"qi"			/* Address of RPC host					*/
#define UDATA		"udata"			/* Some internal data					*/

#define RSTCOUNT	13			/* Count of trying of restarting Downloader		*/
#define BUFSIZE		1024			/* Size of buffer in Named Pipe				*/
#define CHLD_COUNT	256			/* Maximum of child processes				*/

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
			pipe_name;		/* Name of the Named pipe				*/
	time_t		keep;			/* A time to keep torrent/*.dat files in seconds	*/
	unsigned int	trace,			/* Produce extensible diagnostic output			*/
			port_min,		/* Bottom border of rang listen ports for libTorrent	*/
			port_max,		/* Top border of rang listen ports for libTorrent	*/
			time_update,		/* Interval for update torrent files on RPC		*/
			delay;			/* Delay in seconds before start streaming		*/
}
runp =
{
		6689,
		{$ASCINI("50.7.141.10,185.74.220.78")},
		//{$ASCINI("185.74.221.217")},
		{$ASCINI("")},		
		{$ASCINI("\\\\.\\pipe\\dwnldr-pipe")},
		120,
		1,
		6881,
		6889,
		5,
		5
};

OPTS optstbl [] =
{
		{$ASCINI("port"),	&runp.port,		sizeof(runp.port),		OPTS$K_INT},
		{$ASCINI("host"),	&runp.host,		sizeof(runp.host.sts),		OPTS$K_STR},
		{$ASCINI("dir"),	&runp.dir,		sizeof(runp.dir.sts),		OPTS$K_STR},
		{$ASCINI("pipe_name"),	&runp.pipe_name,	sizeof(runp.pipe_name.sts),	OPTS$K_STR},
		{$ASCINI("keep"),	&runp.keep,		sizeof(runp.keep),		OPTS$K_INT},
		{$ASCINI("trace"),	&runp.trace,		sizeof(runp.trace),		OPTS$K_OPT},
		{$ASCINI("port_min"),	&runp.port_min,		sizeof(runp.port_min),		OPTS$K_INT},
		{$ASCINI("port_max"),	&runp.port_max,		sizeof(runp.port_max),		OPTS$K_INT},
		{$ASCINI("time_update"),&runp.time_update,	sizeof(runp.time_update),	OPTS$K_INT},
		{$ASCINI("delay"),	&runp.delay,		sizeof(runp.delay),		OPTS$K_INT},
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
 * HTTP responses 
 */
#define HTTP_200	0
#define HTTP_400	1
#define HTTP_401	2
#define HTTP_401_AUTH	3
#define HTTP_403	4
#define HTTP_408	5
#define HTTP_500	6
#define CROSSDOMAIN	7
#define VERIFY		"verify"

char crossdomain_xml [] = { "crossdomain.xml" };
char http_ans [8][512] = {	
{"HTTP/1.1 200 OK\r\n"
"Version: HTTP/1.1\r\n"
"Access-Control-Allow-Origin: *\r\n"
"\r\n"},

{"HTTP/1.1 400 Bad Request\r\n"
"Version: HTTP/1.1\r\n"
"\r\n"},

{"HTTP/1.1 401 Unauthorized\r\n"
"Version: HTTP/1.1\r\n"
"\r\n"},

{"HTTP/1.1 401 Unauthorized\r\n"
"Version: HTTP/1.1\r\n"
"WWW-Authenticate: Digest realm=\"StarLet-TV/Peer-Agent/X.01/Build at " __DATE__ " " __TIME__ "\", nonce=\"8b84a3b789283a8bea8da7fa7d41f08b\"\r\n"
"\r\n"},

{"HTTP/1.1 403 Forbidden\r\n"
"Version: HTTP/1.1\r\n"
"\r\n"},

{"HTTP/1.1 408 Request Timeout\r\n"
"Version: HTTP/1.1\r\n"
"\r\n"},

{"HTTP/1.1 500 Internal Server Error\r\n"
"Version: HTTP/1.1\r\n"
"\r\n"},

{"HTTP/1.1 200 OK\r\n"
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
"</cross-domain-policy>"}};

char m3u8_ans[1024]; 
int m3u8_len;

typedef struct _cid_info
{
	int	cid,				/* Content_id							*/
		chan;				/* Socket channel descriptor					*/
	ASC	qi_ip;				/* List of QI ip addresses					*/
	WSAPROTOCOL_INFO wsa_proto_info;	/* Protocol info structure for create shared socket		*/	
} CID_INFO;


/*
 * Contains information about STM-Downloader process		
 */
struct DWNLD
{
	DWORD	pid;				/* Pid of process						*/
	HANDLE	hProc,				/* Handle of process						*/
		hPipe;				/* Named Pipe Handle						*/	
} downloader;


typedef struct proc_info
{
    DWORD	pid;				/* Pid of process						*/
    HANDLE	hProc;				/* Handle of process						*/
    
    union					/* Store descriptor of named pipe for Downloader or
						network QI session info for STM-Agents				*/
    {
	HANDLE hPipe;

	struct  
	{
		int cid;			/* Content_id							*/
		int qi_chan;			/* QI session channel						*/
		ASC qi_ip;			/* List of IP addresses with QI service				*/		
	};
   };    
} PROC_INFO;

CRITICAL_SECTION	crsec_dloader,		/* Synchronize monitor and main thread				*/
			crsec_agents;		

HANDLE			hchld_proc[CHLD_COUNT];	/* Array for save handles of all child processes		*/
DWORD			hchl_count = 1;
HANDLE			hJob;

int exit_flag = 0;				/* Global working flag						*/

std::list<PROC_INFO> agents;			/* Contains list of child Agent processes and its content_id	*/

struct _REQ_
{
	int	cid,
		start_pos;
	ASC	req_type,
		cid_type;
	ASC	qi_ip, 
		udata,
		vtid;
	// Add here future params;
} req;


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
 *	Send one of http statuses 
 *
 *  INPUT:
 *      client_sock[in]	-	socket descriptor of connected client
 *	code[in]	-	code type
 *
 *  OUTPUT:
 *
 *  RETURN VALUE:
 *	Status code (See StarLet.h -> Logging facility (STS$K codes)
 *
 *--
 */
int send_ans(int client_sock, int code)
{
int status = STS$K_SUCCESS;

	if ( (send(client_sock, http_ans[code], sizeof(http_ans[code]), 0)) != (sizeof(http_ans[code])) )
		status = $LOG(STS$K_ERROR, "Send answer failure -> %d", WSAGetLastError());
	else {$TRACE(__TFAC__ "Answer\n%.*s", sizeof(http_ans[code]), http_ans[code]);}
	$TRACE(__TFAC__ "chan = %d closed", client_sock);
	closesocket(client_sock);
	return status;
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
	if ( (downloader.hPipe = CreateNamedPipe(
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
	sprintf(args, "STM-Downloader.exe -host=%.*s -dir=%.*s -pipe_name=%.*s -keep=%I64d -time_update=%d",
			  $ASC(&runp.host), $ASC(&runp.dir), $ASC(&runp.pipe_name), runp.keep, runp.time_update);
	$TRACE(__TFAC__ "Command Line for STM-Downloader: %s", args);	

	/*
	 * Start child process STM-Downloader
	 */
	if ( !CreateProcess(
		(LPTSTR)dwnld_path,
		//(LPTSTR)TEXT("..\\..\\STM-Downloader\\x64\\Release\\STM-Downloader.exe"),	// application name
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

	downloader.pid = pi.dwProcessId;
	downloader.hProc = pi.hProcess;
	hchld_proc[0] = pi.hProcess;

	if ( !AssignProcessToJobObject(hJob, pi.hProcess))
	{
		CloseHandle(downloader.hPipe);
		return $LOG(STS$K_FATAL, "AssignProcessToJobObject() -> %d", GetLastError());
	}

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
DWORD dTimeout = 5000, status = 0, DloaderKillTime = 0;
int i;
CID_INFO cid_info;

	$LOG(STS$K_SUCCESS, "Child processes monitor was started");

	while ( !exit_flag )
	{
		/* 
		 * Wait for any child process is stopped
		 */
		if ( (status = WaitForMultipleObjects(hchl_count, hchld_proc, FALSE, dTimeout)) == WAIT_FAILED ) 		
		{
			exit_flag = $LOG(STS$K_FATAL, "WaitForMultipleObject() failure : %d", GetLastError());
			continue;
		}
		else if ( status == WAIT_TIMEOUT )
		{
			/*
			 * Kill Downloader for prevent memory leak
			 */
			if ( DloaderKillTime >= 14400 )
			{
				$LOG(STS$K_INFO, "Kill Downloader on timeout");
				TerminateProcess(hchld_proc[0], STS$K_SUCCESS);
				DloaderKillTime = 0;
			}
			else
				DloaderKillTime += 5;

			continue;	
		}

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
			EnterCriticalSection(&crsec_dloader);
			downloader.pid = 0;
			CloseHandle(downloader.hPipe);
			for (i = 1; i <= 13; i++)
			{
				if ( start_downloader_process() == STS$K_SUCCESS )
					break;

				$LOG(STS$K_ERROR, "Failed to restart STM-Downloader, retry in 1 seconds (%d/13)", i);
				Sleep(1000);
			}			
			LeaveCriticalSection(&crsec_dloader);

			if ( i > 13 )
			{
				exit_flag = $LOG(STS$K_ERROR, "Failed to restart STM-Downloader %d times, aborting...", i-1);
				continue;
			}

			/*
			 * Send all content_ids via Named Pipe
			 */
			EnterCriticalSection(&crsec_agents);
			for (std::list<PROC_INFO>::iterator it = agents.begin(); it != agents.end(); ++it)
			{
				memset(&cid_info, 0, sizeof(cid_info));

				if ( WSADuplicateSocket(it->qi_chan, downloader.pid, &cid_info.wsa_proto_info) == SOCKET_ERROR )
				{
					$LOG(STS$K_ERROR, "WSADuplicateSocket failure : %d", WSAGetLastError());
					closesocket(it->qi_chan);							
					continue;
				}

				cid_info.cid = it->cid;
				cid_info.chan = it->qi_chan;
				if ( $ASCLEN(&it->qi_ip) )
					memcpy(&cid_info.qi_ip, &it->qi_ip, sizeof(cid_info.qi_ip));

				EnterCriticalSection(&crsec_dloader);
				WriteFile(downloader.hPipe, &cid_info, sizeof(cid_info), &status, NULL);
				LeaveCriticalSection(&crsec_dloader);

				if ( status != sizeof(CID_INFO) )
				{
					CloseHandle(downloader.hPipe);				
					exit_flag = $LOG(STS$K_FATAL, "Error while writing to Named pipe  '%.*s' : %d", $ASC(&runp.pipe_name), GetLastError());
					break;
				}
				$LOG(STS$K_INFO, "Sent 'start downloading' CID %d", it->cid);

			}			
			LeaveCriticalSection(&crsec_agents);
		}
		else /* One of STM-Agents/STM-Movies stopped */
		{
			/*
			 * Find process with specific Handle in list and delete
			 */
			EnterCriticalSection(&crsec_agents);
			for (std::list<PROC_INFO>::iterator it = agents.begin(); it != agents.end(); ++it)
			{
				if ( it->hProc == hchld_proc[i] )
				{
					$LOG(STS$K_INFO, "STM-Agent/STM-Movie has stopped with PID = %d", it->pid);		

					/*
					 * Delete process info about agent from list
					 */
					cid_info.cid = it->cid;
					cid_info.chan = it->qi_chan;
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
						if ( status = (itc->cid == cid_info.cid) )
							break;
					}

					/*
					 * Before sending content_id to Downloader check if it was not broken or Agents with the same id exist
					 */
					if ( status )
						break;

					/*
					 * Send content id to Downloader for stop downloading
					 */
					closesocket(cid_info.chan);
					cid_info.chan = 0;

					EnterCriticalSection(&crsec_dloader);
					WriteFile(downloader.hPipe, &cid_info, sizeof(CID_INFO), &status, NULL);
					LeaveCriticalSection(&crsec_dloader);

					if ( status != sizeof(CID_INFO) )
					{
						CloseHandle(downloader.hPipe);				
						exit_flag = $LOG(STS$K_FATAL, "Error while writing to Named pipe  '%.*s' : %d", $ASC(&runp.pipe_name), GetLastError());
						break;
					}

					$LOG(STS$K_INFO, "Sent 'stop downloading' CID %d", cid_info.cid);
					break;
				}
			}
			LeaveCriticalSection(&crsec_agents);
	  	}		
	}	
		
	return $LOG(STS$K_INFO, "Child processes monitor was stopped");
}


/*
 *++
 *
 *  DESCRIPTION:
 *      Check if STM-Agent process with specific content_id is stared and add new content_id to queue (using Named Pipe)
 *      otherwise launch child process STM-Agent with specific content_id (channel id)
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
int start_streamer_process(PROC_INFO agent, int client_sock, struct sockaddr_in remote, int agent_type, int start_pos)
{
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
	 * Prepare params for STM-Agent/STM-Movie
	 */
	if ( agent_type == STM_Agent ) 
	{
		//sprintf(agent_path, "%s\\STM-Agent.exe", "..\\..\\STM-Agent\\x64\\Debug");
		sprintf(agent_path, "%s" __PATH_SEPARATOR_S "STM-Agent.exe", path);
		sprintf(args, "STM-Agent.exe -chan=%d -cid=%d -dir=%.*s -delay=%d", client_sock, agent.cid, $ASC(&runp.dir), runp.delay);
	}
	else /* agent_type == STM_Movie */
	{
		sprintf(agent_path, "%s\\STM-Movie.exe", "..\\..\\STM-Movie\\x64\\Debug");
		//sprintf(agent_path, "%s" __PATH_SEPARATOR_S "STM-Movie.exe", path);
		sprintf(args, "STM-Movie.exe -chan=%d -cid=%d -pos=%d -dir=%.*s", client_sock, agent.cid, start_pos, $ASC(&runp.dir));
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
	agent.hProc = pi.hProcess;	
	hchld_proc[hchl_count++] = pi.hProcess;
	agents.push_back(agent);
	//$TRACE(__TFAC__ "chan = %d closed", client_sock);
	//closesocket(client_sock);

	if ( !AssignProcessToJobObject(hJob, pi.hProcess))
		return $LOG(STS$K_FATAL, "AssignProcessToJobObject() -> %d", GetLastError());

	return $LOG(STS$K_SUCCESS, "%s was started with PID = %d, sd = %d, remote address %s:%d", 
					((agent_type == STM_Agent) ? "STM-Agent" : "STM-Movie"), 
					agent.pid, client_sock, inet_ntoa(remote.sin_addr), ntohs(remote.sin_port));
}


/*
 *++
 *
 *  DESCRIPTION:
 *	Perform connection and authentications to QI
 *
 *  INPUT:
 *	pchan[out]	-	pointer where will be store QI session channel
 *
 *  OUTPUT:
 *	Save session channel
 *
 *  RETURN VALUE:
 *	Status code (See StarLet.h -> Logging facility (STS$K codes)
 *
 *--
 */
int qi_auth (int *pchan)
{
int  status = 0, i, chan = 0;
struct sockaddr_in  lsock;
STMQR_PDU pdu;
char  nonce[128], welcome[1024], *tmp;
unsigned short  tilen = 0, lenwel = 0, nonlen = 0;
ILE3  in_items [] = {	{STMQR$ATTR_WELCOME, sizeof(welcome), welcome, &lenwel},
			{STMQR$ATTR_NONCE, sizeof(nonce), nonce, &nonlen},  $ILENULL};

	/*
	 * Connect to remote server
    	 */
	for (tmp = strtok($ASCPTR(&req.qi_ip), ","); tmp != NULL ;  tmp = strtok(NULL, ","))
	{
		if ( (status = _stmqr$connect(&chan, &lsock, tmp, STMQR$K_PORT, STMQR$K_PORT)) == STS$K_SUCCESS )
			break;
	}

	if ( status != STS$K_SUCCESS ) 
	{
		for (tmp = strtok($ASCPTR(&runp.host), ","); tmp != NULL ;  tmp = strtok(NULL, ","))
		{
			if ( (status = _stmqr$connect(&chan, &lsock, tmp, STMQR$K_PORT, STMQR$K_PORT)) == STS$K_SUCCESS )
				break;
		}
	}

	if ( status != STS$K_SUCCESS ) 
		return status;


	/*
	* I. Authentication phase
	*
	* After of connection we expect a set of attributes from server as an initiation of the authentication phase
	* We expect:
	*  Welcome message - its a just welcome message , no more
	*  NoNonce - it's has been randomly generated sequence of octets
	*/
	if ( (status = _stmqr$read_pdu(chan, &pdu, sizeof(pdu))) != STS$K_SUCCESS )
		return $LOG(STS$K_FATAL," Error reading 'welcome', status = %d, errno = %d", status, errno);

	status = _stmqr$pdu2ile(&pdu, in_items);

	$TRACE("Welcome[0:%u] = '%.*s'", lenwel, lenwel, welcome);
	$TRACE("NoOnce %u octets", nonlen);
#ifdef __TRACE__
	$DUMPHEX(nonce, nonlen);
#endif
	
	{ /* I.1 Generate a SHA1 digest = f(user, nonce, password) */
	HKEY stms_key;
	DWORD type, len;
	int uid;
	unsigned  _uid;
	char  buf[128],
	digest[SHA_DIGEST_LENGTH], snonce[SHA_DIGEST_LENGTH*2];
	
	/*
	 * Open Registry key for getting UID and password 
	 */
	if ( ERROR_SUCCESS != (status = RegOpenKeyEx(HKEY_LOCAL_MACHINE, REG_KEY, 0, KEY_READ, &stms_key)) )
	{
		$LOG(STS$K_ERROR, "Registry key 'HKLM\\" REG_KEY "' -> %d", GetLastError());
		*pchan = 0;
		return status;
	}

	/*
	 * Get UID
	 */
	len = sizeof(uid); 
	if ( (status = RegQueryValueEx(stms_key, REG_UID, NULL, &type, (LPBYTE)&uid, &len)) != ERROR_SUCCESS || type != REG_DWORD ) 
	{ 	
		$LOG(STS$K_ERROR, "Registry key 'HKLM\\" REG_KEY "\\" REG_UID "' -> %d", GetLastError());
		*pchan = 0;
		RegCloseKey(stms_key);	
		return status;
	} 

	/*
	 * Get password SHA1 digest
	 */
	_uid = htonl(uid);
	len = sizeof(buf);
	if ( (status = RegQueryValueEx(stms_key, REG_PWD, NULL, &type, (LPBYTE)buf, &len)) != ERROR_SUCCESS || type != REG_SZ ) 
	{ 		
		$LOG(STS$K_ERROR, "Registry key 'HKLM\\" REG_KEY "\\" REG_PWD "' -> %d", GetLastError());
		*pchan = 0;
		RegCloseKey(stms_key);	
		return status;
	}
	
	SHA_CTX  sha;
	ILE2  out [] = {
	{STMQR$ATTR_UID, sizeof(_uid), (char*)&_uid},
	{STMQR$ATTR_DIGEST, sizeof(digest), digest}, $ILENULL };

	  /* UID + pwd */
/*	SHA1_Init(&sha);
	SHA1_Update(&sha, user, sprintf(user, "%d%.*s", uid, sizeof(pass) - 1, pass) );
	SHA1_Final((unsigned char*)&digest[0], &sha);

	//$BIN2HEX(digest, buf, SHA_DIGEST_LENGTH);
	__starlet$bin2hex(digest, buf, SHA_DIGEST_LENGTH);

*/	/* SHA1 (SHA1(UID + pwd) + NoOnce)  */
	SHA1_Init(&sha);
	SHA1_Update(&sha, buf, SHA_DIGEST_LENGTH * 2);

	//$BIN2HEX(nonce, snonce, nonlen);
	__starlet$bin2hex(nonce, snonce, nonlen);

	SHA1_Update(&sha, snonce, nonlen * 2);
	SHA1_Final((unsigned char*)digest, &sha);

	/*
	 * From PDU and send to network ...
	 */
	status = _stmqr$ile2pdu(&pdu, out, sizeof(pdu));
	pdu.code = STMQR$REQ_AUTH;
	if ( (status = _stmqr$send_pdu(chan, &pdu)) != STS$K_SUCCESS )
		return $LOG(STS$K_FATAL," Error sending request, status = %d, errno = %d", status, errno);

	/*
	 * Wait and read an answer, check Authentication condition status
	 */
	if ( !(1 & (status = _stmqr$read_pdu(chan, &pdu, sizeof(pdu)))) )
		return $LOG(STS$K_FATAL," Error reading answer, status = %d, errno = %d", status, errno);

	$TRACE(" <-Answer: code = %08x", pdu.code);
	}

	*pchan = chan;
	return status;
}


/*
 *++
 *
 *  DESCRIPTION:
 *
 *  INPUT:
 *
 *  OUTPUT:
 *
 *  RETURN VALUE:
 *	Status code (See StarLet.h -> Logging facility (STS$K codes)
 *
 *--
 */
int qi_req (int chan, int cid, unsigned req_type, ASC vtid, ASC udata)
{
int status = 0;
STMQR_PDU pdu;
unsigned _cid = htonl(cid);
ILE2  out [] ={ {STMQR$ATTR_CID, sizeof(_cid), (char*)&_cid},
		{STMQR$ATTR_VTID, $ASCLEN(&vtid), $ASCPTR(&vtid)},
		{STMQR$ATTR_UDATA, $ASCLEN(&udata), $ASCPTR(&udata)},
		$ILENULL};

	/*
	 * StartCID / LinkUID
	 * So, at this point we expect that authentication is OK,
	 * in any other case communication problem is will be take place
	 */	
	status = _stmqr$ile2pdu(&pdu, out, sizeof(pdu));
	pdu.code = req_type;
	if ( (status = _stmqr$send_pdu(chan, &pdu)) != STS$K_SUCCESS )
		return $LOG(STS$K_FATAL," Error sending request, status = %d, errno = %d", status, errno);
	
	if ( !(1 & (status = _stmqr$read_pdu(chan, &pdu, sizeof(pdu)))) )
		return $LOG(STS$K_FATAL," Error reading answer, status = %d, errno = %d", status, errno);

	status = pdu.code;

	$LOG(STS$K_INFO, " <-Answer: code = %08x", status);
	
	return status;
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
struct sockaddr_in remote;					/* Client socket address structure      */
int	len, sock, client_sock = 0, i, status = 0, chan, uid;
char	buf[1024], params[255] = {0}, *tmp, type[24], 
	user_agent[255], pwd[SHA_DIGEST_LENGTH+2];
CID_INFO cid_info = {0};
HANDLE	monitor_tid;						/* Monitor of child processes		*/
JOBOBJECT_EXTENDED_LIMIT_INFORMATION jeli = {0};		/* Extend info about Job		*/
PROC_INFO agent;
HKEY runp_key;
	
	/*
	 * Process command line arguments
	 */
	__starlet$getparams(argc, argv, optstbl);

	/*
	 * Get params from registry
	 */
	if ( ERROR_SUCCESS != (status = RegOpenKeyEx(HKEY_LOCAL_MACHINE, REG_KEY, 0, KEY_READ, &runp_key)) )
		$LOG(STS$K_ERROR, "Registry key 'HKLM\\" REG_KEY "' not found");
	else
	{
		/*
		 * Get update period for Downloader GET TI request
		 */
		len = sizeof(runp.time_update); 
		if ( RegQueryValueEx(runp_key, REG_TU, NULL, (LPDWORD)&status, (LPBYTE)&type[0], (LPDWORD)&len) != ERROR_SUCCESS || status != REG_DWORD ) 
			$LOG(STS$K_ERROR, "Registry key 'HKLM\\" REG_KEY "\\" REG_TU "' -> %d", GetLastError());
		else runp.time_update = (unsigned int)type[0];
		RegCloseKey(runp_key);	
	}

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
	memset(&downloader, 0, sizeof(downloader));	
	InitializeCriticalSection(&crsec_dloader);	
	InitializeCriticalSection(&crsec_agents);	
	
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
	if ( !CreateDirectory($ASCPTR(&runp.dir), NULL) )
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
	for ( len = sizeof(remote) ; !exit_flag; )
	{
		memset(buf, 0, sizeof(buf));
		memset(user_agent, 0, sizeof(user_agent));		
		memset(&req, 0, sizeof(req));
		memset(params, 0, sizeof(params));

		/*
		 * Wait and accept incoming connections requests
		 */
		if ( ( client_sock = accept(sock, (sockaddr*)&remote, &len) ) ==  INVALID_SOCKET )
			return $LOG(STS$K_FATAL, "Accepting connection failure : %d", WSAGetLastError());

		$LOG(STS$K_INFO, "Accepted new connection on port %d from %s:%d, chan = %d", runp.port, inet_ntoa(remote.sin_addr), ntohs(remote.sin_port), client_sock);

		/*
		 * Reading byte-by-byte HTTP's header up to termination sequence: <CR><LF><CR><LF>
		 */
		for (i = 0; i < sizeof(buf); )
		{
			if ( !(status = recv(client_sock, &buf[i], 1, 0)) )
			{
				$TRACE(__TFAC__ "Received %d bytes, status = %d, errcode = %d, chan = %d", i, status, WSAGetLastError(), client_sock);
				continue;	/* Skip sporadic receiving 0 bytes, it can be a result of the keep-alive  */
			}
			else if ( status != 1 )
			{				
				status = $LOG(STS$K_ERROR, "Receiving header from client %s:%d failure : %d, status = %d, chan = %d",
					    inet_ntoa(remote.sin_addr), ntohs(remote.sin_port), WSAGetLastError(), status, client_sock);
				$TRACE(__TFAC__ "chan = %d closed", client_sock);
				closesocket(client_sock);
				break;
			}

			if ( ( i >= 4 ) && ( buf[i-3] == '\r' ) && ( buf[i-2] == '\n' )
					&& ( buf[i-1] == '\r' ) && ( buf[i] == '\n' ) )
			{
				buf[i] = '\0';
				break;
			}

			/* Adjust a current position to the first free byte in the buffer */
			i++;
		}	

		/*
		 * Any error while reading header - it is not fatal, skip request
		 */
		if ( status == STS$K_ERROR )
			continue;

		$TRACE(__TFAC__ "Received from client buf[0:%u]\n%.*s, chan = %d", i, i, buf, client_sock);

		/*
		 * PARSING HTTP HEADER OF 'GET' REQUEST
		 * Possible variants
		 *	1. Verify request  - check availability of system:
		 *		GET /verify HTTP/1.1 ...
		 *
		 *	2. Crossdomain.xml request - FlashPlayer request:
		 *		GET /crossdomain.xml HTTP/1.1 ...
		 *
		 *	3. LOGIN request - add uid and password to registry:
		 *		GET /login?<uid>&<pwd>
		 *	
		 *		- uid - UID
		 *		- pwd - password 
		 *
		 *	4. GET CID requests - GET /<cid>?<req_type>&<cid_type>&qi=<ip1,ip2,ip3,...,ipn>&<future_params>
		 *
		 *		- cid - target content_id number
		 *		- req_type:
		 *			- start - get playlist with ads
		 *			- play - play target content_id
		 *			- link - link user NoxBit UID with user Broadcaster UID
		 *
		 *		- cid_type:
		 *			- stream - translation(stream)
		 *			- movie - archive/movie/audio
		 *
		 *		- qi - list of QI ip addresses (unnecessary now)
		 *
		 *		- udata 
		 *		
		 *		- future params - future possible parameters (not used now)
		 *	
		 */		

		/*
		 * Verify request
		 */
		if ( strstr(buf, VERIFY) )
		{
			$TRACE(__TFAC__ "Client check available of NoxBit PeerAgent");
			send_ans(client_sock, HTTP_200);
			continue;
		}

		/*
		 * Crossdomain.xml request
		 */
		if ( strstr(buf, crossdomain_xml) )
		{
			$TRACE(__TFAC__ "Client requested crossdomain.xml");
			send_ans(client_sock, CROSSDOMAIN);
			continue;
		}

		/*
		 * LOGIN request
		 */
		if ( (status = sscanf(buf, "GET /login?uid=%d[^&]&pwd=\"%20[^\"]", uid, pwd)) == 2  )
		{
			$TRACE(__TFAC__ "LOGIN request uid=%d, pwd=\"%s\"", uid, pwd);
			send_ans(client_sock, HTTP_200);
			continue;			
		}
		/*
		 * GET CID request
		 */
		else if ( (status = sscanf(buf, "GET /%d?%8[^&]&%8[^&^\n ]&%255[^\n ]", &req.cid, $ASCPTR(&req.req_type), $ASCPTR(&req.cid_type), params)) < 3 )
		{
			$TRACE(__TFAC__ "Bad request URL %.*s", i, buf);
			send_ans(client_sock, HTTP_400);
			continue;
		}

		$LOG(STS$K_INFO, "Requested CID = %d, req = %s, type = %s", req.cid, $ASCPTR(&req.req_type), $ASCPTR(&req.cid_type));

		/*  Start parsing params */

		/*
		 * Get VT User-Agent and form VTID - <ip:port,"User-Agent">
		 */
		if ( (tmp = strstr(buf, "User-Agent:")) && sscanf(tmp, "User-Agent: %s[^\n]",  user_agent) )
			$ASCLEN(&req.vtid) = sprintf($ASCPTR(&req.vtid), "%s:%d,\"%s\"", inet_ntoa(remote.sin_addr), ntohs(remote.sin_port), user_agent);

		/*
		 * Check QI param
		 */
		if ( tmp = strstr(params, QI_HOST) )
		{
			if ( !sscanf(tmp, QI_HOST"=\"%255[^\"]", $ASCPTR(&req.qi_ip)) )
				$LOG(STS$K_INFO, "Invalid syntax of \""QI_HOST"\" parameter");
			else
			{
				$ASCLEN(&req.qi_ip) = strlen($ASCPTR(&req.qi_ip));
				$LOG(STS$K_INFO, QI_HOST"=%.*s", $ASC(&req.qi_ip));
			}
		}

		/*
		 * Check UDATA param
		 */
		if ( tmp = strstr(params, UDATA) )
		{
			if ( !sscanf(tmp, UDATA"=\"%255[^\"]", $ASCPTR(&req.udata)) )
					$LOG(STS$K_INFO, "Invalid syntax of \""UDATA"\" parameter");
			else
			{
				$ASCLEN(&req.udata) = strlen($ASCPTR(&req.udata));
				$LOG(STS$K_INFO, UDATA"=%.*s", $ASC(&req.udata));
			}
		}

		/* Here we can parse other params, that will be added in the future */

		/*
		 * LINK ID request
		 */
		if ( !strcmp($ASCPTR(&req.req_type), REQ_TYPE_LINK) )
		{
			if ( qi_auth(&chan) != STS$K_SUCCESS )
			{
				$LOG(STS$K_ERROR, "Authentication to QI failed");
				send_ans(client_sock, HTTP_401);				
				continue;
			}
					
			if ( qi_req(chan, req.cid, STMQR$REQ_LINKUID, req.vtid, req.udata) != STS$K_SUCCESS )
			{
				$LOG(STS$K_INFO, "Error Link UID %d", req.cid);
				send_ans(client_sock, HTTP_500);
				closesocket(chan);
				continue;
			}

			$LOG(STS$K_SUCCESS, "Link UID %d SUCCESS", req.cid);
			send_ans(client_sock, HTTP_200);
			continue;
		}
		
		/*
		 * PLAY CID request
		 */
		if ( strcmp($ASCPTR(&req.req_type), REQ_TYPE_PLAY) )
		{
			$TRACE(__TFAC__ "Bad request URL %.*s", i, buf);
			send_ans(client_sock, HTTP_400);
			continue;
		}

		/*
		 * Check type of content_id (stream or movie)
		 */
		if ( strcmp($ASCPTR(&req.cid_type), STM_TYPE_STR) && strcmp($ASCPTR(&req.cid_type), STM_TYPE_MOV) )
		{
			$TRACE(__TFAC__ "Bad request URL %.*s", i, buf);
			send_ans(client_sock, HTTP_400);
			continue;
		}		

		/*
		 * Get start position Range: bytes=<start_position>-
		 * If field Range is not found - it is not error, its maybe Flash Player
		 */
		if ( (tmp = strstr(buf, "Range: bytes=")) && !sscanf(tmp, "Range: bytes=%d[^-]",  &req.start_pos) )
		{
			send_ans(client_sock, HTTP_500);			
			continue;
		}
				
		/*
		 * Connect to QI and request allow to start CID
		 */
		if ( qi_auth(&chan) != STS$K_SUCCESS )
		{
			$LOG(STS$K_ERROR, "Authentication to QI failed");
			send_ans(client_sock, HTTP_401);
			continue;
		}

		/*
		 * Form VT_ID - <ip:port,"User-agent">
		 */					
		if ( qi_req(chan, req.cid, STMQR$REQ_STARTCID, req.vtid, req.udata) != STS$K_SUCCESS )
		{
			$LOG(STS$K_INFO, "Error Start CID %d", req.cid);
			closesocket(chan);
			send_ans(client_sock, HTTP_403);
			continue;
		}

		if ( WSADuplicateSocket(chan, downloader.pid, &cid_info.wsa_proto_info) == SOCKET_ERROR )
		{
			$LOG(STS$K_ERROR, "WSADuplicateSocket failure : %d", WSAGetLastError());
			closesocket(chan);
			send_ans(client_sock, HTTP_500);			
			continue;
		}					

		agent.qi_chan = chan;		
		agent.cid = req.cid;
		cid_info.cid = req.cid;	
		cid_info.chan = chan;
		if ( $ASCLEN(&req.qi_ip) )		
		{
			memcpy(&agent.qi_ip, &req.qi_ip, sizeof(req.qi_ip));
			memcpy(&cid_info.qi_ip, &req.qi_ip, sizeof(req.qi_ip));
		}

		/*
		 * Start streaming process and add content_id to Downloader if it has not been downloading yet
		 */
		EnterCriticalSection(&crsec_agents);
		if ( start_streamer_process(agent, client_sock, remote, STM_Agent, req.start_pos) != STS$K_SUCCESS )
			exit_flag = $LOG(STS$K_FATAL, "Start Agent process failure");
		else WriteFile(downloader.hPipe, &cid_info, sizeof(cid_info), (LPDWORD)&status, NULL);

		if ( !exit_flag && (status != sizeof(cid_info)) )
			exit_flag = $LOG(STS$K_FATAL, "Error while writing to Named pipe  '%d' : %d", req.cid, GetLastError());
		else $LOG(STS$K_INFO, "Sent 'start downloading' CID %d'", req.cid);
		LeaveCriticalSection(&crsec_agents);	
	}

	WaitForSingleObject(monitor_tid, 1000);
	CloseHandle(downloader.hPipe);
	CloseHandle(hJob);		
	closesocket(sock);
	DeleteCriticalSection(&crsec_dloader);
	DeleteCriticalSection(&crsec_agents);
	return exit_flag;
}

