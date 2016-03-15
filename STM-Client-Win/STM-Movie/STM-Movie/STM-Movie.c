/*
 * ++
 *
 *  ENVIRONMENT: MS Windows
 *
 *  ABSTRACT: STM-Movie module: contains implementation of process which 
 *				read files in dir and send stream to client
 *
 *  AUTHOR: Artem R. Laishev
 *
 *  CREATION DATE: 11-FEB-2016
 *
 *  MODIFICATION HISTORY:
 *		
 *	NONE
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
#define		__FAC__	"MOVIE"			/* Enable empty FAC prefix			*/
#define		__TFAC__ "MOVIE "		/* Special prefix for $TRACE			*/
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
			chan,			/* Descriptor of I/O network channel		*/
			pos;			/* Position if file for start reading		*/

}
runp =
{
		{$ASCINI("")},
		{$ASCINI("C:\\vcache")},
		1,
		-1,
		0
};

OPTS optstbl [] =
{
	{$ASCINI("cid"),	&runp.cid,	sizeof(runp.cid.sts),	OPTS$K_STR},
	{$ASCINI("dir"),	&runp.dir,	sizeof(runp.dir.sts),	OPTS$K_STR},
	{$ASCINI("trace"),	&runp.trace,	sizeof(runp.trace),	OPTS$K_OPT},
	{$ASCINI("chan"),	&runp.chan,	sizeof(runp.chan),	OPTS$K_INT},
	{$ASCINI("pos"),	&runp.pos,	sizeof(runp.pos),	OPTS$K_INT},
	OPTS_NULL
};

const int optslen = sizeof(optstbl) / sizeof(optstbl[0]);

const char _usage [] =
{
	"STM-Agent	<options list>\n"
	"  options:	-dir		- where were store temp files\n"
//	"		-cid		- for internal use\n"
//	"		-pos		- start reading pos\n"
	"		-trace		- additional tracing\n"
	"example:	-dir=C:\\temp -trace=1\n"
};

/*
 * Header of answer which will be sent to client
 */
char ans[255];
int ans_sz;

DWORD	pid;					/* pid of process				*/
HANDLE	hFile;					/* Handle of archive/movie file			*/
DWORD	hFile_sz,				/* Size of archive/movie			*/
	hFile_pos;				/* Position in file for start reading		*/

int	exit_flag,				/* Global 'stop working' flag			*/
	rth_finished;				/* Read stream finish working			*/

#define	IOBUFSZ		4096			/* A size of single buffer			*/
#define	IOBUFCNT	1024			/* A total number of buffers			*/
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


// Backup function
DWORD WINAPI read_stream_stable_old(void *arg)
{
int	status, count;
DWORD	dTimeout = IOTMO;
CRITICAL_SECTION read_crsec;
struct _stm_buf	*sbuf;

	$LOG(STS$K_SUCCESS, "[%d/%s] : Start reading thread for '%s'", pid, $ASCPTR(&runp.cid), (char*)arg);
	InitializeCriticalSection (&read_crsec);

	while ( !exit_flag )
	{
		/*
		 * Wait and get any free buffer
		 */
		while ( ($REMQHEAD(&free_bufs, &sbuf, &count) != SS$_NORMAL) && !exit_flag )
		{
			/*
			 * Start waiting any free buffer
			 */
			EnterCriticalSection(&read_crsec);
			status = SleepConditionVariableCS(&start_reading_sign, &read_crsec, dTimeout);
			LeaveCriticalSection(&read_crsec);

			/*
			 * Any error while using conditions
			 */
			if ( !status && ((status = GetLastError()) != ERROR_TIMEOUT) )
			{
				exit_flag = $LOG(STS$K_ERROR, "[%d/%s] : SleepConditionVariableCS() -> %d", pid, $ASCPTR(&runp.cid), status);
				break;
			}
			else if ( status != ERROR_TIMEOUT )
				$TRACE(__TFAC__ "[%d/%s] : Wake-up on 'start READing!!!' signal", pid, $ASCPTR(&runp.cid));
		}

		if ( exit_flag )
			break;		

		/*
		 * Try to read a next portion into the buffer
		 */
		if ( !ReadFile(hFile, sbuf->buf, IOBUFSZ, &sbuf->len, NULL) )		
		{
			$INSQHEAD(&free_bufs, sbuf, &count);
			exit_flag = $LOG(STS$K_ERROR, "[%d/%s] : ReadFile('%s') error : %d", pid, $ASCPTR(&runp.cid), (char*)arg, GetLastError());
			break;
		}
		else if ( !sbuf->len ) /* EOF ? Return buffer into the pool */
		{
			$INSQHEAD(&free_bufs, sbuf, &count);
			break;
		}
		else /* Data read, copy to busy buffers pool */
		{
			if ( (status = $INSQTAIL(&busy_bufs, sbuf, &count)) != SS$_NORMAL )
			{
				exit_flag = $LOG(STS$K_ERROR, "[%d/%s] : Insert to busy buffers pool error : %d", pid, $ASCPTR(&runp.cid), status);
				break;
			}

			/*
			 * Number of busy buffers is 1 / 50%  /100%
			 */			
			if ( !count || (count == (IOBUFCNT/2-1)) || (count == (IOBUFCNT-1)) )
			{
				WakeConditionVariable(&start_sending_sign);
				$TRACE(__TFAC__ "[%d/%s] : Start SENDing!!! Ready buffers count = %d", pid, $ASCPTR(&runp.cid), count+1);
			}
		}
	}

	/*
	 * Now we notice 'send_stream' thread that file was finished reading and will no more portions in queue
	 */
	DeleteCriticalSection(&read_crsec);	
	WakeConditionVariable(&start_sending_sign);
	rth_finished = STS$K_SUCCESS;
	return $LOG(exit_flag, "[%d/%s] : Reading thread was stopped", pid, $ASCPTR(&runp.cid));	
}


/*
 *++
 *
 * DESCRIPTION: 
 *	Read a has been opened data file by portion IOBUFSZ, fill busy buffers pool by ready to send data
 *	(Processed in separate thread)
 *
 *  INPUT:
 *      arg[in] - name of file, which will be read
 *
 *  OUTPUT:
 *	fill busy buffers pool by ready data to send
 *
 *  RETURN VALUE:
 *      status code (See StarLet.h ->STS$K Codes)
 *
 *--
 */
DWORD WINAPI read_stream(void *arg)
{
int	status, count, i, len, buflen1, buflen2;
DWORD	dTimeout = IOTMO;
CRITICAL_SECTION read_crsec;
struct _stm_buf	*sbuf;
char buf[2*IOBUFSZ], *buf1, *buf2;

	$LOG(STS$K_SUCCESS, "[%d/%s] : Start reading thread for '%s'", pid, $ASCPTR(&runp.cid), (char*)arg);
	InitializeCriticalSection (&read_crsec);

	while ( !exit_flag )
	{
		/*
		 * Read large portion of data to buffer			
		 */
		if ( !ReadFile(hFile, buf, 2*IOBUFSZ, &len, NULL) )		
		{
			status = $LOG(STS$K_ERROR, "[%d/%s] : ReadFile() error : %d", pid, $ASCPTR(&runp.cid), GetLastError());
			break;
		}
		else if ( !len )
		{
			status = STS$K_SUCCESS;
			break;
		}
		
		/*
		 * Split read buffer into two small buffers
		 * 4 possible ways:
		 * 	|<---------2*IOBUFSZ-------->|
		 * 1.	|---IOBUFSZ---||---IOBUFSZ---|
		 * 2.	|---IOBUFSZ---||--len2--|
		 * 3.	|---IOBUFSZ---|
		 * 4.	|---len1---|
		 *
		 * case 2-4 means end of file (or file is too small) - just move buffer to stream queue
		 * case 1 - check second buffer for containing any data and insert first buffer to stream queue if check success
		 * if check fails (second buffer contain no data) - wait some time and retry to read current fragment from file
		 */ 
		buf1 = &buf[0];
		buflen1 = (len >= IOBUFSZ) ? IOBUFSZ : len;
		buf2 = &buf[buflen1];
		buflen2 = len - buflen1;		

		/*
		 * Check any data in second buffer if it exist
		 */
		for (i = 0; (i < buflen2) && !buf2[i]; i++);
		//for (i = 0; (len == 2*IOBUFSZ) && (i < buflen2/sizeof(int)) && !((int*)buf2[i]); i+=sizeof(int));

		/* 
		 * Wait some time and re-read current fragment from file if it`s empty
		 */
		if ( (len == 2*IOBUFSZ) && (i == buflen2) )
		{
			status = SetFilePointer(hFile, -len, 0, FILE_CURRENT);
			$TRACE(__TFAC__ "[%d/%s] : Waiting new pieces in file", pid, $ASCPTR(&runp.cid));
			Sleep(200);
			continue;
		}

		/*
		 * Get buf from queue
		 */
		while ( ($REMQHEAD(&free_bufs, &sbuf, &count) != SS$_NORMAL) && !exit_flag )
		{
			/*
			 * Start waiting any free buffer
			 */
			EnterCriticalSection(&read_crsec);
			status = SleepConditionVariableCS(&start_reading_sign, &read_crsec, dTimeout);
			LeaveCriticalSection(&read_crsec);
				
			if ( !status && ((status = GetLastError()) != ERROR_TIMEOUT) )
			{
				status = $LOG(STS$K_ERROR, "[%d/%s] : SleepConditionVariableCS() -> %d", pid, $ASCPTR(&runp.cid), status);
				break;
			}
			else if ( status != ERROR_TIMEOUT )
				$TRACE(__TFAC__ "[%d/%s] : Wake-up on 'start READing!!!' signal", pid, $ASCPTR(&runp.cid));
		}
		
		if ( exit_flag )
			break;

		/*
		 * Copy first buffer to stream buf
		 */
		memcpy(sbuf->buf, buf1, (sbuf->len = buflen1));
			
		/*
		 * Move buf to queue
		 */
		if ( (status = $INSQTAIL(&busy_bufs, sbuf, &count)) != SS$_NORMAL )
		{
			status = $LOG(STS$K_ERROR, "[%d/%s] : Insert to busy buffers pool error : %d", pid, $ASCPTR(&runp.cid), status);
			break;
		}

		/*
		 * Number of busy buffers is 1 / 25% / 50% / 75% /100%
		 */			
		if ( !count || (count == (IOBUFCNT/4-1)) || (count == (IOBUFCNT/2-1)) || (count == (IOBUFCNT-IOBUFCNT/4-1)) || (count == (IOBUFCNT-1)) )
		{
			WakeConditionVariable(&start_sending_sign);
			$TRACE(__TFAC__ "[%d/%s] : Start SENDing!!! Ready buffers count = %d", pid, $ASCPTR(&runp.cid), count+1);
		}	

		status = SetFilePointer(hFile, -buflen2, 0, FILE_CURRENT);
	}

	/*
	 * Now we notice 'send_stream' thread that file was finished reading and will no more portions in queue
	 */
	DeleteCriticalSection(&read_crsec);	
	WakeConditionVariable(&start_sending_sign);
	rth_finished = STS$K_SUCCESS;
	return $LOG(exit_flag, "[%d/%s] : Reading thread was stopped", pid, $ASCPTR(&runp.cid));	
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
 *      status code (See StarLet.h ->STS$K Codes)
 *
 *--
 */
DWORD WINAPI send_stream(void *arg)
{
int status, count, i, client_sock = *(int*)arg;
DWORD dTimeout = IOTMO;
CRITICAL_SECTION send_crsec;
struct _stm_buf	*sbuf;

	$LOG(STS$K_SUCCESS, "[%d/%s] : Start sending video data on net I/O chan = %d ...", pid, $ASCPTR(&runp.cid), client_sock);
	InitializeCriticalSection(&send_crsec);

	/*
	 * Prepare HTTP answer for client
	 */
	ans_sz = sprintf(ans,	"HTTP/1.1 206 Partial Content\r\n"
				"Version: HTTP/1.1\r\n"				
				"Content-Type: video/x-msvideo\r\n"
				"Server: StarLet-TV/Peer-Agent/X.01/Build at " __DATE__ " " __TIME__ "\r\n"
		 		"Content-Length: %d\r\n"								
		 		"Content-Range: bytes %d-%d/%d\r\n"
				"Connection: close\r\n"
		 		"\r\n", hFile_sz-hFile_pos, hFile_pos, hFile_sz-1, hFile_sz);

	$TRACE(__TFAC__ "[%d/%s] : Answer for client [0:%d]=\n%.*s", pid, $ASCPTR(&runp.cid), ans_sz, ans_sz, ans);


	/*
	 * Send HTTP's header of answer to client
	 */
	if ( send(client_sock, ans, ans_sz, 0) != ans_sz )
		exit_flag = $LOG(STS$K_ERROR, "[%d/%s] : Error while sending answer header to client : %d", pid, $ASCPTR(&runp.cid), GetLastError());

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
			/* 
			 * Stop waiting new data and exit thread if file was finished reading 
			 */
			if ( rth_finished )
			{
				exit_flag = STS$K_SUCCESS;
				break;
			}

			/*
			 * Start waiting for any busy buffer
			 */
			EnterCriticalSection(&send_crsec);
			status = SleepConditionVariableCS(&start_sending_sign, &send_crsec, dTimeout);
			LeaveCriticalSection(&send_crsec);

			if ( !status && ((status = GetLastError()) != ERROR_TIMEOUT) )
			{
				exit_flag = $LOG(STS$K_ERROR, "[%d/%s] : SleepConditionVariableCS() -> %d", pid, $ASCPTR(&runp.cid), status);
				break;
			}
			else if ( status != ERROR_TIMEOUT )
				$TRACE(__TFAC__ "[%d/%s] : Wake-up on 'start SENDing' signal", pid, $ASCPTR(&runp.cid));
		}

		if ( exit_flag ) 
			break;

		/*
		 * Send portion to terminal
		 */
		if ( sbuf->len != (status = send(client_sock, sbuf->buf, sbuf->len, 0)) )
		{
			$LOG(STS$K_INFO, "[%d/%s] : Stream sending stopped, error code: %d", pid, $ASCPTR(&runp.cid), (status = GetLastError()));
			(status == WSAECONNRESET) ? (exit_flag = STS$K_SUCCESS) : (exit_flag = STS$K_ERROR);
			break;
		}

		/*
		 * Return buffer to free buffers pool
		 */
		if ( (status = $INSQTAIL(&free_bufs, sbuf, &count)) != SS$_NORMAL )
		{
			exit_flag = $LOG(STS$K_ERROR, "[%d/%s] : Insert to busy buffers pool error : %d", pid, $ASCPTR(&runp.cid), status);
			break;
		}

		/*
		 * Number of free buffers 50% / 75% / 100% - send signal
		 */
		if ( (count == (IOBUFCNT/2-1)) || (count == (IOBUFCNT-IOBUFCNT/4-1)) || (count == (IOBUFCNT-1)) )
		{
			WakeConditionVariable(&start_reading_sign);
			$TRACE(__TFAC__ "[%d/%s] : Start READing!!! Ready buffers count = %d", pid, $ASCPTR(&runp.cid), count+1);
		}
	}

	DeleteCriticalSection(&send_crsec);
	WakeConditionVariable(&start_reading_sign);
	return $LOG(exit_flag, "[%d/%s] : Streaming thread %d was stopped", pid, $ASCPTR(&runp.cid), client_sock);	
}


/*
 * Main function: start reading archive/movie and streaming threads
 */
int main (int argc, char *argv[])
{
int count, status, i, nextOffset = 0;
DWORD	BytesReturned, dwOffset = 0;
HANDLE hDir, read_tid, strm_tid, tids[2];
WSADATA WsaData; 
char fname[MAX_PATH], PathMask[MAX_PATH], Buffer[1024 * 128], FileName[MAX_PATH];
WIN32_FIND_DATA fspec;	
FILE_NOTIFY_INFORMATION* pInfo = NULL;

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

	$LOG(STS$K_SUCCESS, "[%d/%s] : Started, net I/O chan = %d", pid, $ASCPTR(&runp.cid), runp.chan);

	/*
	 * Initialize WSA
	 */
	if ( WSAStartup(MAKEWORD(2, 2), &WsaData) != NO_ERROR )
		return $LOG(STS$K_FATAL, "[%d/%s] : WSAStartup(2.2) :  %d", pid, $ASCPTR(&runp.cid), GetLastError());
	$TRACE(__TFAC__ "[%d/%s] : WSA Initialization (v2.2) : SUCCESS", pid, $ASCPTR(&runp.cid));	

	/*
	 * Free buffer pool pre initialization
	 */
	InitializeSRWLock(&free_bufs.lock);
	exit_flag = rth_finished = 0;
	for (i = 0; i < IOBUFCNT; i++)
		$INSQTAIL(&free_bufs, &_stm_buf_area[i], &count);

	/*
	 * Register notify handle for waiting target file
	 */
	if ( (hDir = CreateFile($ASCPTR(&runp.dir), FILE_LIST_DIRECTORY, FILE_SHARE_READ | FILE_SHARE_WRITE, NULL, OPEN_EXISTING, FILE_FLAG_BACKUP_SEMANTICS, NULL)) == INVALID_HANDLE_VALUE )  
		exit_flag = $LOG(STS$K_FATAL, "CreateFile('%s') : %d", $ASCPTR(&runp.dir), GetLastError());

	/*
	 * Construct files filter
	 */
	sprintf(PathMask, "%s\\%s*", $ASCPTR(&runp.dir), $ASCPTR(&runp.cid));

	/*
	 * Check given directory for target file with requested content_id
	 */
	if ( INVALID_HANDLE_VALUE == (hFile = FindFirstFile(PathMask, &fspec)) && ((status = GetLastError()) != ERROR_FILE_NOT_FOUND) ) 
		return exit_flag = $LOG(STS$K_ERROR,	"[%d/%s] : FindFirstFile('%s') failure : %d\n"
							"[%d/%s] : Scanning thread for '%s' was stopped", 
							pid, $ASCPTR(&runp.cid), $ASCPTR(&runp.dir), status, pid, $ASCPTR(&runp.cid), $ASCPTR(&runp.dir));
	/*
	 * File not found - wait it via ReadDirectoryChangesW 
	 */
	else if ( status == ERROR_FILE_NOT_FOUND )
	{
		$TRACE(__TFAC__ "[%d/%s] : Start waiting file", pid, $ASCPTR(&runp.cid));

		for (status = 0; !status; )
		{
			if ( !ReadDirectoryChangesW(hDir, &Buffer, sizeof(Buffer), FALSE, FILE_NOTIFY_CHANGE_LAST_WRITE, &BytesReturned, NULL, NULL) )
				return $LOG(STS$K_FATAL, "[%d/%s] : ReadDirectoryChangesW('%s') failure -> %d", $ASCPTR(&runp.dir), GetLastError());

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
				 * Skip files with another content_id`s
				 */
				if ( strnicmp(FileName, $ASCPTR(&runp.cid), $ASCLEN(&runp.cid)) )
					continue;			
	
				/*
				 * Received target notify, create full path to file and break
				 */
				sprintf(fname, "%s\\%s", $ASCPTR(&runp.dir), FileName);			
				status = 1;
				break;			
			}
		}
	}
	else sprintf(fname, "%s\\%s", $ASCPTR(&runp.dir), fspec.cFileName);
	$TRACE(__TFAC__ "[%d/%s] : FileName '%s'", pid, $ASCPTR(&runp.cid), fname);

	/*
	 * Open archive/movie
	 * Get it size
	 * Seek position and start send to VT
	 */	
	if ( (hFile = CreateFile(fname, GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE, NULL, OPEN_EXISTING, 0, NULL)) == INVALID_HANDLE_VALUE )
	{
		closesocket(runp.chan);
		return $LOG(STS$K_FATAL, "[%d/%s] : Opening archive '%s' failure : %d", pid, $ASCPTR(&runp.cid), fname, GetLastError());
	}	
	$TRACE(__TFAC__ "[%d/%s] : File '%s' is opened", pid, $ASCPTR(&runp.cid), fname);
		
	if ( (hFile_sz = GetFileSize(hFile, NULL)) == INVALID_FILE_SIZE )
	{
		closesocket(runp.chan);
		return $LOG(STS$K_FATAL, "[%d/%s] : Cannot get size of '%s' : %d", pid, $ASCPTR(&runp.cid), fname, GetLastError());
	}		
	$TRACE(__TFAC__ "[%d/%s] : Size of '%s' - %d", pid, $ASCPTR(&runp.cid), fname, hFile_sz);

	if ( (hFile_pos = SetFilePointer(hFile, runp.pos, NULL, FILE_BEGIN)) == INVALID_SET_FILE_POINTER )
	{
		closesocket(runp.chan);
		return $LOG(STS$K_FATAL, "[%d/%s] : Cannot seek position of '%s' : %d", pid, $ASCPTR(&runp.cid), fname, GetLastError());
	}
	$TRACE(__TFAC__ "[%d/%s] : Start position of '%s' - %d", pid, $ASCPTR(&runp.cid), fname, hFile_pos);
	/* Now we are ready to begin reading archive in stream buffer and sending portions to client */

	/*
	 * Start reading archive/movie thread
	 */
	if ( (read_tid = CreateThread(NULL, 0, read_stream, (void*)fname, 0, NULL)) == NULL )
	{
		closesocket(runp.chan);
		return $LOG(STS$K_ERROR, "[%d/%s] : Creation reading thread was failed : %d", pid, $ASCPTR(&runp.cid), GetLastError());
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
	 * Wait threads for finish
	 */	
	tids[0] = read_tid; tids[1] = strm_tid;		
	while ( ((status = WaitForMultipleObjects(2, tids, TRUE, 5000)) == WAIT_TIMEOUT) );	
	if ( status == WAIT_FAILED ) 		
		exit_flag = $LOG(STS$K_FATAL, "[%d/%s] : WaitForMultipleObject() failure : %d", pid, $ASCPTR(&runp.cid), GetLastError());
	
	closesocket(runp.chan);
	return $LOG(exit_flag, "[%d/%s] : Stopped, net I/O chan = %d", pid, $ASCPTR(&runp.cid), runp.chan);	
}