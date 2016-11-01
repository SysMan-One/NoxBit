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
**--
*/



#include	"stdafx.h"
#include	"STM-Tray.h"
#include	<stdio.h>

#include	"StarLet.h"

#define	MAX_LOADSTRING		100
#define	WM_USER_SHELLICON	WM_USER + 1

// Global Variables:
HINSTANCE hInst;				// current instance
NOTIFYICONDATA nidApp;
HMENU hPopMenu;
TCHAR szTitle[MAX_LOADSTRING];			// The title bar text
TCHAR szWindowClass[MAX_LOADSTRING];		// the main window class name
TCHAR szApplicationToolTip[MAX_LOADSTRING];	// the main window class name
BOOL bDisable = FALSE;				// keep application state

// Forward declarations of functions included in this code module:
ATOM			MyRegisterClass(HINSTANCE hInstance);
BOOL			InitInstance(HINSTANCE, int);
LRESULT CALLBACK	WndProc(HWND, UINT, WPARAM, LPARAM);
INT_PTR CALLBACK	About(HWND, UINT, WPARAM, LPARAM);

char	srv_path[MAX_PATH] = "STM-Service.exe", 	/* To keep a full path name to the STM-Service */
	update_path [MAX_PATH] = "noxbit-update.exe", 
	log_fspec[MAX_PATH];

const char	svc_name [] = "NoxBitService";


HANDLE	log_handle = NULL;

#define	TIMEOUT	(7 * 1000)

int	_do_exec	(char *prog, char *arg)
{
STARTUPINFO si;
PROCESS_INFORMATION pi; 
int	status;

	memset(&si, 0, sizeof(si));
	memset(&pi, 0, sizeof(pi));

	if ( !CreateProcess( (LPTSTR)prog, arg, NULL, NULL, FALSE, NORMAL_PRIORITY_CLASS, NULL, NULL, &si, &pi) )
		return $LOG(STS$K_FATAL, "CreateProcess('%s', '%s') : %d", prog, arg ? arg : "", status = GetLastError());

	$LOG(STS$K_FATAL, "CreateProcess('%s', '%s') : %d", prog, arg ? arg : "", status = GetLastError());

	return	SS$_NORMAL;
}


int	_do_start	(void)
{
SC_HANDLE SCManager, Service;

	if ( !(SCManager = OpenSCManager(NULL, NULL, SC_MANAGER_ALL_ACCESS)) )
		$LOG(STS$K_FATAL, "OpenSCManager() -> %d", GetLastError());

	if ( !(Service = OpenService(SCManager, svc_name, SERVICE_ALL_ACCESS)) )
		$LOG(STS$K_FATAL, "OpenSCManager(%s) -> %d", svc_name, GetLastError());

	if ( !StartService(Service, 0, 0) )
		$LOG(STS$K_FATAL, "StartService(Service, 0, 0) -> %d", svc_name, GetLastError());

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

int APIENTRY _tWinMain	(
		HINSTANCE hInstance, 
                HINSTANCE hPrevInstance, 
		LPTSTR    lpCmdLine, 
		int       nCmdShow
			)
{
UNREFERENCED_PARAMETER(hPrevInstance);
UNREFERENCED_PARAMETER(lpCmdLine);
MSG msg;
HACCEL hAccelTable;
char	buf[MAX_PATH + 1], *cp;
int	status;

	/* Get a path where we has been executed	*/
	GetModuleFileName(0, buf, MAX_PATH);

	if ( cp = strrchr(buf, '\\') )
		*cp = '\0';
	else	buf[0] = '\0';

	strcpy(buf, "C:\\Program Files\\NoxBit");

	sprintf(srv_path, "%s\\%s", buf, "STM-Service.exe");
	sprintf(update_path, "%s\\%s", buf, "noxbit-update.exe");


	/* Log file ...					*/
	if ( (cp = getenv("TEMP")) || (cp = getenv("TMP")) )
		{
		strcpy(log_fspec, cp);
		strcat(log_fspec, "\\STM-Tray.log");
		}
	else	strcpy(log_fspec, "%TEMP%\\STM-Tray.log");

	status = __starlet$setlogfile(log_fspec);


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

	// Main message loop:
	while (GetMessage(&msg, NULL, 0, 0))
		{
		if (!TranslateAccelerator(msg.hwnd, hAccelTable, &msg))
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
HWND hWnd;
HICON hMainIcon;

	hInst = hInstance; // Store instance handle in our global variable

	if ( !(hWnd = CreateWindow(szWindowClass, szTitle, WS_OVERLAPPEDWINDOW, 
			CW_USEDEFAULT, 0, CW_USEDEFAULT, 0, NULL, NULL, hInstance, NULL)) )
		{
		$LOG(STS$K_FATAL, "CreateWindow () -> %d", GetLastError());
		return FALSE;
		}


	hMainIcon = LoadIcon(hInstance, (LPCTSTR)MAKEINTRESOURCE(IDI_STMTRAY)); 

	nidApp.cbSize	= sizeof(NOTIFYICONDATA); // sizeof the struct in bytes 
	nidApp.hWnd	= (HWND) hWnd;		//handle of the window which will process this app. messages 
	nidApp.uID	= IDI_STMTRAY;		//ID of the icon that willl appear in the system tray 
	nidApp.uFlags	= NIF_ICON | NIF_MESSAGE | NIF_TIP; //ORing of all the flags 
	nidApp.hIcon	= hMainIcon;		// handle of the Icon to be displayed, obtained from LoadIcon 
	nidApp.uCallbackMessage = WM_USER_SHELLICON; 

	LoadString(hInstance, IDS_APPTOOLTIP, nidApp.szTip, MAX_LOADSTRING);

	Shell_NotifyIcon(NIM_ADD, &nidApp); 

	return TRUE;
}

void Init()
{
	// user defined message that will be sent as the notification message to the Window Procedure 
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
LRESULT CALLBACK WndProc(HWND hWnd, UINT message, WPARAM wParam, LPARAM lParam)
{
int wmId, wmEvent;
POINT lpClickPoint;

	switch (message)
		{
		case WM_USER_SHELLICON: 
			// systray msg callback 
			switch(LOWORD(lParam)) 
				{   
				case WM_RBUTTONDOWN: 
					UINT uFlag = MF_BYPOSITION|MF_STRING;

					GetCursorPos(&lpClickPoint);
					hPopMenu = CreatePopupMenu();
					InsertMenu(hPopMenu, 0xFFFFFFFF, MF_BYPOSITION|MF_STRING, IDM_ABOUT, _T("About"));

					if ( bDisable == TRUE )
						uFlag |= MF_GRAYED;

					InsertMenu(hPopMenu, 0xFFFFFFFF, uFlag, IDM_START, _T("Start"));
					InsertMenu(hPopMenu, 0xFFFFFFFF, uFlag, IDM_STOP, _T("Stop"));
					InsertMenu(hPopMenu, 0xFFFFFFFF, uFlag, IDM_UPDATE, _T("Check for Updates"));

					InsertMenu(hPopMenu, 0xFFFFFFFF, MF_SEPARATOR, IDM_SEP, _T("SEP"));				

					/*
					if ( bDisable == TRUE )
						InsertMenu(hPopMenu, 0xFFFFFFFF, MF_BYPOSITION|MF_STRING, IDM_ENABLE, _T("Set Trace=On"));									
					else	InsertMenu(hPopMenu, 0xFFFFFFFF, MF_BYPOSITION|MF_STRING, IDM_DISABLE, _T("Set Trace=Off"));				

					InsertMenu(hPopMenu, 0xFFFFFFFF, MF_SEPARATOR, IDM_SEP, _T("SEP"));
					*/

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
					DialogBox(hInst, MAKEINTRESOURCE(IDD_ABOUTBOX), hWnd, About);
					break;

				case IDM_START:
					_do_start();
					MessageBox(NULL, _T("NoxBit Peer Agent has been started"), _T("Start"), MB_OK);
					break;
				case IDM_STOP:
					_do_stop();
					MessageBox(NULL, _T("NoxBit Peer Agent has been stopped"), _T("Stop"), MB_OK);
					break;

				case IDM_UPDATE:
					_do_exec(update_path, NULL);
					break;

				case IDM_DISABLE:
					bDisable = TRUE;
					break;
				case IDM_ENABLE:
					bDisable = FALSE;
					break;

				case IDM_EXIT:
					Shell_NotifyIcon(NIM_DELETE, &nidApp);
					DestroyWindow(hWnd);
					break;
				default:
					return DefWindowProc(hWnd, message, wParam, lParam);
				}
			break;
			/*
		case WM_PAINT:
			hdc = BeginPaint(hWnd, &ps);
			// TODO: Add any drawing code here...
			EndPaint(hWnd, &ps);
			break;*/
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
