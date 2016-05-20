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
 *	14-MAR-2016	ARL	Realized start reading file after first written portion to disk
 *	05-APR-2016	ARL	Type of connent_id (cid) changed from char[] to int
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

/*
 * Declarations for use command line arguments
 */
struct	_runp					/* Configuration vector				*/
{
	ASC		dir;			/* A directory root to keep accumulated files	*/
	int		trace,			/* Produce extensible diagnostic output		*/
			chan,			/* Descriptor of I/O network channel		*/
			cid,			/* A channel id string, used internally		*/
			delay;			/* Delay in seconds before start streaming	*/
}
runp =
{
		{$ASCINI("C:\\vcache")},
		1,
		-1,
		0,
		0
};

OPTS optstbl [] =
{
	{$ASCINI("cid"),	&runp.cid,	sizeof(runp.cid),	OPTS$K_INT},
	{$ASCINI("dir"),	&runp.dir,	sizeof(runp.dir.sts),	OPTS$K_STR},
	{$ASCINI("trace"),	&runp.trace,	sizeof(runp.trace),	OPTS$K_OPT},
	{$ASCINI("chan"),	&runp.chan,	sizeof(runp.chan),	OPTS$K_INT},
	{$ASCINI("delay"),	&runp.delay,	sizeof(runp.delay),	OPTS$K_INT},
	OPTS_NULL
};

const int optslen = sizeof(optstbl) / sizeof(optstbl[0]);

const char _usage [] =
{
	"STM-Agent	<options list>\n"
	"  options:	-dir		- where were store temp files\n"
//	"		-cid		- for internal use\n"
	"		-trace		- additional tracing\n"
	"		-delay		- start streaming delay in seconds\n"
	"example:	-dir=C:\\temp -trace=1\n"
};

/*
 * Header of answer which will be sent to client
 */
static const char ans[] = {	"HTTP/1.1 200 OK\r\n"
				"Version: HTTP/1.1\r\n"
				"Content-Type: application/octet-stream\r\n"
				"Accept-Ranges: bytes\r\n"
				"Server: StarLet-TV/Peer-Agent/X.01/Build at " __DATE__ " " __TIME__ "\r\n"
				"\r\n"
			  };

DWORD	pid;					/* pid of process				*/
int	exit_flag;				/* Global 'stop working' flag			*/
HANDLE	hRDCEvent;				/* Event for ReadDirectoryChangesW timeout	*/

#define	IOBUFSZ		4096			/* A size of single buffer			*/
#define	IOBUFCNT	1024			/* A total number of buffers			*/
#define	IOTMO		1000			/* I/O timeout in milliseconds			*/

struct _stm_buf					/* One item of Stream buffer			*/
{
	ENTRY	links;				/* Left, right links, used by queue macros	*/
	int	len;				/* Actual length of data in the buffer		*/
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


// BackUp 
int read_stream_file_stable_v1(HANDLE hFile)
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
				status = $LOG(STS$K_ERROR, "[%d/%d] : SleepConditionVariableCS() -> %d", pid, runp.cid, status);
				break;
			}
			else if ( status != ERROR_TIMEOUT )
				$TRACE(__TFAC__ "[%d/%d] : Wake-up on 'start READing!!!' signal", pid, runp.cid);
		}

		if ( exit_flag )
			break;

		/*
		 * Try to read a next portion into the buffer
		 */
		if ( !ReadFile(hFile, sbuf->buf, IOBUFSZ, &sbuf->len, NULL) )		
		{
			$INSQHEAD(&free_bufs, sbuf, &count);
			status = $LOG(STS$K_ERROR, "[%d/%d] : ReadFile() error : %d", pid, runp.cid, GetLastError());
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
				status = $LOG(STS$K_ERROR, "[%d/%d] : Insert to busy buffers pool error : %d", pid, runp.cid, status);
				break;
			}

			/*
			 * Number of busy buffers is 1 / 25% / 50% / 75% /100%
			 */			
			if ( !count || (count == (IOBUFCNT/4-1)) || (count == (IOBUFCNT/2-1)) || (count == (IOBUFCNT-IOBUFCNT/4-1)) || (count == (IOBUFCNT-1)) )
			{
				WakeConditionVariable(&start_sending_sign);
				$TRACE(__TFAC__ "[%d/%d] : Start SENDing!!! Ready buffers count = %d", pid, runp.cid, count+1);
			}
		}
	}

	DeleteCriticalSection(&read_crsec);
	return status;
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
int read_stream_file_stable_v2(HANDLE hFile)
{
char buf[2*IOBUFSZ], *buf1, *buf2;
int	status, count, len, buflen1, buflen2, i;
DWORD	dTimeout = IOTMO;
struct _stm_buf	*sbuf;
CRITICAL_SECTION read_crsec;

	InitializeCriticalSection (&read_crsec);

	while ( !exit_flag )
	{
		/*
		 * Read large portion of data to buffer
		 * (Here we read 2*IOBUFSZ bytes from file)
		 */
		if ( !ReadFile(hFile, buf, 2*IOBUFSZ, &len, NULL) )		
		{
			status = $LOG(STS$K_ERROR, "[%d/%d] : ReadFile() error : %d", pid, runp.cid, GetLastError());
			break;
		}
		else if ( !len )
		{
			status = STS$K_SUCCESS;
			break;
		}
		
		/*
		 * After reading we split buffer into two small buffers
		 * 4 possible ways:
		 * 	|<---------2*IOBUFSZ-------->|
		 *	|-first-buffer||second-buffer|
		 * 1.	|---IOBUFSZ---||---IOBUFSZ---|
		 * 2.	|---IOBUFSZ---||--len2--|
		 * 3.	|---IOBUFSZ---|
		 * 4.	|---len1---|
		 *
		 * if case 1, we check second buffer for containing any data (buffer are not empty) and insert first buffer to stream queue if checking success
		 * And if check fails (second buffer are empty) - wait some time and retry to read current fragment from file
		 * case 2-4 means end of file (or file is too small). In this case we just move first buffer to stream queue and if we have second buffer with 'len2' bytes,
		 * it will be moved to queue in the next iteration of reading loop
		 */ 
		buf1 = &buf[0];
		buflen1 = (len >= IOBUFSZ) ? IOBUFSZ : len;
		buf2 = &buf[buflen1];
		buflen2 = len - buflen1;		

		/*
		 * Check any data in second buffer if it exist
		 */
		for (i = 0; (i < buflen2) && !buf2[i]; i++);
		//for (i = 0; (i < buflen2/sizeof(int)) && !((int*)buf2[i*sizeof(int)]); i++);
		
		/* 
		 * Wait some time and re-read current fragment from file
		 */
		if ( (len == 2*IOBUFSZ) && (i == buflen2) )
		//if ( (len == 2*IOBUFSZ) && (i == buflen2/sizeof(int)) )
		{
			status = SetFilePointer(hFile, -len, 0, FILE_CURRENT);
			$LOG(STS$K_INFO, "[%d/%d] : Waiting new pieces in file", pid, runp.cid);
			Sleep(200);
			continue;
		}

		/*
		 * Get buf from queue
		 */
		while ( !exit_flag && ($REMQHEAD(&free_bufs, &sbuf, &count) != SS$_NORMAL) )
		{
			/*
			 * Start waiting any free buffer
			 */
			EnterCriticalSection(&read_crsec);
			status = SleepConditionVariableCS(&start_reading_sign, &read_crsec, dTimeout);
			LeaveCriticalSection(&read_crsec);
				
			if ( !status && ((status = GetLastError()) != ERROR_TIMEOUT) )
			{
				status = $LOG(STS$K_ERROR, "[%d/%d] : SleepConditionVariableCS() -> %d", pid, runp.cid, status);
				break;
			}
			else if ( status != ERROR_TIMEOUT )
				$TRACE(__TFAC__ "[%d/%d] : Wake-up on 'start READing!!!' signal", pid, runp.cid);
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
			status = $LOG(STS$K_ERROR, "[%d/%d] : Insert to busy buffers pool error : %d", pid, runp.cid, status);
			break;
		}

		/*
		 * Number of busy buffers is 1 / 25% / 50% / 75% /100%
		 */			
		if ( !count || (count == (IOBUFCNT/4-1)) || (count == (IOBUFCNT/2-1)) || (count == (IOBUFCNT-IOBUFCNT/4-1)) || (count == (IOBUFCNT-1)) )
		{
			WakeConditionVariable(&start_sending_sign);
			$TRACE(__TFAC__ "[%d/%d] : Start SENDing!!! Ready buffers count = %d", pid, runp.cid, count+1);
		}		

		status = SetFilePointer(hFile, -buflen2, 0, FILE_CURRENT);
	}

	DeleteCriticalSection(&read_crsec);
	return status;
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
int read_stream_file(HANDLE hFile)
{
int status = STS$K_SUCCESS, count = 0, i;
DWORD	dTimeout = IOTMO;
CRITICAL_SECTION read_crsec;
struct _stm_buf	*sbuf1, *sbuf2;

	InitializeCriticalSection(&read_crsec);

	/*
	 * Get free buffer for reading first portion
	 */ 
	while ( !exit_flag && ($REMQHEAD(&free_bufs, &sbuf1, &count) != SS$_NORMAL) )
	{
		EnterCriticalSection(&read_crsec);
		status = SleepConditionVariableCS(&start_reading_sign, &read_crsec, dTimeout);
		LeaveCriticalSection(&read_crsec);
			
		if ( !status && ((status = GetLastError()) != ERROR_TIMEOUT) )
		{
			exit_flag = $LOG(STS$K_FATAL, "[%d/%d] : SleepConditionVariableCS() -> %d", pid, runp.cid, status);
			DeleteCriticalSection(&read_crsec);
			return STS$K_ERROR;
		}
		else if ( status != ERROR_TIMEOUT )
			$TRACE(__TFAC__ "[%d/%d] : Wake-up on 'start READing!!!' signal", pid, runp.cid);
	}

	/*
	 * Read first buffer from file
	 */
	if ( !ReadFile(hFile, sbuf1->buf, IOBUFSZ, &sbuf1->len, NULL) ) 
	{
		DeleteCriticalSection(&read_crsec);
		return $LOG(STS$K_ERROR, "[%d/%d] : ReadFile() error : %d", pid, runp.cid, GetLastError());	
	}	
	else if ( !sbuf1->len )
	{
		if ( (status = $INSQTAIL(&free_bufs, sbuf1, &count)) != SS$_NORMAL )			
			exit_flag = $LOG(STS$K_FATAL, "[%d/%d] : Insert to free buffers pool error : %d", pid, runp.cid, status);

		DeleteCriticalSection(&read_crsec);
		return STS$K_SUCCESS;
	}	

	while ( !exit_flag )
	{
		/*
		 * Get second buffer and read portion from file to it
		 */
		while ( !exit_flag && ($REMQHEAD(&free_bufs, &sbuf2, &count) != SS$_NORMAL) )
		{
			EnterCriticalSection(&read_crsec);
			status = SleepConditionVariableCS(&start_reading_sign, &read_crsec, dTimeout);
			LeaveCriticalSection(&read_crsec);
			
			if ( !status && ((status = GetLastError()) != ERROR_TIMEOUT) )
			{
				exit_flag = $LOG(STS$K_FATAL, "[%d/%d] : SleepConditionVariableCS() -> %d", pid, runp.cid, status);
				DeleteCriticalSection(&read_crsec);
				return STS$K_ERROR;
			}
			else if ( status != ERROR_TIMEOUT )
				$TRACE(__TFAC__ "[%d/%d] : Wake-up on 'start READing!!!' signal", pid, runp.cid);
		}

		/*
		 * Read second buffer from file
		 */
		if ( !ReadFile(hFile, sbuf2->buf, IOBUFSZ, &sbuf2->len, NULL) ) 
		{
			DeleteCriticalSection(&read_crsec);
			return $LOG(STS$K_ERROR, "[%d/%d] : ReadFile() error : %d", pid, runp.cid, GetLastError());	
		}	
		else if ( !sbuf2->len )
		{
			if ( (status = $INSQTAIL(&busy_bufs, sbuf1, &count)) != SS$_NORMAL )			
				exit_flag = $LOG(STS$K_FATAL, "[%d/%d] : Insert to busy buffers pool error : %d", pid, runp.cid, status);
			else if ( (status = $INSQTAIL(&free_bufs, sbuf2, &count)) != SS$_NORMAL )			
				exit_flag = $LOG(STS$K_FATAL, "[%d/%d] : Insert to free buffers pool error : %d", pid, runp.cid, status);

			DeleteCriticalSection(&read_crsec);
			return STS$K_SUCCESS;
		}	

		/*
		 * After reading we have 4 possible cases:
		 *
		 * 	|<---------2*IOBUFSZ-------->|
		 *	|-first-buffer||second-buffer|
		 * 1.	|---IOBUFSZ---||---IOBUFSZ---|
		 * 2.	|---IOBUFSZ---||--len2--|
		 * 3.	|---IOBUFSZ---|
		 * 4.	|---len1---|
		 *
		 * if case 1, we check second buffer for containing any data (buffer are not empty) and insert first buffer to stream queue if checking success
		 * And if check fails (second buffer are empty) - wait some time and retry to read current fragment from file
		 * case 2-4 means end of file (or file is too small). In this case we just move first buffer to stream queue and if we have second buffer with 'len2' bytes,
		 * it will be moved to queue in the next iteration of reading loop
		 */ 

		/*
		 * Check any data in second buffer if it exist
		 */
		for (i = 0; (i < sbuf2->len) && !sbuf2->buf[i]; i++);
		//for (i = 0; (i < buflen2/sizeof(int)) && !((int*)buf2[i*sizeof(int)]); i++);
		
		/* 
		 * Wait some time and re-read current fragment from file
		 */
		if ( ((sbuf1->len + sbuf2->len) == 2*IOBUFSZ) && (i == sbuf2->len) )
		//if ( (len == 2*IOBUFSZ) && (i == buflen2/sizeof(int)) )
		{
			status = SetFilePointer(hFile, -(sbuf1->len + sbuf2->len), 0, FILE_CURRENT);
			$LOG(STS$K_INFO, "[%d/%d] : Waiting new pieces in file", pid, runp.cid);
			Sleep(300);

			/*
			 * Read first buffer from file
			 */	
			if ( !ReadFile(hFile, sbuf1->buf, IOBUFSZ, &sbuf1->len, NULL) ) 
			{
				DeleteCriticalSection(&read_crsec);
				return $LOG(STS$K_ERROR, "[%d/%d] : ReadFile() error : %d", pid, runp.cid, GetLastError());	
			}	
			else if ( !sbuf1->len )
			{
				if ( (status = $INSQTAIL(&free_bufs, sbuf1, &count)) != SS$_NORMAL )			
					exit_flag = $LOG(STS$K_FATAL, "[%d/%d] : Insert to free buffers pool error : %d", pid, runp.cid, status);
		
				DeleteCriticalSection(&read_crsec);
				return STS$K_SUCCESS;
			}	
			continue;
		}
			
		/*
		 * Move buf1 to queue
		 */
		if ( (status = $INSQTAIL(&busy_bufs, sbuf1, &count)) != SS$_NORMAL )
		{
			exit_flag = status = $LOG(STS$K_ERROR, "[%d/%d] : Insert to busy buffers pool error : %d", pid, runp.cid, status);
			break;
		}

		/*
		 * Number of busy buffers is 1 / 25% / 50% / 75% /100%
		 */			
		if ( !count || (count == (IOBUFCNT/4-1)) || (count == (IOBUFCNT/2-1)) || (count == (IOBUFCNT-IOBUFCNT/4-1)) || (count == (IOBUFCNT-1)) )
		{
			WakeConditionVariable(&start_sending_sign);
			$TRACE(__TFAC__ "[%d/%d] : Start SENDing!!! Ready buffers count = %d", pid, runp.cid, count+1);
		}			
		
		sbuf1 = sbuf2;		
	}

	DeleteCriticalSection(&read_crsec);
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
DWORD WINAPI read_stream(void *arg)
{	
char    *dirname = (char*)arg, fname[MAX_PATH] = {0}, PathMask[MAX_PATH], Buffer[1024 * 128], 
	FileName[MAX_PATH] = {0}, buf[32], *cp, cid[255];
int	status = 0, i, fseq = 0, nextOffset = 0, cid_len;
WIN32_FIND_DATA fspec, fspec2 = {0};	
FILE_NOTIFY_INFORMATION* pInfo = NULL;
HANDLE	hFile, hDir;
DWORD	BytesReturned, dwOffset = 0;

	$LOG(STS$K_SUCCESS, "[%d/%d] : Start scanning thread for '%s' ...", pid, runp.cid, $ASCPTR(&runp.dir));
	cid_len = sprintf(cid, "%d", runp.cid);

	/*
	 * Now we will wait new files via WINAPI notify mechanism
	 * For realize it we need to open target dir with flag FILE_LIST_DIRECTORY 
	 * and wait notifications by using ReadDirectoryChanges(...)
	 */
	if ( (hDir = CreateFile(dirname, FILE_LIST_DIRECTORY, FILE_SHARE_READ | FILE_SHARE_WRITE, NULL, OPEN_EXISTING, FILE_FLAG_BACKUP_SEMANTICS, NULL)) == INVALID_HANDLE_VALUE )  
		return exit_flag = $LOG(STS$K_FATAL, "[%d/%d] : CreateFile('%s') : %d", pid, runp.cid, dirname, GetLastError());

	/*
	 * Make a directory specification (construct files filter)
	 */
	sprintf(PathMask, "%s\\%d*.dat", dirname, runp.cid);

	/*
	 * Scan given directory for *.dat files ...
	 */
	if ( INVALID_HANDLE_VALUE == (hFile = FindFirstFile(PathMask, &fspec)) && ((status = GetLastError()) != ERROR_FILE_NOT_FOUND) ) 
		return exit_flag = $LOG(STS$K_ERROR,	"[%d/%d] : FindFirstFile('%s') failure : %d\n"
							"[%d/%d] : Scanning thread for '%s' was stopped", 
							pid, runp.cid, dirname, status, pid, runp.cid, dirname);	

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
	if ( fname[0] && ((hFile = CreateFile(fname, GENERIC_READ, FILE_SHARE_READ /*| FILE_SHARE_WRITE*/, NULL, OPEN_EXISTING, 0, NULL)) != INVALID_HANDLE_VALUE) )
	{
		if ( cp = strstr(fname, "---") )
		{
			if ( sscanf(cp, "---%10[^\n.]", buf) )
				fseq = atoi(buf);

			$LOG(STS$K_INFO, "[%d/%d] : '%s', Seq. No = %d", pid, runp.cid, fname, fseq);
		}

		$LOG(STS$K_INFO, "[%d/%d] : Start transferring '%s'", pid, runp.cid, fname);
		SetEvent(hRDCEvent);

		if ( read_stream_file(hFile) != STS$K_SUCCESS )
			$LOG(STS$K_ERROR, "[%d/%d] : Error while reading from file '%s' : %d", pid, runp.cid, fname, GetLastError());

		CloseHandle(hFile);
		$LOG(STS$K_INFO, "[%d/%d] : Transferring '%s' finished", pid, runp.cid, fname);
		runp.delay = 0;
	}

	$LOG(STS$K_INFO, "[%d/%d] : Start waiting new files...", pid, runp.cid);

	/*
	 * Wait new files via notify mechanism
	 */
	while ( !exit_flag )
	{
		if ( !ReadDirectoryChangesW(hDir, &Buffer, sizeof(Buffer), FALSE, // FILE_NOTIFY_CHANGE_CREATION |
			FILE_NOTIFY_CHANGE_LAST_WRITE/* |
			/*FILE_NOTIFY_CHANGE_SIZE*/, &BytesReturned, NULL, NULL) )
		{
			exit_flag = $LOG(STS$K_FATAL, "[%d/%d] : ReadDirectoryChangesW('%s') failure -> %d", pid,  runp.cid, dirname, GetLastError());
			break;
		}

		$LOG(STS$K_INFO, "[%d/%d] : Received notify", pid, runp.cid);

		if ( runp.delay )
		{
			$LOG(STS$K_INFO, "[%d/%d] : Delay %d sec", pid, runp.cid, runp.delay);
			Sleep(runp.delay * 1000);
			runp.delay = 0;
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
			status = WideCharToMultiByte(CP_ACP, 0, pInfo->FileName, pInfo->FileNameLength, FileName, sizeof(FileName)/sizeof(char), NULL, NULL);
			FileName[status/2] = 0;	

			$LOG(STS$K_INFO, "[%d/%d] : File %s", pid, runp.cid, FileName);


			/*
			 * Skip files with another content_id`s and any types exclude *.dat
			 */			
			if ( !strstr(FileName, ".dat") || strnicmp(FileName, &cid[0], cid_len) )
				continue;			

			/*
			 * Open next file in directory
			 */
			sprintf(fname, "%s\\%s", dirname, FileName);		
			if ( (hFile = CreateFile(fname, GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE, NULL, OPEN_EXISTING, 0, NULL)) == INVALID_HANDLE_VALUE )				
			{
				if ( (status = GetLastError()) != ERROR_SHARING_VIOLATION )
					$LOG(STS$K_ERROR, "[%d/%d] : Opening file '%s' failure : %d", pid, runp.cid, fname, status);
				continue;
			}		

			if ( cp = strstr(FileName, "---") )
			{
				if ( sscanf(cp, "---%10[^\n.]", buf) )
				{					
					if ( fseq > atoi(buf) )
					{
						$LOG (STS$K_ERROR, "[%d/%d] : '%s' out of sequence (expected > %u)", pid, runp.cid, buf, fseq);
						CloseHandle(hFile);
						continue;
					}
					else if ( fseq == atoi(buf) )
					{
						CloseHandle(hFile);
						continue;
					}
					else
					{
						$LOG(STS$K_INFO, "[%d/%d] : Current Seq. No = %d, new Seq. No = %s", pid, runp.cid, fseq, buf);
						fseq = atoi(buf);						
					}
				}
			}	

			/*
			 * Sent Signal for prevent destroy this thread
			 */						
			SetEvent(hRDCEvent);	
			
			/*
			 *  Reading file to stream buffer
			 */
			$LOG(STS$K_INFO, "[%d/%d] : Start transferring '%s'", pid, runp.cid,  fname);
			if ( read_stream_file(hFile) != STS$K_SUCCESS )
				$LOG(STS$K_ERROR, "[%d/%d] : Reading from file '%s' failure : %d", pid, runp.cid, fname, GetLastError());

			CloseHandle(hFile);
			$LOG(STS$K_INFO, "[%d/%d] : Transferring '%s' finished", pid, runp.cid, fname);				
			$LOG(STS$K_INFO, "[%d/%d] : Waiting new file...", pid, runp.cid);			

	/*		if ( (hFile = CreateFile(fname, GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE, NULL, OPEN_EXISTING, 0, NULL)) != INVALID_HANDLE_VALUE )
			{
				/*
				 * Sent Signal for prevent destroy this thread
				 *					
				strcpy(prevFileName, FileName);
				SetEvent(hRDCEvent);

				if ( cp = strstr(FileName, "---") )
				{
					if ( sscanf(cp, "---%10[^\n.]", buf) )
					{
						$LOG(STS$K_INFO, "[%d/%d] : Current Seq. No = %d, new Seq. No = %s", pid, runp.cid, fseq, buf);

						if ( fseq > atoi(buf) )
						{
							$LOG (STS$K_ERROR, "[%d/%d] : '%s' out of sequence (expected > %u)", pid, runp.cid, buf, fseq);
							CloseHandle(hFile);
							continue;
						}
						else fseq = atoi(buf);
					}
				}	

				/*
				 *  Reading file to stream buffer
				 *
				$LOG(STS$K_INFO, "[%d/%d] : Start transferring '%s'", pid, runp.cid,  fname);
				if ( read_stream_file(hFile) == STS$K_ERROR )
					$LOG(STS$K_ERROR, "[%d/%d] : Reading from file '%s' failure : %d", pid, runp.cid, fname, GetLastError());

				CloseHandle(hFile);
				$LOG(STS$K_INFO, "[%d/%d] : Transferring '%s' finished", pid, runp.cid, fname);				
				$LOG(STS$K_INFO, "[%d/%d] : Waiting new file...", pid, runp.cid);
			}
			else if ( (status = GetLastError()) != ERROR_SHARING_VIOLATION )
				$LOG(STS$K_ERROR, "[%d/%d] : Opening file '%s' failure : %d", pid, runp.cid, fname, status);
	*/
		} 
	}

	WakeConditionVariable(&start_sending_sign);
	SetEvent(hRDCEvent);
	return $LOG(exit_flag, "[%d/%d] : Scanning thread for '%s' was stopped", pid, runp.cid, dirname);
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

	$LOG(STS$K_SUCCESS, "[%d/%d] : Start sending video data on net I/O chan = %d ...", pid, runp.cid, client_sock);
	InitializeCriticalSection(&send_crsec);

	/*
	 * Send HTTP's header of answer to client
	 */
	if ( (status = send(client_sock, ans, sizeof(ans), 0)) != sizeof(ans) )
		exit_flag = $LOG(STS$K_ERROR, "[%d/%d] : Error while sending answer header to client : %d", pid, runp.cid, GetLastError());

	/*
	 * Start sending video stream
	 */
	while ( !exit_flag )
	{
		/*
		 * Wait and get chunk/portion of data from stream buffer
		 */
		while ( !exit_flag && ($REMQHEAD(&busy_bufs, &sbuf, &count) != SS$_NORMAL) )
		{
			/*
			 * Start waiting for any busy buffer
			 */
			EnterCriticalSection(&send_crsec);
			status = SleepConditionVariableCS(&start_sending_sign, &send_crsec, dTimeout);
			LeaveCriticalSection(&send_crsec);

			if ( !status && ((status = GetLastError()) != ERROR_TIMEOUT) )
			{
				exit_flag = $LOG(STS$K_ERROR, "[%d/%d] : SleepConditionVariableCS() -> %d", pid, runp.cid, status);
				break;
			}
			else if ( status != ERROR_TIMEOUT )
				$TRACE(__TFAC__ "[%d/%d] : Wake-up on 'start SENDing' signal", pid, runp.cid);
		}

		if ( exit_flag ) 
			break;

		/*
		 * Send portion to terminal
		 */
		if ( sbuf->len != (status = send(client_sock, sbuf->buf, sbuf->len, 0)) )
		{
			$LOG(STS$K_INFO, "[%d/%d] : Stream sending stopped, error code: %d", pid, runp.cid, (status = GetLastError()));
			(status == WSAECONNRESET) ? (exit_flag = STS$K_SUCCESS) : (exit_flag = STS$K_ERROR);
			break;
		}

		/*
		 * Return buffer to free buffers pool
		 */
		if ( (status = $INSQTAIL(&free_bufs, sbuf, &count)) != SS$_NORMAL )
		{
			exit_flag = $LOG(STS$K_ERROR, "[%d/%d] : Insert to busy buffers pool error : %d", pid, runp.cid, status);
			break;
		}

		/*
		 * Number of free buffers 50% / 75% / 90% / 100% - send signal
		 */
		if ( (count == (IOBUFCNT/2-1)) || (count == (IOBUFCNT-IOBUFCNT/4-1)) || (count == (IOBUFCNT-IOBUFCNT/10-1)) || (count == (IOBUFCNT-1)) )
		{
			WakeConditionVariable(&start_reading_sign);
			$TRACE(__TFAC__ "[%d/%d] : Start READing!!! Ready buffers count = %d", pid, runp.cid, count+1);
		}
	}
	
	DeleteCriticalSection(&send_crsec);
	WakeConditionVariable(&start_reading_sign);
	SetEvent(hRDCEvent);
	return $LOG(exit_flag, "[%d/%d] : Streaming thread %d was stopped", pid, runp.cid, client_sock);	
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

	$LOG(STS$K_INFO, "[%d/%d] : Started, net I/O chan = %d", pid, runp.cid, runp.chan);

	/*
	 * Create Event for ReadDirectoryChangesW
	 */
	if ( (hRDCEvent = CreateEvent(NULL, FALSE, FALSE, NULL)) == NULL )
		return $LOG(STS$K_FATAL, "[%d/%d] : CreateEvent() failure -> %d", pid, runp.cid, GetLastError());

	/*
	 * Initialize WSA
	 */
	if ( WSAStartup(MAKEWORD(2, 2), &WsaData) != NO_ERROR )
		return $LOG(STS$K_FATAL, "[%d/%d] : WSAStartup(2.2) :  %d", pid, runp.cid, GetLastError());
	$TRACE(__TFAC__ "[%d/%d] : WSA Initialization (v2.2) : SUCCESS", pid, runp.cid);	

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
	if ( (scan_tid = CreateThread(NULL, 0, read_stream, (void*)$ASCPTR(&runp.dir), 0, NULL)) == NULL )
	{
		closesocket(runp.chan);
		return $LOG(STS$K_FATAL, "[%d/%d] : Creation scanning thread was failed : %d", pid, runp.cid, GetLastError());
	}

	/*
	 * Start streaming thread
	 */
	if ( (strm_tid = CreateThread(NULL, 0, send_stream, (void*)&runp.chan, 0, NULL)) == NULL )
	{
		closesocket(runp.chan);
		return $LOG(STS$K_FATAL, "[%d/%d] : Creation streaming thread was failed : %d", pid, runp.cid, GetLastError());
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
			exit_flag = $LOG(STS$K_ERROR, "[%d/%d] : Waiting stream files timeout, aborting...", pid, runp.cid);			
		}
		else if ( status == WAIT_FAILED )
			$LOG(STS$K_ERROR, "[%d/%d] : WaitForSingleObject() failed -> %d", pid, runp.cid, GetLastError());
	}
	
	WaitForSingleObject(strm_tid, 100);	
	WaitForSingleObject(scan_tid, 100);			
	TerminateThread(scan_tid, 0);
	TerminateThread(strm_tid, 0);
	CloseHandle(hRDCEvent);
	status = closesocket(runp.chan);
	$LOG(exit_flag, "[%d/%d] : Stopped, net I/O chan = %d, closesocket status = %d", pid, runp.cid, runp.chan, status);
	return exit_flag;
}



