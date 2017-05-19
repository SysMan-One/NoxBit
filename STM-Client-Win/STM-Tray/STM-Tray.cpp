#define	__MODULE__	"STM-TRAY"

/*
**++
**  Abstract: STM-Tray Control Program - is supposed to be started by STM-Service process at first time to
**	perform a control function over STM-Service and NoxBit Perr Agent configuration properties like: UID, Password
**	and so on ...
**
**  Author: Mark Zitnik (See SysTrayDemo kit)
**
**  Creation date: 31-OCT-2016
**
**  Modification history:
**	31-OCT-2016	RRL	Stole code, some cleaning, changed according our needs.
**	 1-NOV-2016	RRL	Replaced calling the "STM-Service -start, -stop" by using Win32 API services.
**	 2-NOV-2016	RRL	Added a check to prevent muptiple instances of the processes;
**				added 'Clear Cache' functionality to remove chunck's files.
**	 8-NOV-2016	RRL	Added checking for running STM-Service.exe and disallow "Start" option in this case;
**				retreive a version information from registry.
**	17-NOV-2016	RRL	Added a dialog box to change UID and Password;
**				added Restart as Stop/Start actine there is need;
**	18-NOV-2016	RRL	Fixed a problem during Stop/Sart (1056 and 1062) by adding delay between start and stop.
**	 2-DEC-2016	RRL	SysMan's Day!!! Fixed a bug with garbage characters at end of 'Password' stored in the registry.
**	17-MAR-2017	RRL	Moved actual validation and credentials updating to external;
**				removed or disabled unused stuff;
**				added message box "You already have the latest version of NoxBit".
**	18-MAR-2017	RRL	Correct exit from "Set UID, Password" dialog when do not need change anything.
**
**	 6-APR-2017	RRL	Added show as tray notification of messages incoming from STM-processes through named pipe.
**
**	10-APR-2017	RRL	Replaced display messages MessageBox() with show_ballon();
**				changed show_balloon() to use existen nidApp.
**
**	19-MAY-2017	RRL	Added dialog for setting limits.
**--
*/

#define _WIN32_IE	_WIN32_IE_IE70

#include	"stdafx.h"
#include	"STM-Tray.h"
#include	<stdio.h>

#include	"StarLet.h"

#define	MAX_LOADSTRING		100
#define	WM_USER_SHELLICON	WM_USER + 1
#define WM_USER_SHOWBALLOON	WM_USER + 135

// Global Variables:
HINSTANCE hInst;				// current instance
NOTIFYICONDATA nidApp;
HMENU hPopMenu;
TCHAR	szTitle[MAX_LOADSTRING],		// The title bar text
	szWindowClass[MAX_LOADSTRING],		// the main window class name
	szApplicationToolTip[MAX_LOADSTRING];	// the main window class name
BOOL bDisable = FALSE;				// keep application state

HWND hWnd;


// Forward declarations of functions included in this code module:
ATOM			MyRegisterClass(HINSTANCE hInstance);
BOOL			InitInstance(HINSTANCE, int);
LRESULT CALLBACK	WndProc(HWND, UINT, WPARAM, LPARAM);
INT_PTR CALLBACK	About(HWND, UINT, WPARAM, LPARAM);

char	srv_path[MAX_PATH] = "STM-Service.exe", 	/* To keep a full path name to the STM-Service */
	update_path [MAX_PATH] = "noxbit-update.exe", 
	log_fspec[MAX_PATH];

int	restart = 0;		/* Global restart flag	*/

const char	svc_name [] = "NoxBitService",
		mtx_name [] = "Global\\STM-Tray.exe",
		svc_mtx_name [] = "Global\\NoxBit STM-Service",
		trace_mtx_name [] = "Global\\NoxBit Trace=ON",
		tray_pipe_name []  = "\\\\.\\pipe\\tray-pipe";	/* A pipe to receive messages from STM-	*/

HANDLE	log_handle = NULL,
	tray_pipe_hnd;		/* A hand of the STM-Tray's pipe			*/

#define	TIMEOUT	(7 * 1000)
#define	BUFSIZE	1024		/* Size of buffer in Named Pipe				*/

/*
 * Which registry key in HKLM should we get config info from?
 */
#define REG_KEY "SOFTWARE\\NoxBit"
#define	REG_UID	"UserName"
#define	REG_PWD	"Password"

/*
**
*/
int	getreg_string (HKEY  key, LPCSTR name, LPBYTE out, LPDWORD outlen)
{
DWORD	type = 0,

	status = RegQueryValueEx(key, name, NULL, &type, out, outlen);

	if ( status != ERROR_SUCCESS || (type != REG_SZ) )
		{
		SetLastError (status);
		$LOG(STS$K_ERROR, "Error querying registry key of type REG_SZ: HKLM\\" REG_KEY "\\%s, errno = %d", name, GetLastError());
		}

	return	status;
}

/*
** Description: Start process. If waitflag is set - then wait when child has been started will be end,
**	obtain and return exit code of the child process.
**
**  Input:
**
**	prog:	an program name, path to executable and so on ...
**	arg:	a string with arguments
**	waitflag: a flag to wait when child will ben end
**	rc:	an exit/return code of the has been started child
**
**  Output:
**
**	NONE.
**
**  Return:
**	Condition code.
**
*/
int	_do_exec	(char *prog, char *arg, int waitflag, int *rc)
{
STARTUPINFO si;
PROCESS_INFORMATION pi; 
int	status;

	memset(&si, 0, sizeof(si));
	memset(&pi, 0, sizeof(pi));

	if ( !CreateProcess( (LPTSTR)prog, arg, NULL, NULL, FALSE, NORMAL_PRIORITY_CLASS, NULL, NULL, &si, &pi) )
		return $LOG(STS$K_FATAL, "CreateProcess('%s', '%s') : %d", prog, arg ? arg : "", status = GetLastError());

	$LOG(STS$K_FATAL, "CreateProcess('%s', '%s') : %d", prog, arg ? arg : "", status = GetLastError());

	if ( waitflag )
		{
		/*
		** Wait until child process exits, get exit code
		*/
		WaitForSingleObject(pi.hProcess, INFINITE );

		GetExitCodeProcess(pi.hProcess, (LPDWORD) rc);
		}

	/*
	** Close process and thread handles. 
	*/
	CloseHandle( pi.hProcess );
	CloseHandle( pi.hThread );

	return	SS$_NORMAL;
}

/*
 *
 *  DESCRIPTION:
 *      Remove old *.dat/*.torrent files
 *
 *  INPUT:
 *	NONE
 *
 *  OUTPUT:
 *	NONE
 *
 *  RETURN VALUE:
 *	NONE
 *
 */
int	_do_clearcache	(void)
{
int	status;
char	buf[MAX_PATH], FileMask[MAX_PATH] = "%TEMP%\\vcache\\*.*" ,
	dir[MAX_PATH] = "vcache", *tmp;
WIN32_FIND_DATAA fspec;
HANDLE hFind;

	/*
	 * Get %TEMP%/%TMP% variable environment path if exist or create local folder
	 */
	if ( (tmp = getenv("TEMP")) || (tmp = getenv("TMP")) )
		sprintf(dir, "%s" __PATH_SEPARATOR_S "vcache", tmp);

	sprintf(FileMask, "%s" __PATH_SEPARATOR_S "*---*.*", dir);

	if ( (hFind = FindFirstFile(FileMask, &fspec)) != INVALID_HANDLE_VALUE ) 
		{
		do	{
			/*
			 * Construct a full file specification
			 */
			sprintf(buf, "%s" __PATH_SEPARATOR_S "%s", dir, fspec.cFileName);

			if ( !DeleteFile(buf) && (ERROR_SHARING_VIOLATION != (status = GetLastError())) )
				$LOG (STS$K_ERROR, "DeleteFile('%s') : errno = %d", buf, status);
			}
		while ( FindNextFile(hFind, &fspec) );
		}
	else if ( GetLastError() != ERROR_FILE_NOT_FOUND) 
		return $LOG(STS$K_ERROR, "FindFirstFile('%s') failure : %d", $ASCPTR(&dir), GetLastError());

	FindClose(hFind);
	return STS$K_SUCCESS;
}


int	_do_start	(void)
{
SC_HANDLE SCManager, Service;

	if ( !(SCManager = OpenSCManager(NULL, NULL, SC_MANAGER_ALL_ACCESS)) )
		$LOG(STS$K_FATAL, "OpenSCManager() -> %d", GetLastError());

	if ( !(Service = OpenService(SCManager, svc_name, SERVICE_ALL_ACCESS)) )
		$LOG(STS$K_FATAL, "OpenSCManager(%s) -> %d", svc_name, GetLastError());

	if ( !StartService(Service, 0, 0) )
		$LOG(STS$K_FATAL, "StartService(%s, 0, 0) -> %d", svc_name, GetLastError());

	CloseServiceHandle(Service);
	CloseServiceHandle(SCManager);

	return	SS$_NORMAL;
}


int	_do_stop	(void)
{
SC_HANDLE SCManager, Service;
SERVICE_STATUS service_status;

	if ( !(SCManager = OpenSCManager(NULL, NULL, SC_MANAGER_ALL_ACCESS)) )
		return	$LOG(STS$K_FATAL, "OpenSCManager() -> %d", GetLastError());

	if ( !(Service = OpenService(SCManager, svc_name, SERVICE_ALL_ACCESS)) )
		$LOG(STS$K_FATAL, "OpenSCManager(%s) -> %d", svc_name, GetLastError());

	if ( !ControlService(Service, SERVICE_CONTROL_STOP, &service_status) )
		$LOG(STS$K_FATAL, "ControlService(SERVICE_CONTROL_STOP, %s) -> %d", svc_name, GetLastError());

	CloseServiceHandle(Service);
	CloseServiceHandle(SCManager);

	return	SS$_NORMAL;
}

int	_do_restart	(void)
{
SC_HANDLE SCManager, Service;
SERVICE_STATUS service_status;

	if ( !(SCManager = OpenSCManager(NULL, NULL, SC_MANAGER_ALL_ACCESS)) )
		return	$LOG(STS$K_FATAL, "OpenSCManager() -> %d", GetLastError());

	if ( !(Service = OpenService(SCManager, svc_name, SERVICE_ALL_ACCESS)) )
		$LOG(STS$K_FATAL, "OpenSCManager(%s) -> %d", svc_name, GetLastError());

	if ( !ControlService(Service, SERVICE_CONTROL_STOP, &service_status) )
		$LOG(STS$K_FATAL, "ControlService(SERVICE_CONTROL_STOP, %s) -> %d", svc_name, GetLastError());

	Sleep(3 * 1000);

	if ( !StartService(Service, 0, 0) )
		$LOG(STS$K_FATAL, "StartService(%s, 0, 0) -> %d", svc_name, GetLastError());

	CloseServiceHandle(Service);
	CloseServiceHandle(SCManager);

	return	SS$_NORMAL;
}

/*
*   Description: read data from the pipe, display tray notification.
*
*
*/
DWORD	show_balloon	(
		TCHAR* szInfoTitle,
		TCHAR* szInfo
			)
{
DWORD status, buflen = 0;
char	buf[BUFSIZE];

	if ( szInfoTitle && szInfo )
		{
		strcpy(nidApp.szInfo, szInfo);
		}
	else	{
		/* read data from the pipe */
		if ( !(status = ReadFile(tray_pipe_hnd, &buf, sizeof(buf), &buflen, NULL)) )		
			$LOG(STS$K_FATAL, "Reading from Named Pipe failure, errno = %d", status = GetLastError());

		DisconnectNamedPipe(tray_pipe_hnd);

		strncpy(nidApp.szInfo, buf, buflen);
		}

	nidApp.uTimeout = 3500;
	nidApp.dwInfoFlags |= NIIF_INFO | NIIF_USER;
	nidApp.uFlags |= NIF_INFO | NIF_ICON;

	Shell_NotifyIcon(NIM_MODIFY, &nidApp);

	return	SS$_NORMAL;
}

/*
*
*  Description: Initalize a pipe to accept messages, watching messages and posting WM_USER_SHOWBALOON.
*
*  Input:	NONE
*  Output:	NONE
*
*  Returns:	Condition status.
*
*/
DWORD WINAPI	pipe_reader (void *arg)
{
UNREFERENCED_PARAMETER(arg);
DWORD status = 0;

	/*
	* Open named pipe for get new Content Id
	*/
	/*
	 * Create named pipe for sending content_id`s to STM-Downloader
	 */		
	if ( (tray_pipe_hnd = CreateNamedPipe(tray_pipe_name, PIPE_ACCESS_INBOUND, PIPE_TYPE_MESSAGE | PIPE_READMODE_MESSAGE | PIPE_WAIT,
			33, BUFSIZE, BUFSIZE, 3*1000, NULL)) == INVALID_HANDLE_VALUE )
		return $LOG(STS$K_FATAL, "Named pipe '%.*s' creation failed : %d", tray_pipe_name, status = GetLastError());

#if 0
	if ( (tray_pipe_hnd = CreateFile(tray_pipe_name, GENERIC_READ, 0, NULL, OPEN_EXISTING, 0, NULL)) == INVALID_HANDLE_VALUE )          
		return $LOG(STS$K_FATAL, "Cannot open Named pipe  '%.*s' : %d", tray_pipe_name, status = GetLastError());
#endif

	/*
	** Main loop: wait for ready data to be read from the  pipe, generate WM_USER_SHOWBALOON
	*/
	for (status = 0; ; status = 0 )
		{
		if ( ConnectNamedPipe(tray_pipe_hnd, NULL) )
			{
			if ( PeekNamedPipe(tray_pipe_hnd, NULL, 0, NULL, &status, NULL) && status )
				PostMessage(hWnd, WM_USER_SHOWBALLOON, 0 , 0);
			}

		Sleep ( 300 );
		}

	return	SS$_NORMAL;
}



/*
**
*/
int APIENTRY _tWinMain	(
		HINSTANCE hInstance, 
                HINSTANCE hPrevInstance, 
		LPTSTR    lpCmdLine, 
		int       nCmdShow
			)
{
UNREFERENCED_PARAMETER(hPrevInstance);
UNREFERENCED_PARAMETER(lpCmdLine);
MSG	msg;
HACCEL	hAccelTable;
char	buf[MAX_PATH + 1], *cp;
HANDLE	hMutex, pipe_reader_tid;
int	status;

	/* We are alone ?	*/
	if ( !(hMutex = CreateMutex (NULL, TRUE, mtx_name)) )
		$LOG(STS$K_FATAL, "CreateMutex (%s) -> %d", mtx_name, status = GetLastError());
	else if ( GetLastError() == ERROR_ALREADY_EXISTS ) 
		{
		CloseHandle(hMutex);
		return	$LOG(STS$K_INFO, "CreateMutex (%s) -> %d", mtx_name, status = GetLastError());
		}

	/* Get a path where we has been executed	*/
	GetModuleFileName(0, buf, MAX_PATH);

	if ( cp = strrchr(buf, '\\') )
		*cp = '\0';
	else	buf[0] = '\0';

#if _DEBUG
	strcpy(buf, "C:\\Program Files\\NoxBit");

	/* Log file ...					*/
	if ( (cp = getenv("USERPROFILE")) )
		{
		strcpy(log_fspec, cp);
		strcat(log_fspec, "\\NoxBit-PeerAgent.log");
		}
	else	strcpy(log_fspec, "%USERPROFILE%\\NoxBit-PeerAgent.log");

	status = __starlet$setlogfile(log_fspec);
#endif

	sprintf(srv_path, "%s\\%s", buf, "STM-Service.exe");
	sprintf(update_path, "%s\\%s", buf, "noxbit-update.exe");

	// Initialize global strings
	LoadString(hInstance, IDS_APP_TITLE, szTitle, MAX_LOADSTRING);
	LoadString(hInstance, IDC_STMTRAY, szWindowClass, MAX_LOADSTRING);
	
	MyRegisterClass(hInstance);

	// Perform application initialization:
	if (!InitInstance (hInstance, nCmdShow))
		{
		$LOG(STS$K_FATAL, "InitInstance () -> %d", GetLastError());
		return FALSE;
		}

	hAccelTable = LoadAccelerators(hInstance, MAKEINTRESOURCE(IDC_STMTRAY));


	/* Start thread to watching messages from STM-processes being sent to the STM-Try pipe */
	if ( (pipe_reader_tid = CreateThread(NULL, 0, (LPTHREAD_START_ROUTINE) pipe_reader, NULL, 0, NULL)) == NULL )
		return $LOG(STS$K_FATAL, "Starting process monitor failure : %d", GetLastError());

	/*
	** Main message loop
	*/
	while ( GetMessage(&msg, NULL, 0, 0) )
		{
		if ( !TranslateAccelerator(msg.hwnd, hAccelTable, &msg) )
			{
			TranslateMessage(&msg);
			DispatchMessage(&msg);
			}
		}

	return (int) msg.wParam;
}



//
//  FUNCTION: MyRegisterClass()
//
//  PURPOSE: Registers the window class.
//
//  COMMENTS:
//
//    This function and its usage are only necessary if you want this code
//    to be compatible with Win32 systems prior to the 'RegisterClassEx'
//    function that was added to Windows 95. It is important to call this function
//    so that the application will get 'well formed' small icons associated
//    with it.
//
ATOM MyRegisterClass(HINSTANCE hInstance)
{
WNDCLASSEX wcex;

	wcex.cbSize = sizeof(WNDCLASSEX);

	wcex.style		= CS_HREDRAW | CS_VREDRAW;
	wcex.lpfnWndProc	= WndProc;
	wcex.cbClsExtra		= 0;
	wcex.cbWndExtra		= 0;
	wcex.hInstance		= hInstance;
	wcex.hIcon		= LoadIcon(hInstance, MAKEINTRESOURCE(IDI_STMTRAY));
	wcex.hCursor		= LoadCursor(NULL, IDC_ARROW);
	wcex.hbrBackground	= (HBRUSH)(COLOR_WINDOW+1);
	wcex.lpszMenuName	= MAKEINTRESOURCE(IDC_STMTRAY);
	wcex.lpszClassName	= szWindowClass;
	wcex.hIconSm		= LoadIcon(wcex.hInstance, MAKEINTRESOURCE(IDI_SMALL));

	return RegisterClassEx(&wcex);
}

//
//   FUNCTION: InitInstance(HINSTANCE, int)
//
//   PURPOSE: Saves instance handle and creates main window
//
//   COMMENTS:
//
//        In this function, we save the instance handle in a global variable and
//        create and display the main program window.
//
BOOL InitInstance(HINSTANCE hInstance, int nCmdShow)
{
HICON hMainIcon;

	hInst = hInstance; // Store instance handle in our global variable

	if ( !(hWnd = CreateWindow(szWindowClass, szTitle, WS_OVERLAPPEDWINDOW, 
			CW_USEDEFAULT, 0, CW_USEDEFAULT, 0, NULL, NULL, hInstance, NULL)) )
		{
		$LOG(STS$K_FATAL, "CreateWindow () -> %d", GetLastError());
		return FALSE;
		}


	hMainIcon = LoadIcon(hInstance, (LPCTSTR)MAKEINTRESOURCE(IDI_STMTRAY)); 

	nidApp.cbSize	= sizeof(NOTIFYICONDATA); /* sizeof the struct in bytes	*/
	nidApp.hWnd	= (HWND) hWnd;		/* handle of the window which will process this app. messages	*/
	nidApp.uID	= IDI_STMTRAY;		/* ID of the icon that will appear in the system tray		*/
	nidApp.uFlags	= NIF_ICON | NIF_MESSAGE | NIF_TIP; /* ORing of all the flags				*/
	nidApp.hIcon	= hMainIcon;		/* handle of the Icon to be displayed, obtained from LoadIcon	*/
	nidApp.uCallbackMessage = WM_USER_SHELLICON; 

	LoadString(hInstance, IDS_APPTOOLTIP, nidApp.szTip, MAX_LOADSTRING);

	Shell_NotifyIcon(NIM_ADD, &nidApp); 

	return TRUE;
}

void	Init()
{
	
	// user defined message that will be sent as the notification message to the Window Procedure 
}


void	__About()
{
char	sts[32] = {0}, buf[255];
DWORD	len = sizeof(sts);
HKEY	stms_key;

	if ( !RegOpenKeyEx( HKEY_LOCAL_MACHINE, REG_KEY, 0, KEY_READ, &stms_key) )
		{
		getreg_string(stms_key, "Version", (LPBYTE) sts, (LPDWORD) &len);
		RegCloseKey (stms_key);
		}

	sprintf(buf, "NoxBit Peer Agent, Version: %.*s", len, sts);

	//MessageBox(NULL, _T(buf), _T("About"), MB_OK);
	show_balloon( _T("About"), _T(buf) );
}


/*
** Description: Message handler for Set UID, Password
*/
INT_PTR CALLBACK ModLogin(HWND hDlg, UINT message, WPARAM wParam, LPARAM lParam)
{
UNREFERENCED_PARAMETER(lParam);
int	status, uid = 0, ulen = 0, plen = 0;
static int olduid = 0;
char	buf[128], pass[128];
static char oldpass[128];
HKEY	stms_key;

	switch (message)
		{
		case WM_INITDIALOG:
			/* Retrieve a current UID from registry		*/
			if ( RegOpenKeyEx( HKEY_LOCAL_MACHINE, REG_KEY, 0, KEY_READ, &stms_key) )
				{
				$LOG(STS$K_ERROR, "RegOpenKeyEx() -> %d", status = GetLastError() );
				return	(INT_PTR)FALSE;
				}

			status = sizeof(olduid);
			getreg_string(stms_key, "UserName", (LPBYTE) &olduid, (LPDWORD) &status);
			sprintf(buf, "%u", olduid);

			status = sizeof(oldpass);
			getreg_string(stms_key, "Password", (LPBYTE) &oldpass, (LPDWORD) &status);

			RegCloseKey (stms_key);

			/* 'Show' first 8 characters of the the has been retreived 'Password'		*/
			oldpass[8] = '\0';
			if ( !SetDlgItemText(hDlg, IDC_UID, buf) || !SetDlgItemText(hDlg, IDC_PASSWORD, oldpass) )
				$LOG(STS$K_ERROR, "SetDlgItemText() -> %d", status = GetLastError() );

			return (INT_PTR)TRUE;

		case WM_COMMAND:
			status = restart = 0;

			if (LOWORD(wParam) == IDCANCEL)
				{
				EndDialog(hDlg, LOWORD(wParam));
				return (INT_PTR)TRUE;
				}

			if ( LOWORD(wParam) == IDOK )
				{
				if ( !(ulen = GetDlgItemText(hDlg, IDC_UID, buf, sizeof(buf))) )
					break;

				buf[ulen] = '\0';

				/* Sanity check for zero length and 999=Red Devil account	*/
				if ( 999 == (uid = atoi(buf)) )
					break;
				if ( !(plen = GetDlgItemText(hDlg, IDC_PASSWORD, pass, sizeof(pass))) )
					break;

				pass[plen] = '\0';

				if ( (uid != olduid) || (memcmp(oldpass, pass, 8)) )
					{
					char cmdline[1024];

					sprintf(cmdline, "\"%s\" -auth -login=%.*s -pass=%.*s", update_path, ulen, buf, plen, pass);
					_do_exec(update_path, cmdline, 1, &status);
					}
				else	status = 1;

				if ( !(restart = (1 & status)) )
					break;

				EndDialog(hDlg, LOWORD(wParam));
				return (INT_PTR) TRUE;
				}
  			break;
		}

	return (INT_PTR)FALSE;
}

/*
** Description: Message handler for Set UID, Password
*/
INT_PTR CALLBACK SetLimits(HWND hDlg, UINT message, WPARAM wParam, LPARAM lParam)
{
UNREFERENCED_PARAMETER(lParam);
int	status, uprate = 0, downrate = 0, maxpeers = 0;
static	int olduprate = 0, olddownrate = 0, oldmaxpeers = 0;
char	buf[128], tuprate[32] = {0}, tdownrate[32] = {0}, tmaxpeers[32] = {0};
HKEY	stms_key;

	switch (message)
	{
	case WM_INITDIALOG:
		/* Retrieve a current Up/Down Rates from registry		*/
		if ( RegOpenKeyEx( HKEY_LOCAL_MACHINE, REG_KEY, 0, KEY_READ, &stms_key) )
			{
			$LOG(STS$K_ERROR, "RegOpenKeyEx() -> %d", status = GetLastError() );
			return	(INT_PTR)FALSE;
			}

		status = sizeof(uprate);
		getreg_string(stms_key, "uprate", (LPBYTE) &olduprate, (LPDWORD) &status);
		if ( status && olduprate )
			sprintf(tuprate, "%d", olduprate);

		status = sizeof(downrate);
		getreg_string(stms_key, "downrate", (LPBYTE) &olddownrate, (LPDWORD) &status);
		if ( status && olddownrate)
			sprintf(tdownrate, "%d", olddownrate);

		status = sizeof(oldmaxpeers);
		getreg_string(stms_key, "maxpeers", (LPBYTE) &oldmaxpeers, (LPDWORD) &status);
		if ( status && oldmaxpeers)
			sprintf(tmaxpeers, "%d", oldmaxpeers);

		RegCloseKey (stms_key);

		if ( !SetDlgItemText(hDlg, IDC_UPRATE, tuprate) || !SetDlgItemText(hDlg, IDC_DOWNRATE, tdownrate)
				|| !SetDlgItemText(hDlg, IDC_MAXPEERS, tmaxpeers) )
			$LOG(STS$K_ERROR, "SetDlgItemText() -> %d", status = GetLastError() );

		return (INT_PTR)TRUE;

	case WM_COMMAND:
		status = restart = 0;

		if (LOWORD(wParam) == IDCANCEL)
			{
			EndDialog(hDlg, LOWORD(wParam));
			return (INT_PTR)TRUE;
			}

		if ( LOWORD(wParam) == IDOK )
			{
			if ( (status = GetDlgItemText(hDlg, IDC_UPRATE, buf, sizeof(buf))) )
				{
				buf[status] = '\0';
				uprate = atoi(buf);
				}

			if ( (status = GetDlgItemText(hDlg, IDC_DOWNRATE, buf, sizeof(buf))) )
				{
				buf[status] = '\0';
				downrate = atoi(buf);
				}

			if ( !(status = GetDlgItemText(hDlg, IDC_MAXPEERS, buf, sizeof(buf))) )
				{
				buf[status] = '\0';
				maxpeers = atoi(buf);
				}

			if ( (olduprate != uprate) || (olddownrate != downrate) || (oldmaxpeers != maxpeers) )
				{
				if ( ERROR_SUCCESS != (status = RegOpenKeyEx(HKEY_LOCAL_MACHINE, REG_KEY, 0, KEY_SET_VALUE, &stms_key)) )
					$LOG(STS$K_ERROR, "Registry key 'HKLM\\" REG_KEY "' -> %d", GetLastError());

				RegSetValueEx(stms_key, "uprate", 0, REG_DWORD, (LPBYTE) &uprate, sizeof(uprate));
				RegSetValueEx(stms_key, "downrate", 0, REG_DWORD, (LPBYTE) &downrate, sizeof(downrate));
				RegSetValueEx(stms_key, "maxpeers", 0, REG_DWORD, (LPBYTE) &maxpeers, sizeof(maxpeers));

				RegCloseKey(stms_key);

				restart = 1;
				}

			EndDialog(hDlg, LOWORD(wParam));
			return (INT_PTR) TRUE;
		}
		break;
	}

	return (INT_PTR)FALSE;
}



//
//  FUNCTION: WndProc(HWND, UINT, WPARAM, LPARAM)
//
//  PURPOSE:  Processes messages for the main window.
//
//  WM_COMMAND	- process the application menu
//  WM_PAINT	- Paint the main window
//  WM_DESTROY	- post a quit message and return
//
//

HANDLE	hMutex_trc = NULL;

LRESULT CALLBACK WndProc(HWND hWnd, UINT message, WPARAM wParam, LPARAM lParam)
{
int wmId, wmEvent, running = FALSE, status;
POINT lpClickPoint;
HANDLE	hMutex = NULL;

	switch (message)
		{
		case WM_USER_SHELLICON: 
			/* systray msg callback	*/
			switch(LOWORD(lParam)) 
				{   
				case WM_RBUTTONDOWN: 
					UINT uFlag = MF_BYPOSITION|MF_STRING;

					/* Is the STM-Service.exe has been started ?	*/
					if ( hMutex = CreateMutex (NULL, TRUE, svc_mtx_name) )
						{
						if ( (status = GetLastError()) == ERROR_ALREADY_EXISTS ) 
							running = TRUE;
						}
					
					if ( (status = GetLastError()) == ERROR_ACCESS_DENIED )
						running = TRUE;

					CloseHandle(hMutex);


					GetCursorPos(&lpClickPoint);
					hPopMenu = CreatePopupMenu();
					InsertMenu(hPopMenu, 0xFFFFFFFF, MF_BYPOSITION|MF_STRING, IDM_ABOUT, _T("About"));
					InsertMenu(hPopMenu, 0xFFFFFFFF, MF_SEPARATOR, IDM_SEP, _T("SEP"));				

					/*
					if ( bDisable == TRUE )
						uFlag |= MF_GRAYED;
					*/
					if ( !running )	/* Don't display "Start" option in case of STM-Service.exe running */
						InsertMenu(hPopMenu, 0xFFFFFFFF, uFlag, IDM_START, _T("Start"));
					else	InsertMenu(hPopMenu, 0xFFFFFFFF, uFlag, IDM_STOP,  _T("Stop"));

					InsertMenu(hPopMenu, 0xFFFFFFFF, uFlag, IDM_UPDATE, _T("Check for Updates"));
					InsertMenu(hPopMenu, 0xFFFFFFFF, uFlag, IDM_MODLOGIN, _T("Set UID, Password"));

					/*
					*/
					InsertMenu(hPopMenu, 0xFFFFFFFF, MF_SEPARATOR, IDM_SEP, _T("SEP"));				

					InsertMenu(hPopMenu, 0xFFFFFFFF, uFlag, IDM_CLEARCACHE, _T("Clear Cache"));

					if ( !hMutex_trc )
						InsertMenu(hPopMenu, 0xFFFFFFFF, MF_BYPOSITION|MF_STRING, IDM_ENABLE, _T("Trace On"));									
					else	InsertMenu(hPopMenu, 0xFFFFFFFF, MF_BYPOSITION|MF_STRING, IDM_DISABLE, _T("Trace Off"));				

					InsertMenu(hPopMenu, 0xFFFFFFFF, MF_SEPARATOR, IDM_SEP, _T("SEP"));	
					InsertMenu(hPopMenu, 0xFFFFFFFF, MF_BYPOSITION|MF_STRING, IDM_LIMITS, _T("Set Limits"));									

					/*
					*/
					InsertMenu(hPopMenu, 0xFFFFFFFF, MF_SEPARATOR, IDM_SEP, _T("SEP"));	
					InsertMenu(hPopMenu, 0xFFFFFFFF, MF_BYPOSITION|MF_STRING, IDM_EXIT, _T("Exit"));
									
					SetForegroundWindow(hWnd);
					TrackPopupMenu(hPopMenu, TPM_LEFTALIGN|TPM_LEFTBUTTON|TPM_BOTTOMALIGN, lpClickPoint.x, lpClickPoint.y, 0, hWnd, NULL);
					return TRUE; 

				}
			break;

		case WM_COMMAND:
			wmId    = LOWORD(wParam);
			wmEvent = HIWORD(wParam);
			// Parse the menu selections:
			switch (wmId)
				{
				case IDM_ABOUT:
					__About();
					//DialogBox(hInst, MAKEINTRESOURCE(IDD_ABOUTBOX), hWnd, About);
					break;

				case IDM_LIMITS:
					restart = 0;
					if ( IDOK == (status = DialogBox(hInst, MAKEINTRESOURCE(IDD_LIMITS), hWnd, SetLimits))  )
						{
						if ( restart )
							_do_restart();

						restart	= 0;
						}
					else	status = GetLastError();
					break;

				case IDM_MODLOGIN:
					restart = 0;
					if ( IDOK == DialogBox(hInst, MAKEINTRESOURCE(IDD_MODLOGIN), hWnd, ModLogin) )
						{
						if ( restart )
							_do_restart();

						restart	= 0;
						}
					break;


				case IDM_START:
					_do_start();
					//MessageBox(NULL, _T("NoxBit Peer Agent has been started"), _T("Start"), MB_OK);

					show_balloon(_T("Start"), _T("Starting NoxBit Peer Agent ...") );
					break;
				case IDM_STOP:
					_do_stop();
					//MessageBox(NULL, _T("NoxBit Peer Agent has been stopped"), _T("Stop"), MB_OK);

					show_balloon(_T("Stop"), _T("Stoping NoxBit Peer Agent ...") );
					break;

				case IDM_UPDATE:
					_do_exec(update_path, NULL, 1, &status);
					if ( !status )
						show_balloon(_T("Update"), _T("You already have the latest version of NoxBit") );

					/*
						MessageBox(NULL,
							_T("You already have the latest version of NoxBit"),
							_T("Check for Updates"),
							MB_OK);
					*/

					break;

				case IDM_CLEARCACHE:
					_do_clearcache();
					//MessageBox(NULL, _T("Cache has been cleared"), _T("Clear Cache"), MB_OK);

					show_balloon(_T("Stop"), _T("Cache has been cleared") );
					break;

				case IDM_DISABLE:	/* Set /TRACE=OFF	*/
					CloseHandle(hMutex_trc);
					hMutex_trc = NULL;

					_do_restart();

					//MessageBox(NULL, _T("Tracing has been switched off"), _T("Trace Off"), MB_OK);

					show_balloon(_T("Trace"), _T("Tracing has been switched off") );
					break;

				case IDM_ENABLE:	/* Set /TRACE=ON	*/
					if ( !(hMutex_trc = CreateMutex (NULL, TRUE, trace_mtx_name)) )
						{
						char sts[255];
						sprintf(sts, "Error: %d", GetLastError());
						//MessageBox(NULL, _T(sts), _T("Error Trace On"), MB_OK);

						show_balloon(_T(sts), _T("Error Trace On") );
						}
					else	{
						_do_restart();

						//MessageBox(NULL, _T("Tracing has been switched on"), _T("Trace On"), MB_OK);

						show_balloon(_T("Trace On"), _T("Tracing has been switched on") );
						}
					break;

				case IDM_EXIT:
					Shell_NotifyIcon(NIM_DELETE, &nidApp);
					DestroyWindow(hWnd);
					break;
				default:
					return DefWindowProc(hWnd, message, wParam, lParam);
				}
			break;

		case WM_USER_SHOWBALLOON:
			show_balloon( NULL, NULL);

			/*
			hdc = BeginPaint(hWnd, &ps);
			// TODO: Add any drawing code here...
			EndPaint(hWnd, &ps);
			break;*/
			break;

		case WM_PAINT:
			/*
			hdc = BeginPaint(hWnd, &ps);
			// TODO: Add any drawing code here...
			EndPaint(hWnd, &ps);
			break;*/
			break;

		case WM_DESTROY:
			PostQuitMessage(0);
			break;
		default:
			return DefWindowProc(hWnd, message, wParam, lParam);
		}

	return 0;
}


// Message handler for about box.
INT_PTR CALLBACK About(HWND hDlg, UINT message, WPARAM wParam, LPARAM lParam)
{
UNREFERENCED_PARAMETER(lParam);
char	sts[255] = {0};
DWORD	len = sizeof(sts);
HKEY	stms_key;

	if ( !RegOpenKeyEx( HKEY_LOCAL_MACHINE, REG_KEY, 0, KEY_READ, &stms_key) )
		{
		getreg_string(stms_key, "Version", (LPBYTE) sts, (LPDWORD) &len);
		RegCloseKey (stms_key);
		}

	switch (message)
		{
		case WM_INITDIALOG:
			return (INT_PTR)TRUE;

		case WM_COMMAND:
			if (LOWORD(wParam) == IDOK || LOWORD(wParam) == IDCANCEL)
				{
				EndDialog(hDlg, LOWORD(wParam));
				return (INT_PTR)TRUE;
				}
			break;
		}

	return (INT_PTR)FALSE;
}


