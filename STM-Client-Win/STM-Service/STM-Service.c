/*
 * ++
 *
 *  ENVIRONMENT: MS Windows
 *
 *  ABSTRACT: This is a Windoze's service module, supposed to be used to start and restart (if need) the STM-Hypervisor process.
 *
 *  AUTHOR: Ruslan R. Laishev
 *
 *  CREATION DATE:  3-NOV-2015
 *
 *  MODIFICATION HISTORY:
 *	26-NOV-2015	RRL	Initial coding.
 *	27-NOV-2015	RRL	Removed unused stuff.
 *	30-NOV-2015	RRL	Set service as "Autostart" during installing with "-install" command;
 *				removed stuff related to event notification of state of child process.
 *	 2-DEC-2015	RRL	Added child process termination during Stopping Service.
 *	19-APR-2016	RRL	Fixed logic bug with process termination due missing 'log_dir' key,
 *				replaced some macros with routines.     
 *      25-JUL-2016     RRL     Fixed a logic bug th in the ServiceStart();
 *                              'log_dir' changed to 'log_fspec'
 *	28-OCT-2018	RRL	Replaced "StarLet-TV" with "NoxBit"; removed unused code.
 *	 7-NOV-2016	RRL	Added global mutex initialization to help STM-Tray define that service has been started
 *				or ... not.
 *	 8-NOV-2016	RRL	Changed area scope for the mutex 'svc_name' to "Global\\NoxBit STM-Service";
 *				added a logic to start STM-Hypervisor with 'trace' option depending
 *				on "Global\\NoxBit Trace=ON";
 *--
 */

#include	<windows.h>
#include	<stdlib.h>
#include	<stdio.h>
#include	<stdarg.h>
#include	<process.h>

#include	"service.h"

#define		_CRT_SECURE_NO_WARNINGS		1

/* bool definitions */
#define bool int
#define true 1
#define false 0

/* These are new for 2000/XP, so they aren't in the mingw headers yet */
#ifndef BELOW_NORMAL_PRIORITY_CLASS
#define BELOW_NORMAL_PRIORITY_CLASS 0x00004000
#endif
#ifndef ABOVE_NORMAL_PRIORITY_CLASS
#define ABOVE_NORMAL_PRIORITY_CLASS 0x00008000
#endif

#define	TIMEOUT	(7 * 1000)	/* Interval in milliseconds of alive process checking	*/

struct security_attributes
{
	SECURITY_ATTRIBUTES sa;
	SECURITY_DESCRIPTOR sd;
} sa;

STARTUPINFO	si;
PROCESS_INFORMATION	pi;

char		command_line[MAX_PATH],
		log_fspec[MAX_PATH];
DWORD		port = 6689, gtrace = 0;
char	exe_path[MAX_PATH] = "STM-Hypervisor";
const char	svc_name [] = "Global\\NoxBit STM-Service",
		trace_mtx_name [] = "Global\\NoxBit Trace=ON";

/*
 * Which registry key in HKLM should we get config info from?
 */
#define REG_KEY "SOFTWARE\\NoxBit"

/* clear an object */
#define CLEAR(x) memset(&(x), 0, sizeof(x))

/*
 * Message handling
 */
#define M_INFO    (0)                                  /* informational */
#define M_SYSERR  (MSG_FLAGS_ERROR|MSG_FLAGS_SYS_CODE) /* error + system code */
#define M_ERR     (MSG_FLAGS_ERROR)                    /* error */

/* write error to event log */
void	log2evt (
		DWORD flags,
		LPCSTR format,
		...
		)
{
char x_msg[256];
va_list arglist;
int len = 0;

	va_start (arglist, format);
	len = vsnprintf (x_msg, sizeof(x_msg), format, arglist);
	va_end (arglist);

	x_msg[len] = '\0';

	AddToMessageLog (flags, x_msg);
}

#define SHOW_PARM(name, value, format)	log2evt(M_INFO, "[%s\\%u]  " #name " = " format, __FUNCTION__, __LINE__, (value))
#define SHOW_STR(var)			SHOW_PARM(var, (var ? var : "UNDEF(NULL)"), "'%s'")
#define SHOW_INT(var)			SHOW_PARM(var, var, "%d") 

int stms_snprintf(char *str, int size, const char *format, ...)
{
va_list arglist;
int len = -1;

	if (size)
		{
		va_start (arglist, format);
		len = vsnprintf (str, size, format, arglist);
		va_end (arglist);
		str[size - 1] = 0;
		}

	return (len >= 0 && len < size);
}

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
		log2evt(M_SYSERR, "Error querying registry key of type REG_SZ: HKLM\\" REG_KEY "\\%s", name);
		}

	return	status;
}

/*
**
*/
int	getreg_dword (HKEY  key, LPCSTR name, LPDWORD out)
{
DWORD	len = sizeof(DWORD), type = 0,
	status = RegQueryValueEx(key, name, NULL, &type, (LPBYTE) out, &len);

	if ( (status != ERROR_SUCCESS) || (type != REG_DWORD) || (len != sizeof (DWORD)) )
		{
		SetLastError (status);
		log2evt(M_SYSERR, "Error querying registry key of type REG_DWORD: HKLM\\" REG_KEY "\\%s", name);
		}

	return	status;
}

int	init_security_attributes_allow_all (struct security_attributes *obj)
{
	CLEAR (*obj);

	obj->sa.nLength = sizeof (SECURITY_ATTRIBUTES);
	obj->sa.lpSecurityDescriptor = &obj->sd;
	obj->sa.bInheritHandle = TRUE;

	if ( !InitializeSecurityDescriptor (&obj->sd, SECURITY_DESCRIPTOR_REVISION) )
		return false;

	if ( !SetSecurityDescriptorDacl (&obj->sd, TRUE, NULL, FALSE) )
		return false;

	return true;
}

HANDLE	create_event (const char *name, bool allow_all, bool initial_state, bool manual_reset)
{
struct security_attributes sa;

	if (allow_all)
		return ( !init_security_attributes_allow_all (&sa) )
			?  NULL
			: CreateEvent (&sa.sa, (BOOL)manual_reset, (BOOL)initial_state, name);

	return CreateEvent (NULL, (BOOL)manual_reset, (BOOL)initial_state, name);
}

int	start_stms_instances	(void)
{
int	i = 0;
HANDLE	log_handle = NULL;
DWORD	exit_code = 0;

	/*
	** If it is not a first start - check firstly that process has not be started 
	*/
	if ( pi.dwProcessId && pi.dwThreadId )
		{
		if ( GetExitCodeProcess(pi.hProcess, &exit_code) )
			{
			if ( exit_code == STILL_ACTIVE )
				return	1;

			log2evt(M_SYSERR, "NoxBit instance has stoped, exe='%s', cmdline='%s', exit_code=0x%x(%d)",
				exe_path, command_line, exit_code, exit_code);
			}
		else	{
			log2evt(M_SYSERR, "Non-exist process, exe='%s', cmdline='%s', pid=0x%x (%d), tid=0x%x(%d)",
				exe_path, command_line, pi.dwProcessId, pi.dwProcessId, pi.dwThreadId, pi.dwThreadId);

			return	1;
			}
		}

	log2evt(M_INFO, "Starting NoxBit instance process , exe='%s', cmdline='%s'", exe_path, command_line);
		
	/* Open logfile as stdout/stderr for soon-to-be-spawned subprocess */
	if ( gtrace && log_fspec[0] )
		{
		strcat(command_line, " -trace ");

		log_handle = CreateFile (log_fspec, GENERIC_WRITE, FILE_SHARE_READ, &sa.sa, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, NULL);

		if ( log_handle == INVALID_HANDLE_VALUE )
			log2evt(M_SYSERR, "Cannot open logfile '%s'", log_fspec); 
		else		/* Update SYS$OUPUT/SYS$ERROR ... */
			si.hStdOutput = si.hStdError = log_handle;

		}





	/*
	** Create an StarLet Streaming-system instance process
	*/
	if ( !CreateProcess(exe_path, command_line, NULL, NULL, TRUE, CREATE_NEW_CONSOLE, NULL, NULL, &si, &pi) )
		log2evt(M_SYSERR, "CreateProcess failed, exe='%s', cmdline='%s'", exe_path, command_line);
	else	log2evt(M_INFO, "Created process , exe='%s', cmdline='%s', pid=0x%x (%d), tid=0x%x(%d)",
			exe_path, command_line, pi.dwProcessId, pi.dwProcessId, pi.dwThreadId, pi.dwThreadId);

	/*
	** Close unneeded handles,
	** try to prevent race if we close logfile   handle before child process DUPs
	*/
	Sleep (1000);
	if ( log_handle && !CloseHandle (log_handle) )
		log2evt(M_SYSERR, "CloseHandle failed");

	return	1;	/* SS$_NORMAL	*/
}


VOID ServiceStart (DWORD dwArgc, LPTSTR *lpszArgv)
{
DWORD	len, status;
char *	cp, buf[MAX_PATH];
HKEY stms_key;
HANDLE	hMutex, hMutex_trc;

	/* We are alone ?	*/
	if ( !(hMutex = CreateMutex (NULL, TRUE, svc_name)) )
		log2evt(M_SYSERR, "CreateMutex (%s) -> %d", svc_name, GetLastError());
	else if ( GetLastError() == ERROR_ALREADY_EXISTS ) 
		{
		CloseHandle(hMutex);
		log2evt(M_SYSERR, "CreateMutex (%s) -> %d", svc_name, GetLastError());
		goto	finish;
		}

	/* Set /TRACE=ON ?	*/
	if ( !(hMutex_trc = CreateMutex (NULL, TRUE, trace_mtx_name)) )
		gtrace = FALSE;
	else if ( GetLastError() == ERROR_ALREADY_EXISTS ) 
		gtrace = TRUE;

	if ( (status = GetLastError()) == ERROR_ACCESS_DENIED )
		gtrace = TRUE;

	CloseHandle(hMutex_trc);



	ResetError ();

	if ( !ReportStatusToSCMgr(SERVICE_START_PENDING, NO_ERROR, 3000) )
		{
		log2evt(M_ERR, "ReportStatusToSCMgr #1 failed");
		goto	finish;
		}

	if ( !ReportStatusToSCMgr(SERVICE_START_PENDING, NO_ERROR, 3000) )
		{
		log2evt(M_ERR, "ReportStatusToSCMgr #2 failed");
		goto	finish;
		}


	GetModuleFileName(0, buf, MAX_PATH);
	log2evt(M_INFO, "GetModuleFileName() -> %s", buf);


	if ( cp = strrchr(buf, '\\') )
		*cp = '\0';
	else	buf[0] = '\0';

	log2evt(M_INFO, "Path to .exe : '%s'", buf);

#if	0
	{
	/* Start STM-Tray	*/

	exe_path[sprintf(exe_path, "%s\\%s", buf, "STM-Tray.exe")] = '\0';
	log2evt(M_INFO, "Executable filespec: '%s'", exe_path);


	/* fill in STARTUPINFO struct */
	GetStartupInfo(&si);
	si.cb = sizeof(STARTUPINFO);
	si.dwFlags = STARTF_USESTDHANDLES | STARTF_USESHOWWINDOW;
	si.wShowWindow = SW_SHOW;
	si.lpDesktop = L"WinSta0\\Default";
	si.hStdInput = GetStdHandle(STD_INPUT_HANDLE); 

	if ( !CreateProcess(exe_path, NULL, NULL, NULL, TRUE, DETACHED_PROCESS | NORMAL_PRIORITY_CLASS | CREATE_UNICODE_ENVIRONMENT, NULL, NULL, &si, &pi) )
		log2evt(M_SYSERR, "CreateProcess failed, exe='%s'", exe_path);

	}
#endif


	exe_path[sprintf(exe_path, "%s\\%s", buf, "STM-Hypervisor.exe")] = '\0';
	log2evt(M_INFO, "Executable filespec: '%s'", exe_path);

	if ( ERROR_SUCCESS != (status = RegOpenKeyEx( HKEY_LOCAL_MACHINE, REG_KEY, 0, KEY_READ, &stms_key)) )
		{
		SetLastError (status);
		log2evt(M_SYSERR, "Registry key 'HKLM\\" REG_KEY "' not found");
		}
	else	{
		len = sizeof(log_fspec);

		if ( status = getreg_string(stms_key, "log_fspec", (LPBYTE) log_fspec, &len) )
			{
			/*
			* Get %TEMP%/%TMP% variable environment path if exist or create local folder
			*/
			if ( (cp = getenv("TEMP")) || (cp = getenv("TMP")) )
				sprintf(log_fspec, "%s\\STM-Service.log", cp);
			else	log_fspec[0] = '\0';
			}
		else	log_fspec[len] = '\0';
				
		status = getreg_dword (stms_key, "port", &port);

		RegCloseKey (stms_key);
		}

	if ( !ReportStatusToSCMgr(SERVICE_START_PENDING, NO_ERROR, 3000) )
		{
		log2evt(M_ERR, "ReportStatusToSCMgr #3 failed");
		goto finish;
		}

	/* Make security attributes struct for logfile handle so it can be inherited. */
	if ( !init_security_attributes_allow_all (&sa) )
		{
		log2evt(M_SYSERR, "InitializeSecurityDescriptor  failed");
		goto finish;
		}


	/* fill in STARTUPINFO struct */
	GetStartupInfo(&si);
	si.cb = sizeof(STARTUPINFO);
	si.dwFlags = STARTF_USESTDHANDLES | STARTF_USESHOWWINDOW;
	si.wShowWindow = SW_HIDE;
	si.hStdInput = GetStdHandle(STD_INPUT_HANDLE); 

	/*
	** We have prepared startup information for STMS instance process,
	** so got to starting ....
	*/
	start_stms_instances();

	/* We are now fully started */
	if ( !ReportStatusToSCMgr(SERVICE_RUNNING, NO_ERROR, 0) )
		{
		log2evt(M_ERR, "ReportStatusToSCMgr SERVICE_RUNNING failed");
		goto finish;
		}

	/*
	* Wait for shutdown signal <TIMEOUT> seconds, check process states and restart if need and sleep again
	*/
	while (1)
		{
		if ( ( WAIT_OBJECT_0 == (status = WaitForSingleObject (pi.hProcess, TIMEOUT))) )
                        {
                        log2evt(M_INFO, "WaitForSingleObject() -> %d, %d", status, GetLastError());
                        }
		else if ( status != WAIT_TIMEOUT )
			{
			log2evt(M_ERR, "WaitForSingleObject() -> %d, %d", status, GetLastError());
			break;
			}

		start_stms_instances();
		}

finish:	
	ServiceStop ();
	CloseHandle(hMutex);
}

VOID ServiceStop()
{
DWORD	status;

	/*
	**  Send termination signal to the process, wait for exit ...
	*/
HANDLE hp = OpenProcess(PROCESS_TERMINATE, FALSE, pi.dwProcessId);

	if (hp == NULL)
		log2evt(M_SYSERR, "OpenProcess() -> %d", GetLastError());

	if ( !TerminateProcess(hp, 0) )
		log2evt(M_SYSERR, "TerminateProcess() -> %d", GetLastError());
	else if ( WAIT_OBJECT_0 == (status = WaitForSingleObject (hp, TIMEOUT)) )
		log2evt(M_ERR, "WaitForSingleObject() -> %d, %d", status, GetLastError());

	/*
	** Close process and thread handles. 
	*/
	CloseHandle( pi.hProcess );
	CloseHandle( pi.hThread );
} 