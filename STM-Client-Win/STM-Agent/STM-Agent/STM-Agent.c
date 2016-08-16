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
 *	 9-AUG-2016	RRL	Some non-principal code reorganizing, clean from  unused stuff.
 *	10-AUG-2016	RRL	Added reset the 'miss count' in the read_stream_file().
 *	11-AUG-2016	RRL	Added reset of the sequence number checking in case when a incomming sequence is out of MAXDEVIATION range.
 *				correct diagnositc message;
 *	15-AUG-2016	RRL	Redesign a logic of the read_stream_file() in part of hit 'zero block';
 *				changed buffering related options.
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
#define		__TFAC__ "AGENT: "		/* Special prefix for $TRACE			*/
#include	"StarLet.h"			/* Trace and logging utils			*/

/* Global configuration parameters  */
ASC		dir = {$ASCINI("%TEMP\\vcache")};/* A directory to keep accumulated files	*/
int		trace = 1,			/* Produce extensible diagnostic output		*/
		chan = -1,			/* Descriptor of I/O network channel		*/
		cid = 0,			/* A channel id, used internally		*/
		delay = 0;			/* Delay in seconds before start streaming	*/

OPTS optstbl [] =
{
	{$ASCINI("cid"),	&cid,	0,		OPTS$K_INT},
	{$ASCINI("dir"),	&dir,	sizeof(dir.sts),OPTS$K_STR},
	{$ASCINI("trace"),	&trace,	0,		OPTS$K_OPT},
	{$ASCINI("chan"),	&chan,	0,		OPTS$K_INT},
	{$ASCINI("delay"),	&delay,	0,		OPTS$K_INT},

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
				"Cache-Control: no-cache, max-age=0\r\n"				
				"Expires: Mon, 17 Nov 1958 00:00:01\r\n"
				"Server: StarLet-TV/Peer-Agent/X.01/Build at " __DATE__ " " __TIME__ "\r\n"
				"\r\n"
			  };

DWORD	pid;					/* pid of process				*/
int	exit_flag;				/* Global 'stop working' flag			*/
HANDLE	hRDCEvent;				/* Event for ReadDirectoryChangesW timeout	*/

#define	IOBUFSZ		4096			/* A size of single buffer			*/
#define	IOBUFCNT	1024			/* A total number of buffers			*/
#define	IOTMO		1000			/* I/O timeout in milliseconds			*/
#define	RETRYCOUNT	3
#define	MAXDEVIATION	120			/* A maximum deviation of the sequence number	*/


struct _stm_buf					/* One item of Stream buffer			*/
{
	ENTRY	links;				/* Left, right links, used by queue macros	*/
	int	len;				/* Actual length of data in the buffer		*/
	char buf[IOBUFSZ];			/* Buffer itself				*/
} _stm_buf_area[IOBUFCNT];			/* We declare a static buffers area		*/


QUEUE	free_bufs = QUEUE_INITIALIZER,
	busy_bufs = QUEUE_INITIALIZER;

/* Primitives to performs signaling */
CONDITION_VARIABLE	start_reading_sign,
			start_sending_sign;

CRITICAL_SECTION	read_crsec,
			send_crsec;

/*
 * Output usage syntax
 */
int usage ()
{
	puts(_usage);
	return STS$K_WARN;
}

#if 0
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
				status = $LOG(STS$K_ERROR, "CID=%d : SleepConditionVariableCS() -> %d", cid, status);
				break;
			}
			else if ( status != ERROR_TIMEOUT )
				$TRACE(__TFAC__ "CID=%d : Wake-up on 'start READing!!!' signal", cid);
		}

		if ( exit_flag )
			break;

		/*
		 * Try to read a next portion into the buffer
		 */
		if ( !ReadFile(hFile, sbuf->buf, IOBUFSZ, &sbuf->len, NULL) )		
		{
			$INSQHEAD(&free_bufs, sbuf, &count);
			status = $LOG(STS$K_ERROR, "CID=%d : ReadFile() error : %d", cid, GetLastError());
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
				status = $LOG(STS$K_ERROR, "CID=%d : Insert to busy buffers pool error : %d", cid, status);
				break;
			}

			/*
			 * Number of busy buffers is 1 / 25% / 50% / 75% /100%
			 */			
			if ( !count || (count == (IOBUFCNT/4-1)) || (count == (IOBUFCNT/2-1)) || (count == (IOBUFCNT-IOBUFCNT/4-1)) || (count == (IOBUFCNT-1)) )
			{
				WakeConditionVariable(&start_sending_sign);
				$TRACE(__TFAC__ "CID=%d : Start SENDing!!! Ready buffers count = %d", cid, count+1);
			}
		}
	}

	DeleteCriticalSection(&read_crsec);
	return status;
}


// BackUp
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
			status = $LOG(STS$K_ERROR, "CID=%d : ReadFile() error : %d", cid, GetLastError());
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
			$LOG(STS$K_INFO, "CID=%d : Waiting new pieces in file", cid);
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
				status = $LOG(STS$K_ERROR, "CID=%d : SleepConditionVariableCS() -> %d", cid, status);
				break;
			}
			else if ( status != ERROR_TIMEOUT )
				$TRACE(__TFAC__ "CID=%d : Wake-up on 'start READing!!!' signal", cid);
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
			status = $LOG(STS$K_ERROR, "CID=%d : Insert to busy buffers pool error : %d", cid, status);
			break;
		}

		/*
		 * Number of busy buffers is 1 / 25% / 50% / 75% /100%
		 */			
		if ( !count || (count == (IOBUFCNT/4-1)) || (count == (IOBUFCNT/2-1)) || (count == (IOBUFCNT-IOBUFCNT/4-1)) || (count == (IOBUFCNT-1)) )
		{
			WakeConditionVariable(&start_sending_sign);
			$TRACE(__TFAC__ "CID=%d : Start SENDing!!! Ready buffers count = %d", cid, count+1);
		}		

		status = SetFilePointer(hFile, -buflen2, 0, FILE_CURRENT);
	}

	DeleteCriticalSection(&read_crsec);
	return status;
}
#endif


#if 0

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
int read_stream_file(HANDLE hFile, char* fname)
{
int status = STS$K_SUCCESS, i, *iptr, flag = 1;
DWORD	dTimeout = IOTMO, misscnt = 0;
struct _stm_buf	*sbuf1 = NULL, *sbuf2 = NULL;

	/* Get buffer for reading first portion from file	*/ 
	while ( !exit_flag && ($REMQHEAD(&free_bufs, &sbuf1, &i) != SS$_NORMAL) )
	{
		EnterCriticalSection(&read_crsec);
		status = SleepConditionVariableCS(&start_reading_sign, &read_crsec, dTimeout);
		LeaveCriticalSection(&read_crsec);
			
		if ( !status && ((status = GetLastError()) != ERROR_TIMEOUT) )
			return exit_flag = $LOG(STS$K_FATAL, "CID=%d : SleepConditionVariableCS() -> %d", cid, status);

		if ( status != ERROR_TIMEOUT )
			$TRACE(__TFAC__ "CID=%d : Wake-up on 'start READing!!!' signal", cid);
	}

	/* Read a data from file in the first buffer		*/
	if ( !ReadFile(hFile, sbuf1->buf, IOBUFSZ, (LPDWORD ) &sbuf1->len, NULL) ) 
		return $LOG(STS$K_ERROR, "CID=%d : ReadFile() error : %d", cid, GetLastError());	
	else if ( !sbuf1->len )
	{
		if ( (status = $INSQTAIL(&free_bufs, sbuf1, &i)) != SS$_NORMAL )			
			exit_flag = $LOG(STS$K_FATAL, "CID=%d : Insert to free buffers pool error : %d", cid, status);

		return STS$K_SUCCESS;
	}	

	while ( !exit_flag )
		{
		/* Get second buffer	*/
		if ( !sbuf2 )
			{
			while ( !exit_flag && ($REMQHEAD(&free_bufs, &sbuf2, &i) != SS$_NORMAL) )
				{
				EnterCriticalSection(&read_crsec);
				status = SleepConditionVariableCS(&start_reading_sign, &read_crsec, dTimeout);
				LeaveCriticalSection(&read_crsec);
			
				if ( !status && ((status = GetLastError()) != ERROR_TIMEOUT) )
					return exit_flag = $LOG(STS$K_FATAL, "CID=%d : SleepConditionVariableCS() -> %d", cid, status);

				if ( status != ERROR_TIMEOUT )
					$TRACE(__TFAC__ "CID=%d : Wake-up on 'start READing!!!' signal", cid);
				}
			}

		/* Read second buffer from file	*/
		if ( !ReadFile(hFile, sbuf2->buf, IOBUFSZ, (LPDWORD ) &sbuf2->len, NULL) ) 
			return $LOG(STS$K_ERROR, "CID=%d : ReadFile() error : %d", cid, GetLastError());	
		else if ( sbuf2->len < IOBUFSZ )
			{	/* EOF */
			if ( (status = $INSQTAIL(&busy_bufs, sbuf1, &i)) != SS$_NORMAL )			
				exit_flag = $LOG(STS$K_FATAL, "CID=%d : Insert to busy buffers pool error : %d", cid, status);
			if ( (status = $INSQTAIL(&free_bufs, sbuf2, &i)) != SS$_NORMAL )			
				exit_flag = $LOG(STS$K_FATAL, "CID=%d : Insert to free buffers pool error : %d", cid, status);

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
		 * Check a data in the buffer for a consecution of zero octets (we don't expect so in the real multimedia stream),
		 * for performance reason  stepping by 4 bytes.
		 */
		for (i = sbuf2->len/sizeof(int), iptr = (int *) &sbuf2->buf; i && (*iptr); i--, iptr++);

		$LOG(STS$K_INFO, "i = %d, sbuf2->len = %d", i, sbuf2->len);


		if ( i  < ((sbuf2->len/sizeof(int))/3) )
			{
			/* Put ready buffer into the 'ready buffers pool'	*/
			if ( (status = $INSQTAIL(&busy_bufs, sbuf1, &i)) != SS$_NORMAL )
				{
				exit_flag = status = $LOG(STS$K_ERROR, "CID=%d : Insert to busy buffers pool error : %d", cid, status);
				break;
				}

			/* Signaling to waiters, level: 1 / 25% / 50% / 75% /100%	*/			
			if ( !i || (i == (IOBUFCNT/4-1)) || (i == (IOBUFCNT/2-1)) || (i == (IOBUFCNT-IOBUFCNT/4-1)) || (i == (IOBUFCNT-1)) )
				{
				WakeConditionVariable(&start_sending_sign);
				$TRACE(__TFAC__ "CID=%d : Start SENDing!!! Ready buffers count = %d", cid, i + 1);
				}			
		
			sbuf1 = sbuf2;
			sbuf2 = NULL;
			misscnt = 0;

			continue;
			}

		/* 
		 * If we have got the data from the file into the two buffer and zero-bytes was took place
		 * we have to wait some time and re-read current fragment from file
		 */
		if ( misscnt++ > RETRYCOUNT )
			{
			misscnt = 0;

			continue;
			}


		/*
		* Move file pointer back to previous position (before read first buffer),
		* wait 0,5 seconds for incomming data from a network ...
		*/
		status = SetFilePointer(hFile, - sbuf2->len, 0, FILE_CURRENT);

		$LOG(STS$K_WARN, "CID=%d : Waiting pieces in file '%s' ... (%d/%d)", cid, fname, misscnt, RETRYCOUNT);

		Sleep(IOTMO); /* Sleep ... and wait that new data will be received and stored in the file ...*/
		}

	return status;
}
#endif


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
int read_stream_file(HANDLE hFile, char* fname)
{
int status = STS$K_SUCCESS, i, *iptr;
DWORD	dTimeout = 2000, misscnt = 0;
struct _stm_buf	*sbuf = NULL;

	Sleep(128);	/* Expiremental */

	while ( !exit_flag )
		{
		if ( !sbuf )
			{
			while ( !exit_flag && ($REMQHEAD(&free_bufs, &sbuf, &i) != SS$_NORMAL) )
				{
				EnterCriticalSection(&read_crsec);
				status = SleepConditionVariableCS(&start_reading_sign, &read_crsec, dTimeout);
				LeaveCriticalSection(&read_crsec);
			
				if ( !status && ((status = GetLastError()) != ERROR_TIMEOUT) )
					return exit_flag = $LOG(STS$K_FATAL, "CID=%d : SleepConditionVariableCS() -> %d", cid, status);

				if ( status != ERROR_TIMEOUT )
					$TRACE(__TFAC__ "CID=%d : Wake-up on 'start READing!!!' signal", cid);
				}
			}

		if ( !ReadFile(hFile, sbuf->buf, IOBUFSZ, (LPDWORD ) &sbuf->len, NULL) ) 
			return $LOG(STS$K_ERROR, "CID=%d : ReadFile() error : %d", cid, GetLastError());	
		else if ( sbuf->len < IOBUFSZ )
			{	/* EOF */
			if ( (status = $INSQTAIL(&busy_bufs, sbuf, &i)) != SS$_NORMAL )			
				exit_flag = $LOG(STS$K_FATAL, "CID=%d : Insert to busy buffers pool error : %d", cid, status);

			return STS$K_SUCCESS;
			}	

		/*
		 * Check a data in the buffer for a consecution of zero octets (we don't expect so in the real multimedia stream),
		 * for performance reason  stepping by 4 bytes.
		 */
		for (i = 64, iptr = (int *) &sbuf->buf[IOBUFSZ - i*sizeof(int)]; i && !(*iptr); i--, iptr++);

		if ( i )
			{
			/* Put ready buffer into the 'ready buffers pool'	*/
			if ( (status = $INSQTAIL(&busy_bufs, sbuf, &i)) != SS$_NORMAL )
				{
				exit_flag = status = $LOG(STS$K_ERROR, "CID=%d : Insert to busy buffers pool error : %d", cid, status);
				break;
				}

			/* Signaling to waiters, level: 1 / 25% / 50% / 75% /100%	*/			
			if ( !i || (i == (IOBUFCNT/4-1)) || (i == (IOBUFCNT/2-1)) || (i == (IOBUFCNT-IOBUFCNT/4-1)) || (i == (IOBUFCNT-1)) )
				{
				WakeConditionVariable(&start_sending_sign);
				$TRACE(__TFAC__ "CID=%d : Start SENDing!!! Ready buffers count = %d", cid, i + 1);
				}			

			sbuf = NULL;
			misscnt = 0;

			continue;
			}


#if	0	/* DEBUG stuff - should be killed after some time ...*/
		$LOG(STS$K_INFO, "i = %d, sbuf2->len = %d, *iptr = %d, off = %d", i, sbuf->len, *iptr, ((char *) iptr) - &sbuf->buf);

		
		i = 32;;
		iptr = (int *) &sbuf->buf[IOBUFSZ - i*sizeof(int)];


		$DUMPHEX(iptr, i*sizeof(int));
#endif

		/* 
		 * If we have got the data from the file into the two buffer and zero-bytes was took place
		 * we have to wait some time and re-read current fragment from file - but no more then RETRYCOUNT times
		 */
		if ( ++misscnt > RETRYCOUNT )
			{
			$LOG(STS$K_ERROR, "CID=%d : '%s' - skip block after %d attempts.", cid, fname, misscnt);

			misscnt = 0;

			continue;
			}


		/*
		* Move file pointer back to previous position (before read first buffer),
		* wait 0,5 seconds for incomming data from a network ...
		*/
		if ( INVALID_SET_FILE_POINTER == (status = SetFilePointer(hFile, -sbuf->len, 0, FILE_CURRENT)) )
			$LOG(STS$K_ERROR, "CID=%d : SetFilePointer() -> %d, error : %d", cid, status, GetLastError());

		$LOG(STS$K_WARN, "CID=%d : '%s' - waiting %d milliseconds ... (%d/%d)", cid, fname, IOTMO, misscnt, RETRYCOUNT);

		Sleep(IOTMO); /* Sleep ... and wait that new data will be received and stored in the file ...*/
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
DWORD WINAPI read_stream(void *arg)
{	
char    *dirname = (char*)arg, fname[MAX_PATH] = {0}, PathMask[MAX_PATH], Buffer[1024 * 128], 
	FileName[MAX_PATH] = {0}, buf[32], *cp, scid[255];
int	status = 0, i, fseq = 0, nextOffset = 0, scid_len;
WIN32_FIND_DATA fspec = {0}, fspec2 = {0};	
FILE_NOTIFY_INFORMATION* pInfo = NULL;
HANDLE	hFile, hDir, hEvent;
OVERLAPPED RDCOverlapped;
DWORD	BytesReturned, dwOffset = 0;

	$LOG(STS$K_SUCCESS, "CID=%d : Start scanning thread for '%s' ...", cid, $ASCPTR(&dir));
	scid_len = sprintf(scid, "%d", cid);

	/*
	 * Now we will wait new files via WINAPI notify mechanism
	 * For realize it we need to open target dir with flag FILE_LIST_DIRECTORY 
	 * and wait notifications by using ReadDirectoryChanges(...)
	 */
	if ( (hDir = CreateFile(dirname, FILE_LIST_DIRECTORY, FILE_SHARE_READ | FILE_SHARE_WRITE, 
			NULL, OPEN_EXISTING, FILE_FLAG_BACKUP_SEMANTICS | FILE_FLAG_OVERLAPPED, NULL)) == INVALID_HANDLE_VALUE )  
		return exit_flag = $LOG(STS$K_FATAL, "CID=%d : CreateFile('%s') : %d", cid, dirname, GetLastError());

	memset(&RDCOverlapped, 0,  sizeof(RDCOverlapped));
	RDCOverlapped.hEvent = CreateEvent(NULL, FALSE, FALSE, NULL);

	if ( !ReadDirectoryChangesW(hDir, &Buffer, sizeof(Buffer), FALSE, FILE_NOTIFY_CHANGE_LAST_WRITE, &BytesReturned, &RDCOverlapped, NULL) )
		return exit_flag = $LOG(STS$K_FATAL, "CID=%d : ReadDirectoryChangesW('%s') failure -> %d", pid,  cid, dirname, GetLastError());

	/*
	 * Make a directory specification (construct files filter)
	 */
	sprintf(PathMask, "%s\\%d---*.dat", dirname, cid);

	/*
	 * Scan given directory for *.dat files ...
	 */
	if ( INVALID_HANDLE_VALUE == (hFile = FindFirstFile(PathMask, &fspec)) && ((status = GetLastError()) != ERROR_FILE_NOT_FOUND) ) 
		return exit_flag = $LOG(STS$K_ERROR,	"CID=%d : FindFirstFile('%s') failure : %d\n"
							"CID=%d : Scanning thread for '%s' was stopped", 
							cid, dirname, status, cid, dirname);	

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
	if ( fname[0] && ((hFile = CreateFile(fname, GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE, NULL, 
			OPEN_EXISTING, FILE_FLAG_NO_BUFFERING | FILE_FLAG_SEQUENTIAL_SCAN, NULL)) != INVALID_HANDLE_VALUE) )
	{

		if ( cp = strstr(fname, "---") )
		{
			if ( sscanf(cp, "---%10[^\n.]", buf) )
				fseq = atoi(buf);

		//	$LOG(STS$K_INFO, "CID=%d : '%s', Seq. No = %d", cid, fname, fseq);
		}
	
		$LOG(STS$K_INFO, "CID=%d : Start transferring '%s'", cid, fname);
		SetEvent(hRDCEvent);

		if ( read_stream_file(hFile, fname) != STS$K_SUCCESS )
			$LOG(STS$K_ERROR, "CID=%d : Error while reading from file '%s' : %d", cid, fname, GetLastError());

		CloseHandle(hFile);
		$LOG(STS$K_INFO, "CID=%d : Transferring '%s' finished", cid, fname);
	}
	else
	{
		$LOG(STS$K_INFO, "CID=%d : Delay %d sec", cid, delay);
		Sleep(delay * 1000);	
	}

	$LOG(STS$K_INFO, "CID=%d : Start waiting new files ...", cid);
	
	/*
	 * Wait new files via notify mechanism
	 */
	while ( !exit_flag )
	{
		if ( (status = WaitForSingleObject(RDCOverlapped.hEvent, 5000)) == WAIT_TIMEOUT )
			continue;
		else if ( status == WAIT_FAILED )
			return exit_flag = $LOG(STS$K_ERROR, "CID=%d : WaitForSingleObject() failed -> %d", cid, GetLastError());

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
			FileName[status/2 + status % 2] = 0;	

			/*
			 * Skip files with another content_id`s and any types exclude *.dat
			 */			
			if ( !strstr(FileName, ".dat") || strnicmp(FileName, scid, scid_len) )
				continue;			

			/*
			 * Check file sequence
			 */
			if ( cp = strstr(FileName, "---") )
			{
				if ( sscanf(cp, "---%10[^\n.]", buf) )
				{					
					if ( fseq ==  (status = atoi(buf)) )
						continue;
					else if ( !$ISINRANGE(status , fseq - MAXDEVIATION, fseq + MAXDEVIATION) )
						{
						/*
						* A sequence of the new file is out of range - we need to resyncronizing
						*/
						$LOG(STS$K_WARN, "CID=%d : '%s' out of range [%d ; %d], reset sequence %d to = %d", 
							cid, buf, fseq - MAXDEVIATION, fseq + MAXDEVIATION, fseq, status);
						fseq = status;

						}
					else if ( fseq > status )
						{
						$LOG (STS$K_ERROR, "CID=%d : '%s' out of sequence (expected > %u)", cid, buf, fseq);
						continue;
						}
					else	{
						$LOG(STS$K_INFO, "CID=%d : Current Seq. No = %d, new Seq. No = %s", cid, fseq, buf);
						fseq = status;						
						}
				}
			}	

			/*
			 * Open next file in directory
			 */
			sprintf(fname, "%s\\%s", dirname, FileName);		
			if ( (hFile = CreateFile(fname, GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE, NULL, OPEN_EXISTING, 0, NULL)) == INVALID_HANDLE_VALUE )				
			{
				if ( (status = GetLastError()) != ERROR_SHARING_VIOLATION )
					$LOG(STS$K_ERROR, "CID=%d : Opening file '%s' failure : %d", cid, fname, status);
				continue;
			}					

			/*
			 * Sent Signal for prevent destroy this thread
			 */						
			SetEvent(hRDCEvent);	
			
			/*
			 *  Reading file to stream buffer
			 */
			$LOG(STS$K_INFO, "CID=%d : Start transferring '%s'", cid,  fname);
			if ( read_stream_file(hFile, fname) != STS$K_SUCCESS )
				$LOG(STS$K_ERROR, "CID=%d : Reading from file '%s' failure : %d", cid, fname, GetLastError());

			CloseHandle(hFile);
			$LOG(STS$K_INFO, "CID=%d : Transferring '%s' finished.", cid, fname);
		} 

		if ( !ReadDirectoryChangesW(hDir, &Buffer, sizeof(Buffer), FALSE, FILE_NOTIFY_CHANGE_LAST_WRITE, &BytesReturned, &RDCOverlapped, NULL) )
			return exit_flag = $LOG(STS$K_FATAL, "CID=%d : ReadDirectoryChangesW('%s') failure -> %d", pid,  cid, dirname, GetLastError());	
	}

	WakeConditionVariable(&start_sending_sign);
	SetEvent(hRDCEvent);
	return $LOG(exit_flag, "CID=%d : Scanning thread for '%s' was stopped", cid, dirname);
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
int status = 0, i, client_sock = *(int*)arg;
DWORD dTimeout = IOTMO;
struct _stm_buf	*sbuf;

	$LOG(STS$K_SUCCESS, "CID=%d : Start sending video data on net I/O chan = %d ...", cid, client_sock);

	/*
	 * Send HTTP's header of answer to client
	 */
	if ( (status = send(client_sock, ans, sizeof(ans)-1, 0)) != (sizeof(ans)-1) )
		return	exit_flag = $LOG(STS$K_ERROR, "CID=%d : Error while sending answer header to client : %d", cid, GetLastError());

	/*
	 * Start sending video stream
	 */
	while ( !exit_flag )
	{
		/*
		 * Wait and get chunk/portion of data from stream buffer
		 */
		while ( !exit_flag && ($REMQHEAD(&busy_bufs, &sbuf, &i) != SS$_NORMAL) )
		{
			/*
			 * Start waiting for any busy buffer
			 */
			EnterCriticalSection(&send_crsec);
			status = SleepConditionVariableCS(&start_sending_sign, &send_crsec, dTimeout);
			LeaveCriticalSection(&send_crsec);

			if ( !status && ((status = GetLastError()) != ERROR_TIMEOUT) )
			{
				exit_flag = $LOG(STS$K_ERROR, "CID=%d : SleepConditionVariableCS() -> %d", cid, status);
				break;
			}
			else if ( status != ERROR_TIMEOUT )
				$TRACE(__TFAC__ "CID=%d : Wake-up on 'start SENDing' signal", cid);
		}

		if ( exit_flag ) 
			break;

		/*
		 * Send portion to terminal
		 */
		if ( sbuf->len != (status = send(client_sock, sbuf->buf, sbuf->len, 0)) )
		{
			$LOG(STS$K_INFO, "CID=%d : Stream sending stopped, error code: %d", cid, (status = GetLastError()));
			(status == WSAECONNRESET) ? (exit_flag = STS$K_SUCCESS) : (exit_flag = STS$K_ERROR);
			break;
		}

		/*
		 * Return buffer to free buffers pool
		 */
		if ( (status = $INSQTAIL(&free_bufs, sbuf, &i)) != SS$_NORMAL )
		{
			exit_flag = $LOG(STS$K_ERROR, "CID=%d : Insert to busy buffers pool error : %d", cid, status);
			break;
		}

		/*
		 * Number of free buffers 50% / 75% / 90% / 100% - send signal
		 */
		if ( (i == (IOBUFCNT/2-1)) || (i == (IOBUFCNT-IOBUFCNT/4-1)) || (i == (IOBUFCNT-IOBUFCNT/10-1)) || (i == (IOBUFCNT-1)) )
		{
			WakeConditionVariable(&start_reading_sign);
			$TRACE(__TFAC__ "CID=%d : Start READing!!! Ready buffers count = %d", cid, i+1);
		}
	}
	

	WakeConditionVariable(&start_reading_sign);
	SetEvent(hRDCEvent);
	return $LOG(exit_flag, "CID=%d : Streaming thread %d was stopped", cid, client_sock);	
}


/*
 * Main function: start scanning and streaming threads
 */
int main (int argc, char *argv[])
{
int status, i;
HANDLE scan_tid, strm_tid;
WSADATA WsaData;

	/*
	 * Parse arguments
	 */
	if ( argc < 2 )
		return usage();

	/*
	 * Process command line arguments
	 */
	__starlet$getparams(argc, argv, optstbl);
	__starlet$showparams(optstbl);

	$LOG(STS$K_INFO, "CID=%d : Started, net I/O chan = %d", cid, chan);

	/*
	 * Create Event for ReadDirectoryChangesW
	 */
	if ( (hRDCEvent = CreateEvent(NULL, FALSE, FALSE, NULL)) == NULL )
		return $LOG(STS$K_FATAL, "CID=%d : CreateEvent() failure -> %d", cid, GetLastError());

	/*
	 * Initialize WSA
	 */
	if ( WSAStartup(MAKEWORD(2, 2), &WsaData) != NO_ERROR )
		return $LOG(STS$K_FATAL, "CID=%d : WSAStartup(2.2) :  %d", cid, GetLastError());

	/*
	 * Free buffer pool pre initialization
	 */
	for (i = 0; i < IOBUFCNT; i++)
		$INSQTAIL(&free_bufs, &_stm_buf_area[i], &status);

	/*
	 * Start dir scanning thread
	 */
	InitializeCriticalSection(&read_crsec);
	if ( (scan_tid = CreateThread(NULL, 0, read_stream, (void*)$ASCPTR(&dir), 0, NULL)) == NULL )
	{
		closesocket(chan);
		return $LOG(STS$K_FATAL, "CID=%d : Creation scanning thread was failed : %d", cid, GetLastError());
	}

	/*
	 * Start streaming thread
	 */
	InitializeCriticalSection(&send_crsec);
	if ( (strm_tid = CreateThread(NULL, 0, send_stream, (void*)&chan, 0, NULL)) == NULL )
	{
		closesocket(chan);
		return $LOG(STS$K_FATAL, "CID=%d : Creation streaming thread was failed : %d", cid, GetLastError());
	}
	
	/*
	 * Monitor scan_dir thread and terminate it no stream files in dir after specified time (exit on timeout) 
	 */
	while ( !exit_flag )
	{
		status = WaitForSingleObject(hRDCEvent, 300000);

		if ( status == WAIT_TIMEOUT )
		{
			exit_flag = $LOG(STS$K_ERROR, "CID=%d : Waiting stream files timeout, aborting...", cid);
			break;
		}
		else if ( status == WAIT_FAILED )
			$LOG(STS$K_ERROR, "CID=%d : WaitForSingleObject() failed -> %d", cid, GetLastError());
	}


	WaitForSingleObject(strm_tid, 100);	
	WaitForSingleObject(scan_tid, 100);			

	TerminateThread(scan_tid, 0);
	TerminateThread(strm_tid, 0);
	
	DeleteCriticalSection(&read_crsec);
	DeleteCriticalSection(&send_crsec);

	CloseHandle(hRDCEvent);

	status = closesocket(chan);

	return	$LOG(exit_flag, "CID=%d : Stopped, net I/O chan = %d, closesocket status = %d", cid, chan, status);
}