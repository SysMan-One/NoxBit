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
 *		NONE	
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
#define		__TRACE__			/* Enable $TRACE facility macro			*/
#define		__FAC__	"AGENT"			/* Enable empty FAC prefix			*/
#define		__TFAC__ "AGENT "		/* Special prefix for $TRACE			*/
#include	"StarLet.h"			/* Trace and logging utils			*/
#include	"STM-RPC/STM_Reqs.h"

/*
 * Declarations for use command line arguments
 */
struct	_runparams			/* Configuration vector					*/
{
	ASC		cid,		/* A channel id string, used internally			*/
			dir;		/* A directory root to keep accumulated files		*/
	unsigned int	trace;		/* Produce extensible diagnostic output			*/
}
runparams =
{
		{$ASCINI("ch33")},
		{$ASCINI("T:\\Temp\\torrent")},
		1
};

OPTS optstbl [] =
{
	{$ASCINI("cid"),	&runparams.cid,		sizeof(runparams.cid.sts),	OPTS$K_STR},
	{$ASCINI("dir"),	&runparams.dir,		sizeof(runparams.dir.sts),	OPTS$K_STR},
	{$ASCINI("trace"),	&runparams.trace,	sizeof(runparams.trace),	OPTS$K_OPT},
	OPTS_NULL
};

const int optslen = sizeof(optstbl) / sizeof(optstbl[0]);

const char _usage [] =
{
	"STM-Agent	<options list>\n"
	"  options:	-dir		- where were store temp files\n"
//	"		-cid		- for internal use\n"
	"		-trace		- additional tracing\n"
	"example:	-dir=C:\temp -trace=1\n"


};

/*
 * Header of answer which will be sent to client
 */
static const char ans[] = {	"HTTP/1.1 200 OK\r\n"
				"Version: HTTP/1.1\r\n"
				"Content-Type: application/octet-stream\r\n"
				"\r\n"
			  };

DWORD	pid;				/* pid of process				*/
char	content_id[STMS_K_MAXCIDLEN];	/* content_id					*/

int	exit_flag;			/* Global 'stop working' flag			*/


#define	IOBUFSZ		4096		/* A size of single buffer			*/
#define	IOBUFCNT	4096		/* A total number of buffers			*/
#define NBUFCNT		128		/* A total number of network output buffers	*/
#define	IOTMO		1		/* I/O timeout in seconds			*/
#define VTTMO		300		/* Timeout for Video Terminal			*/


struct _stm_buf				/* One item of Stream buffer			*/
{
	ENTRY	links;			/* Left, right links, used by queue macros	*/
	int	len;			/* Actual length of data in the buffer		*/
	int	ref;			/* Count of reference				*/
	char buf[IOBUFSZ];		/* Buffer itself				*/
} _stm_buf_area[IOBUFCNT];		/* We declare a static buffers area		*/

QUEUE	free_bufs = QUEUE_INITIALIZER,
	busy_bufs = QUEUE_INITIALIZER;

/* Primitives used to performs signaling	*/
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
int read_stream4dat(HANDLE hFile)
{
int	status, count;
DWORD	dTimeout = IOTMO * 1000;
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
				$TRACE(__TFAC__ "[%d/%s] : Wake-up on 'start READing!!!' signal", pid, $ASCPTR(&runparams.cid));
		}

		/*
		 * Try to read a next portion into the buffer
		 */
		if ( !ReadFile(hFile, sbuf->buf, IOBUFSZ, &sbuf->len, NULL) )		
		{
			$INSQHEAD(&free_bufs, sbuf, &count);
			status = $LOG(STS$K_ERROR, "[%d/%s] : ReadFile() error : %d", pid, $ASCPTR(&runparams.cid), GetLastError());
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
				status = $LOG(STS$K_ERROR, "[%d/%s] : Insert to busy buffers pool error : %d", pid, $ASCPTR(&runparams.cid), status);
				break;
			}

			/*
			 * Number of busy buffers is 12.5% / 25% / 50% / 75% / 100%
			 */			
			if ( (++count == IOBUFCNT/8) || (count == IOBUFCNT/4) || (count == IOBUFCNT/2) || (count == (IOBUFCNT - IOBUFCNT/4)) || (count == IOBUFCNT) )
			{
				WakeConditionVariable(&start_sending_sign);
				$TRACE(__TFAC__ "[%d/%s] : Start SENDing!!! Ready buffers count  = %d", pid, $ASCPTR(&runparams.cid), count);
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
char    *dirname = (char*)arg, fname[MAX_PATH] = {0}, DirSpec[MAX_PATH], szBuffer[1024 * 128], 
	szFileName[MAX_PATH] = {0}, buf [32], *cp;
int	length, fd, wd, status = 0, i, fseq = 0;
WIN32_FIND_DATA fspec, fspec2 = {0};	
FILE_NOTIFY_INFORMATION* pInfo = NULL;
HANDLE	hNotify, hFile;
DWORD	BytesReturned, dwOffset = 0;

	$LOG(STS$K_SUCCESS, "[%d/%s] : Scanning thread for dir '%s' was started", pid, $ASCPTR(&runparams.cid), $ASCPTR(&runparams.dir));

	/*
	 * Make a directory specification (construct files filter)
	 */
	memset(&DirSpec, 0 , sizeof(DirSpec));
	sprintf(DirSpec, "%s\\*.dat", dirname);

	/*
	 * Scan given directory for *.dat files ...
	 */
	if ( INVALID_HANDLE_VALUE == (hFile = FindFirstFile(DirSpec, &fspec)) && ((status = GetLastError()) != ERROR_FILE_NOT_FOUND) ) 
		return $LOG(exit_flag = STS$K_ERROR, "[%d/%s] : FindFirstFile('%s') failure : %d", pid, $ASCPTR(&runparams.cid), dirname, status);
		
	/* 
	 * Looking for a latest stream file for the <CID> 
	 */
	do
	{
		/*
		 * Looking for <cid>*.dat files 
		 */
		if ( strnicmp(fspec.cFileName, $ASCPTR(&runparams.cid), $ASCLEN(&runparams.cid)) )
			continue;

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
	while ( FindNextFile(hFile, &fspec) );

	/*
	 * Open latest file in directory
	 */
	if ( fname[0] )
	{
		if ( cp = strstr(fname, "---") )
		{
			if ( sscanf(cp, "---%08[^\n.]", buf) )
				fseq = atoi(buf);

			$TRACE(__TFAC__ "[%d/%s] : '%s', Seq. No = %d", pid, $ASCPTR(&runparams.cid), fname, fseq);
		}

		if ( (hFile = CreateFile(fname, GENERIC_READ, FILE_SHARE_READ, NULL, OPEN_EXISTING, 0, NULL)) == INVALID_HANDLE_VALUE )
			$LOG(STS$K_ERROR, "[%d/%s] : Opening file '%s' failure : %d", pid, $ASCPTR(&runparams.cid), fname, GetLastError());
		else	
		{
			$TRACE(__TFAC__ "[%d/%s] : Opened '%s'", pid, $ASCPTR(&runparams.cid),  fname);

			if ( read_stream4dat(hFile) == STS$K_ERROR )
				$LOG(STS$K_ERROR, "[%d/%s] : Error while reading from file '%s' : %d", pid, $ASCPTR(&runparams.cid), fname, GetLastError());

			CloseHandle(hFile);
			$TRACE(__TFAC__ "[%d/%s] : Closed '%s'", pid, $ASCPTR(&runparams.cid), fname);
		}
	}

	/*
	 * Now we will wait new files via WIN notify mechanism
	 * For realize it we need to Open target dir with flag FILE_LIS_DIRECTORY 
	 * and wait notifications by using ReadDirectoryChanges(...)
	 */
	if ( (hNotify = CreateFile(dirname, FILE_LIST_DIRECTORY, FILE_SHARE_DELETE | FILE_SHARE_READ | FILE_SHARE_WRITE, NULL, OPEN_EXISTING, FILE_FLAG_BACKUP_SEMANTICS, NULL)) == INVALID_HANDLE_VALUE )  
		exit_flag = $LOG(STS$K_FATAL, "CreateFile('%s') : %d", GetLastError());		

	/*
	 * Wait new files via notify mechanism
	 */
	while ( !exit_flag && ReadDirectoryChangesW(hNotify, &szBuffer, sizeof(szBuffer), TRUE, FILE_NOTIFY_CHANGE_LAST_WRITE, &BytesReturned, NULL, NULL) )
	{		
		dwOffset = 0;

		do 
		{		
			pInfo = (FILE_NOTIFY_INFORMATION*)&szBuffer[dwOffset];

			if ( pInfo->Action != FILE_ACTION_MODIFIED )
				continue;

			//$TRACE(__TFAC__ "Notify gotten");

			/*
			 * ReadDirectoryChangesW processes filenames in Unicode. We will convert them to a TCHAR format...			
			 */
			WideCharToMultiByte(CP_ACP, 0, pInfo->FileName, pInfo->FileNameLength, szFileName, sizeof(szFileName)/sizeof(char), NULL, NULL);
			szFileName[pInfo->FileNameLength/2] = 0;

			/*
			 * Skip files with another content_id`s and any types exclude *.dat
			 */
			if ( !strstr(szFileName, ".dat") || strnicmp(szFileName, $ASCPTR(&runparams.cid), $ASCLEN(&runparams.cid)) )
				continue;

			if ( cp = strstr(szFileName, "---") )
			{
				if ( sscanf(cp, "---%08[^\n.]", buf) )
				{
					$TRACE(__TFAC__ "[%d/%s] : Current Seq. No = %d, new Seq. No = %s", pid, $ASCPTR(&runparams.cid), fseq, buf);

					if ( fseq > atoi(buf) )
					{
						$LOG (STS$K_ERROR, "[%d/%s] : '%s' out of sequence (expected > %u)", pid, $ASCPTR(&runparams.cid), buf, fseq);
						continue;
					}
					else	fseq = atoi(buf);
				}
			}

			/*
			 * Open next file in directory
			 */
			sprintf(fname, "%s\\%s", dirname, szFileName);
			if ( (hFile = CreateFile(fname, GENERIC_READ, FILE_SHARE_READ, NULL, OPEN_EXISTING, 0, NULL)) != INVALID_HANDLE_VALUE )
			{				
				/*
				*  Reading file to stream buffer
				*/
				$TRACE(__TFAC__ "[%d/%s] : Opened '%s'", pid, $ASCPTR(&runparams.cid), fname);
				if ( read_stream4dat(hFile) == STS$K_ERROR )
					$LOG(STS$K_ERROR, "[%d/%s] : Reading from file '%s' failure : %d", pid, $ASCPTR(&runparams.cid), fname, GetLastError());

				CloseHandle(hFile);
				$TRACE(__TFAC__ "[%d/%s] : Closed '%s'", pid, $ASCPTR(&runparams.cid), fname);
			}
			else if ( (status = GetLastError()) != ERROR_SHARING_VIOLATION )
			{
				$LOG(STS$K_ERROR, "[%d/%s] : Opening file '%s' failure : %d", pid, $ASCPTR(&runparams.cid), fname, status);
				continue;
			}

			// More than one change may happen at the same time. Load the next change and continue...
			dwOffset += pInfo->NextEntryOffset;
		} while (pInfo->NextEntryOffset != 0);
	}

	return $LOG(STS$K_INFO, "[%d/%s] : Scanning thread for '%s' was stopped, status = %d, exit_flag = %d",
		pid, $ASCPTR(&runparams.cid), dirname, status, exit_flag);
}


/*
 *++
 *
 *  DESCRIPTION:
 *	Sending stream chunks from stream buffer to terminals
 *      (Processed in separate thread)
 *
 *  INPUT:
 *	arg - pointer to socket descriptor of client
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
DWORD dTimeout = IOTMO * 1000;
CRITICAL_SECTION send_crsec;
struct _stm_buf	*sbuf;

	$LOG(STS$K_SUCCESS, "[%d/%s] : Streaming thread %d was started", pid, $ASCPTR(&runparams.cid), client_sock);
	InitializeCriticalSection(&send_crsec);

	/*
	 * Set network buffer size
	 */
#if 0
	i = IOBUFSZ * NBUFCNT;
	if ( setsockopt(client_sock, SOL_SOCKET, SO_SNDBUF, &i, sizeof(i)) == -1 )
		$LOG(STS$K_ERROR, "[%d/%s] : Set option SO_SNDBUF failed : %s", pid, $ASCPTR(&runparams.cid), strerror(errno));

	//$TRACE(__TFAC__ "Option SO_SNDBUF set");

	if ( setsockopt(client_sock, SOL_SOCKET, SO_KEEPALIVE, &i, sizeof(i)) == -1 )
		$LOG(STS$K_ERROR, "[%d/%s] : Set option SO_KEEPALIVE failed : %s", pid, $ASCPTR(&runparams.cid), strerror(errno));

	//$TRACE(__TFAC__ "Option SO_KEEPALIVE set");
#endif 

	/*
	 * Send HTTP's header of answer to client
	 */
/*	if ( send(client_sock, ans, sizeof(ans), 0) != sizeof(ans) )
	{
		closesocket(client_sock);
		exit_flag = $LOG(STS$K_ERROR, "[%d/%s] : Error while sending answer header to client : %d", pid, $ASCPTR(&runparams.cid), GetLastError());
	}
*/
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
			$TRACE(__TFAC__ "[%d/%s] : No buffer to SEND, waiting...", pid, $ASCPTR(&runparams.cid));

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
				$TRACE(__TFAC__ "[%d/%s] : Wake-up on 'start SENDing' signal", pid, $ASCPTR(&runparams.cid));
		}

		/*
		 * Send portion to terminal
		 */
/*		if ( sbuf->len != (status = send(client_sock, sbuf->buf, sbuf->len, 0)) )
		{
			exit_flag = ( GetLastError() == WSAECONNRESET ) ?
				$LOG(STS$K_SUCCESS, "[%d/%s] : Stream sending aborted : %d", pid, $ASCPTR(&runparams.cid), GetLastError()) :
				$LOG(STS$K_ERROR,   "[%d/%s] : Stream sending failure : %d", pid, $ASCPTR(&runparams.cid), GetLastError());
		}
*/
		/*
		 * Return buffer to free buffers pool
		 */
		if ( (status = $INSQTAIL(&free_bufs, sbuf, &count)) != SS$_NORMAL )
		{
			status = $LOG(STS$K_ERROR, "[%d/%s] : Insert to busy buffers pool error : %d", pid, $ASCPTR(&runparams.cid), status);
			break;
		}

		/*
		 * Number of free buffers 100% / 90% / 75% / 50% - send signal
		 */
		count++;
		if ( (count == IOBUFCNT) || (count == (IOBUFCNT-IOBUFCNT/10)) || (count == (IOBUFCNT-IOBUFCNT/4)) || (count == IOBUFCNT/2) )
		{
			WakeConditionVariable(&start_reading_sign);
			$TRACE(__TFAC__ "[%d/%s] : Start READing!!! Ready buffers count = %d.", pid, $ASCPTR(&runparams.cid), count);
		}
	}

	return exit_flag = $LOG(STS$K_INFO, "[%d/%s] : Streaming thread %d was stopped, status = %d, exit_flag = %d",
		pid, $ASCPTR(&runparams.cid), client_sock, status, exit_flag);	
}


/*
 * Main function: start scanning and streaming threads
 */
int main (int argc, char *argv[])
{
int count, status, i, client_sock;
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
	__starlet$getparams((argc-1), (argv+1), optstbl);

	/*
	 * Get client socket descriptor, form directory
	 */
	client_sock = atoi(argv[0]);

	/*
	 * Initialize WSA
	 */
	if ( WSAStartup(MAKEWORD(2, 2), &WsaData) != NO_ERROR )
		return $LOG(STS$K_FATAL, "WSAStartup(2.2) :  %d", GetLastError());

	$TRACE(__TFAC__ "WSAStartup(2.2) : SUCCESS");

	$LOG(STS$K_INFO, "Starting ..., pid = %d, net I/O chan = %d, CID[0:%u] = '%.*s'", pid, client_sock,
		$ASCLEN(&runparams.cid), $ASC(&runparams.cid));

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
	if ( (scan_tid = CreateThread(NULL, 0, scan_dir, (void*)$ASCPTR(&runparams.dir), 0, NULL)) == NULL )
	{
		closesocket(client_sock);
		return $LOG(STS$K_ERROR, "[%d/%s] : Creation streaming thread was failed : %d", pid, $ASCPTR(&runparams.cid), GetLastError());
	}

	/*
	 * Start streaming thread
	 */
	if ( (strm_tid = CreateThread(NULL, 0, send_stream, (void*)&client_sock, 0, NULL)) == NULL )
	{
		closesocket(client_sock);
		return $LOG(STS$K_ERROR, "[%d/%s] : Creation streaming thread was failed : %d", pid, $ASCPTR(&runparams.cid), GetLastError());
	}

	WaitForSingleObject(strm_tid, INFINITE);
	WaitForSingleObject(scan_tid, INFINITE);

	closesocket(client_sock);
	return STS$K_SUCCESS;
}
