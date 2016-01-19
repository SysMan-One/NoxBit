/*
 * ++
 *
 *  ENVIRONMENT: MS Windows
 *
 *  ABSTRACT: STM-Agent module: contains implementation of process which 
 *				read files in dir and send stream to client
 *
 *  AUTHOR: Artem R. Laishev
 *
 *  CREATION DATE: 03-NOV-2015
 *
 *  MODIFICATION HISTORY:
 *		
 *	01-DEC-2015	ARL	Fixed bug, when received notify by ReadDirectoryChanges which was not interested,
 *				referred to infinity DO/While loop, because dwOffset was not increased 
 *				(scan_dir() -> added statemenet "dwOffset += pInfo->NextEntryOffset" before continie in compare notify with cid)
 *	08-DEC-2015	ARL	Added Event for stopping Agent if no stream files was in dir after specified time (exit on timeout) 
 *	08-DEC-2015	ARL	Fixed bug with high CPU usage (scan_dir() -> added statemenet "dwOffset += pInfo->NextEntryOffset" before continue in checking notify type:
 *				pInfo->Action != (FILE_ACTION_MODIFIED)
 *	10-DEC-2015	ARL	Fixed bug with few times open one file after receiving notifies about writing file (scan_dir() function)
 *	15-DEC-2015	ARL	Files sequence checking moved after trying to open file ( inside if CreateFile(FILE_SHARE_READ) )
 *	18-DEC-2015	ARL	'Do/While' loop of processing ReadDirectoryChangesW notifies changed to 'For' loop
 *
 * --
 */
#include	<stdio.h>
#include	<stdlib.h>
#include	<string.h>
#include	<WinSock2.h>

/*
 * Defines and includes for enable extend trace and logging
 */
//#define		__TRACE__		/* Enable $TRACE facility macro			*/
#define		__FAC__	"AGENT"			/* Enable empty FAC prefix			*/
#define		__TFAC__ "AGENT "		/* Special prefix for $TRACE			*/
#include	"StarLet.h"			/* Trace and logging utils			*/
#define		STMS_K_MAXCIDLEN 64

/*
 * Declarations for use command line arguments
 */
struct	_runp					/* Configuration vector				*/
{
	ASC		cid,			/* A channel id string, used internally		*/
			dir;			/* A directory root to keep accumulated files	*/
	int		trace,			/* Produce extensible diagnostic output		*/
			chan;			/* Descriptor of I/O network channel		*/

}
runp =
{
		{$ASCINI("MatchTV")},
		{$ASCINI("d:\\zz\\vcache")},
		1,
		-1
};

OPTS optstbl [] =
{
	{$ASCINI("cid"),	&runp.cid,	sizeof(runp.cid.sts),	OPTS$K_STR},
	{$ASCINI("dir"),	&runp.dir,	sizeof(runp.dir.sts),	OPTS$K_STR},
	{$ASCINI("trace"),	&runp.trace,	sizeof(runp.trace),	OPTS$K_OPT},
	{$ASCINI("chan"),	&runp.chan,	sizeof(runp.trace),	OPTS$K_INT},
	OPTS_NULL
};

const int optslen = sizeof(optstbl) / sizeof(optstbl[0]);

const char _usage [] =
{
	"STM-Agent	<options list>\n"
	"  options:	-dir		- where were store temp files\n"
//	"		-cid		- for internal use\n"
	"		-trace		- additional tracing\n"
	"example:	-dir=C:\\temp -trace=1\n"


};

/*
 * Header of answer which will be sent to client
 */
static const char ans[] = {	/*"HTTP/1.1 200 OK\r\n"
				"Version: HTTP/1.1\r\n"
				"Content-Type: application/octet-stream\r\n"
				"\r\n"*/

				"HTTP/1.1 200 OK\r\n"
				"Version: HTTP/1.1\r\n"
				"Content-Type: application/octet-stream\r\n"
				"Accept-Ranges: bytes\r\n"
				"Server: StarLet-TV/Peer-Agent/X.01/Build at " __DATE__ " " __TIME__ "\r\n"
				"\r\n"

				/*"HTTP/1.1 200 OK\r\n"
				"Server: nginx\r\n"
				"Date: Tue, 22 Dec 2015 16:04:20 GMT\r\n"
				"Content-Type: video/mp2t\r\n"
				"Content-Length: 35305648\r\n"
				"Last-Modified: Tue, 22 Dec 2015 16:03:56 GMT\r\n"
				"Connection: keep-alive\r\n"
				"ETag: \"5679746c-169678\"\r\n"
				"Accept-Ranges: bytes\r\n"
				"\r\n"*/
			  };

DWORD	pid;					/* pid of process				*/
char	content_id[STMS_K_MAXCIDLEN];		/* content_id					*/

int	exit_flag;				/* Global 'stop working' flag			*/
HANDLE	hRDCEvent;				/* Event for ReadDirectoryChangesW timeout	*/


#define	IOBUFSZ		4096			/* A size of single buffer			*/
#define	IOBUFCNT	4096			/* A total number of buffers			*/
#define NBUFCNT		128			/* A total number of network output buffers	*/
#define	IOTMO		1000			/* I/O timeout in milliseconds			*/

struct _stm_buf					/* One item of Stream buffer			*/
{
	ENTRY	links;				/* Left, right links, used by queue macros	*/
	int	len;				/* Actual length of data in the buffer		*/
	int	ref;				/* Count of reference				*/
	char buf[IOBUFSZ];			/* Buffer itself				*/
} _stm_buf_area[IOBUFCNT];			/* We declare a static buffers area		*/

QUEUE	free_bufs = QUEUE_INITIALIZER,
	busy_bufs = QUEUE_INITIALIZER;

/* Primitives used to performs signaling */
CONDITION_VARIABLE	start_reading_sign,
			start_sending_sign;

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
 * DESCRIPTION: Read a has been opened data file by portion IOBUFSZ, fill busy buffers pool by ready to send data.
 *
 *  INPUT:
 *      hFile[in] - handle of file, which will be read
 *
 *  OUTPUT:
 *	fill busy buffers pool by ready data to send
 *
 *  RETURN VALUE:
 *      status code (See StarLet.h ->STS$K Codes)
 *
 *--
 */
int read_stream(HANDLE hFile)
{
int	status = 0, count;
DWORD	dTimeout = IOTMO;
struct _stm_buf	*sbuf;
CRITICAL_SECTION read_crsec;

	InitializeCriticalSection (&read_crsec);

	while ( !exit_flag )
	{
		/*
		 * Wait and get any free buffer
		 */
		while ( $REMQHEAD(&free_bufs, &sbuf, &count) != SS$_NORMAL )
		{
			//TODO $REMQHEAD error checking

			/*
			 * Start waiting any free buffer
			 */
			EnterCriticalSection(&read_crsec);
			status = SleepConditionVariableCS(&start_reading_sign, &read_crsec, dTimeout);
			LeaveCriticalSection(&read_crsec);

			if ( !status && ((status = GetLastError()) != ERROR_TIMEOUT) )
			{
				status = $LOG(STS$K_ERROR, "SleepConditionVariableCS() -> %d", status);
				break;
			}
			else if ( status != ERROR_TIMEOUT )
				$TRACE(__TFAC__ "[%d/%s] : Wake-up on 'start READing!!!' signal", pid, $ASCPTR(&runp.cid));
		}

		/*
		 * Try to read a next portion into the buffer
		 */
		if ( !ReadFile(hFile, sbuf->buf, IOBUFSZ, &sbuf->len, NULL) )		
		{
			$INSQHEAD(&free_bufs, sbuf, &count);
			status = $LOG(STS$K_ERROR, "[%d/%s] : ReadFile() error : %d", pid, $ASCPTR(&runp.cid), GetLastError());
			break;
		}
		else if ( !sbuf->len ) /* EOF ? Return buffer into the pool */
		{
			$INSQHEAD(&free_bufs, sbuf, &count);
			status = STS$K_SUCCESS;
			break;
		}
		else /* Data read, copy to busy buffers pool */
		{
			if ( (status = $INSQTAIL(&busy_bufs, sbuf, &count)) != SS$_NORMAL )
			{
				status = $LOG(STS$K_ERROR, "[%d/%s] : Insert to busy buffers pool error : %d", pid, $ASCPTR(&runp.cid), status);
				break;
			}

			/*
			 * Number of busy buffers is 12.5% / 25% / 50% / 75% / 100%
			 */			
			if ( (count == IOBUFCNT/8) || (count == IOBUFCNT/4) || (count == IOBUFCNT/2) || (count == (IOBUFCNT - IOBUFCNT/4)) || (count == (IOBUFCNT-1)) )
			{
				WakeConditionVariable(&start_sending_sign);
				$TRACE(__TFAC__ "[%d/%s] : Start SENDing!!! Ready buffers count = %d", pid, $ASCPTR(&runp.cid), count);
			}
		}
	}
	return status;
}


/*
 *++
 *
 * DESCRIPTION:
 *      Read files in specified directory and sent in to stream buffer
 *          (Processed in separate thread)
 *
 *  INPUT:
 *      arg[in] - pointer to the name of the directory, contains files, corresponding content_id
 *
 *  OUTPUT:
 *	NONE
 *
 *  RETURN VALUE:
 *      always NULL
 *
 *--
 */
DWORD WINAPI scan_dir (void *arg)
{	
char    *dirname = (char*)arg, fname[MAX_PATH] = {0}, PathMask[MAX_PATH], Buffer[1024 * 128], 
	FileName[MAX_PATH] = {0}, prevFile[MAX_PATH] = {0}, buf[32], *cp;
int	length, fd, wd, status = 0, i, fseq = 0, nextOffset = 0;
WIN32_FIND_DATA fspec, fspec2 = {0};	
FILE_NOTIFY_INFORMATION* pInfo = NULL;
HANDLE	hFile, hDir;
DWORD	BytesReturned, dwOffset = 0;

	$LOG(STS$K_SUCCESS, "[%d/%s] : Starting scanning thread for '%s' ...", pid, $ASCPTR(&runp.cid), $ASCPTR(&runp.dir));

	/*
	 * Make a directory specification (construct files filter)
	 */
	memset(&PathMask, 0 , sizeof(PathMask));
	sprintf(PathMask, "%s\\%s*.dat", dirname, $ASCPTR(&runp.cid));

	/*
	 * Scan given directory for *.dat files ...
	 */
	if ( INVALID_HANDLE_VALUE == (hFile = FindFirstFile(PathMask, &fspec)) && ((status = GetLastError()) != ERROR_FILE_NOT_FOUND) ) 
		return $LOG(exit_flag = STS$K_ERROR, "[%d/%s] : FindFirstFile('%s') failure : %d", pid, $ASCPTR(&runp.cid), dirname, status);
		
	/* 
	 * Looking for a latest stream file for the <CID> 
	 */
	for (status = 1; hFile != INVALID_HANDLE_VALUE && status; status = FindNextFile(hFile, &fspec))
	{
		/* 
		 * Is the current file oldest then previous ? 
		 */
		if ( CompareFileTime(&fspec.ftLastWriteTime, &fspec2.ftLastWriteTime) == -1 )
			continue;

		/*
		 * Store status block of the current file
		 */
		fspec2 = fspec;
		sprintf(fname, "%s\\%s", dirname, fspec2.cFileName);
	}

	/*
	 * Open latest file in directory
	 */
	if ( fname[0] )
	{		
		if ( (hFile = CreateFile(fname, GENERIC_READ, FILE_SHARE_READ, NULL, OPEN_EXISTING, 0, NULL)) != INVALID_HANDLE_VALUE )
		{
			if ( cp = strstr(fname, "---") )
			{
				if ( sscanf(cp, "---%10[^\n.]", buf) )
					fseq = atoi(buf);

				$LOG(STS$K_INFO, "[%d/%s] : '%s', Seq. No = %d", pid, $ASCPTR(&runp.cid), fname, fseq);
			}

			$LOG(STS$K_INFO, "[%d/%s] : Start transfering '%s'", pid, $ASCPTR(&runp.cid),  fname);
			SetEvent(hRDCEvent);

			if ( read_stream(hFile) == STS$K_ERROR )
				$LOG(STS$K_ERROR, "[%d/%s] : Error while reading from file '%s' : %d", pid, $ASCPTR(&runp.cid), fname, GetLastError());

			CloseHandle(hFile);
			$LOG(STS$K_INFO, "[%d/%s] : Transfering '%s' finished", pid, $ASCPTR(&runp.cid), fname);
			$LOG(STS$K_INFO, "[%d/%s] : Waiting new file...", pid,  $ASCPTR(&runp.cid));
		}
		else if ( (status = GetLastError()) != ERROR_SHARING_VIOLATION )
			$LOG(STS$K_ERROR, "[%d/%s] : Opening file '%s' failure : %d", pid, $ASCPTR(&runp.cid), fname, status);
	}

	/*
	 * Now we will wait new files via WINAPI notify mechanism
	 * For realize it we need to open target dir with flag FILE_LIST_DIRECTORY 
	 * and wait notifications by using ReadDirectoryChanges(...)
	 */
	if ( (hDir = CreateFile(dirname, FILE_LIST_DIRECTORY, FILE_SHARE_READ | FILE_SHARE_WRITE, NULL, OPEN_EXISTING, FILE_FLAG_BACKUP_SEMANTICS, NULL)) == INVALID_HANDLE_VALUE )  
		exit_flag = $LOG(STS$K_FATAL, "CreateFile('%s') : %d", dirname, GetLastError());	

	/*
	 * Wait new files via notify mechanism
	 */
	while ( !exit_flag )
	{
		if ( !ReadDirectoryChangesW(hDir, &Buffer, sizeof(Buffer), FALSE, FILE_NOTIFY_CHANGE_LAST_WRITE, &BytesReturned, NULL, NULL) )
		{
			exit_flag = $LOG(STS$K_FATAL, "ReadDirectoryChangesW('%s') failure -> %d", dirname, GetLastError());
			continue;
		}

		for (dwOffset = nextOffset = 0; !nextOffset; dwOffset += pInfo->NextEntryOffset)
		{		 
			pInfo = (FILE_NOTIFY_INFORMATION*)&Buffer[dwOffset];
			nextOffset = (pInfo->NextEntryOffset == 0);

			if ( pInfo->Action != (FILE_ACTION_MODIFIED) )
				continue;

			/*
			 * ReadDirectoryChangesW processes filenames in Unicode. We will convert them to a TCHAR format...			
			 */
			WideCharToMultiByte(CP_ACP, 0, pInfo->FileName, pInfo->FileNameLength, FileName, sizeof(FileName)/sizeof(char), NULL, NULL);
			FileName[pInfo->FileNameLength/2] = 0;

			/*
			 * Skip files with another content_id`s and any types exclude *.dat
			 */
			if ( !strstr(FileName, ".dat") || strnicmp(FileName, $ASCPTR(&runp.cid), $ASCLEN(&runp.cid)) || !strcmp(FileName, prevFile) )
				continue;

			/*
			 * Received notify is wanted - Signal Event for prevent destroy this thread
			 */			
			$TRACE(__TFAC__ "[%d/%s] : Received notify about file '%s'", pid,  $ASCPTR(&runp.cid), FileName);

			/*
			 * Open next file in directory
			 */
			sprintf(fname, "%s\\%s", dirname, FileName);			
			if ( (hFile = CreateFile(fname, GENERIC_READ, FILE_SHARE_READ, NULL, OPEN_EXISTING, 0, NULL)) != INVALID_HANDLE_VALUE )
			{
				strcpy(prevFile, FileName);
				SetEvent(hRDCEvent);

				if ( cp = strstr(FileName, "---") )
				{
					if ( sscanf(cp, "---%10[^\n.]", buf) )
					{
						$LOG(STS$K_INFO, "[%d/%s] : Current Seq. No = %d, new Seq. No = %s", pid, $ASCPTR(&runp.cid), fseq, buf);

						if ( fseq > atoi(buf) )
						{
							$LOG (STS$K_ERROR, "[%d/%s] : '%s' out of sequence (expected > %u)", pid, $ASCPTR(&runp.cid), buf, fseq);
							CloseHandle(hFile);
							continue;
						}
						else fseq = atoi(buf);
					}
				}	

				/*
				 *  Reading file to stream buffer
				 */
				$LOG(STS$K_INFO, "[%d/%s] : Start transfering '%s'", pid, $ASCPTR(&runp.cid),  fname);
				if ( read_stream(hFile) == STS$K_ERROR )
					$LOG(STS$K_ERROR, "[%d/%s] : Reading from file '%s' failure : %d", pid, $ASCPTR(&runp.cid), fname, GetLastError());

				CloseHandle(hFile);
				$LOG(STS$K_INFO, "[%d/%s] : Transfering '%s' finished", pid, $ASCPTR(&runp.cid), fname);
				$LOG(STS$K_INFO, "[%d/%s] : Waiting new file...", pid,  $ASCPTR(&runp.cid));
			}
			else if ( (status = GetLastError()) != ERROR_SHARING_VIOLATION )
				$LOG(STS$K_ERROR, "[%d/%s] : Opening file '%s' failure : %d", pid, $ASCPTR(&runp.cid), fname, status);
		} 
	}

	return exit_flag = $LOG(STS$K_INFO, "[%d/%s] : Scanning thread for '%s' was stopped, status = %d, exit_flag = %d",
							pid, $ASCPTR(&runp.cid), dirname, status, exit_flag);
}


/*
 *++
 *
 *  DESCRIPTION:
 *	Sending stream chunks from stream buffer to terminals
 *      (Processed in separate thread)
 *
 *  INPUT:
 *	arg[in] - pointer to socket descriptor of client 
 *
 *  OUTPUT:
 *	NONE
 *
 *  RETURN VALUE:
 *      NONE
 *
 *--
 */
DWORD WINAPI send_stream(void *arg)
{
int status = 0, count, i, client_sock = *(int*)arg;
DWORD dTimeout = IOTMO;
CRITICAL_SECTION send_crsec;
struct _stm_buf	*sbuf;

	$LOG(STS$K_SUCCESS, "[%d/%s] : Start sending video data on net I/O chan=%d ...", pid, $ASCPTR(&runp.cid), client_sock);
	InitializeCriticalSection(&send_crsec);

	/*
	 * Send HTTP's header of answer to client
	 */
	if ( (status = send(client_sock, ans, sizeof(ans), 0)) != sizeof(ans) )
	{
		exit_flag = $LOG(STS$K_ERROR, "[%d/%s] : Error while sending answer header to client : %d", pid, $ASCPTR(&runp.cid), GetLastError());
		closesocket(client_sock);
		return exit_flag;
	}

	/*
	 * Start sending video stream
	 */
	while ( !exit_flag )
	{
		/*
		 * Wait and get chunk/portion of data from stream buffer
		 */
		while ( ($REMQHEAD(&busy_bufs, &sbuf, &count) != SS$_NORMAL) && !exit_flag )
		{
			//TODO $REMQHEAD error checking

			/*
			 * Start waiting for any busy buffer
			 */
			EnterCriticalSection(&send_crsec);
			status = SleepConditionVariableCS(&start_sending_sign, &send_crsec, dTimeout);
			LeaveCriticalSection(&send_crsec);

			if ( !status && ((status = GetLastError()) != ERROR_TIMEOUT) )
			{
				exit_flag = $LOG(STS$K_ERROR, "SleepConditionVariableCS() -> %d", status);
				break;
			}
			else if ( status != ERROR_TIMEOUT )
				$TRACE(__TFAC__ "[%d/%s] : Wake-up on 'start SENDing' signal", pid, $ASCPTR(&runp.cid));
		}

		/*
		 * Send portion to terminal
		 */
		if ( sbuf->len != (status = send(client_sock, sbuf->buf, sbuf->len, 0)) )
		{
			exit_flag = (/*( GetLastError() == WSAECONNRESET ) ?*/
				/*$LOG(STS$K_SUCCESS, "[%d/%s] : Stream sending aborted : %d", pid, $ASCPTR(&runp.cid), GetLastError()) :*/
				$LOG(STS$K_ERROR,   "[%d/%s] : Stream sending stopped, error code: %d", pid, $ASCPTR(&runp.cid), GetLastError()));
		}

		/*
		 * Return buffer to free buffers pool
		 */
		if ( (status = $INSQTAIL(&free_bufs, sbuf, &count)) != SS$_NORMAL )
		{
			status = $LOG(STS$K_ERROR, "[%d/%s] : Insert to busy buffers pool error : %d", pid, $ASCPTR(&runp.cid), status);
			break;
		}

		/*
		 * Number of free buffers 100% / 90% / 75% / 50% - send signal
		 */
		if ( (count == (IOBUFCNT - 1)) || (count == (IOBUFCNT-IOBUFCNT/10)) || (count == (IOBUFCNT-IOBUFCNT/4)) || (count == IOBUFCNT/2) )
		{
			WakeConditionVariable(&start_reading_sign);
			$TRACE(__TFAC__ "[%d/%s] : Start READing!!! Ready buffers count = %d", pid, $ASCPTR(&runp.cid), count);
		}
	}

	exit_flag = 1;
	SetEvent(hRDCEvent);
	return $LOG(STS$K_INFO, "[%d/%s] : Streaming thread %d was stopped, status = %d, exit_flag = %d",
		pid, $ASCPTR(&runp.cid), client_sock, status, exit_flag);	
}


/*
 * Main function: start scanning and streaming threads
 */
int main (int argc, char *argv[])
{
int count, status, i;
HANDLE scan_tid, strm_tid;
WSADATA WsaData;

	pid = GetCurrentProcessId();

	/*
	 * Parse arguments
	 */
	if ( argc < 2 )
		return usage();

	/*
	 * Process command line arguments
	 */
	__starlet$getparams(argc, argv, optstbl);

	$LOG(STS$K_INFO, "Starting agent, PID = %d, net I/O chan = %d, CID[0:%u] = '%.*s'", pid, runp.chan, $ASCLEN(&runp.cid), $ASC(&runp.cid));

	/*
	 * Create Event for ReadDirectoryChangesW
	 */
	if ( (hRDCEvent = CreateEvent(NULL, FALSE, FALSE, NULL)) == NULL )
		return $LOG(STS$K_FATAL, "CreateEvent() failure -> %d", GetLastError());

	/*
	 * Initialize WSA
	 */
	if ( WSAStartup(MAKEWORD(2, 2), &WsaData) != NO_ERROR )
		return $LOG(STS$K_FATAL, "WSAStartup(2.2) :  %d", GetLastError());
	$TRACE(__TFAC__ "WSAStartup(2.2) : SUCCESS");	

	/*
	 * Free buffer pool pre initialization
	 */
	InitializeSRWLock(&free_bufs.lock);
	exit_flag = 0;
	for (i = 0; i < IOBUFCNT; i++)
		$INSQTAIL(&free_bufs, &_stm_buf_area[i], &count);
	
	/*
	 * Start dir scanning thread
	 */
	if ( (scan_tid = CreateThread(NULL, 0, scan_dir, (void*)$ASCPTR(&runp.dir), 0, NULL)) == NULL )
	{
		closesocket(runp.chan);
		return $LOG(STS$K_ERROR, "[%d/%s] : Creation streaming thread was failed : %d", pid, $ASCPTR(&runp.cid), GetLastError());
	}

	/*
	 * Start streaming thread
	 */
	if ( (strm_tid = CreateThread(NULL, 0, send_stream, (void*)&runp.chan, 0, NULL)) == NULL )
	{
		closesocket(runp.chan);
		return $LOG(STS$K_ERROR, "[%d/%s] : Creation streaming thread was failed : %d", pid, $ASCPTR(&runp.cid), GetLastError());
	}
	
	/*
	 * Monitor scan_dir thread and terminate it no stream files in dir after specified time (exit on timeout) 
	 */
	while ( !exit_flag )
	{
		status = WaitForSingleObject(hRDCEvent, 300000);

		if ( status == WAIT_TIMEOUT )
		{
			TerminateThread(scan_tid, 0);
			exit_flag = $LOG(STS$K_ERROR, "Waiting stream files timeout, aborting...");
		}
		else if ( status == WAIT_FAILED )
			$LOG(STS$K_ERROR, "WaitForSingleObject() failed -> %d", GetLastError());
	}

	WaitForSingleObject(strm_tid, 300);
	TerminateThread(scan_tid, 0);
	WaitForSingleObject(scan_tid, 300);

	closesocket(runp.chan);
	CloseHandle(hRDCEvent);
	exit(STS$K_SUCCESS);
}



