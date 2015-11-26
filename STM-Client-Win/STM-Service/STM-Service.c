/*
 *
 *  Modification history:
 *	27-JUL-2015	RRL	Added check & restart has been crashed process functionality.
 *	29-JUL-2015	RRL	Removed debug and unusefull stuff.
 *	30-JUL-2015	RRL	TIMOUT - an interval of checking alive processes ...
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

struct security_attributes
{
	SECURITY_ATTRIBUTES sa;
	SECURITY_DESCRIPTOR sd;
};

/* @RRL: a structure to keep process creation/live data, process creation context block	*/

#define	TIMEOUT	(15 * 1000)	/* Interval in milliseconds of alive process checking	*/

typedef	struct pcb {
		STARTUPINFO	start_info;
	PROCESS_INFORMATION	proc_info;
struct security_attributes	sa;
		char		command_line[MAX_PATH], log_fspec[MAX_PATH];
	} PCB;

/* Global array to keep live processes information	*/
PCB	pcb;


/*
 * This event is initially created in the non-signaled
 * state.  It will transition to the signaled state when
 * we have received a terminate signal from the Service
 * Control Manager which will cause an asynchronous call
 * of ServiceStop below.
 */
#define EXIT_EVENT_NAME "StarLet-TV_exit_1"

/*
 * Which registry key in HKLM should
 * we get config info from?
 */
#define REG_KEY "SOFTWARE\\StarLet-TV"

/*
** Globals
*/
static HANDLE exit_event = NULL;
WORD	port;
char	exe_path[MAX_PATH] = "STM-Hypervisor";

/* clear an object */
#define CLEAR(x) memset(&(x), 0, sizeof(x))

/*
 * Message handling
 */
#define M_INFO    (0)                                  /* informational */
#define M_SYSERR  (MSG_FLAGS_ERROR|MSG_FLAGS_SYS_CODE) /* error + system code */
#define M_ERR     (MSG_FLAGS_ERROR)                    /* error */

/* write error to event log */
#define MSG(flags, ...) \
        { \
           char x_msg[256]; \
           stms_snprintf (x_msg, sizeof(x_msg), __VA_ARGS__);      \
           AddToMessageLog ((flags), x_msg); \
        }

/* get a registry string */
#define QUERY_REG_STRING(name, data) \
  { \
    len = sizeof (data); \
    status = RegQueryValueEx(stms_key, name, NULL, &type, data, &len); \
    if (status != ERROR_SUCCESS || type != REG_SZ) \
      { \
        SetLastError (status); \
        MSG (M_SYSERR, error_format_str, name); \
	RegCloseKey (stms_key); \
	goto finish; \
      } \
  }

/* get a registry string */
#define QUERY_REG_DWORD(name, data) \
  { \
    len = sizeof (DWORD); \
    status = RegQueryValueEx(stms_key, name, NULL, &type, (LPBYTE)&data, &len); \
    if (status != ERROR_SUCCESS || type != REG_DWORD || len != sizeof (DWORD)) \
      { \
        SetLastError (status); \
        MSG (M_SYSERR, error_format_dword, name); \
	RegCloseKey (stms_key); \
	goto finish; \
      } \
  }

#define SHOW_PARM(name, value, format)	MSG(M_INFO, "[%s\\%u]  " #name " = " format, __FUNCTION__, __LINE__, (value))
#define SHOW_STR(var)			SHOW_PARM(var, (var ? var : "UNDEF(NULL)"), "'%s'")
#define SHOW_INT(var)			SHOW_PARM(var, var, "%d") 


int stms_snprintf(char *str, size_t size, const char *format, ...)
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


int	start_stms_instances	(PCB *pcb)
{
int	i = 0;
HANDLE	log_handle;
DWORD	exit_code = 0;

	/*
	** If it is not a first start - check firstly that process has not be started 
	*/
	if ( pcb->proc_info.dwProcessId && pcb->proc_info.dwThreadId )
		{
		if ( GetExitCodeProcess(pcb->proc_info.hProcess, &exit_code) )
			{
			if ( exit_code == STILL_ACTIVE )
				return	1;

			MSG(M_SYSERR, "StarLet-TV instance has stoped, exe='%s', cmdline='%s', exit_code=0x%x(%d)",
					exe_path, pcb->command_line, exit_code, exit_code);
			}
		else	{
			MSG(M_SYSERR, "Non-exist process, exe='%s', cmdline='%s', pid=0x%x, tid=0x%x",
				exe_path, pcb->command_line, pcb->proc_info.dwProcessId, pcb->proc_info.dwThreadId);

			return	1;
			}
		}

	MSG(M_INFO, "Starting StarLet-TV instance process , exe='%s', cmdline='%s'", exe_path, pcb->command_line);
		
	/* Open logfile as stdout/stderr for soon-to-be-spawned subprocess */
	log_handle = CreateFile (pcb->log_fspec, GENERIC_WRITE, FILE_SHARE_READ, &pcb->sa.sa, OPEN_ALWAYS, FILE_ATTRIBUTE_NORMAL, NULL);

	if ( log_handle == INVALID_HANDLE_VALUE )
		MSG (M_SYSERR, "Cannot open logfile '%s'", pcb->log_fspec); 

	/* Append to logfile - set file pointer to EOF */
	if ( SetFilePointer (log_handle, 0, NULL, FILE_END) == INVALID_SET_FILE_POINTER )
		{
		MSG (M_SYSERR, "Cannot seek to end of logfile: %s", pcb->log_fspec);
		CloseHandle (log_handle);
		}

	/* Update SYS$OUPUT/SYS$ERROR ... */
	pcb->start_info.hStdOutput = pcb->start_info.hStdError = log_handle;

	/*
	** Create an StarLet Streaming-system instance process
	*/
	if ( !CreateProcess(exe_path, pcb->command_line, NULL, NULL, TRUE, CREATE_NEW_CONSOLE, NULL, NULL, &pcb->start_info, &pcb->proc_info) )
		{
		MSG (M_SYSERR, "CreateProcess failed, exe='%s', cmdline='%s'", exe_path, pcb->command_line);
		}
	else	{
		MSG(M_INFO, "Created process , exe='%s', cmdline='%s', pid=0x%x, tid=0x%x", 
			exe_path, pcb->command_line, pcb->proc_info.dwProcessId, pcb->proc_info.dwThreadId);
		}

	/*
	** Close unneeded handles,
	** try to prevent race if we close logfile   handle before child process DUPs
	*/
	Sleep (1000);
	if ( !CloseHandle (log_handle) )
		MSG (M_SYSERR, "CloseHandle failed");

	return	1;	/* SS$_NORMAL	*/
}

VOID ServiceStart (DWORD dwArgc, LPTSTR *lpszArgv)
{
unsigned status;
DWORD	len, type, port = 0;
char	error_format_str[] = "Error querying registry key of type REG_SZ: HKLM\\" REG_KEY "\\%s",
	error_format_dword[] = "Error querying registry key of type REG_DWORD: HKLM\\" REG_KEY "\\%s",
	*cp;

HKEY stms_key;
WIN32_FIND_DATA find_obj;
char	buf[MAX_PATH];

	memset( &pcb, 0, sizeof(pcb) );
	ResetError ();

	if ( !ReportStatusToSCMgr(SERVICE_START_PENDING, NO_ERROR, 3000) )
		{
		MSG (M_ERR, "ReportStatusToSCMgr #1 failed");
		goto finish;
		}

	/*
	* Create our exit event
	*/
	if ( !(exit_event = create_event (EXIT_EVENT_NAME, false, false, true)) )
		{
		MSG (M_ERR, "CreateEvent failed");
		goto finish;
		}	

	/*
	* If exit event is already signaled, it means we were not  shut down properly.
	*/
	if ( WaitForSingleObject (exit_event, 0) != WAIT_TIMEOUT )
		{
		MSG (M_ERR, "Exit event is already signaled -- we were not shut down properly");
		goto finish;
		}

	if ( !ReportStatusToSCMgr(SERVICE_START_PENDING, NO_ERROR, 3000) )
		{
		MSG (M_ERR, "ReportStatusToSCMgr #2 failed");
		goto finish;
		}

	/*
	* Read info from registry in key HKLM\SOFTWARE\stms
	*/
	if ( (cp = getenv("TEMP")) || (cp = getenv("TMP")) )
		{
		strcpy(pcb.log_fspec, cp);
		strcat(pcb.log_fspec, "\\STMS-Service.log");
		}
	else	strcpy(pcb.log_fspec, "%TEMP%\\STM-Service.log");

	GetModuleFileName(0, buf, MAX_PATH);
	MSG (M_INFO, "GetModuleFileName() -> %s", buf);


	if ( cp = strrchr(buf, '\\') )
		*cp = '\0';
	else	buf[0] = '\0';

	MSG (M_INFO, "Exe path %s", buf);

	stms_snprintf(exe_path, MAX_PATH, "%s\\%s", buf, "STM-Hypervisor.exe");
	MSG (M_INFO, "Exe path %s", buf);


	if ( ERROR_SUCCESS != (status = RegOpenKeyEx( HKEY_LOCAL_MACHINE, REG_KEY, 0, KEY_READ, &stms_key)) )
		{
		SetLastError (status);
		MSG (M_SYSERR, "Registry key 'HKLM\\" REG_KEY "' not found");
		}
	else	{
		QUERY_REG_STRING ("log_dir", pcb.log_fspec);	/* get path to log directory */
		QUERY_REG_DWORD	("port", port);	/* get priority for spawned stms subprocesses */

		RegCloseKey (stms_key);
		}

	

	if ( !ReportStatusToSCMgr(SERVICE_START_PENDING, NO_ERROR, 3000) )
		{
		MSG (M_ERR, "ReportStatusToSCMgr #3 failed");
		goto finish;
		}


	stms_snprintf (pcb.command_line, MAX_PATH, "--service %s 1 ", EXIT_EVENT_NAME, find_obj.cFileName);

	/* Make security attributes struct for logfile handle so it can be inherited. */
	if ( !init_security_attributes_allow_all (&pcb.sa) )
		{
		MSG (M_SYSERR, "InitializeSecurityDescriptor  failed");
		goto finish;
		}

	/* fill in STARTUPINFO struct */
	GetStartupInfo(&pcb.start_info);
	pcb.start_info.cb = sizeof(STARTUPINFO);
	pcb.start_info.dwFlags = STARTF_USESTDHANDLES|STARTF_USESHOWWINDOW;
	pcb.start_info.wShowWindow = SW_HIDE;
	pcb.start_info.hStdInput = GetStdHandle(STD_INPUT_HANDLE); 

	/*
	** We have prepared startup information for stms instance process,
	** so got to starting ....
	*/
	start_stms_instances(&pcb);

	/* We are now fully started */
	if ( !ReportStatusToSCMgr(SERVICE_RUNNING, NO_ERROR, 0) )
		{
		MSG (M_ERR, "ReportStatusToSCMgr SERVICE_RUNNING failed");
		goto finish;
		}

	/*
	* Wait for shutdown signal 60 seconds, check process states and restart if need and sleep again
	*/
	while (1)
		{
		if ( ( WAIT_OBJECT_0 == (status = WaitForSingleObject (exit_event, TIMEOUT))) )
			break;

		if ( status != WAIT_TIMEOUT )
			{
			MSG (M_ERR, "Wait for shutdown signal failed");
			break;
			}

		start_stms_instances(&pcb);
		}

finish:
	ServiceStop ();

	if (exit_event)
		CloseHandle (exit_event);
}

VOID ServiceStop()
{
	if (exit_event)
		SetEvent(exit_event);
} 