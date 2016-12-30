#define	__MODULE__	"STM-AGENT"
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
 *	11-AUG-2016	RRL	Added reset of the sequence number checking in case when a incoming sequence is out of MAXDEVIATION range.
 *				correct diagnositc message;
 *	15-AUG-2016	RRL	Redesign a logic of the read_stream_file() in part of hit 'zero block';
 *				changed buffering related options.
 *	17-AUG-2016	RRL	Redesigned a global idle monitoring with ordinary int flag.
 *	13-SEP-2016	RRL	Added additional checking of 'exit_flag' in the read_file_stream() to prevent ACCVIO.
 *	15-SEP-2016	RRL	Removed unused stuff,;
 *					read_stream () redesigned file sequence checking,
 *					fixed a bug in matching file against CID;
 *					some other non-principal cosmetic changes;
 *	16-DEC-2016	RRL	Changed I/O granularity (I/O read/write size) to align to MPEG TS's packet size (188 bytes);
 *				IOTMO from 1000 mseconds to 1500 mseconds;
 *				increased a number of buffers from 1024 -> 1536;
 *	23-DEC-2016	RRL	Improved diagnostic messages.
 *	27-DEC-2016	RRL	Replaced "FILE_FLAG_NO_BUFFERING | FILE_FLAG_SEQUENTIAL_SCAN" with 0 due error 87 during
 *				ReadFile().
 *	30-DEC-2016	RRL	Create a system's wide semaphore to help Downloader checking a reader of the CID;
 *				commented some unuseful stuff.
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
#define		_DEBUG

#define		__FAC__	"AGENT"			/* Enable empty FAC prefix			*/
#define		__TFAC__ __FAC__ ": "		/* Special prefix for $TRACE		*/
#include	"StarLet.h"			/* Trace and logging utils			*/

/* MPEGDEFS.H	*/
#define MPEG2TS$K_SYNCBYTE	0x47
#define MPEG2TS$K_PKTSZ		188

/* Global configuration parameters  */
ASC		dir = {$ASCINI("%TEMP\\vcache")};/* A directory to keep accumulated files	*/
int		trace = 0,			/* Produce extensible diagnostic output		*/
		chan = -1,			/* Descriptor of I/O network channel		*/
		cid = 0,			/* A channel id, used internally		*/
		delay = 7;			/* Delay in seconds before start streaming	*/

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
static const char ans[] = {	"HTTP/1.1 200 OK" CRLF 
				"Version: HTTP/1.1" CRLF 
				"Content-Type: video/mp2t" CRLF 
				"Accept-Ranges: bytes" CRLF 
				"Cache-Control: no-cache, max-age=0" CRLF 				
				"Expires: Mon, 17 Nov 1958 00:00:01" CRLF 
				"Server: StarLet-TV/Peer-Agent/X.35/Build at " __DATE__ " " __TIME__ 
				CRLF CRLF 
			  };

DWORD	pid;					/* pid of process				*/
int	exit_flag, 				/* Global 'stop working' flag			*/
	idle_flag;				/* A global idle flag				*/
						/* A size of single buffer			*/

#define	IOBUFSZ		4096			/* An I/O buffers size				*/
						/* An I/O size alignet to MPEG TS packet size	*/
#define	IOREADSZ	((IOBUFSZ/MPEG2TS$K_PKTSZ) * MPEG2TS$K_PKTSZ)
#define	IOBUFCNT	(512+1024)		/* A total number of buffers			*/
#define	IOTMO		1500			/* I/O timeout in milliseconds			*/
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
int usage (void)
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
 *	fname[in] - name of current processed file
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
DWORD	dTimeout = IOTMO, misscnt = 0;
struct _stm_buf	*sbuf = NULL;

	Sleep(128);	/* Expiremental */

	while ( !exit_flag )
	{
		if ( !sbuf )
		{
			while ( !exit_flag && !(1 & (status = $REMQHEAD(&free_bufs, &sbuf, &i))) )
			{
				EnterCriticalSection(&read_crsec);
				status = SleepConditionVariableCS(&start_reading_sign, &read_crsec, dTimeout);
				LeaveCriticalSection(&read_crsec);
			
				if ( !status && ((status = GetLastError()) != ERROR_TIMEOUT) )
					return exit_flag = $LOG(STS$K_FATAL, "CID=%d : SleepConditionVariableCS() -> %d", cid, status);
			}
		}

		if ( exit_flag )
			break;

		if ( !ReadFile(hFile, sbuf->buf, IOREADSZ, (LPDWORD ) &sbuf->len, NULL) ) 
			return $LOG(STS$K_ERROR, "CID=%d : ReadFile() error : %d", cid, GetLastError());	
		else if ( sbuf->len < IOREADSZ )
		{	/* EOF */
			if ( (status = $INSQTAIL(&busy_bufs, sbuf, &i)) != SS$_NORMAL )			
				exit_flag = $LOG(STS$K_FATAL, "CID=%d : Insert to busy buffers pool error -> %d", cid, status);

			return STS$K_SUCCESS;
		}	

		/*
		 * Check a data in the buffer for a consecution of zero octets (we don't expect so in the real multimedia stream),
		 * for performance reason  stepping by 4 bytes.
		 */
		for (i = MPEG2TS$K_PKTSZ, iptr = (int *) &sbuf->buf[IOREADSZ - i*sizeof(int)]; i && !(*iptr); i--, iptr++);

		if ( i )
		{
			/* Put ready buffer into the 'ready buffers pool'	*/
			if ( (status = $INSQTAIL(&busy_bufs, sbuf, &i)) != SS$_NORMAL )
			{
				exit_flag = status = $LOG(STS$K_ERROR, "CID=%d : Insert to busy buffers pool error -> %d", cid, status);
				break;
			}
			
			/* Signaling to waiters, level: 1 / 25% / 50% / 75% /100%	*/			
			if ( !i || (i == (IOBUFCNT/4-1)) || (i == (IOBUFCNT/2-1)) || (i == (IOBUFCNT-IOBUFCNT/4-1)) || (i == (IOBUFCNT-1)) )
				WakeConditionVariable(&start_sending_sign);	

			sbuf = NULL;
			misscnt = 0;

			continue;
		}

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
			$LOG(STS$K_ERROR, "CID=%d : SetFilePointer() -> %d, error -> %d", cid, status, GetLastError());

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
char    *dirname = (char*)arg, fname[MAX_PATH] = {0}, PathMask[MAX_PATH], FileMask[MAX_PATH], Buffer[1024 * 128], 
	FileName[MAX_PATH] = {0};
int	status = 0, fseq = 0, nextOffset = 0;
WIN32_FIND_DATA fspec = {0}, fspec2 = {0};	
FILE_NOTIFY_INFORMATION* pInfo = NULL;
HANDLE	hFile, hDir;
OVERLAPPED RDCOverlapped;
DWORD	BytesReturned, dwOffset = 0;

	$LOG(STS$K_SUCCESS, "CID=%d : Start scanning thread for '%s' ...", cid, $ASCPTR(&dir));

	/*
	 * Now we will wait new files via WINAPI notify mechanism
	 * For realize it we need to open target dir with flag FILE_LIST_DIRECTORY 
	 * and wait notifications by using ReadDirectoryChanges(...)
	 */
	if ( (hDir = CreateFile(dirname, FILE_LIST_DIRECTORY, FILE_SHARE_READ | FILE_SHARE_WRITE, 
			NULL, OPEN_EXISTING, FILE_FLAG_BACKUP_SEMANTICS | FILE_FLAG_OVERLAPPED, NULL)) == INVALID_HANDLE_VALUE )  
		return exit_flag = $LOG(STS$K_FATAL, "CID=%d : CreateFile('%s') -> %d", cid, dirname, GetLastError());

	memset(&RDCOverlapped, 0,  sizeof(RDCOverlapped));
	RDCOverlapped.hEvent = CreateEvent(NULL, FALSE, FALSE, NULL);

	if ( !ReadDirectoryChangesW(hDir, &Buffer, sizeof(Buffer), FALSE, FILE_NOTIFY_CHANGE_LAST_WRITE, &BytesReturned, &RDCOverlapped, NULL) )
		return exit_flag = $LOG(STS$K_FATAL, "CID=%d : ReadDirectoryChangesW('%s') failure -> %d", cid, PathMask, GetLastError());

	/*
	 * Make a full and short file specification
	 */
	sprintf(PathMask, "%s\\%d---*.dat", dirname, cid);
	sprintf(FileMask, "%d---*.dat", cid);

	/*
	 * Scan directory for latest <cid>---*.dat files ...
	 */
	if ( INVALID_HANDLE_VALUE == (hFile = FindFirstFile(PathMask, &fspec)) && ((status = GetLastError()) != ERROR_FILE_NOT_FOUND) ) 
		return exit_flag = $LOG(STS$K_FATAL,	"CID=%d : FindFirstFile('%s') failure -> %d", cid, PathMask, status);	

	for (status = 1; hFile != INVALID_HANDLE_VALUE && status; status = FindNextFile(hFile, &fspec))
	{
		/* Is the current file oldest then previous - skip ?  */
		if ( CompareFileTime(&fspec.ftLastWriteTime, &fspec2.ftLastWriteTime) == -1 )
			continue;

		/* Store status block of the current file */
		fspec2 = fspec;
		sprintf(fname, "%s\\%s", dirname, fspec2.cFileName);
	}

	FindClose(hFile);

	/*
	 * Is there has been found existen file - send it to VT ...
	 */
	if ( fname[0] && ((hFile = CreateFile(fname, GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE, NULL, 
			OPEN_EXISTING, 0, NULL)) != INVALID_HANDLE_VALUE) ) // FILE_FLAG_NO_BUFFERING | FILE_FLAG_SEQUENTIAL_SCAN
		{
		if ( 2 == sscanf(fname, "%d---%d.dat", &fseq, &fseq) )
			$LOG(STS$K_INFO, "CID=%d : '%s', Seq. No = %d", cid, fname, fseq);
	
		$LOG(STS$K_INFO, "CID=%d : Start transferring '%s', idle_flag = %d", cid, fname, idle_flag);
		idle_flag = 0;

		if ( !(1 & read_stream_file(hFile, fname)) )
			$LOG(STS$K_ERROR, "CID=%d : Error while reading from file '%s' -> %d", cid, fname, GetLastError());

		CloseHandle(hFile);
		$LOG(STS$K_INFO, "CID=%d : Transferring '%s' finished", cid, fname);
		}
	else	{
		$LOG(STS$K_INFO, "CID=%d : Delay %d sec ... ", cid, delay);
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

			//$IFTRACE(trace, __TFAC__ "CID=%d : +dwOffset = %d, pInfo->Action = %d, ", cid, dwOffset, pInfo->Action);

			if ( pInfo->Action != (FILE_ACTION_MODIFIED) )
				continue;

			/*
			 * ReadDirectoryChangesW processes filenames in Unicode. We will convert them to a TCHAR format...			
			 */
			status = WideCharToMultiByte(CP_ACP, 0, pInfo->FileName, pInfo->FileNameLength, FileName, sizeof(FileName)/sizeof(char), NULL, NULL);
			FileName[status/2 + status % 2] = '\0';	

			/*
			 * Skip unrelated files ...
			 */
			if ( !(1 & __starlet$pattern_match(FileName, FileMask)) )
			{
				//$IFTRACE(trace, __TFAC__ "'%s' did not match to '%s', skip.", FileName, FileMask);
				continue;			
			}

			/*
			 * Check file sequence
			 */
			if ( (2 == sscanf(FileName, "%d---%d", &status, &status)) && !(status == fseq) )
			{					
				if ( !$ISINRANGE(status, fseq - MAXDEVIATION, fseq + MAXDEVIATION) )
				{
					/*
					* A sequence of the new file is out of range - we need to resynchronizing
					*/
					$LOG(STS$K_WARN, "CID=%d : %d out of range [%d %; %d], reset sequence %d to = %d", 
						cid, status, fseq - MAXDEVIATION, fseq + MAXDEVIATION, fseq, status);

					fseq = status;
				}
				else if ( fseq > status )
				{
					$LOG (STS$K_ERROR, "CID=%d : %d out of sequence (expected > %u)", cid, status, fseq);
					continue;
				}
				else	
				{
					$LOG(STS$K_INFO, "CID=%d : Current Seq. No = %d, new Seq. No = %d", cid, fseq, status);
					fseq = status;						
				}
			}
			else if ( fseq == status )
				continue;

			/*
			 * Open next file in directory
			 */
			sprintf(fname, "%s\\%s", dirname, FileName);		
			if ( (hFile = CreateFile(fname, GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE, NULL, OPEN_EXISTING, 0, NULL)) == INVALID_HANDLE_VALUE )				
			{
				if ( (status = GetLastError()) != ERROR_SHARING_VIOLATION )
					$LOG(STS$K_ERROR, "CID=%d : Opening file '%s' failure -> %d", cid, fname, status);

				continue;
			}					
			
			/*
			 *  Reading file to stream buffer
			 */
			$LOG(STS$K_INFO, "CID=%d : Start transferring '%s', idle_flag = %d", cid,  fname, idle_flag);
			idle_flag = 0;

			if ( !(1 & read_stream_file(hFile, fname)) )
				$LOG(STS$K_ERROR, "CID=%d : Reading from file '%s' failure -> %d", cid, fname, GetLastError());

			CloseHandle(hFile);
			$LOG(STS$K_INFO, "CID=%d : Transferring '%s' finished.", cid, fname);
		} 

		if ( !ReadDirectoryChangesW(hDir, &Buffer, sizeof(Buffer), FALSE, FILE_NOTIFY_CHANGE_LAST_WRITE, &BytesReturned, &RDCOverlapped, NULL) )
			return exit_flag = $LOG(STS$K_FATAL, "CID=%d : ReadDirectoryChangesW('%s') failure -> %d", pid,  cid, dirname, GetLastError());	
	}

	WakeConditionVariable(&start_sending_sign);
	return $LOG(exit_flag, "CID=%d : Scanning thread for '%s' was stopped", cid, PathMask);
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
int status = 0, i, client_sock = *(int*) arg;
DWORD dTimeout = IOTMO;
struct _stm_buf	*sbuf = NULL;

	$LOG(STS$K_SUCCESS, "CID=%d : Start sending video data on net I/O chan = %d ...", cid, client_sock);

	/*
	 * Send HTTP's header of answer to client
	 */
	i = sizeof(ans)-1;
	if ( (i != (status = send(client_sock, ans, i, 0))) )
		return	exit_flag = $LOG(STS$K_ERROR, "CID=%d : Error send header, send(%d, %d octets) -> %d, errno = %d", 
			cid, client_sock, i, status, GetLastError());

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

		}

		if ( exit_flag ) 
			break;

		/*
		 * Send portion to Video-Terminal
		 */
		if ( sbuf->len != (status = send(client_sock, sbuf->buf, sbuf->len, 0)) )
		{
			$LOG(STS$K_INFO, "CID=%d : Stream sending stopped, error code -> %d", cid, (status = GetLastError()));
			(status == WSAECONNRESET) ? (exit_flag = STS$K_SUCCESS) : (exit_flag = STS$K_ERROR);
			break;
		}

		/*
		 * Return buffer to free buffers pool
		 */
		if ( (status = $INSQTAIL(&free_bufs, sbuf, &i)) != SS$_NORMAL )
		{
			exit_flag = $LOG(STS$K_ERROR, "CID=%d : Insert to busy buffers pool error -> %d", cid, status);
			break;
		}

		/*
		 * Number of free buffers 50% / 75% / 90% / 100% - send signal
		 */
		if ( (i == (IOBUFCNT/2-1)) || (i == (IOBUFCNT-IOBUFCNT/4-1)) || (i == (IOBUFCNT-IOBUFCNT/10-1)) || (i == (IOBUFCNT-1)) )
		{
			WakeConditionVariable(&start_reading_sign);
			$IFTRACE(trace, __TFAC__ "CID=%d : Start READing!!! Ready buffers count = %d", cid, i+1);
		}
	}	

	WakeConditionVariable(&start_reading_sign);
	return $LOG(exit_flag, "CID=%d : Streaming thread %d was stopped", cid, client_sock);	
}


struct security_attributes
{
	SECURITY_ATTRIBUTES sa;
	SECURITY_DESCRIPTOR sd;
} sa;


int	init_security_attributes_allow_all (struct security_attributes *obj)
{

	memset(obj, 0, sizeof(struct security_attributes));

	obj->sa.nLength = sizeof (SECURITY_ATTRIBUTES);
	obj->sa.lpSecurityDescriptor = &obj->sd;
	obj->sa.bInheritHandle = FALSE;

	if ( !InitializeSecurityDescriptor (&obj->sd, SECURITY_DESCRIPTOR_REVISION) )
		return 0;
	if ( !SetSecurityDescriptorDacl (&obj->sd, TRUE, NULL, FALSE) )
		return 0;

	return	1;
} 


/*
 * Main function: start scanning and streaming threads
 */
int main (int argc, char *argv[])
{
int status, i;
HANDLE scan_tid, strm_tid;
WSADATA WsaData;
char	sema_name [MAX_PATH];
HANDLE	sema_hnd;

	/*
	 * Process command line arguments
	 */
	__starlet$getparams(argc, argv, optstbl);
	__starlet$showparams(optstbl);

	/**
	*/
	init_security_attributes_allow_all (&sa);

	sprintf(sema_name, "Global\\StarLet-TV-CID=%d", cid);

	if ( !(sema_hnd = CreateSemaphore(&sa.sa, 1, 1, sema_name)) )
		return	$LOG(STS$K_ERROR, "CreateSemaphore(%s), errno = %d", sema_name, GetLastError());

	$LOG(STS$K_INFO, "CID=%d : Started, net I/O chan = %d, sema = %s/%d", cid, chan, sema_name, sema_hnd);

	/*
	 * Initialize WSA
	 */
	if ( WSAStartup(MAKEWORD(2, 2), &WsaData) != NO_ERROR )
		return $LOG(STS$K_FATAL, "CID=%d : WSAStartup(2.2) -> %d", cid, GetLastError());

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
		return $LOG(STS$K_FATAL, "CID=%d : Creation scanning thread was failed -> %d", cid, GetLastError());
		}

	/*
	 * Start streaming thread
	 */
	InitializeCriticalSection(&send_crsec);
	if ( (strm_tid = CreateThread(NULL, 0, send_stream, (void*)&chan, 0, NULL)) == NULL )
		{
		closesocket(chan);
		return $LOG(STS$K_FATAL, "CID=%d : Creation streaming thread was failed -> %d", cid, GetLastError());
		}
	
	/* Looping ... waiting for something ... */
	while ( !exit_flag && ((idle_flag++)  < 60) )
		Sleep(3 * 1000);

	exit_flag = exit_flag ? exit_flag : idle_flag;

	WaitForSingleObject(strm_tid, 300);	
	WaitForSingleObject(scan_tid, 300);			
	
	DeleteCriticalSection(&read_crsec);
	DeleteCriticalSection(&send_crsec);

	status = closesocket(chan);

	return	$LOG(exit_flag, "CID=%d : Stopped, net I/O chan = %d, closesocket status = %d, idle_flag = %d", cid, chan, status, idle_flag);
}