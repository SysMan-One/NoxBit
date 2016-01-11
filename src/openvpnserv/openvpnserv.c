/*
 *  OpenVPN -- An application to securely tunnel IP networks
 *             over a single TCP/UDP port, with support for SSL/TLS-based
 *             session authentication and key exchange,
 *             packet encryption, packet authentication, and
 *             packet compression.
 *
 *  Copyright (C) 2002-2010 OpenVPN Technologies, Inc. <sales@openvpn.net>
 *
 *  This program is free software; you can redistribute it and/or modify
 *  it under the terms of the GNU General Public License version 2
 *  as published by the Free Software Foundation.
 *
 *  This program is distributed in the hope that it will be useful,
 *  but WITHOUT ANY WARRANTY; without even the implied warranty of
 *  MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the
 *  GNU General Public License for more details.
 *
 *  You should have received a copy of the GNU General Public License
 *  along with this program (see the file COPYING included with this
 *  distribution); if not, write to the Free Software Foundation, Inc.,
 *  59 Temple Place, Suite 330, Boston, MA  02111-1307  USA
 */

/*
 * This program allows one or more OpenVPN processes to be started
 * as a service.  To build, you must get the service sample from the
 * Platform SDK and replace Simple.c with this file.
 *
 * You should also apply service.patch to
 * service.c and service.h from the Platform SDK service sample.
 *
 * This code is designed to be built with the mingw compiler.
 *
 *  Modification history:
 *	27-JUL-2015	RRL	Added check & restart has been crashed process functionality.
 *	29-JUL-2015	RRL	Removed debug and unusefull stuff.
 *	30-JUL-2015	RRL	TIMOUT - an interval of checking alive processes ...
 */

#ifdef HAVE_CONFIG_H
#include	"config.h"
#elif defined(_MSC_VER)
#include	"config-msvc.h"
#endif
#include	<windows.h>
#include	<stdlib.h>
#include	<stdio.h>
#include	<stdarg.h>
#include	<process.h>
#include	"service.h"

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

#define	TIMEOUT	(15*1000)	/* Interval in milliseconds of alive process checking	*/

typedef	struct pcb {
		STARTUPINFO	start_info;
	PROCESS_INFORMATION	proc_info;
struct security_attributes	sa;
		char		command_line[MAX_PATH], log_fspec[MAX_PATH];
	} PCB;

/* Global array to keep live processes information	*/
PCB	pcb[128];
const unsigned	maxproc = sizeof(pcb) / sizeof(pcb[0]);

/*
 * This event is initially created in the non-signaled
 * state.  It will transition to the signaled state when
 * we have received a terminate signal from the Service
 * Control Manager which will cause an asynchronous call
 * of ServiceStop below.
 */
#define EXIT_EVENT_NAME PACKAGE "_exit_1"

/*
 * Which registry key in HKLM should
 * we get config info from?
 */
#define REG_KEY "SOFTWARE\\" PACKAGE_NAME

/*
** Globals
*/
static HANDLE exit_event = NULL;
DWORD priority = NORMAL_PRIORITY_CLASS;
unsigned append = 0;
char exe_path[MAX_PATH] , config_dir[MAX_PATH] , log_dir[MAX_PATH];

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
           openvpn_snprintf (x_msg, sizeof(x_msg), __VA_ARGS__);      \
           AddToMessageLog ((flags), x_msg); \
        }

/* get a registry string */
#define QUERY_REG_STRING(name, data) \
  { \
    len = sizeof (data); \
    status = RegQueryValueEx(openvpn_key, name, NULL, &type, data, &len); \
    if (status != ERROR_SUCCESS || type != REG_SZ) \
      { \
        SetLastError (status); \
        MSG (M_SYSERR, error_format_str, name); \
	RegCloseKey (openvpn_key); \
	goto finish; \
      } \
  }

/* get a registry string */
#define QUERY_REG_DWORD(name, data) \
  { \
    len = sizeof (DWORD); \
    status = RegQueryValueEx(openvpn_key, name, NULL, &type, (LPBYTE)&data, &len); \
    if (status != ERROR_SUCCESS || type != REG_DWORD || len != sizeof (DWORD)) \
      { \
        SetLastError (status); \
        MSG (M_SYSERR, error_format_dword, name); \
	RegCloseKey (openvpn_key); \
	goto finish; \
      } \
  }

#define SHOW_PARM(name, value, format)	MSG(M_INFO, "[%s\\%u]  " #name " = " format, __FUNCTION__, __LINE__, (value))
#define SHOW_STR(var)			SHOW_PARM(var, (var ? var : "UNDEF(NULL)"), "'%s'")
#define SHOW_INT(var)			SHOW_PARM(var, var, "%d") 

/*
 * This is necessary due to certain buggy implementations of snprintf,
 * that don't guarantee null termination for size > 0.
 * (copied from ../buffer.c, line 217)
 * (git: 100644 blob e2f8caab0a5b2a870092c6cd508a1a50c21c3ba3	buffer.c)
 */

int openvpn_snprintf(char *str, size_t size, const char *format, ...)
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

void	close_if_open (HANDLE h)
{
	if ( h )
		CloseHandle (h);
}

int	match (const WIN32_FIND_DATA *find, const char *ext)
{
size_t i;

	if ( find->dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY )
		return false;

	if ( !strlen (ext) )
		return true;

	i = strlen (find->cFileName) - strlen (ext) - 1;

	if (i < 1)
		return false;

	return find->cFileName[i] == '.' && !_stricmp (find->cFileName + i + 1, ext);
}

/*
 *  Description:
 *	Modify the extension on a filename.
 *
 *  Inputs:
 *	src:	A source filespec, ASCIZ
 *	ext:	A new extension to be replace/add into the new file specefication.
 *
 *  Outputs:
 *	dst:	A destination filespec, ASCIZ
 *
 *  Return:
 *	true
 *
 */
int	modext (const char *src, const char *ext, char *dst)
{
char *cp;

	if ( cp = strrchr(src, '.') )
		{
		/* We found a dot at end of string */
		strncpy(dst, src, cp - src);
		strcpy(dst + (cp - src), ext);
		}
	else	{
		/* There is a file w/o '.ext', so we just add 'ext' at end of string. */
		strcpy(dst, src);
		strcat(dst, ext);
		}

	return	true;
}

int	start_vpn_instances	(PCB *pcb, int maxinstance)
{
int	i;
HANDLE	log_handle;
DWORD	exit_code = 0;

	for (i = 0; i < maxinstance; i++)
		{
		/*
		** If it is not a firsty start - check firstly that process has not be started 
		*/
		if ( pcb[i].proc_info.dwProcessId && pcb[i].proc_info.dwThreadId )
			{
			if ( GetExitCodeProcess(pcb[i].proc_info.hProcess, &exit_code) )
				{
				if ( exit_code == STILL_ACTIVE )
					continue;

				MSG(M_SYSERR, "OpenVPN instance has stoped, exe='%s', cmdline='%s', exit_code=0x%x(%d)",
						exe_path, pcb[i].command_line, exit_code, exit_code);
				}
			else	{
				MSG(M_SYSERR, "Non-exist process, exe='%s', cmdline='%s', dir='%s', pid=0x%x, tid=0x%x",
					exe_path, pcb[i].command_line, config_dir, pcb[i].proc_info.dwProcessId, pcb[i].proc_info.dwThreadId);

				continue;
				}
			}

		MSG(M_INFO, "Starting OpenVPN instance process , exe='%s', cmdline='%s', dir='%s'", exe_path, pcb[i].command_line, config_dir);
		
		/*
		** Open logfile as stdout/stderr for soon-to-be-spawned subprocess
		*/
		log_handle = CreateFile (pcb[i].log_fspec, GENERIC_WRITE, FILE_SHARE_READ, &pcb[i].sa.sa,
			   append ? OPEN_ALWAYS : CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, NULL);

		if ( log_handle == INVALID_HANDLE_VALUE )
			{
			MSG (M_SYSERR, "Cannot open logfile: %s", pcb[i].log_fspec);
			continue;
			}

		/*
		** Append to logfile - set file pointer to EOF
		*/
		if ( append &&  (SetFilePointer (log_handle, 0, NULL, FILE_END) == INVALID_SET_FILE_POINTER) )
			{
			MSG (M_SYSERR, "Cannot seek to end of logfile: %s", pcb[i].log_fspec);
			CloseHandle (log_handle);
			continue;
			}

		/*
		** Update SYS$OUPUT/SYS$ERROR ...
		*/
		pcb[i].start_info.hStdOutput = pcb[i].start_info.hStdError = log_handle;

		/*
		** Create an OpenVPN instance process for one config file
		*/
		if ( !CreateProcess(exe_path, pcb[i].command_line, NULL, NULL, TRUE, priority | CREATE_NEW_CONSOLE,
				NULL, config_dir, &pcb[i].start_info, &pcb[i].proc_info))
			{
			CloseHandle (log_handle);
			MSG (M_SYSERR, "CreateProcess failed, exe='%s', cmdline='%s', dir='%s'", exe_path, pcb[i].command_line, config_dir);
			continue;
			}

		MSG(M_INFO, "Created process , exe='%s', cmdline='%s', dir='%s', pid=0x%x, tid=0x%x",
			exe_path, pcb[i].command_line, config_dir, pcb[i].proc_info.dwProcessId, pcb[i].proc_info.dwThreadId);

		/*
		** Close unneeded handles,
		** try to prevent race if we close logfile   handle before child process DUPs
		*/
		Sleep (1000);
		if ( !CloseHandle (log_handle) )
			MSG (M_SYSERR, "CloseHandle failed");
		}


	return	1;	/* SS$_NORMAL	*/
}

VOID ServiceStart (DWORD dwArgc, LPTSTR *lpszArgv)
{
unsigned i, status, pcbmax;
DWORD	len, type;
char ext_string[16] , priority_string[64], append_string[2], find_string[MAX_PATH], log_file[MAX_PATH],
	error_format_str[] = "Error querying registry key of type REG_SZ: HKLM\\" REG_KEY "\\%s",
	error_format_dword[] = "Error querying registry key of type REG_DWORD: HKLM\\" REG_KEY "\\%s";
HKEY openvpn_key;
WIN32_FIND_DATA find_obj;
HANDLE find_handle;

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
	* Read info from registry in key HKLM\SOFTWARE\OpenVPN
	*/
	if ( ERROR_SUCCESS != (status = RegOpenKeyEx( HKEY_LOCAL_MACHINE, REG_KEY, 0, KEY_READ, &openvpn_key)) )
		{
		SetLastError (status);
		MSG (M_SYSERR, "Registry key 'HKLM\\" REG_KEY "' not found");
		goto finish;
		}

	QUERY_REG_STRING ("exe_path", exe_path);	/* get path to openvpn.exe */
	QUERY_REG_STRING ("config_dir", config_dir);	/* get path to configuration directory */
	QUERY_REG_STRING ("config_ext", ext_string);	/* get extension on configuration files */
	QUERY_REG_STRING ("log_dir", log_dir);		/* get path to log directory */
	QUERY_REG_STRING ("priority", priority_string);	/* get priority for spawned OpenVPN subprocesses */
	QUERY_REG_STRING ("log_append", append_string);	/* should we truncate or append to logfile? */

	RegCloseKey (openvpn_key);

	/* set process priority */
	if ( !_stricmp (priority_string, "IDLE_PRIORITY_CLASS") )
		priority = IDLE_PRIORITY_CLASS;
	else if ( !_stricmp (priority_string, "BELOW_NORMAL_PRIORITY_CLASS") )
		priority = BELOW_NORMAL_PRIORITY_CLASS;
	else if ( !_stricmp (priority_string, "NORMAL_PRIORITY_CLASS") )
		priority = NORMAL_PRIORITY_CLASS;
	else if ( !_stricmp (priority_string, "ABOVE_NORMAL_PRIORITY_CLASS") )
		priority = ABOVE_NORMAL_PRIORITY_CLASS;
	else if ( !_stricmp (priority_string, "HIGH_PRIORITY_CLASS") )
		priority = HIGH_PRIORITY_CLASS;
	else	{
		MSG (M_ERR, "Unknown priority name: '%s'", priority_string);
		goto finish;
		}
	
	append = (append_string[0] == '1');	/* set log file append/truncate flag */

	/*
	* Instantiate an OpenVPN process for each configuration file found.
	*/
	openvpn_snprintf (find_string, MAX_PATH, "%s\\*.%s", config_dir, ext_string);

	if ( INVALID_HANDLE_VALUE == (find_handle = FindFirstFile (find_string, &find_obj)) )
		{
		MSG (M_ERR, "Cannot get configuration file list using: '%s'", find_string);
		goto finish;
		}

	/*
	* Scan in loop configuration directory for config files and start OpenVPN instance
	*/
	memset( pcb, 0, sizeof(pcb) );

	for (pcbmax = i = 0; (find_handle != INVALID_HANDLE_VALUE) && (i < maxproc);)
		{
		if ( !ReportStatusToSCMgr(SERVICE_START_PENDING, NO_ERROR, 3000) )
			{
			MSG (M_ERR, "ReportStatusToSCMgr #3 failed");
			FindClose (find_handle);
			goto finish;
			}

		/* does file have the correct type and extension? */
		if ( match (&find_obj, ext_string) )
			{ /* get log file pathname */
			if ( !modext (find_obj.cFileName, ".log", log_file) )
				{
				MSG (M_ERR, "Cannot construct logfile name based on: '%s'", find_obj.cFileName);
				FindClose (find_handle);
				goto finish;
				}

			openvpn_snprintf (pcb[i].log_fspec, MAX_PATH, "%s\\%s", log_dir, log_file);

			/* construct command line */
			openvpn_snprintf (pcb[i].command_line, MAX_PATH, PACKAGE " --service %s 1 --config \"%s\"",
				EXIT_EVENT_NAME, find_obj.cFileName);

			/* Make security attributes struct for logfile handle so it can be inherited. */
			if ( !init_security_attributes_allow_all (&pcb[i].sa) )
				{
				MSG (M_SYSERR, "InitializeSecurityDescriptor 'start_" PACKAGE "' failed");
				goto finish;
				}

			/* fill in STARTUPINFO struct */
			GetStartupInfo(&pcb[i].start_info);
			pcb[i].start_info.cb = sizeof(STARTUPINFO);
			pcb[i].start_info.dwFlags = STARTF_USESTDHANDLES|STARTF_USESHOWWINDOW;
			pcb[i].start_info.wShowWindow = SW_HIDE;
			pcb[i].start_info.hStdInput = GetStdHandle(STD_INPUT_HANDLE); 

			i++;
			}

		if ( !FindNextFile (find_handle, &find_obj) )
			break;

		}

	FindClose (find_handle);

	/*
	** We have prepared startup information for OpenVPN instance process,
	** so got to starting ....
	*/
	start_vpn_instances(pcb, pcbmax = i );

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

		start_vpn_instances(pcb, pcbmax);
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