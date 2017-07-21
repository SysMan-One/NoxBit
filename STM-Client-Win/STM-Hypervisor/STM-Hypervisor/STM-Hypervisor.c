#define	__MODULE__	"STM-HYPER"
#define	__REVISION__	"X.54-05"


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
 *	01-DEC-2015	ARL	Added getting directory of Binary file and launching of childs from gotten dir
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
 *	 1-DEC-2016	RRL	Added generation of the PEER_ID.
 *	 2-DEC-2016	RRL	Improved unique Peer Id generation to fixing:
 *				02-12-2016 14:07:49.296 0x118C %DWNLD-I: 614: peer_disconnected_alert 
 *				'3577---1480676806.dat peer (46.32.66.199:53148, libtorrent 1.0.0) disconnecting: [libtorrent error] duplicate peer-id'
 *	16-DEC-2016	RRL	Improved a peer id generation by using OpenSSL's routine;
 *				some code reformating;
 *	20-DEC-2016	RRL	Improved error diagnostic; replace RAND_pseudo_bytes by RAND_bytes,
 *				calling RAND_bytes() in loop.
 *	23-DEC-2016	RRL	Fixed bug with sending double HTTP answer 200 and 403;
 *				improved error handling and diagnistics;
 *				added a number of currently served CIDs into the VTID string.
 *	26-DEC-2016	RRL	Fixed a logic bug in the parse_request(), improved error handling in the main loop.
 *	27-DEC-2016	RRL	Fixed incorrect branching in the main loop in case when CID already has been streamed.
 *	28-DEC-2016	RRL	Fixed incorrect VERIFY request handling in the parse_request(); simplified and improved
 *				logic in the main loop;
 *	29-DEC-2016	RRL	Replaced STL stuff by plain-C. STM-Hypervisor.CPP renamed to .C
 *	30-DEC-2016	RRL	Resolved incorrect CID deletion after STM-Agent termination;
 *				correct number of STM-Agents for one CID;
 *	 9-JAN-2017	RRL	Corrected diagnostic messages; added a delay to prevent sending of  Start CID too frequently;
 *	12-JAN-2017	RRL	Fixed bug with CID counting.
 *	20-JAN-2017	RRL	Added supoort of HTML5/HLS requests; improced diagnostic messaging;
 *				moved reading http request from main lopp into the read_request() routine;
 *	24-JAN-2017	RRL	Some code cosmetic changes; fixed bug in the read_request() with incorrect input buffer pointer;
 *	25-JAN-2017	ARL	Fixed a bug with incorrect extraction of the 'User-Agent' in the parse_request	().
 *	27-JAN-2017	RRL	Changed keep from 120 to 67 seconds;
 *				fixed disconnection handling in the read_request();
 *	17-FEB-2017	RRL	Redesigned read_request () in part of handling of I/O timeout;
 *				fixed a connection bug has been introduced uninitialized addr/sport variables in the qi_auth();
 *
 *	20-FEB-2017	RRL	Correct format specifier of the "-keep" arguments.
 *
 *	27-FEB-2017	RRL	Disabled killing the STM-Downloader at regular basis.
 *
 *	14-MAR-2013	RRL	Added display of UID in trace mode;
 *
 *	30-MAR-2017	RRL	Added handling of STMQR$ATTR_GOURL, implement a start default browser with URL hass been returned
 *				within STMQR$ATTR_GOURL attribute;
 *				changed a qi_req() and cast of some arguments;
 *
 *	 6-APR-2017	RRL	Added log2tray() routine to performs sending message to be show as tray notofication;
 *				hardcoded pipe name for downloader;
 *
 *	 10-APR-2017	RRL	Added some more diagnostics messages to be show at tray;
 *				mode log2tray("Stopped") to a couple line upper;
 *
 *	18-APR-2014	RRL	Refactoring logic of processing HLS request;
 *				fixed popuping balon every request (every 50+ seconds) in the HLS mode;
 *
 *	20-APR-2017	RRL	Reset qi_sd to initial state (INVALID_SOCKET)  in the main processing loop.
 *
 *	26-MAY-2017	RRL	Some code cleanuping.
 *
 *	19-JUN-2017	RRL	X.54-03 : Added a logic from POSIX version to prevent bumping QI by requests.
 *
 *	 4-JUL-2017	RRL	X.54-04 : Added start STM-Agent with 'duration'.
 *
 *	14-JUL-2017	RRL	X.54-05 : Correct format of pop-up with the GoURL
 * --
 */

#include	<stdio.h>
#include	<stdlib.h>
#include	<WinSock2.h>
#include	<openssl/sha.h>
#include	<openssl/rand.h>


#if	WIN32
	#if	(_WIN64)
		#define	__ARCH__NAME__	"Win64"
	#else
		#define	__ARCH__NAME__	"Win32"
	#endif
#endif

/*
 * Defines and includes for enable extend trace and logging
 */
#define		__TRACE__			/* Enable $TRACE facility macro		*/
#define		__FAC__	"HPVIS"			/* Faclitity prefix for the $LOG stuff	*/
#define		__TFAC__ __FAC__ ": "		/* Special prefix for $TRACE		*/
#include	"StarLet.h"			/* Trace and logging utils		*/
#include	"STM-QInfo.h"			/* Query TI module			*/
#include	"ssdef.h"


#define		MAXCONNQLEN	135

/*
 * Which registry key in HKLM should we get config info from?
 */
#define REG_KEY		"SOFTWARE\\NoxBit"
#define REG_UID		"UserName"
#define REG_PWD		"Password"
#define REG_VER		"Version"
#define REG_GUID	"GUID"
#define REG_TU		"TimeUpdate"
#define REG_CP		"CachePath"

struct __req__
{
	int	req_type,		/* REQ$K_* constants				*/
		cid,			/* CID - Content Id				*/
		start_pos,		/* A stream start position			*/
		chunk;			/* A chunk number in HLS mode			*/

	ASC	qi_ip,			/* QI-servers IPs list				*/
		udata,			/* User data					*/
		vtid,			/* VideoTerminal Id string: UA and so on ...	*/
		sid;			/* A sequence id in HLS mode			*/
} req;

/*
 * Names of HTTP request params
 */
enum	{
	REQ$K_VERIFY = 0,		/* Check available of PeerAgent			*/
	REQ$K_CROSSDOMAIN,		/* Flash Player request crossdomain before start*/
	REQ$K_LINK,			/* Link user NoxBit UID with user Broadcaster UID*/
	REQ$K_STREAM,			/* Request content as TV stream			*/
	REQ$K_MOVIE,			/* Request content as movie or TV archive	*/
	REQ$K_HLS,			/* Request playlist				*/

	REQ$K_MAX
};

const ASC reqs[REQ$K_MAX] =
{
	$ASCINI("verify"),
	$ASCINI("crossdomain.xml"),
	$ASCINI("link"),
	$ASCINI("stream"),
	$ASCINI("movie"),
	$ASCINI("hls"),
};

/*
 * Names of URL params
 */
OPTS params[] = 
{
	{$ASCINI("cid"),	&req.cid,	0,			OPTS$K_INT},
	{$ASCINI("qi"),		&req.qi_ip,	sizeof(req.qi_ip.sts),	OPTS$K_STR},	
	{$ASCINI("udata"),	&req.udata,	sizeof(req.udata.sts),	OPTS$K_STR},
	{$ASCINI("sid"),	&req.sid,	sizeof(req.sid.sts),	OPTS$K_STR},
	{$ASCINI("chunk"),	&req.chunk,	0,			OPTS$K_INT}

};
#define PARAMS_COUNT	$ARRSZ(params)

/*
 * HTTP responses 
 */
enum	{
	HTTP_200 = 0,
	HTTP_400,
	HTTP_401,
	HTTP_403,
	HTTP_408,
	HTTP_500,
	HTTP_CRSDMN
};
const char http_ans [][512] = {	
{"HTTP/1.1 200 OK" CRLF "Version: HTTP/1.1" CRLF "Access-Control-Allow-Origin: *" CRLF CRLF},
{"HTTP/1.1 400 Bad Request" CRLF "Access-Control-Allow-Origin: *" CRLF "Version: HTTP/1.1" CRLF CRLF},
{"HTTP/1.1 401 Unauthorized" CRLF "Access-Control-Allow-Origin: *" CRLF "Version: HTTP/1.1" CRLF CRLF},
{"HTTP/1.1 403 Forbidden" CRLF "Version: HTTP/1.1" CRLF "Access-Control-Allow-Origin: *" CRLF CRLF},
{"HTTP/1.1 408 Request Timeout" CRLF "Version: HTTP/1.1" CRLF "Access-Control-Allow-Origin: *" CRLF CRLF},
{"HTTP/1.1 500 Internal PeerAgent Error" CRLF "Version: HTTP/1.1" CRLF "Access-Control-Allow-Origin: *" CRLF CRLF},
{"HTTP/1.1 200 OK" CRLF "Version: HTTP/1.1" CRLF "Access-Control-Allow-Origin: *" CRLF
	"Cache-Control: max-age=1209600" CRLF 
	"Connection: keep-alive" CRLF
	"Content-Type: text/xml"  CRLF
	"Server: StarLet-TV PA/" __ARCH__NAME__ "/X.53/Build at " __DATE__ " " __TIME__ CRLF CRLF

	"<?xml version=\"1.0\"?>" CRLF
	"<!DOCTYPE cross-domain-policy SYSTEM \"http://www.adobe.com/xml/dtds/cross-domain-policy.dtd\">" CRLF
	"<cross-domain-policy>" CRLF
	"<allow-access-from domain=\"*\"/>" CRLF
	"</cross-domain-policy>"}
};

const size_t http_ans_sz = $ARRSZ(http_ans);

#define RSTCOUNT        13			/* Count of trying of restarting Downloader		*/
#define BUFSIZE		1024			/* Size of buffer in Named Pipe				*/
#define MAXCIDS		512			/* Maximum of child processes				*/

/*
 * Global configuration parameters
 */
const char	svc_name [] = "NoxBit STM-Hypervisor";

						/* A pipe name to send data to the STM-Tray		*/
const char	tray_pipe_name []  = {"\\\\.\\pipe\\tray-pipe"},
						/* A pipe to send info to the Downloader		*/
		dldr_pipe_name [] = {"\\\\.\\pipe\\dwnldr-pipe"};


						/* A host address for RPC communication			*/
ASC		host = {$ASCINI("50.7.141.10,185.74.223.182,185.74.223.183")},
		vcache = {0},			/* A directory root to keep accumulated files		*/			
						/* A host address for RPC communication			*/
		speer_id = {0};			/* Bit Torrent's Peer Id				*/


int		port = 6689,			/* Port for accept local connections			*/
		keep = 67,			/* A time to keep torrent/*.dat files in seconds	*/
		trace = 0,			/* Produce extensible diagnostic output			*/
		port_min = 6881,		/* Bottom border of range listen ports for libTorrent	*/
		port_max = 6889,		/* Top border of rang listen ports for libTorrent	*/
		delay = 5,			/* Delay in seconds before start streaming		*/

		duration = 0;			/* A videofragment duration				*/

OPTS optstbl [] =
{
		{$ASCINI("port"),	&port, 0,				OPTS$K_INT},
		{$ASCINI("host"),	&host, sizeof(host.sts),		OPTS$K_STR},
		{$ASCINI("dir"),	&vcache, sizeof(vcache.sts),		OPTS$K_STR},
		{$ASCINI("keep"),	&keep, 0,				OPTS$K_INT},
		{$ASCINI("trace"),	&trace, 0,				OPTS$K_OPT},
		{$ASCINI("port_min"),	&port_min, 0,				OPTS$K_INT},
		{$ASCINI("port_max"),	&port_max, 0,				OPTS$K_INT},
		{$ASCINI("delay"),	&delay, 0,				OPTS$K_INT},

		OPTS_NULL			/* Options list terminator				*/
};

/*
 * Array for send params to child processes
 */
char	args[MAX_PATH],
	exe_path[MAX_PATH] = "C:\\Program Files\\NoxBit\\";

const char _usage [] =
{
	"STM-Hypervisor	<options list>\n"
	"  options:	-port		- local port for accept connections\n"
	"		-host		- address of host for update stream-files\n"
	"		-dir		- where were store temp files\n"
	"		-keep		- time to keep files before delete\n"
	"		-trace		- additional tracing\n"
	"		-time_update	- interval in seconds for update stream-files\n\n"
//	"		-dldr_pipe_name	- for internal use\n"
	"		-port_min	- bottom border of range ports for download-engine\n"
	"		-port_max	- top border of range ports for download-engine\n"
	"example:	-port=6689\n"
	"		-keep=60 -port=6689 -trace=1\n"
};

#pragma	pack(push)
#pragma	pack(1)

typedef struct __cid__
{
	int	cid,				/* Content_id						*/
		qi_sd,				/* QI socket descriptor					*/
		state;				/* 1 - CID is active					*/
	ASC	qi_ip;				/* List of QI ip addresses				*/	
	WSAPROTOCOL_INFO wsa_proto_info;	/* Protocol info structure for create shared socket	*/
} CID;

#pragma	pack(pop)

const int cid_sz = sizeof(CID);
	//offsetof(CID, agents);		/* A length of the data to be send over pipe to Downloader*/

/*
 * STM-Downloader's process attributes		
 */
DWORD	stm_dldr_pid;				/* Pid of process					*/
HANDLE	stm_dldr_hnd,				/* Handle of process					*/
	stm_dldr_ctl;				/* Named Pipe Handle					*/
	
CRITICAL_SECTION        crsec_dloader,		/* Synchronize monitor and main thread			*/
			proc_hnd_lock;

CID			cids_tbl[MAXCIDS];
HANDLE			proc_hnd[MAXCIDS];	/* Array to keep handles of all child processes		*/

DWORD			cids_cnt = 1;		/* Zero element is supposed to be used to keep		*/
						/* STM-Downloader information				*/
HANDLE			hJob;

int	exit_flag = 0;				/* Global working flag					*/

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
 *  Description: format a message string and send it over name pipe to the STM-Tray process.
 *
 * Input:
 *	fmt:	A format string
 *	...	Format string arguments
 * Output:
 *	NONE
 * Return:
 *	NONE
 *
 *--
 */

int	log2tray	(
		const char *	fmt,
			...
			)
{
va_list arglist;
char	out[BUFSIZE];
unsigned olen = 0, status;
HANDLE	stm_tray_hnd = INVALID_HANDLE_VALUE;

	/* Format variable part of string line	*/
	va_start (arglist, fmt);
	olen += vsnprintf(out, sizeof(out), fmt, arglist);
	va_end (arglist);

	/* Add NUL-char at end of record	*/
	out[olen++] = '\0';

	/* Open pipe, write message to pipe, close pipe	*/
	if ( (stm_tray_hnd = CreateFile(tray_pipe_name, GENERIC_WRITE, 0, NULL, OPEN_EXISTING, 0, NULL)) == INVALID_HANDLE_VALUE )          
		return $LOG(STS$K_FATAL, "Open  '%s' : %d", tray_pipe_name, status = GetLastError());


	if ( !WriteFile(stm_tray_hnd, out, olen, &status, NULL) )
		status = $LOG(STS$K_FATAL, "Write to  #%d/'%.*s' : %d", tray_pipe_name, stm_tray_hnd, status = GetLastError());
	else	status = SS$_NORMAL;

	CloseHandle(stm_tray_hnd);

	return	status;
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
int	create_and_listen (int *sock, unsigned int port)
{
struct sockaddr_in local;       /* server socket address structure  */
char on = 1;
WSADATA WsaData;

	/*
	 * Initialize WSA
	 */
	if ( WSAStartup(MAKEWORD(2, 2), &WsaData) != NO_ERROR )
		return $LOG(STS$K_FATAL, "WSAStartup(2.2), errno = %d", GetLastError());

	$IFTRACE(trace, __TFAC__ "WSAStartup(2.2) : SUCCESS");

	/*
	 * Create an TCP socket and checking that creation is success,
	 *	otherwise return bad status and save error code
	 */
	if ( ( *sock = socket(AF_INET, SOCK_STREAM, 0) ) == -1 )
		return $LOG(STS$K_FATAL, "socket(), errno = %d", GetLastError());

	$IFTRACE(trace, __TFAC__ "TCP Socket %d was created", *sock);

	if ( setsockopt(*sock, SOL_SOCKET, SO_REUSEADDR, &on, sizeof(on)) == -1 )
		$LOG(STS$K_ERROR, "setsockopt(%d, SO_REUSEADDR), errno = %d", *sock, GetLastError());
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
	if ( bind(*sock, (struct sockaddr*)&local, sizeof(local)) == -1 )
		return $LOG(STS$K_FATAL,"bind(%d, port = %d), errno = %d", *sock, port , GetLastError());

	$IFTRACE(trace, __TFAC__ "Socket %d was bound to port %d, start listening ...", *sock, port);

	/*
	 * Switching socket to listening mode
	 */
	if( listen(*sock, MAXCONNQLEN) == -1 )
		return $LOG(STS$K_FATAL, "[#%d] listen(%d, %d), errno = %d", *sock, MAXCONNQLEN, GetLastError());

	return $LOG(STS$K_SUCCESS, "[#%d] Start listening on %s:%d", *sock, inet_ntoa(local.sin_addr), ntohs(local.sin_port));
}

/*
 *++
 *
 *  DESCRIPTION:
 *	Send one of HTTP statuses 
 *
 *  INPUT:
 *      clnt_sd[in]	-	socket descriptor of connected client
 *	code[in]	-	code type
 *
 *  OUTPUT:
 *
 *  RETURN VALUE:
 *	Status code (See StarLet.h -> Logging facility (STS$K codes)
 *
 *--
 */
int	send_ans (int clnt_sd, int code)
{
int status = STS$K_SUCCESS, len;

	if ( code > $ARRSZ(http_ans) )
		return	 $LOG(STS$K_ERROR, "code = %d is out of range (%d)", code, $ARRSZ(http_ans));

	len = strnlen(http_ans[code], sizeof(http_ans[0]) - 1);

	if ( send(clnt_sd, http_ans[code], len, 0) != len )
		status = $LOG(STS$K_ERROR, "Send (%d, %d octets) answer (code = %d) failure -> %d", clnt_sd, len, code, WSAGetLastError());
	else	$IFTRACE(trace, __TFAC__ "Sent answer[0:%d] = \n%.*s", len, len, http_ans[code]);

	shutdown(clnt_sd, SD_BOTH);
	closesocket(clnt_sd);

	$IFTRACE(trace, __TFAC__ "connection closed, chan = %d", clnt_sd);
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
int	start_downloader_process (void)
{
int status, len;
STARTUPINFO si;
PROCESS_INFORMATION pi;
char dwnld_path[MAX_PATH];

	memset(&si, 0, sizeof(si));
	si.cb = sizeof(si);
	memset(&pi, 0, sizeof(pi));
	
	/*
	 * Create named pipe for sending content_id`s to STM-Downloader
	 */		
	if ( (stm_dldr_ctl = CreateNamedPipe(
		dldr_pipe_name, 	// pipe name 
		PIPE_ACCESS_OUTBOUND,			// only write access 
		PIPE_TYPE_MESSAGE |			// message type pipe 
		PIPE_READMODE_MESSAGE |			// message-read mode 
		PIPE_WAIT,				// blocking mode 
		1,					// max. instances  
		BUFSIZE,				// output buffer size 
		BUFSIZE,				// input buffer size 
		10000,					// client time-out 
		NULL)) == INVALID_HANDLE_VALUE )
		return $LOG(STS$K_FATAL, "Named pipe '%s' creation failed : %d", dldr_pipe_name, GetLastError());

	$IFTRACE(trace, __TFAC__ "Named pipe '%s' is created", dldr_pipe_name);

	/*
	 * Prepare command line arguments
	 */
	sprintf(dwnld_path, "%s" __PATH_SEPARATOR_S "STM-Downloader.exe", exe_path);

	len = sprintf(args, "STM-Downloader.exe -dir=%.*s -keep=%d -peer_id=%.*s", 
			$ASC(&vcache), keep, $ASC(&speer_id) );

	if ( trace )
		len += sprintf(&args[len], " -trace");

	$IFTRACE(trace, __TFAC__ "Command Line for STM-Downloader: %s", args);	

	/*
	 * Start child process STM-Downloader
	 */
	if ( !CreateProcess(
		(LPTSTR)dwnld_path,
		//(LPTSTR)TEXT("..\\..\\STM-Downloader\\x64\\Release\\STM-Downloader.exe"),	// application name
		(LPSTR)args,		// command Line
		NULL,				// process handle not inheritable
		NULL,				// thread handle not inheritable
		FALSE,				// set handle inheritance to FALSE
		NORMAL_PRIORITY_CLASS,		// default priority class
		NULL,				// use parent's environment block
		NULL,				// use parent's starting directory 
		&si,				// pointer to STARTUPINFO structure
		&pi) )				// pointer to PROCESS_INFORMATION structure
		{
		CloseHandle(stm_dldr_ctl);
		return $LOG(STS$K_FATAL, "CreateProcess('STM-Downloader.exe') : %d", GetLastError());	
		}

	stm_dldr_pid	= pi.dwProcessId;
	stm_dldr_hnd	= pi.hProcess;
	proc_hnd[0] = pi.hProcess;

	if ( !AssignProcessToJobObject(hJob, pi.hProcess))
		{
		CloseHandle(stm_dldr_ctl);
		return $LOG(STS$K_FATAL, "AssignProcessToJobObject(), errno = %d", GetLastError());
		}

	$LOG(STS$K_SUCCESS, "%s was started with PID = %d, handle=%d/0x%x", 
		dwnld_path, stm_dldr_pid, stm_dldr_hnd, stm_dldr_hnd);
			
	/*
	 * Wait until STM-Downloader open Named Pipe
	 */
	if ( !ConnectNamedPipe(stm_dldr_ctl, NULL) && ( (status = GetLastError()) != ERROR_PIPE_CONNECTED ) 
			&& (status != ERROR_PIPE_LISTENING) )
		{
		CloseHandle(stm_dldr_ctl);
		return $LOG(STS$K_FATAL, "ConnectNamedPipe('%s') : errno = %d", dldr_pipe_name, GetLastError());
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
DWORD dTimeout = 2000, status = 0, DloaderKillTime = 0;
int	pind, dwld_rest_count = 0, i, cid;
CID	*cidp, oldcid;

	$LOG(STS$K_SUCCESS, "Child processes monitor was started");

	while ( !exit_flag )
	{
		/* 
		 * Wait for any child process is stopped
		 */
		if ( (status = WaitForMultipleObjects(cids_cnt, proc_hnd, FALSE, dTimeout)) == WAIT_FAILED ) 		
			{
			exit_flag = $LOG(STS$K_FATAL, "WaitForMultipleObject() failure : %d", GetLastError());
			continue;
			}
		else if ( status == WAIT_TIMEOUT )
			continue;	

		pind = status;

		$IFTRACE(trace, __TFAC__ "Object's index returned = %d", status);

		if ( pind >= cids_cnt )
			$LOG(STS$K_FATAL, "Object's index (%d) is out of maximum (%d)", status,cids_cnt);

		EnterCriticalSection(&proc_hnd_lock);

		if ( !pind )
			{
			$LOG(STS$K_ERROR, "STM-Downloader (PID=%d)  has stopped, trying to restart...", stm_dldr_pid);

			/*
			 * Downloader was stopped, trying to restart
			 */
			EnterCriticalSection(&crsec_dloader);
			stm_dldr_pid = 0;
			CloseHandle(stm_dldr_ctl);

			for (dwld_rest_count++; dwld_rest_count <= 13; dwld_rest_count++)
				{
				if ( 1 & start_downloader_process() )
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
			 * Send all active CIDs via Named Pipe to Downloader
			 */
			for (i = 1, cidp = &cids_tbl[1]; i < cids_cnt; i++, cidp++)
				{
				if ( cid == cidp->cid )
					continue;

				$LOG(STS$K_INFO, "Send 'start downloading' CID=%d (%d bytes)", cidp->cid, cid_sz);

				EnterCriticalSection(&crsec_dloader);
				WriteFile(stm_dldr_ctl, &(*cidp), cid_sz, &status, NULL);
				LeaveCriticalSection(&crsec_dloader);
				
				if ( status != cid_sz )
					{				
					exit_flag = $LOG(STS$K_FATAL, "Writing CID=%d to Named pipe failure (%d bytes) : %d", cidp->cid, status, GetLastError());
					break;
					}				
				}
			}	
		else	{/* One of STM-Agents/STM-Movies stopped */
			$LOG(STS$K_INFO, "STM-Agent/STM-Movie has stopped, PID = %d", GetProcessId(proc_hnd[pind]));

			cidp = &cids_tbl[pind];
			oldcid = *cidp;

			/*
			 * Find process with specific Handle in list of cids and delete
			 */
			cid = cidp->cid;

			if ( pind < (--cids_cnt) )
				{
				proc_hnd[pind] = proc_hnd[cids_cnt];
				cids_tbl[pind] = cids_tbl[cids_cnt];
				}

			/*
			* If no more agents associated with CID - send 'stop downloading'
			*/
			for ( i = 1, status = 0, cidp = cids_tbl; (i < cids_cnt) && (status = (cid - cidp->cid)); i++, cidp++);

			if ( !status )
				{
				$IFTRACE(trace, __TFAC__ "No Agents served CID=%d", oldcid.cid);

				closesocket(oldcid.qi_sd);
				oldcid.qi_sd = oldcid.state = 0;

				$LOG(STS$K_INFO, "Send 'stop downloading' CID=%d (%d bytes)", oldcid.cid, cid_sz);

				EnterCriticalSection(&crsec_dloader);
				WriteFile(stm_dldr_ctl, &oldcid, cid_sz, &status, NULL);
				LeaveCriticalSection(&crsec_dloader);

				if ( status != cid_sz )
					{			
					exit_flag = $LOG(STS$K_FATAL, "Writing CID %d to Named pipe failure (%d bytes) : %d", oldcid.cid, status, GetLastError());
					break;
					}
				}		
	  		}
		LeaveCriticalSection(&proc_hnd_lock);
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
 *      hProc[out]	-	Here will be stored Handle of started Agent process
 *      clnt_sd[in]	-	socket descriptor of new connected client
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
int	start_agent (HANDLE *hProc, int clnt_sd, int cid, struct sockaddr_in remote, int agent_type, int start_pos)
{
STARTUPINFO si;
PROCESS_INFORMATION pi;
char agent_path[MAX_PATH];

	memset(&si, 0, sizeof(si));
	si.cb = sizeof(si);
	memset(&pi, 0, sizeof(pi));

	/*
	 * Prepare params for STM-Agent/STM-Movie
	 */
	switch	(agent_type)
		{
		case	REQ$K_STREAM:
		case	REQ$K_HLS:
			//sprintf(agent_path, "%s\\STM-Agent.exe", "..\\..\\STM-Agent\\x64\\Debug");
			sprintf(agent_path, "%s" __PATH_SEPARATOR_S "STM-Agent.exe", exe_path);

			sprintf(args, "STM-Agent.exe -chan=%d -cid=%d -dir=%.*s -delay=%d -sid=%.*s -chunk=%d %s %s", 
				clnt_sd, cid, $ASC(&vcache), delay, $ASC(&req.sid), req.chunk,
				trace ? "-trace" : "",
				agent_type == REQ$K_HLS ? "-hls" : "");

			if ( duration )
				{
				char __buf__ [128];
				sprintf(__buf__, " -duration=%d", duration);

				strcat(args, __buf__);
				}

			break;

		case	REQ$K_MOVIE:
			//sprintf(agent_path, "%s\\STM-Movie.exe", "..\\..\\STM-Movie\\x64\\Debug");
			sprintf(agent_path, "%s" __PATH_SEPARATOR_S "STM-Movie.exe", exe_path);
			sprintf(args, "STM-Movie.exe -chan=%d -cid=%d -pos=%d -dir=%.*s", clnt_sd, cid, start_pos, $ASC(&vcache));
			break;
		default:
			return	$LOG(STS$K_FATAL, "Illegal/unhandled agent type code = %d", agent_type);
		}
	
	$IFTRACE(trace, __TFAC__ "RUN /DETACH : '%s' ARGS: '%s'", agent_path, args);

	/*
	 * Start child process
	 */
	if ( !CreateProcess((LPTSTR)agent_path, (LPTSTR)args, NULL, NULL, TRUE, NORMAL_PRIORITY_CLASS, NULL, NULL, &si, &pi) )
		return $LOG(STS$K_FATAL, "CreateProcess(%s, %s), errno = %d", agent_path, args, GetLastError());

	if ( !AssignProcessToJobObject(hJob, pi.hProcess))
		return $LOG(STS$K_FATAL, "AssignProcessToJobObject(), errno = %d", GetLastError());

	*hProc = pi.hProcess;

	return $LOG(STS$K_SUCCESS, "%s was started: PID = %d (handle = %d), sd = %d, remote address %s:%d", 
		args, pi.dwProcessId, pi.hProcess, clnt_sd, inet_ntoa(remote.sin_addr), ntohs(remote.sin_port));
}

/*
 *++
 *
 *  DESCRIPTION:
 *      Parse received HTTP Get request from VT, process a some set of the request internaly.
 *
 *  INPUT:
 *      clnt_sd	- VT network socket descriptor
 *      buf	- HTTP request body to be parsed
 *	len	- HTTP's reqiest body len
 *	rsock	- A remote socket structure
 *
 *  OUTPUT:
 *	NONE
 *
 *  RETURN VALUE:
 *	Status code (See StarLet.h -> Logging facility (STS$K codes)
 *	SS$_SKIP_CHECKS - the request has been processed in the routine and 
 *			future processing should be skipped.
 *
 *--
 */
int	parse_request	(
		int	clnt_sd,
		char*	buf,
		int	len,
	struct sockaddr_in * rsock
			)
{
int	i, status;
char tmp[255], *ptr, param[255];

	/*
	 * PARSING HTTP HEADER OF 'GET' REQUEST
	 * Possible variants
	 *	GET /verify HTTP/1.1 ...
	 *	GET /crossdomain.xml HTTP/1.1 ...
	 *	GET /<req>?<cid=value>[&qi=<ip1,ip2,ip3,...,ipn>&<udata=value>&sid=<sid>]
	 *	GET /playlist?<cid_type>&<cid=value>[&qi=<ip1,ip2,ip3,...,ipn>&<udata=value>]
	 *
	 *		- req - /link, /stream, /movie...
	 *		- cid - target content_id number
	 *		- qi  - list of QI ip addresses (unnecessary now)
	 *		- udata
	 */

	/*
	 * Get request type and check it
	 */
	if ( !sscanf(buf, "GET /%16[^? \n]", tmp) )
		{
		send_ans(clnt_sd, HTTP_400);
		return $LOG(STS$K_ERROR, "[#%d] Illformed request '%.*s'", clnt_sd, len, buf);
		}

	for (i = 0; i < REQ$K_MAX; i++)
		if ( !strncmp(tmp, $ASCPTR(&reqs[i]), $ASCLEN(&reqs[i])) )
			break;

	if ( i >= REQ$K_MAX )
		{
		send_ans(clnt_sd, HTTP_400);
		return $LOG(STS$K_ERROR, "[#%d] Unrecognized request '%.*s'",clnt_sd, len, buf);
		}

	req.req_type = i;

	$IFTRACE(trace, __TFAC__ "[#%d] Got request code %d (%.*s)",clnt_sd, req.req_type, $ASC(&reqs[req.req_type]));
	
	/*
	* Get start position Range: bytes=<start_position>-
	* If field Range is not found - it is not error, its maybe Flash Player
	*/
	if ( ptr = strstr(buf, "Range: bytes=") ) 
		sscanf(ptr, "Range: bytes=%d[^-\n]", &req.start_pos);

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
			$IFTRACE(trace, "%.*s[0:%d]='%s'", $ASC(&params[i].name), status = strlen(param), param);

			if ( params[i].type == OPTS$K_INT ) 
				*((int*)params[i].ptr) = atoi(param);				
			else /* OPTS$K_STR */
				$ASCLEN(params[i].ptr) = sprintf($ASCPTR(params[i].ptr), "%s", param);			
			}
		}

	/*
	 * Get VT User-Agent and form VTID - <[cids]ip:port,"User-Agent">
	 */
	for ( i = 1, status = 0; req.cid && (i < cids_cnt); i++)
		status += (req.cid == cids_tbl[i].cid);

	if ( (ptr = strstr(buf, "User-Agent:")) && sscanf(ptr, "User-Agent: %s[^\n]",  tmp) )
		$ASCLEN(&req.vtid) = sprintf($ASCPTR(&req.vtid), "[%d]%s:%d,\"%s\"", 
			status, inet_ntoa(rsock->sin_addr), ntohs(rsock->sin_port), tmp);
	else	$ASCLEN(&req.vtid) = sprintf($ASCPTR(&req.vtid), "[%d]%s:%d", 
			status, inet_ntoa(rsock->sin_addr), ntohs(rsock->sin_port) );

	$IFTRACE(trace, __TFAC__ "[#%d] VTID[0:%u] = ('%.*s')",clnt_sd, $ASCLEN(&req.vtid), $ASC(&req.vtid) );

	switch ( req.req_type )
	{
		case REQ$K_VERIFY:
			send_ans(clnt_sd, HTTP_200);
			return SS$_SKIP_CHECKS;

		case REQ$K_CROSSDOMAIN:
			send_ans(clnt_sd, HTTP_CRSDMN);
			return SS$_SKIP_CHECKS;

		case REQ$K_HLS:
		case REQ$K_LINK:
		case REQ$K_STREAM:
		case REQ$K_MOVIE:
			if ( !req.cid )
				{
				send_ans(clnt_sd, HTTP_400);
				return $LOG(STS$K_ERROR, "[#%d] No CID in request '%.*s'",clnt_sd, len, buf);
				}

			/* */ 
			if ( !$ASCLEN(&req.qi_ip) )
				$ASCLEN(&req.qi_ip) = sprintf(&$ASCPTR(&req.qi_ip)[$ASCLEN(&req.qi_ip)], "%.*s", $ASC(&host));			

			return STS$K_SUCCESS;

		default:
			$LOG(STS$K_ERROR,"[#%d] Illegal/unrecognized request code = %d",clnt_sd, req.req_type);
	}

	return STS$K_ERROR;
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
int qi_auth (int *pchan, ASC *qi_ip)
{
int  status = 0, i, chan = 0, port = 0;
struct sockaddr_in  lsock;
STMQR_PDU pdu;
char  nonce[128], welcome[1024], *qi, *ctx, qilist[256] = {0}, addr[128] = {0}, sport[32] = {0};
unsigned short  tilen = 0, lenwel = 0, nonlen = 0;
ILE3  in_items [] = {	{STMQR$ATTR_WELCOME, sizeof(welcome), welcome, &lenwel},
			{STMQR$ATTR_NONCE, sizeof(nonce), nonce, &nonlen},  $ILENULL};

	$IFTRACE(trace, __TFAC__ "qi_ip[0:%u] = '%.*s', peer id [0:%u] = '%.*s'", 
			$ASCLEN(&qi_ip), $ASC(qi_ip), $ASCLEN(&speer_id), $ASC(&speer_id));

	strncpy(qilist, $ASCPTR(qi_ip), $ASCLEN(qi_ip));

	/*
	 * Connect to remote server
    	 */
	*pchan = 0;
	
	for ( status = STS$K_FATAL, ctx = NULL; ; status = STS$K_FATAL )
		{
		if ( !( qi = strtok_s(ctx ? NULL : qilist, ",", &ctx)) )
			return	$LOG(STS$K_ERROR, ctx ? "No more QI" : "Illformed QI List");

		$IFTRACE(trace, __TFAC__ "qi:%s", qi);

		addr [0] = sport[0] = '\0';

		if ( ! (status = sscanf(qi, "%127[^:\n]:%5[0-9^\n]", addr, sport)) )
			continue;
		if ( !addr[0] )
			continue;

		port = atoi(sport);
		port = port ? port : STMQR$K_PORT;

		$IFTRACE(trace, __TFAC__ "%s:%d, status = %d", addr, port, status);

		/* 
		 * If connection is established break loop, 
		 * in other case get a next IP from list and try ...
		 */
		if ( 1 & (status = _stmqr$connect(&chan, addr, port, port)) )
			break;
		}

	if ( !(1 & status) ) 
		return $LOG(status, "Cannot connect to '%s:%d'", addr, port);

	*pchan = chan;

	/*
	* I. Authentication phase
	*
	* After of connection we expect a set of attributes from server as an initiation of the authentication phase
	* We expect:
	*  Welcome message - its a just welcome message , no more
	*  NoNonce - it's has been randomly generated sequence of octets
	*/
	if ( !(1 & (status = _stmqr$read_pdu(chan, &pdu, sizeof(pdu)))) )
		return $LOG(STS$K_FATAL, "[#%d] Error reading 'welcome', status = %d, errno = %d",chan,  status, errno);

	status = _stmqr$pdu2ile(&pdu, in_items);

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


	$IFTRACE(trace, "UID = %d", uid);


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

	{
	unsigned  _uid = htonl(uid);
	SHA_CTX  sha;
	ILE2  out [] = {
		{STMQR$ATTR_UID, sizeof(_uid), (char*)&_uid},
		{STMQR$ATTR_DIGEST, sizeof(digest), digest}, 
		{STMQR$ATTR_PID, $ASCLEN(&speer_id), $ASCPTR(&speer_id)},
		$ILENULL };

	/* SHA1 (SHA1(UID + pwd) + NoOnce)  */
	SHA1_Init(&sha);
	SHA1_Update(&sha, buf, SHA_DIGEST_LENGTH * 2);

	__starlet$bin2hex(nonce, snonce, nonlen);

	SHA1_Update(&sha, snonce, nonlen * 2);
	SHA1_Final((unsigned char*)digest, &sha);

	/*
	 * From PDU and send to network ...
	 */
	status = _stmqr$ile2pdu(&pdu, out, sizeof(pdu));
	pdu.code = STMQR$REQ_AUTH;
	if ( !(1 & (status = _stmqr$send_pdu(chan, &pdu))) )
		return	$LOG(status, "[#%d] Sending authentication request is failed", chan);

	/*
	 * Wait and read an answer, check Authentication condition status
	 */
	if ( !(1 & (status = _stmqr$read_pdu(chan, &pdu, sizeof(pdu)))) )
		return	$LOG(status, "[#%d] Reading an answer to authentication request is failed", chan);

	$IFTRACE(trace, __TFAC__ "[#%d] <-Answer: code = %08x", chan, pdu.code);
	}
	}

	return pdu.code;
}


/*
 *++
 *
 *  DESCRIPTION:
 *	Send specific request to QI info server
 *
 *  INPUT:
 *	chan[in]	- QI socket descriptor 
 *	cid[in]		- target cid
 *	req_type[in]	- type of sending request (LINK/START etc)
 *	vtid[in]	- VideoTerminal ID
 *	udata[in]	- specific parameter
 *	gourl		- An URL to be gor with default browser
 *
 *  OUTPUT:
 *	NONE
 *
 *  RETURN VALUE:
 *	Status code (See StarLet.h -> Logging facility (STS$K codes)
 *
 *--
 */
int	qi_req	(
	int	chan,
	int	cid,
	unsigned req_type,
	ASC *	vtid,
	ASC  *	udata,
	ASC *	gourl
		)
{
int status = 0;
unsigned short len = 0;
STMQR_PDU pdu;
unsigned _cid = htonl(cid);
ILE2  out [] ={ {STMQR$ATTR_CID, sizeof(_cid), (char*)&_cid},
		{STMQR$ATTR_VTID, $ASCLEN(vtid), $ASCPTR(vtid)},
		{STMQR$ATTR_UDATA, $ASCLEN(udata), $ASCPTR(udata)},
	$ILENULL};

ILE3  in [] ={	{STMQR$ATTR_DURATION, sizeof(duration), (char*)&duration,  NULL},
		{gourl ? STMQR$ATTR_GOURL : 0, ASC$K_SZ, $ASCPTR(gourl), &len},
	$ILENULL};

	duration = 0;

	Sleep(1000);	/* Try to reduce a rate of requests	*/

	/*
	 * StartCID / LinkUID
	 * So, at this point we expect that authentication is OK,
	 * in any other case communication problem is will be take place
	 */	
	status = _stmqr$ile2pdu(&pdu, out, sizeof(pdu));
	pdu.code = req_type;
	if ( !(1 & (status = _stmqr$send_pdu(chan, &pdu))) )
		return $LOG(STS$K_FATAL,"[#%d] Error sending request, status = %d, errno = %d", chan, status, errno);
	
	if ( !(1 & (status = _stmqr$read_pdu(chan, &pdu, sizeof(pdu)))) )
		return $LOG(STS$K_FATAL,"[#%d] Error reading answer, status = %d, errno = %d",chan, status, errno);

	status = _stmqr$pdu2ile(&pdu, in);
	duration = ntohl(duration);

	if ( gourl )
		$ASCLEN(gourl) = (unsigned char) len;

	/* Is there Go-URL attribute ? */

	$IFTRACE(trace, __TFAC__ "[#%d] <-Answer: code = %08x, duration = %d", chan, pdu.code, duration);

	return pdu.code;
}

/*
**  Description:
**	Read from netwrk socket HTTP URL-encoded formed request with timeout

**  Input:
**	sd	- socket descriptor
**	buf	- a buffer to accept received request
**	bufsz	- a size of the buffer
**
**  Output:
**	retlen	- a length of the HTTP request w/o termination CRLFCRLF sequence
**
**  Returns:
**	Condition code: SS$_NORMAL - on success
**
*/
int	read_request	(
			int	sd,
			char *	buf,
			int	bufsz,
			int *	retlen
			)
{
int	status, len, stv = 0, tmo = 5;
char	*cp;
time_t	now, etime;
#ifndef	WIN32
struct pollfd pfd = {sd, POLLIN, 0};
#else
fd_set	fdr;
struct timeval	tmos = {tmo, 0};
#endif

	//$IFTRACE(trace, __TFAC__ "[#%d] Start waiting HTTP URL-Encoded request (timeout = %d seconds) ...", sd, tmos.tv_sec);

	/* Compute an end of I/O operation time	*/
	etime = tmo + time(&now);

	for ( *retlen = len = 0, cp = buf;  len < bufsz; )
		{
		/*
		 * Wait for data or disconnection ...
		*/
#ifndef	WIN32
		if( 0 >  (status = poll(&pfd, 1, tmo)) )
#else
		FD_ZERO(&fdr);
		FD_SET(sd, &fdr);

		tmos.tv_sec = 5;

		if ( 0 > (status = select(sd + 1, &fdr, NULL, NULL, &tmos)) )
#endif
			return	$LOG(STS$K_FATAL, "[#%d] poll/select() -> %d, errno = %d", sd, errno, status);

		//$IFTRACE(trace, __TFAC__ "select() -> %d, errno = %d", status, (status < 0) ? errno : 0);

		/* Do we reach an end of I/O time ?	*/
		if ( etime < time(&now) )
			break;

#ifndef	WIN32
	#error	"No poll() result catching code!!!!"
#else
		if ( !FD_ISSET(sd, &fdr) )
			break;
#endif

		if ( 0 < (status = recv(sd, cp, bufsz - len, 0)) )
			{
			cp	+= status;
			len	+= status;

			/* <CR><LF><CR><LF> ? */
			if ( (len >= sizeof(CRLFCRLF_LW))
				&& (status = ((*((int *) (cp - sizeof(CRLFCRLF_LW)))) == CRLFCRLF_LW)) )
				{
				*retlen = (len - sizeof(CRLFCRLF_LW));

				$IFTRACE(trace, __TFAC__ "Received from client buf[0:%u]\n%.*s", len, len, buf);

				return	STS$K_SUCCESS;
				}

			continue;
			}

		$IFTRACE(trace, __TFAC__ "recv() -> %d, errno = %d", status, GetLastError());

		if ( status <= 0 )
			break;
		}

	return	$LOG(STS$K_ERROR, "[#%d] Did not get HTTP URL-encoded request in %d seconds (got %d octets)", sd, tmo, len);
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
int main (int argc, char* argv[])
{
struct sockaddr_in remote;					
int	len, sock, clnt_sd = 0, i, status = 0, qi_sd, uid = 0, activecid = 0, ___delay = 0;
char	buf[1024], *tmp, type[24], user_agent[255];
HANDLE	monitor_tid, hProc, hMutex;
JOBOBJECT_EXTENDED_LIMIT_INFORMATION jeli = {0};		
HKEY runp_key;
CID	cid_info;
ASC	gourl = {$ASCINI("www.NoxBit.com")};

	$LOG(STS$K_INFO, "Starting ... (built  at "__DATE__ " " __TIME__ ")");

	/* We are alone ?	*/
	if ( !(hMutex = CreateMutex (NULL, TRUE, svc_name)) )
		$LOG(STS$K_FATAL, "CreateMutex (%s) -> %d", svc_name, GetLastError());
	else if ( GetLastError() == ERROR_ALREADY_EXISTS ) 
		{
		CloseHandle(hMutex);
		return	$LOG(STS$K_INFO, "CreateMutex (%s) -> %d", svc_name, GetLastError());
		}

	/*
	 * Retrieve params from registry
	 */
	if ( ERROR_SUCCESS != (status = RegOpenKeyEx(HKEY_LOCAL_MACHINE, REG_KEY, 0, KEY_READ, &runp_key)) )
		$LOG(STS$K_ERROR, "Registry key 'HKLM\\" REG_KEY "' not found");
	else	{ 
		/* Cache dir path	*/
		len = sizeof(buf);
		if ( RegQueryValueEx(runp_key, REG_CP, NULL, (LPDWORD)&status, (LPBYTE)buf, (LPDWORD)&len) != ERROR_SUCCESS || status != REG_SZ ) 
			$LOG(STS$K_ERROR, "Registry key 'HKLM\\" REG_KEY "\\" REG_CP "' -> %d", GetLastError());
		else $ASCLEN(&vcache) = sprintf($ASCPTR(&vcache), "%.*s" __PATH_SEPARATOR_S "vcache", len, buf);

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
	
	if ( !SetInformationJobObject(hJob, JobObjectExtendedLimitInformation, &jeli, sizeof(jeli)) )
		return $LOG(STS$K_FATAL, "SetInformationJobObject() failure -> %d", GetLastError());	
	
	/*
	 * Initialization of STM_Downloader control objects and child monitor Event
	 */
	InitializeCriticalSection(&crsec_dloader);	
	InitializeCriticalSection(&proc_hnd_lock);	

	/*
	 * Get Path for current module
	 */
#if	!(_DEBUG)
	if ( !GetModuleFileName(0, exe_path, MAX_PATH))
		return $LOG(STS$K_FATAL, "GetModuleFileName() error -> %d", GetLastError());
#endif

	$LOG(STS$K_INFO, "Path to module : %s", exe_path);

	if ( tmp = strrchr(exe_path, __PATH_SEPARATOR ) )
		*tmp = '\0';
	else exe_path[0] = '\0';

	/*
	 * Construct a path for directory
	 */
	if ( !$ASCLEN(&vcache) )
		{
		/* Get %TEMP%/%TMP% variable environment path if exist or create local folder */
		if ( (tmp = getenv("TEMP")) || (tmp = getenv("TMP")) )
			$ASCLEN(&vcache) = sprintf($ASCPTR(&vcache), "%s" __PATH_SEPARATOR_S "vcache", tmp);
		else	$ASCLEN(&vcache) = sprintf($ASCPTR(&vcache), "%s" __PATH_SEPARATOR_S "vcache", exe_path);
		}	

	$LOG(STS$K_INFO, "Cache dir path : %.*s", $ASC(&vcache));

	/*
	 * Create directory for store *.dat files
	 */
	if ( !CreateDirectory($ASCPTR(&vcache), NULL) )
		if ( (status = GetLastError()) != ERROR_ALREADY_EXISTS ) 
			{
			log2tray("Cache directory problem detected!");

			return $LOG(STS$K_FATAL, "Creation dir '%.*s' failure : %d", $ASC(&vcache), GetLastError());
			}

	$IFTRACE(trace, __TFAC__ "Directory %.*s was created", $ASC(&vcache));

	/* Generate Peer Id		*/
	{
	unsigned	r[2];
	for (i = 1024; i && !RAND_bytes((unsigned char *) &r, sizeof(r)); i--);
	$ASCLEN(&speer_id) = (unsigned char) sprintf($ASCPTR(&speer_id), "%X%XSTM$", r[0], r[1]);
	}

#if	1	//???
	/* Start downloader process	*/	
	if ( !(1 & start_downloader_process()) )
		return $LOG(STS$K_FATAL, "Failed to start STM-Downloader");

	/* Start monitor of child processes */
	if ( (monitor_tid = CreateThread(NULL, 0, child_monitor, NULL, 0, NULL)) == NULL )
		return $LOG(STS$K_FATAL, "Starting process monitor failure : %d", GetLastError());

#endif	//???

	 /* Create a passive TCP-socket	*/
	if ( !(1 & create_and_listen(&sock, port)) )
		return $LOG(STS$K_FATAL, "Error creation passive socket on port %d", port);

	log2tray("NoxBit PeerAgent is Up & Running");

	/*
	 * Main cycle of waiting incoming connection and send answer
	 */
	for (len = sizeof(remote) ; !exit_flag; len = sizeof(remote))
		{
		memset(&req, 0, sizeof(req));
		qi_sd = INVALID_SOCKET;

		/*
		 * If last request was not processed successfully - delay for some time
		 * to prevent bumping the QI with requests
		 */
		if ( ___delay )
			Sleep(1000 * ___delay);

		___delay = 3;

		
		/* Wait and accept incoming connection request	*/
		len = sizeof(remote);
		if ( ( clnt_sd = accept(sock, (struct sockaddr*)&remote, &len) ) ==  INVALID_SOCKET )
			return $LOG(STS$K_FATAL, "Accepting connection failure : %d", WSAGetLastError());

		status = 1;
		if ( setsockopt(clnt_sd, IPPROTO_TCP, TCP_NODELAY, (char *)&status, sizeof(status)) == -1 )
			$LOG(STS$K_ERROR, "setsockopt(%d, TCP_NODELAY), errno = %d", clnt_sd, GetLastError());

		$LOG(STS$K_INFO, "Accepted new connection on port %d from %s:%d, sd = %d", port, inet_ntoa(remote.sin_addr), ntohs(remote.sin_port), clnt_sd);

		if ( !(1 & read_request(clnt_sd, buf, sizeof(buf), &i)) )
			{
			$LOG(status, "Receive from %s:%d, sd = %d, errno = %d",
					    inet_ntoa(remote.sin_addr), ntohs(remote.sin_port), clnt_sd, WSAGetLastError());

			closesocket(clnt_sd);
			continue;
			}

		/* Parse URL-encoded request, some request will be processed internally in the parse_request */
		if ( !(1 & (status = parse_request(clnt_sd, buf, i, &remote)))  || (status == SS$_SKIP_CHECKS) )
			continue;

		/* LINK UID request		*/
		if ( req.req_type == REQ$K_LINK )
			{
			if ( !(1 & qi_auth(&qi_sd, &req.qi_ip)) )
				{
				$LOG(STS$K_ERROR, "Authentication to QI failed");
				send_ans(clnt_sd, HTTP_401);

				log2tray("Authentication error, check UID and Password");
				}					
			else if ( !(1 & (qi_req(qi_sd, req.cid, STMQR$REQ_LINKUID, &req.vtid, &req.udata, NULL))) )
				{
				$LOG(STS$K_ERROR, "Error Link UID for CID=%d", req.cid);
				send_ans(clnt_sd, HTTP_500);

				log2tray("Error linking UID, contact support");
				}
			else	{
				$IFTRACE(trace, __TFAC__ "Link UID for CID=%d SUCCESS", req.cid);
				send_ans(clnt_sd, HTTP_200);

				log2tray("UID has been linked successfully");
				}

			closesocket(qi_sd);
			continue;
			}

		/* STREAM/MOVIE requests	*/
		if ( (req.req_type != REQ$K_STREAM) && (req.req_type != REQ$K_MOVIE) 
			&& (req.req_type != REQ$K_HLS) )
			{
			$LOG(STS$K_ERROR, "Unhandled request, code = %d", req.req_type);

			send_ans(clnt_sd, HTTP_400);
			continue;
			}

		/*
		** We don't check anything in case of SID<>0, in other case:
		** check that access to CID is has been authorized for the consumer (UID)
		*/
		if (!$ASCLEN(&req.sid) &&  !(1 & qi_auth(&qi_sd, &req.qi_ip)) )
			{
			$LOG(STS$K_ERROR, "Authentication to QI failed");

			closesocket(qi_sd);
			send_ans(clnt_sd, HTTP_401);

			log2tray("Authentication error, check UID and Password");
			continue;
			}
		else if (!$ASCLEN(&req.sid) &&  !(1 & qi_req(qi_sd, req.cid, STMQR$REQ_STARTCID, &req.vtid, &req.udata, &gourl)) )
			{
			$LOG(STS$K_INFO, "Error Start CID=%d", req.cid);

			closesocket(qi_sd);
			send_ans(clnt_sd, HTTP_403);

			log2tray("CID=%d is not accessible, try later", req.cid );
			continue;
			}

		if ( cids_cnt > MAXCIDS )
			{
			$LOG(STS$K_ERROR, "Failed to start agent, process count limit %d", MAXCIDS);

			closesocket(qi_sd);
			send_ans(clnt_sd, HTTP_403);
			continue;
			}

		/* So, at this point we has been approved to serve stream/movie request
		 * for the consumer.
		 * Prepare CID information for adding to list of CIDs
		 */
		memset(&cid_info, 0, sizeof(cid_info));
		cid_info.state	= 1;
		cid_info.cid	= req.cid;
		cid_info.qi_sd	= qi_sd;
		cid_info.qi_ip	= req.qi_ip;

		/*
		* Start STM-Agent process
		*/
		EnterCriticalSection(&proc_hnd_lock);

		if ( !(1 & (status = start_agent(&hProc, clnt_sd, req.cid, remote, req.req_type, req.start_pos))) )
			{
			LeaveCriticalSection(&proc_hnd_lock);

			exit_flag = $LOG(STS$K_FATAL, "Start Agent process failure");					

			closesocket(qi_sd);
			send_ans(clnt_sd, HTTP_500);
			continue;
			}

		cids_tbl[cids_cnt] = cid_info;
		proc_hnd[cids_cnt] = hProc;
		cids_cnt++;

		LeaveCriticalSection(&proc_hnd_lock);

		/*
		 * Create shared socket for Downloader
		 */
		if ( !$ASCLEN(&req.sid) && (WSADuplicateSocket(qi_sd, stm_dldr_pid, &cid_info.wsa_proto_info) == SOCKET_ERROR) )
			{
			$LOG(STS$K_ERROR, "WSADuplicateSocket failure : %d", WSAGetLastError());
			TerminateProcess(hProc, STS$K_SUCCESS);

			send_ans(clnt_sd, HTTP_500);		
			continue;
			}

		$IFTRACE(trace, __TFAC__ "Sent 'start downloading' CID=%d (%d bytes)", req.cid, cid_sz);		
		EnterCriticalSection(&crsec_dloader);	
		WriteFile(stm_dldr_ctl, &cid_info, cid_sz, (LPDWORD)&status, NULL);
		LeaveCriticalSection(&crsec_dloader);	

		if ( status != cid_sz )		
			exit_flag = $LOG(STS$K_FATAL, "Writing CID=%d to Named pipe failure (%d bytes) : %d", req.cid, status, GetLastError());			

		/* So we can show balloon!!!	*/
		if ( !$ASCLEN(&req.sid) )
			{
			if ( $ASCLEN(&gourl) )
				log2tray("Start streaming CID=%d (%.*s)", req.cid, $ASC(&gourl));
			else	log2tray("Start streaming CID=%d", req.cid);
			}


		/*
		** We reach this point in successfull processed request,
		** prevent bumping the Hypervisor by requests ...
		*/
		Sleep(1* 1000);
		closesocket(clnt_sd);
		___delay = 0;
		}

	log2tray("NoxBit PeerAgent stopped");

	WaitForSingleObject(monitor_tid, 5000);

	CloseHandle(stm_dldr_ctl);
	CloseHandle(hJob);		

	closesocket(sock);

	DeleteCriticalSection(&crsec_dloader);
	DeleteCriticalSection(&proc_hnd_lock);

	ExitProcess(exit_flag);
}

