#define	__MODULE__	"STM-HYPER"

/*
 * ++
 *
 * ENVIRONMENT: MS Windows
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
 *	 2-AUG-2016	RRL	Some code reorganizing; fixed incorrect length of data sending in the http_ans().
 *	 9-SEP-2016	RRL	Correct 'struct _cid' definition and 'cid_sz';
 *				redesign a logic to stop downloading CID;
 *	13-SEP-2016	RRL	Fixed bugs with referencing to the invalid iterators after .erase ('iterators') operation.
 *	07-OCT-2016	ARL	Fixed some diagnostic, added descripton to all functions, fixed return of status code in update_acc_info()\
 *	02-NOV-2016	RRL	Fixed incorrect scanf() of QI addr and port in qi_auth function;
 *	 7-NOV-2016	RRL	Icreased the listen()'s 'backlog' value from 1 to 135 to resolve a problem with the dropping
 *				TCP-connections request from browsers by AJAX;
 *				added a global mutex to to help checking the process state from the STM-Tray utility
 *				and prevent start of second instance.
 *	 8-NOV-2016	RRL	Correct diagnostic message.
 *	22-NOV-2016	RRL	Added shutdown() (before closesocket()) into the send_ans() to prevent destroy has been sent data.
 *				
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
#define		__FAC__	"HPVIS"			/* Faclitity prefix for the $LOG stuff	*/
#define		__TFAC__ __FAC__ ": "		/* Special prefix for $TRACE		*/
#include	"StarLet.h"			/* Trace and logging utils		*/
#include	"STM-QInfo.h"			/* Query TI module			*/

#define		MAXCONNQLEN	135

/*
 * Which registry key in HKLM should we get config info from?
 */
#define REG_KEY		"SOFTWARE\\NoxBit"
#define REG_GUID	"GUID"
#define REG_VER		"Version"
#define REG_UID		"UserName"
#define REG_PWD		"Password"
#define REG_TU		"TimeUpdate"
#define REG_CP		"CachePath"

struct _REQ_
{
	int	req_type,
		cid,
		start_pos,
		uid;
	ASC	qi_ip, 
		udata,
		vtid,		
		pwd;
	// Add here future params;
} req;

/*
 * Names of HTTP request params
 */
#define VERIFY		0			/* Check available of PeerAgent				*/
#define CROSSDOMAIN	1			/* Flash Player request crossdomain before start	*/
#define LOGIN		2			/* Update user account data				*/
#define LINK		3			/* Link user NoxBit UID with user Broadcaster UID	*/
#define STREAM		4			/* Request content as TV stream		 		*/
#define MOVIE		5			/* Request content as movie or TV archive		*/
#define PLAYLIST	6			/* Request playlist					*/
#define BAD		7			/* Bad or unknown request				*/
#define REQS_COUNT	8
const ASC reqs[REQS_COUNT] =
{	
	$ASCINI("verify"),
	$ASCINI("crossdomain.xml"),
	$ASCINI("login"),
	$ASCINI("link"),
	$ASCINI("stream"),
	$ASCINI("movie"),
	$ASCINI("playlist"),
	$ASCINI("bad/unknown")
};

/*
 * URL params
 */
#define PARAMS_COUNT	5
OPTS params[PARAMS_COUNT] = 
{
	{$ASCINI("cid"),	&req.cid,	0,			OPTS$K_INT},
	{$ASCINI("qi"),		&req.qi_ip,	sizeof(req.qi_ip.sts),	OPTS$K_STR},	
	{$ASCINI("uid"),	&req.uid,	0,			OPTS$K_INT},
	{$ASCINI("pwd"),	&req.pwd,	sizeof(req.pwd.sts),	OPTS$K_STR},
	{$ASCINI("udata"),	&req.udata,	sizeof(req.udata.sts),	OPTS$K_STR}
};

/*
 * HTTP responses 
 */
#define HTTP_200        0
#define HTTP_400	1
#define HTTP_401	2
#define HTTP_401_AUTH	3
#define HTTP_403	4
#define HTTP_408	5
#define HTTP_500	6
#define HTTP_CRSDMN	7
const char http_ans [8][512] = {	
{"HTTP/1.1 200 OK\r\n"
"Version: HTTP/1.1\r\n"
"Access-Control-Allow-Origin: *\r\n"
"\r\n"},

{"HTTP/1.1 400 Bad Request\r\n"
"Access-Control-Allow-Origin: *\r\n"
"Version: HTTP/1.1\r\n"
"\r\n"},

{"HTTP/1.1 401 Unauthorized\r\n"
"Access-Control-Allow-Origin: *\r\n"
"Version: HTTP/1.1\r\n"
"\r\n"},

{"HTTP/1.1 401 Unauthorized\r\n"
"Version: HTTP/1.1\r\n"
"Access-Control-Allow-Origin: *\r\n"
"WWW-Authenticate: Digest realm=\"StarLet-TV/Peer-Agent/X.01/Build at " __DATE__ " " __TIME__ "\", nonce=\"8b84a3b789283a8bea8da7fa7d41f08b\"\r\n"
"\r\n"},

{"HTTP/1.1 403 Forbidden\r\n"
"Version: HTTP/1.1\r\n"
"Access-Control-Allow-Origin: *\r\n"
"\r\n"},

{"HTTP/1.1 408 Request Timeout\r\n"
"Version: HTTP/1.1\r\n"
"Access-Control-Allow-Origin: *\r\n"
"\r\n"},

{"HTTP/1.1 500 Internal PeerAgent Error\r\n"
"Version: HTTP/1.1\r\n"
"Access-Control-Allow-Origin: *\r\n"
"\r\n"},

{"HTTP/1.1 200 OK\r\n"
"Version: HTTP/1.1\r\n"
"Access-Control-Allow-Origin: *\r\n"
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

const size_t http_ans_sz = $ARRSZ(http_ans);
char m3u8_ans[1024]; 
int m3u8_len;

#define RSTCOUNT        13			/* Count of trying of restarting Downloader		*/
#define BUFSIZE		1024			/* Size of buffer in Named Pipe				*/
#define CHLD_COUNT	256			/* Maximum of child processes				*/

/*
 * Global configuration parameters
 */
const char	svc_name [] = "NoxBit STM-Hypervisor";

int		port = 6689;			/* Port for accept local connections			*/
						/* A host address for RPC communication			*/
ASC		host = {$ASCINI("50.7.141.10,185.74.220.78")},
		dir = {0},			/* A directory root to keep accumulated files		*/			
						/* A host address for RPC communication			*/
		pipe_name = {$ASCINI("\\\\.\\pipe\\dwnldr-pipe")};
time_t		keep = 240;			/* A time to keep torrent/*.dat files in seconds	*/
unsigned int	trace = 0,			/* Produce extensible diagnostic output			*/
		port_min = 6881,		/* Bottom border of rang listen ports for libTorrent	*/
		port_max = 6900,		/* Top border of rang listen ports for libTorrent	*/
		time_update = 7,		/* Interval for update torrent files on RPC		*/
		delay = 5;			/* Delay in seconds before start streaming		*/

OPTS optstbl [] =
{
		{$ASCINI("port"),	&port, 0,				OPTS$K_INT},
		{$ASCINI("host"),	&host, sizeof(host.sts),		OPTS$K_STR},
		{$ASCINI("dir"),	&dir, sizeof(dir.sts),			OPTS$K_STR},
		{$ASCINI("pipe_name"),	&pipe_name, sizeof(pipe_name.sts),	OPTS$K_STR},
		{$ASCINI("keep"),	&keep, 0,				OPTS$K_INT},
		{$ASCINI("trace"),	&trace, 0,				OPTS$K_OPT},
		{$ASCINI("port_min"),	&port_min, 0,				OPTS$K_INT},
		{$ASCINI("port_max"),	&port_max, 0,				OPTS$K_INT},
		{$ASCINI("time_update"),&time_update, 0,			OPTS$K_INT},
		{$ASCINI("delay"),	&delay, 0,				OPTS$K_INT},

		OPTS_NULL			/* Options list terminator				*/
};

/*
 * Array for send params to child processes
 */
char	args[MAX_PATH],
	path[MAX_PATH];

const char _usage [] =
{
	"STM-Hypervisor	<options list>\n"
	"  options:	-port		- local port for accept connections\n"
	"		-host		- address of host for update stream-files\n"
	"		-dir		- where were store temp files\n"
	"		-keep		- time to keep files before delete\n"
	"		-trace		- additional tracing\n"
	"		-time_update	- interval in seconds for update stream-files\n\n"
//	"		-pipe_name	- for internal use\n"
	"		-port_min	- bottom border of range ports for download-engine\n"
	"		-port_max	- top border of range ports for download-engine\n"
	"example:	-port=6689\n"
	"		-keep=60 -port=6689 -trace=1\n"
};

#pragma	pack(push)
#pragma	pack(1)

typedef struct _cid
{
	int	cid,				/* Content_id							*/
		chan,				/* QI socket descriptor						*/
		state;				/* 1 - CID is active						*/
	ASC	qi_ip;				/* List of QI ip addresses					*/	
	WSAPROTOCOL_INFO wsa_proto_info;	/* Protocol info structure for create shared socket		*/

	std::list<HANDLE> agents;		/* Contains handles of associated Agent processes		*/
} CID;

#pragma	pack(pop)

const int cid_sz = offsetof(CID, agents);	/* A length of the data to be send over pipe to Downloader	*/

std::list<CID> cids;				/* Contains list of content_ids and associated Agents processes	*/

/*
 * Contains information about STM-Downloader process		
 */
struct DWNLD
{
	DWORD	pid;				/* Pid of process						*/
	HANDLE	hProc,				/* Handle of process						*/
		hPipe;				/* Named Pipe Handle						*/	
} downloader;

CRITICAL_SECTION        crsec_dloader,		/* Synchronize monitor and main thread				*/
			proc_handles_lock;

HANDLE			proc_handles[CHLD_COUNT];/* Array for save handles of all child processes		*/
DWORD			proc_handles_cnt = 1;
HANDLE			hJob;

int exit_flag = 0;				/* Global working flag						*/

/*
 * Output usage syntactics
 */
int usage()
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
char on = 1;
WSADATA WsaData;

	/*
	 * Initialize WSA
	 */
	if ( WSAStartup(MAKEWORD(2, 2), &WsaData) != NO_ERROR )
		return $LOG(STS$K_FATAL, "WSAStartup(2.2) :  %d", GetLastError());

	$IFTRACE(trace, __TFAC__ "WSAStartup(2.2) : SUCCESS");

	/*
	 * Create an TCP socket and checking that creation is success,
	 *	otherwise return bad status and save error code
	 */
	if ( ( *sock = socket(AF_INET, SOCK_STREAM, 0) ) == -1 )
		return $LOG(STS$K_FATAL, "socket() :  %d", GetLastError());

	$IFTRACE(trace, __TFAC__ "TCP Socket %d was created", *sock);

	if ( setsockopt(*sock, SOL_SOCKET, SO_REUSEADDR, &on, sizeof(on)) == -1 )
		$LOG(STS$K_ERROR, "setsockopt(%d, SO_REUSEADDR) : %d", *sock, GetLastError());
	else $IFTRACE(trace, __TFAC__ "setsockopt(%d, SO_REUSEADDR) :  SUCCESS", *sock);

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

	$IFTRACE(trace, __TFAC__ "Socket %d was bound to port %d, start listening ...", *sock, port);

	/*
	 * Switching socket to listening mode
	 */
	if( listen(*sock, MAXCONNQLEN) == -1 )
		return $LOG(STS$K_FATAL, "listen(%d, %d) : %d", *sock, MAXCONNQLEN, GetLastError());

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
int status = STS$K_SUCCESS, len;

	if ( code > $ARRSZ(http_ans) )
		return	 $LOG(STS$K_ERROR, "code = %d is out of range (%d)", code, $ARRSZ(http_ans));

	len = strnlen(http_ans[code], sizeof(http_ans[0]) - 1);

	if ( send(client_sock, http_ans[code], len, 0) != len )
		status = $LOG(STS$K_ERROR, "Send (%d, %d octets) answer (code = %d) failure -> %d", client_sock, len, code, WSAGetLastError());
	else {$IFTRACE(trace, __TFAC__ "Sent answer[0:%d] = \n%.*s", len, len, http_ans[code]);}

	shutdown(client_sock, SD_BOTH);
	closesocket(client_sock);

	$IFTRACE(trace, __TFAC__ "connection closed, chan = %d", client_sock);
	return status;
}


/*
 *++
 *
 *  DESCRIPTION:
 *	Start STM-Downloader process and open Named Pipe for communication with it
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
int len;

	memset(&si, 0, sizeof(si));
	si.cb = sizeof(si);
	memset(&pi, 0, sizeof(pi));
	
	/*
	 * Create named pipe for sending content_id`s to STM-Downloader
	 */		
	if ( (downloader.hPipe = CreateNamedPipe(
		(LPCSTR)&pipe_name.sts[0], 		// pipe name 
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
		return $LOG(STS$K_FATAL, "Named pipe '%.*s' creation failed : %d", $ASC(&pipe_name), GetLastError());

	$IFTRACE(trace, __TFAC__ "Named pipe '%.*s' is created", $ASC(&pipe_name));

	/*
	 * Prepare command line arguments
	 */
	sprintf(dwnld_path, "%s" __PATH_SEPARATOR_S "STM-Downloader.exe", path);

	len = sprintf(args, "STM-Downloader.exe -dir=%.*s -pipe_name=%.*s -keep=%I64d -time_update=%d -port_min=%d, -port_max=%d", $ASC(&dir), $ASC(&pipe_name), keep, time_update, port_min, port_max);

	if ( trace )
		sprintf(&args[len], " -trace");
		//strcat(args, " -trace");

	$IFTRACE(trace, __TFAC__ "Command Line for STM-Downloader: %s", args);	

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
	proc_handles[0] = pi.hProcess;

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
		return $LOG(STS$K_FATAL, "ConnectNamedPipe('%.*s') : %d", $ASC(&pipe_name), GetLastError());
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
DWORD WINAPI child_monitor(void *arg)
{
DWORD dTimeout = 2000, status = 0, DloaderKillTime = 0;
int i, dwld_rest_count = 0;

	$LOG(STS$K_SUCCESS, "Child processes monitor was started");

	while ( !exit_flag )
	{
		/* 
		 * Wait for any child process is stopped
		 */
		if ( (status = WaitForMultipleObjects(proc_handles_cnt, proc_handles, FALSE, dTimeout)) == WAIT_FAILED ) 		
		{
			exit_flag = $LOG(STS$K_FATAL, "WaitForMultipleObject() failure : %d", GetLastError());
			continue;
		}
		else if ( status == WAIT_TIMEOUT )
		{
			/*
			 * Kill Downloader for prevent memory leak
			 */
			if ( DloaderKillTime >= 7200 )
			{
				$LOG(STS$K_INFO, "Kill Downloader on timeout (%d > 7200)", DloaderKillTime);
				TerminateProcess(proc_handles[0], STS$K_SUCCESS);
				DloaderKillTime = 0;
			}
			else	DloaderKillTime++;

			continue;	
		}

		/*
		 * Get index of signaled handle in process handles array
		 */
		EnterCriticalSection(&proc_handles_lock);
		for (i = 0; i < proc_handles_cnt; i++)
			if ( status == (WAIT_OBJECT_0 + i) )
				break;
		
		if ( !i )
		{
			$LOG(STS$K_ERROR, "Downloader was stopped, trying to restart...");

			/*
			 * Downloader was stopped, trying to restart
			 */
			EnterCriticalSection(&crsec_dloader);
			downloader.pid = 0;
			CloseHandle(downloader.hPipe);

			for (dwld_rest_count++; dwld_rest_count <= 13; dwld_rest_count++)
			{
				if ( start_downloader_process() == STS$K_SUCCESS )
				{
					dwld_rest_count = 0;
					break;
				}

				$LOG(STS$K_ERROR, "Failed to restart STM-Downloader, retry in 1 seconds (%d/13)", dwld_rest_count);
				Sleep(1000);
			}			
			LeaveCriticalSection(&crsec_dloader);

			if ( dwld_rest_count > 13 )
			{
				exit_flag = $LOG(STS$K_ERROR, "Failed to restart STM-Downloader %d times, aborting...", dwld_rest_count-1);
				continue;
			}

			/*
			 * Send all content_ids via Named Pipe
			 */
			for (std::list<CID>::iterator it = cids.begin(); it != cids.end(); ++it)
			{
				$LOG(STS$K_INFO, "Sent 'start downloading' CID %d (%d bytes)", it->cid, cid_sz);
				EnterCriticalSection(&crsec_dloader);
				WriteFile(downloader.hPipe, &(*it), cid_sz, &status, NULL);
				LeaveCriticalSection(&crsec_dloader);
				
				if ( status != cid_sz )
				{				
					exit_flag = $LOG(STS$K_FATAL, "Writing CID %d to Named pipe failure (%d bytes) : %d", it->cid, status, GetLastError());
					break;
				}				
			}			
		}
		else /* One of STM-Agents/STM-Movies stopped */
		{
			$LOG(STS$K_INFO, "STM-Agent/STM-Movie has stopped with PID = %d", GetProcessId(proc_handles[i]));
			/*
			 * Find process with specific Handle in list of cids and delete
			 */
			for (std::list<CID>::iterator itc = cids.begin(); itc != cids.end(); ++itc)
			{
				for (std::list<HANDLE>::iterator ita = itc->agents.begin(); ita != itc->agents.end(); ++ita)
				{
					if ( status = (proc_handles[i] == *ita) )
					{
						itc->agents.erase(ita);
						ita = itc->agents.begin();

						if ( i < (--proc_handles_cnt) )
						{	
							proc_handles[i] = proc_handles[proc_handles_cnt];						
							proc_handles[proc_handles_cnt] = NULL;
						}
						else proc_handles[i] = NULL;
						break;
					}
				}				

				/*
				 * If no more agents associated with cid, sent it to Downloader and stop
				 */
				if ( status && itc->agents.empty() )
				{
					$IFTRACE(trace, __TFAC__ "chan = %d closed", itc->chan);
					closesocket(itc->chan);
					itc->chan = itc->state = 0;

					$LOG(STS$K_INFO, "Sent 'stop downloading' CID %d (%d bytes)", itc->cid, cid_sz);
					EnterCriticalSection(&crsec_dloader);
					WriteFile(downloader.hPipe, &(*itc), cid_sz, &status, NULL);
					LeaveCriticalSection(&crsec_dloader);

					if ( status != cid_sz )
					{			
						exit_flag = $LOG(STS$K_FATAL, "Writing CID %d to Named pipe failure (%d bytes) : %d", itc->cid, status, GetLastError());
						break;
					}

					cids.erase(itc);
					itc = cids.begin();

					break;
				}
				/*
				 * It means that we delete stopped process handle from associated CID
				 * but exist another processes 
				 */
				else if ( status )
					break;				
			}		
	  	}
		LeaveCriticalSection(&proc_handles_lock);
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
 *      hProc[out]	 -	Here will be stored Handle of started Agent process
 *      client_sock[in]	-	socket descriptor of new connected client
 *	remote		-	contains IP and port of connected VT
 *	agent_type	-	STM-Agent for TV streams, STM-Movie - for archive/movie stream
 *	start_pos	-	start file reading position
 *
 *  OUTPUT:
 *	hProc[out]	 -	Here will be stored Handle of started Agent process
 *
 *  RETURN VALUE:
 *	Status code (See StarLet.h -> Logging facility (STS$K codes)
 *
 *--
 */
int start_streamer_process(HANDLE *hProc, int client_sock, int cid, struct sockaddr_in remote, int agent_type, int start_pos)
{
STARTUPINFO si;
PROCESS_INFORMATION pi;
char agent_path[MAX_PATH];
int len;

	memset(&si, 0, sizeof(si));
	si.cb = sizeof(si);
	memset(&pi, 0, sizeof(pi));
	
	/*
	 * Prepare params for STM-Agent/STM-Movie
	 */
	if ( agent_type == STREAM ) 
	{
		//sprintf(agent_path, "%s\\STM-Agent.exe", "..\\..\\STM-Agent\\x64\\Debug");
		sprintf(agent_path, "%s" __PATH_SEPARATOR_S "STM-Agent.exe", path);
		len = sprintf(args, "STM-Agent.exe -chan=%d -cid=%d -dir=%.*s -delay=%d", client_sock, cid, $ASC(&dir), delay);

		if ( trace )
			strcat(args, " -trace");
	}
	else /* agent_type == MOVIE */
	{
		//sprintf(agent_path, "%s\\STM-Movie.exe", "..\\..\\STM-Movie\\x64\\Debug");
		sprintf(agent_path, "%s" __PATH_SEPARATOR_S "STM-Movie.exe", path);
		len = sprintf(args, "STM-Movie.exe -chan=%d -cid=%d -pos=%d -dir=%.*s", client_sock, cid, start_pos, $ASC(&dir));

		if ( trace )
			strcat(args, " -trace");
	}
	
	$IFTRACE(trace, __TFAC__ "Command Line for %s: %s", ((agent_type == STREAM) ? "STM-Agent" : "STM-Movie"), args);

	/*
	 * Start child process
	 */
	if ( !CreateProcess((LPTSTR)agent_path, (LPTSTR)args, NULL, NULL, TRUE, NORMAL_PRIORITY_CLASS, NULL, NULL, &si, &pi) )
		return $LOG(STS$K_FATAL, "Starting %s process failure : %d", ((agent_type == STREAM) ? "STM-Agent" : "STM-Movie"), GetLastError());		

	$IFTRACE(trace, __TFAC__ "chan = %d closed", client_sock);

	if ( !AssignProcessToJobObject(hJob, pi.hProcess))
		return $LOG(STS$K_FATAL, "AssignProcessToJobObject() -> %d", GetLastError());

	*hProc = pi.hProcess;

	return $LOG(STS$K_SUCCESS, "%s was started with PID = %d, sd = %d, remote address %s:%d", ((agent_type == STREAM) ? "STM-Agent" : "STM-Movie"), 
									pi.dwProcessId, client_sock, inet_ntoa(remote.sin_addr), ntohs(remote.sin_port));
}


/*
 *++
 *
 *  DESCRIPTION:
 *      Update Account information in Registry
 *
 *  INPUT:
 *      uid[in]	- UID of user
 *	pwd[in] - SHA1(uid + password)
 *
 *  OUTPUT:
 *	NONE
 *
 *  RETURN VALUE:
 *	Status code (See StarLet.h -> Logging facility (STS$K codes)
 *
 *--
 */
int update_acc_info(int uid, char* pwd)
{
HKEY stms_key;
int	status = 0;
char	tmp[255];
DWORD key_len;

	//$IFTRACE(trace, __TFAC__ "LOGIN request uid=%d, pwd=\"%s\"", uid, pwd);

	/*
	 * Open Registry key for set UID and password 
	 */
	if ( ERROR_SUCCESS != (status = RegOpenKeyEx(HKEY_LOCAL_MACHINE, REG_KEY, 0, KEY_SET_VALUE, &stms_key)) )
		return	$LOG(STS$K_ERROR, "Registry key 'HKLM\\" REG_KEY "' -> %d", GetLastError());
	
	/*
	 * Set UID
	 */
	key_len = sizeof(uid); 
	if ( (status = RegSetValueEx(stms_key, REG_UID, 0, REG_DWORD, (LPBYTE)&uid, key_len)) != ERROR_SUCCESS )			
	{ 	
		RegCloseKey(stms_key);	
		return	$LOG(STS$K_ERROR, "Registry key 'HKLM\\" REG_KEY "\\" REG_UID "' -> %d", GetLastError());
	}

	/*
	 * Set PWD
	 */
	key_len = SHA_DIGEST_LENGTH*2+1; 
	if ( (status = RegSetValueEx(stms_key, REG_PWD, 0, REG_SZ, (LPBYTE)pwd, key_len)) != ERROR_SUCCESS )			
	{ 	
		RegCloseKey(stms_key);	
		return	$LOG(STS$K_ERROR, "Registry key 'HKLM\\" REG_KEY "\\" REG_UID "' -> %d", GetLastError());
	}

	RegCloseKey(stms_key);

	return STS$K_SUCCESS;	
}


/*
 *++
 *
 *  DESCRIPTION:
 *      Check if STM-Agent process with specific content_id is stared and add new content_id to queue (using Named Pipe)
 *      otherwise launch child process STM-Agent with specific content_id (channel id)
 *
 *  INPUT:
 *      hProc[out]	 -	Here will be stored Handle of started Agent process
 *      client_sock[in]	-	socket descriptor of new connected client
 *	remote		-	contains IP and port of connected VT
 *	agent_type	-	STM-Agent for TV streams, STM-Movie - for archive/movie stream
 *	start_pos	-	start file reading position
 *
 *  OUTPUT:
 *	hProc[out]	 -	Here will be stored Handle of started Agent process
 *
 *  RETURN VALUE:
 *	Status code (See StarLet.h -> Logging facility (STS$K codes)
 *
 *--
 */
int parse_request(int client_sock, char* buf, int len)
{
int i;
char tmp[255], *ptr, param[255];

	/*
	 * PARSING HTTP HEADER OF 'GET' REQUEST
	 * Possible variants
	 *	GET /verify HTTP/1.1 ...
	 *	GET /crossdomain.xml HTTP/1.1 ...
	 *	GET /login?<uid>&<pwd>
	 *	GET /<req>?<cid=value>[&qi=<ip1,ip2,ip3,...,ipn>&<udata=value>]
	 *	GET /playlist?<cid_type>&<cid=value>[&qi=<ip1,ip2,ip3,...,ipn>&<udata=value>]
	 *	
	 *		- req	- /link, /stream, /movie...
	 *		- cid	- target content_id number
	 *		- qi	- list of QI ip addresses (unnecessary now)
	 *		- udata -
	 */

	/*
	 * Get request type and check it
	 */
	if ( !sscanf(buf, "GET /%16[^? \n]", tmp) )
	{		
		send_ans(client_sock, HTTP_400);
		return STS$K_ERROR;
	}

	for (i = 0; i < REQS_COUNT; i++)	
		if ( !strncmp(tmp, $ASCPTR(&reqs[i]), $ASCLEN(&reqs[i])) )
			break;

	$LOG(STS$K_INFO, "Request = %.*s", $ASC(&reqs[req.req_type = i]));

	/*
	 * BAD Request
	 */
	if ( i >= REQS_COUNT )
	{
		send_ans(client_sock, HTTP_400);
		return STS$K_ERROR;
	}	

	/*
	 * Start parsing params
	 * We expect to see params in one of these forms:
	 *	...<param_name>=<param_value>...	 
	 *	...<param_name>="<param_value>"...	 
	 *	...<param_name>=%22<param_value>%22...	 
	 */
	sscanf(buf, "GET /%*16[^?]?%255[^\n ]", &tmp);
	for (i = 0; i < PARAMS_COUNT; i++)
	{
		if ( !(ptr = strstr(tmp, $ASCPTR(&params[i].name))) )
			continue;

		ptr += $ASCLEN(&params[i].name);

		if ( sscanf(ptr, "=%%22%255[^%%]%%22", param) ||
		     sscanf(ptr, "=\"%255[^\"]", param) ||		     
		     sscanf(ptr, "=%255[^& \n]", param)  )	
		{
			$IFTRACE(trace, "%.*s=%s", $ASC(&params[i].name), param);

			if ( params[i].type == OPTS$K_INT ) 
				*((int*)params[i].ptr) = atoi(param);				
			else /* OPTS$K_STR */
				$ASCLEN(params[i].ptr) = sprintf($ASCPTR(params[i].ptr), "%s", param);			
		}
	}

	/*
	 * Processing request
	 */
	switch ( req.req_type )
	{
		case VERIFY:
			send_ans(client_sock, HTTP_200);
			return STS$K_WARN;

		case CROSSDOMAIN:	
			send_ans(client_sock, HTTP_CRSDMN);
			return STS$K_WARN;

		case LOGIN:
			if ( !req.uid || ($ASCLEN(&req.pwd) != SHA_DIGEST_LENGTH*2) )
			{
				send_ans(client_sock, HTTP_400);							
				return STS$K_ERROR;
			}

			if ( update_acc_info(req.uid, $ASCPTR(&req.pwd)) == STS$K_SUCCESS ) 
			{
				$LOG(STS$K_SUCCESS, "Account info updated");
				send_ans(client_sock, HTTP_200);
				return STS$K_WARN;
			}
			else
			{
				$LOG(STS$K_FATAL, "Updating account info failure");
				send_ans(client_sock, HTTP_500);
				return STS$K_ERROR;
			}

		case LINK: case STREAM: case MOVIE:				

			if ( !req.cid )
			{
				send_ans(client_sock, HTTP_400);
				return STS$K_ERROR;
			}

			/*
			 * Add additional QI ip`s
			 */ 
			if ( $ASCLEN(&req.qi_ip) )
				$ASCPTR(&req.qi_ip)[$ASCLEN(&req.qi_ip)++] = ',';

			$ASCLEN(&req.qi_ip) += sprintf(&$ASCPTR(&req.qi_ip)[$ASCLEN(&req.qi_ip)], "%.*s", $ASC(&host));			
			//$LOG(STS$K_INFO, "qi=%.*s", $ASC(&req.qi_ip));
			
			$LOG(STS$K_INFO, "Requested CID = %d", req.cid);
			return STS$K_SUCCESS;

		case PLAYLIST:
			//Send_playlist(client_sock, tmp);
			send_ans(client_sock, HTTP_200);
			return STS$K_WARN;
	}	
}


/*
 *++
 *
 *  DESCRIPTION:
 *	Perform connection and authentications to QI
 *
 *  INPUT:
 *	pchan[out]	-	pointer where will be store QI session channel
 *	qi_ip[in]	-	list of QI-Info IP addresses
 *
 *  OUTPUT:
 *	pchan[out]	-	Save session channel
 *
 *  RETURN VALUE:
 *	Status code (See StarLet.h -> Logging facility (STS$K codes)
 *
 *--
 */
int qi_auth(int *pchan, ASC *qi_ip)
{
int  status = 0, i, chan = 0, port = 0;
struct sockaddr_in  lsock;
STMQR_PDU pdu;
char  nonce[128], welcome[1024], *qi, *ctx, qilist[256] = {0}, addr[128], sport[32] = {0};
unsigned short  tilen = 0, lenwel = 0, nonlen = 0;
ILE3  in_items [] = {	{STMQR$ATTR_WELCOME, sizeof(welcome), welcome, &lenwel},
			{STMQR$ATTR_NONCE, sizeof(nonce), nonce, &nonlen},  $ILENULL};

	$IFTRACE(trace, __TFAC__ "qi_ip[0:%u] = '%.*s'", $ASCLEN(qi_ip), $ASC(qi_ip) );
	strncpy(qilist, $ASCPTR(qi_ip), $ASCLEN(qi_ip));

	/*
	 * Connect to remote server
    	 */
	*pchan = 0;
	
	for ( status = STS$K_FATAL, ctx = NULL; ; status = STS$K_FATAL )
	{
		if ( !( qi = strtok_s(ctx ? NULL : qilist, ",", &ctx)) )
			return	STS$K_ERROR;

		$IFTRACE(trace, __TFAC__ "qi:%s", qi);

		if ( ! (status = sscanf(qi, "%127[^:\n]:%5[0-9^\n]", addr, sport)) )
			continue;
		if ( !addr[0] )
			continue;

		port = atoi(sport);
		port = port ? port : STMQR$K_PORT;

		$IFTRACE(trace, __TFAC__ "%s:%d, status = %d", addr, port, status);

		if ( (status = _stmqr$connect(&chan, &lsock, addr, port, port)) == STS$K_SUCCESS )
			break;
	}

	if ( status != STS$K_SUCCESS ) 
		return status;

	*pchan = chan;

	/*
	* I. Authentication phase
	*
	* After of connection we expect a set of attributes from server as an initiation of the authentication phase
	* We expect:
	*  Welcome message - its a just welcome message , no more
	*  NoNonce - it's has been randomly generated sequence of octets
	*/
	if ( (status = _stmqr$read_pdu(chan, &pdu, sizeof(pdu))) != STS$K_SUCCESS )
		return $LOG(STS$K_FATAL, "Error reading 'welcome', status = %d, errno = %d", status, errno);

	status = _stmqr$pdu2ile(&pdu, in_items);

#if trace
	$IFTRACE(trace, __TFAC__ "Welcome[0:%u] = '%.*s'", lenwel, lenwel, welcome);
	$IFTRACE(trace, __TFAC__ "NoOnce %u octets", nonlen);

	$DUMPHEX(nonce, nonlen);
#endif
	
	{ /* I.1 Generate a SHA1 digest = f(user, nonce, password) */
	HKEY stms_key;
	DWORD type, len;
	int uid;	
	char  buf[128],
	digest[SHA_DIGEST_LENGTH], snonce[SHA_DIGEST_LENGTH*2];
	
	/*
	 * Open Registry key for getting UID and password 
	 */
	if ( ERROR_SUCCESS != (status = RegOpenKeyEx(HKEY_LOCAL_MACHINE, REG_KEY, 0, KEY_READ, &stms_key)) )
		return	$LOG(STS$K_ERROR, "Registry key 'HKLM\\" REG_KEY "' not found, status = %d", status);

	/*
	 * Get UID
	 */
	len = sizeof(uid); 
	if ( (status = RegQueryValueEx(stms_key, REG_UID, NULL, &type, (LPBYTE)&uid, &len)) != ERROR_SUCCESS || type != REG_DWORD ) 
	{ 	
		RegCloseKey(stms_key);	
		return	$LOG(STS$K_ERROR, "Registry key 'HKLM\\" REG_KEY "\\" REG_UID "' not found, status = %d", status);
	} 

	/*
	 * Get password SHA1 digest
	 */	
	len = sizeof(buf);
	if ( (status = RegQueryValueEx(stms_key, REG_PWD, NULL, &type, (LPBYTE)buf, &len)) != ERROR_SUCCESS || type != REG_SZ ) 
	{ 		
		RegCloseKey(stms_key);	
		return	$LOG(STS$K_ERROR, "Registry key 'HKLM\\" REG_KEY "\\" REG_PWD "' not found, status = %d", status);
	}

	RegCloseKey(stms_key);	

	unsigned  _uid = htonl(uid);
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
	if ( !(1 & (status = _stmqr$send_pdu(chan, &pdu))) )
		return status;

	/*
	 * Wait and read an answer, check Authentication condition status
	 */
	if ( !(1 & (status = _stmqr$read_pdu(chan, &pdu, sizeof(pdu)))) )
		return status;

	$IFTRACE(trace, __TFAC__ "[#%d] <-Answer: code = %08x", chan, pdu.code);
	}

	return status;

}


/*
 *++
 *
 *  DESCRIPTION:
 *	Send specific request to QI info server
 *
 *  INPUT:
 *	chan[in]	-	QI socket descriptor 
 *	cid[in]		-	target cid
 *	req_type[in]	-	type of sending request (LINK/START etc)
 *	vtid[in]	-	video player ID
 *	udata[in]	-	specific parameter
 *
 *  OUTPUT:
 *	NONE
 *
 *  RETURN VALUE:
 *	Status code (See StarLet.h -> Logging facility (STS$K codes)
 *
 *--
 */
int qi_req(int chan, int cid, unsigned req_type, ASC vtid, ASC udata)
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
 *--
 */
int main(int argc, char* argv[])
{
struct sockaddr_in remote;					
int	len, sock, client_sock = 0, i, status = 0, chan, uid = 0;
char	buf[1024], *tmp, user_agent[255];
HANDLE	monitor_tid,						
	hProc,
	hMutex;
JOBOBJECT_EXTENDED_LIMIT_INFORMATION jeli = {0};		
HKEY runp_key;

#if	0
	{
	//char sts [] = "http://127.0.0.1:6689/login?uid=261204013&pwd=\"5d920235f87d259dcc8698ff1b7d03bbea61e19f\"",
	char sts [] = "GET /login?uid=261204013&pwd=5d920235f87d259dcc8698ff1b7d03bbea61e19f",
		suid[32], pwd[48];
	//status = sscanf(sts, "%[^?\n]?uid=%[^&\n]&pwd=\"%40[^\"\n]", buf, suid, pwd);
	status = sscanf(sts, "GET /login?uid=%[^&\n]&pwd=%40[^&\n ]", &suid, &pwd);

	i = strlen(pwd);

	status++;
	}

#endif
	
	/* We are alone ?	*/
	if ( !(hMutex = CreateMutex (NULL, TRUE, svc_name)) )
		$LOG(STS$K_FATAL, "CreateMutex (%s) -> %d", svc_name, GetLastError());
	else if ( GetLastError() == ERROR_ALREADY_EXISTS ) 
	{
		CloseHandle(hMutex);
		return	$LOG(STS$K_INFO, "CreateMutex (%s) -> %d", svc_name, GetLastError());
	}	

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
		len = sizeof(time_update); 

		if ( RegQueryValueEx(runp_key, REG_TU, NULL, (LPDWORD)&status, (LPBYTE)buf, (LPDWORD)&len) != ERROR_SUCCESS || status != REG_DWORD ) 
			$LOG(STS$K_ERROR, "Registry key 'HKLM\\" REG_KEY "\\" REG_TU "' -> %d", GetLastError());
		else time_update = (unsigned int)buf[0];

		/*
		 * Get cache dir path
		 */
		len = sizeof(buf);
		if ( RegQueryValueEx(runp_key, REG_CP, NULL, (LPDWORD)&status, (LPBYTE)buf, (LPDWORD)&len) != ERROR_SUCCESS || status != REG_SZ ) 
			$LOG(STS$K_ERROR, "Registry key 'HKLM\\" REG_KEY "\\" REG_CP "' -> %d", GetLastError());
		else $ASCLEN(&dir) = sprintf($ASCPTR(&dir), "%.*s" __PATH_SEPARATOR_S "vcache", len, buf);

		RegCloseKey(runp_key);	
	}

	/*
	 * Process command line arguments
	 */
	__starlet$getparams(argc, argv, optstbl);
	__starlet$showparams(optstbl);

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
	InitializeCriticalSection(&crsec_dloader);	
	InitializeCriticalSection(&proc_handles_lock);	

	/*
	 * Get Path for current module
	 */
	if ( !GetModuleFileName(0, path, MAX_PATH))
		return $LOG(STS$K_FATAL, "GetModuleFileName() error -> %d", GetLastError());

	$LOG(STS$K_INFO, "Path to module : %s", path);

	if ( tmp = strrchr(path, __PATH_SEPARATOR ) )
		*tmp = '\0';
	else path[0] = '\0';

	/*
	 * Construct a path for directory
	 */
	if ( !$ASCLEN(&dir) )
	{
		/*
		 * Get %TEMP%/%TMP% variable environment path if exist or create local folder
		 */
		if ( (tmp = getenv("TEMP")) || (tmp = getenv("TMP")) )
			$ASCLEN(&dir) = sprintf($ASCPTR(&dir), "%s" __PATH_SEPARATOR_S "vcache", tmp);
		else	$ASCLEN(&dir) = sprintf($ASCPTR(&dir), "%s" __PATH_SEPARATOR_S "vcache", path);
	}	

	$LOG(STS$K_INFO, "Cache dir path : %.*s", $ASC(&dir));

	/*
	 * Create directory for store *.dat files
	 */
	if ( !CreateDirectory($ASCPTR(&dir), NULL) )
		if ( (status = GetLastError()) != ERROR_ALREADY_EXISTS ) 
			return $LOG(STS$K_FATAL, "Creation dir '%.*s' failure : %d", $ASC(&dir), GetLastError());

	$IFTRACE(trace, __TFAC__ "Directory %.*s was created", $ASC(&dir));
	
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
	 * Create a passive TCP-socket
	 */
	if ( create_and_listen(&sock, port) != STS$K_SUCCESS )
		return $LOG(STS$K_FATAL, "Error creation passive socket on port %d", port);

	/*
	 * Main cycle of waiting incoming connection and send answer
	 */
	for (len = sizeof(remote) ; !exit_flag; len = sizeof(remote))
	{
		CID cid_info;
		memset(&req, 0, sizeof(req));		

		/*
		 * Wait and accept incoming connections requests
		 */
		if ( ( client_sock = accept(sock, (sockaddr*)&remote, &len) ) ==  INVALID_SOCKET )
			return $LOG(STS$K_FATAL, "Accepting connection failure : %d", WSAGetLastError());

		$LOG(STS$K_INFO, "Accepted new connection on port %d from %s:%d, chan = %d", port, inet_ntoa(remote.sin_addr), ntohs(remote.sin_port), client_sock);

		/*
		 * Reading byte-by-byte HTTP's header up to termination sequence: <CR><LF><CR><LF>
		 */
		for (i = 0; i < sizeof(buf); i++)
		{
			if ( 0 > (status = recv(client_sock, &buf[i], 1, 0)) )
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
		}	

		/*
		 * Any error while reading header - it is not fatal, skip request
		 */
		if ( status == STS$K_ERROR )
		{
			closesocket(client_sock);
			continue;
		}

		$IFTRACE(trace, __TFAC__ "Received from client buf[0:%u]\n%.*s", i, i, buf);

		/*
		 * Parse URL request
		 */
		if ( parse_request(client_sock, buf, i) != STS$K_SUCCESS )
			continue;

		/*
		 * Get VT User-Agent and form VTID - <ip:port,"User-Agent">
		 */
		if ( (tmp = strstr(buf, "User-Agent:")) && sscanf(tmp, "User-Agent: %s[^\n]",  user_agent) )
			$ASCLEN(&req.vtid) = sprintf($ASCPTR(&req.vtid), "%s:%d,\"%s\"", inet_ntoa(remote.sin_addr), ntohs(remote.sin_port), user_agent);

		/*
		 * LINK UID request
		 */
		if ( req.req_type == LINK )
		{
			if ( qi_auth(&chan, &req.qi_ip) != STS$K_SUCCESS )
			{
				$LOG(STS$K_ERROR, "Authentication to QI failed");
				send_ans(client_sock, HTTP_401);
				continue;
			}
					
			if ( qi_req(chan, req.cid, STMQR$REQ_LINKUID, req.vtid, req.udata) != STS$K_SUCCESS )
			{
				$LOG(STS$K_ERROR, "Error Link UID %d", req.cid);
				send_ans(client_sock, HTTP_500);

				closesocket(chan);
				continue;
			}

			$LOG(STS$K_SUCCESS, "Link UID %d SUCCESS", req.cid);
			send_ans(client_sock, HTTP_200);
			continue;
		}

		/* LOGIN request already processed in parse_request function */		

		/*
		 * STREAM request
		 */
		if ( (req.req_type != STREAM) && (req.req_type != MOVIE) )
			continue;

		/*
		 * Get start position Range: bytes=<start_position>-
		 * If field Range is not found - it is not error, its maybe Flash Player
		 */
		if ( tmp = strstr(buf, "Range: bytes=") ) 
			sscanf(tmp, "Range: bytes=%d[^-\n]", &req.start_pos);

		/*
		 * Start STM-Agent process
		 */
		EnterCriticalSection(&proc_handles_lock);
		if ( proc_handles_cnt < CHLD_COUNT )
		{
			if ( (status = start_streamer_process(&hProc, client_sock, req.cid, remote, STREAM, req.start_pos)) != STS$K_SUCCESS )
				exit_flag = $LOG(STS$K_FATAL, "Start Agent process failure");					
		}
		else status = $LOG(STS$K_WARN, "Failed to start agent, process count limit %d", CHLD_COUNT);

		/*
		 * Check status of starting Agent
		 */
		if ( status != STS$K_SUCCESS )
		{
			LeaveCriticalSection(&proc_handles_lock);
			closesocket(client_sock);
			continue;
		}

		/*
		 * Add started agent to associated cid and continue listening or connect to QI and start downloading new cid
		 */
		status = 0;
		for (std::list<CID>::iterator it = cids.begin(); it != cids.end(); ++it)
		{
			if ( status = (it->cid == req.cid) )
			{	
				/*
				 * If requested cid is already exist in list, just add Agent`s process handle to cid and register handle in child process monitor
				 */
				it->state = 1;
				it->agents.push_back(hProc);
				proc_handles[proc_handles_cnt++] = hProc;
				break;
			}
		}

		LeaveCriticalSection(&proc_handles_lock);
		
		if ( status )
		{
			closesocket(client_sock);
			continue;
		}
				
		/*
		 * Opening QI session
		 */
		if ( qi_auth(&chan, &req.qi_ip) != STS$K_SUCCESS )
		{
			$LOG(STS$K_ERROR, "Authentication to QI failed");
			send_ans(client_sock, HTTP_401);
			TerminateProcess(hProc, STS$K_SUCCESS);
			continue;
		}

		/*
		 * Sent START_CID request to QI
		 */				
		if ( qi_req(chan, req.cid, STMQR$REQ_STARTCID, req.vtid, req.udata) != STS$K_SUCCESS )
		{
			$LOG(STS$K_INFO, "Error Start CID %d", req.cid);
			closesocket(chan);
			send_ans(client_sock, HTTP_403);
			TerminateProcess(hProc, STS$K_SUCCESS);
			continue;
		}

		/*
		 * Prepare CID information for adding to list of cids
		 */
		cid_info.state	= 1;
		cid_info.cid	= req.cid;
		cid_info.chan	= chan;
		cid_info.qi_ip	= req.qi_ip;

		cid_info.agents.push_back(hProc);				

		/*
		 * Create shared socket for Downloader
		 */
		if ( WSADuplicateSocket(chan, downloader.pid, &cid_info.wsa_proto_info) == SOCKET_ERROR )
		{
			$LOG(STS$K_ERROR, "WSADuplicateSocket failure : %d", WSAGetLastError());
			closesocket(chan);
			send_ans(client_sock, HTTP_500);			
			TerminateProcess(hProc, STS$K_SUCCESS);
			continue;
		}

		/*
		 * Add new CID to list and register Agent handle process in process monitor
		 */
		EnterCriticalSection(&proc_handles_lock);
		cids.push_back(cid_info);
		proc_handles[proc_handles_cnt++] = hProc;
		LeaveCriticalSection(&proc_handles_lock);

		$LOG(STS$K_INFO, "Sent 'start downloading' CID %d (%d bytes)", req.cid, cid_sz);		
		EnterCriticalSection(&crsec_dloader);	
		WriteFile(downloader.hPipe, &cid_info, cid_sz, (LPDWORD)&status, NULL);
		LeaveCriticalSection(&crsec_dloader);	

		if ( status != cid_sz )		
			exit_flag = $LOG(STS$K_FATAL, "Writing CID %d to Named pipe failure (%d bytes) : %d", req.cid, status, GetLastError());			

		closesocket(client_sock);
	}

	WaitForSingleObject(monitor_tid, 5000);

	CloseHandle(downloader.hPipe);
	CloseHandle(hJob);		

	closesocket(sock);

	DeleteCriticalSection(&crsec_dloader);
	DeleteCriticalSection(&proc_handles_lock);

	ExitProcess(exit_flag);
}

