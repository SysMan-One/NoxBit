#define	__MODULE__	"STM-AGENT"
#define	__REVISION__	"X.54-03"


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
 *				referred to infinity DO/While loop, because boff was not increased 
 *				(scan_dir() -> added statemenet "boff += pInfo->NextEntryOffset" before continie in compare notify with cid)
 *	08-DEC-2015	ARL	Added Event for stopping Agent if no stream files was in dir after specified time (exit on timeout) 
 *	08-DEC-2015	ARL	Fixed bug with high CPU usage (scan_dir() -> added statemenet "boff += pInfo->NextEntryOffset" before continue in checking notify type:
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
 *	12-JAN-2017	RRL	Added "Access-Control-Allow-Origin: *" in to the HTTP's answer to allow HTML5 working.
 *	20-JAN-2017	RRL	Moved from Hypervisor handling HLS requests, we suppose use 'Connection: keep-alive' 
 *				of the HTTP 1.1 feature.
 *	23-JAN-2017	RRL	Resolved a bug with new file skipping; s
 *				split processing of HLS and STREAM requests to two independed set of routines;
 *				correct ReadFile's EOF handling;
 *				this is supposed to be used in HLS mode to form correct 'duration' .M3U8 attributes.
 *	24-JAN-2017	RRL	Some code cosmetic changes; fixed bug in the read_request() with incorrect input buffer pointer;
 *	27-JAN-2017	RRL	Fixed disconnection handling in the read_request();
 *	29-JAN-2017	RRL	Disabled a piece of code to check zero filed block to exclude a long freezes in case when a big numbers 
 *				of zero-block take place in files.
 *
 *	30-JAN-2017	RRL	Changed logic in case of zero-blocks in file: stop reading file after 'RETRYCOUNT' attempts.
 *
 *	15-FEB-2017	RRL	Removed unused stuff, other cosmetic changes.
 *				
 *	 1-MAR-2017	RRL	Changed size of buffers to reorganize I/O.
 *
 *	 6-APR-2017	RRL	Added log2tray() routine to performs sending messages to the STM-Tray.
 *
 *	10-APR-2017	RRL	Corrected octets computation.
 *
 *	14-APR-2017	RRL	X.54
 *				Changed behavior of the STM-Agent in the /hls mode, close TCP-connection after sending
 *				HLS and video chunk pair.
 *
 *	18-APR-2017	RRL	Resolved problem with the HLS mode: now it are two variants: m3u8 and chunk;
 *				correct incorrect sscanf's format specs in the read_stream();
 *				fixed an incorrect idle count computing;
 *
 *	20-APR-2017	RRL	Correct processing of the HLS requests.
 *
 *	29-MAY-2017	RRL	Added validation of the /DUARATION option value;
 *				some other cosmetic changes.
 *
 *	 1-JUN-2017	RRL	Restored an incorrectly removed setting of the exit_flag on reaching of idle loops.
 *
 *	14-JUN-2017	RRL	X.54-03: Fighting with the premature dropping of connection by the players like SS-IPTV;
 *				Added sending of the MPEG2TS Null frame in case of no-video data ready to send;
 *				some non-principal refactoring;
 * --
 */

#include	<stdio.h>
#include	<stdlib.h>
#include	<string.h>
#include	<WinSock2.h>
#include	<signal.h>

#if	WIN32
	#if	(_WIN64)
		#define	__ARCH__NAME__	"Win64"
	#else
		#define	__ARCH__NAME__	"Win32"
	#endif
#endif

/*
 * Defines and includes for enable extend trace and logging
 */
#define		__TRACE__			/* Enable $TRACE facility macro			*/
#define		_DEBUG

#define		__FAC__	"AGENT"			/* Enable empty FAC prefix			*/
#define		__TFAC__ __FAC__ ": "		/* Special prefix for $TRACE			*/
#include	"StarLet.h"			/* Utility routines				*/

/* MPEGDEFS.H	*/
#define MPEG2TS$K_SYNCBYTE	0x47
#define MPEG2TS$K_PKTSZ		188

/* A pipe name to send data to the STM-Tray		*/
const char	tray_pipe_name []  = {"\\\\.\\pipe\\tray-pipe"};

/* Global configuration parameters  */
ASC		vcache = {$ASCINI("%TEMP\\vcache")},/* A directory to keep accumulated files	*/
		req_sid = {$ASCINI("%SYSTEM-F-GAMEOVER, all your base are belong to us")};


int		trace = 0,			/* Produce extensible diagnostic output		*/
		clnt_sd = -1,			/* Descriptor of I/O network channel		*/
		cid = 0,			/* A channel id, used internally		*/
		delay = 7,			/* Delay in seconds before start streaming	*/
		hls = 0,			/* A flag that VT is the HTML5 Video player	*/
		duration = 55,			/* A duration of the videofragment (chunk)	*/
		chunk = 0;

DWORD		chunklen = 0;			/* In case of HTML5 flag is set 'chunklen' will	*/
						/* keep a file size to be sent to VT		*/

OPTS optstbl [] =
{
	{$ASCINI("sid"),	&req_sid, sizeof(req_sid.sts),	OPTS$K_STR},
	{$ASCINI("chunk"),	&chunk, 0,			OPTS$K_INT},
	{$ASCINI("cid"),	&cid,	0,			OPTS$K_INT},
	{$ASCINI("dir"),	&vcache,sizeof(vcache.sts),	OPTS$K_STR},
	{$ASCINI("trace"),	&trace,	0,			OPTS$K_OPT},
	{$ASCINI("chan"),	&clnt_sd, 0,			OPTS$K_INT},
	{$ASCINI("delay"),	&delay,	0,			OPTS$K_INT},
	{$ASCINI("hls"),	&hls,	0,			OPTS$K_OPT},
	{$ASCINI("duration"),	&duration,0,			OPTS$K_INT},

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
**	From and send an answer with a playlist in the .M3U8 format
**
*/
const char	hdr_fmt  [] = {"HTTP/1.1 200 OK" CRLF "Version: HTTP/1.1" CRLF 
	"Content-Type: application/vnd.apple.mpegurl" CRLF
	"Access-Control-Allow-Origin: *" CRLF
	"Connection: close" CRLF
	"Cache-Control: no-cache, max-age=0" CRLF 				
	"Expires: Mon, 17 Nov 1958 00:00:01" CRLF 
	"Server: StarLet-TV PA/" __ARCH__NAME__ "/" __REVISION__ "/Build at " __DATE__ " " __TIME__ CRLF
	"Content-Length: %d" CRLF

	CRLF},

	plist_fmt [] = {
	"#EXTM3U" CRLF
	"#EXT-X-VERSION:3" CRLF
	"#EXT-X-MEDIA-SEQUENCE:%d" CRLF	/*	"#EXT-X-DISCONTINUITY-SEQUENCE" CRLF	*/
	"#EXT-X-TARGETDURATION:%d" CRLF
	"#EXTINF:%d.0," CRLF
	"/hls.chunk?cid=%d&sid=%d&chunk=%d" CRLF},		/* "http://127.0.0.1:6689/stream?cid=%d" CRLF	*/

	ans[] = {	"HTTP/1.1 200 OK" CRLF 
				"Version: HTTP/1.1" CRLF
				"Access-Control-Allow-Origin: *" CRLF
				"Content-Type: video/mp2t" CRLF 
				"Connection: close" CRLF
				"Accept-Ranges: bytes" CRLF 
				"Cache-Control: no-cache, max-age=0" CRLF 				
				"Expires: Mon, 17 Nov 1958 00:00:01" CRLF 
				"Server: StarLet-TV PA/" __ARCH__NAME__ "/" __REVISION__ "/Build at " __DATE__ " " __TIME__ 
				CRLF CRLF },

	ans_hls[] = {	"HTTP/1.1 200 OK" CRLF 
				"Version: HTTP/1.1" CRLF
				"Access-Control-Allow-Origin: *" CRLF
				"Content-Type: video/mp2t" CRLF 
				"Connection: close" CRLF /* keep-alive */
				"Content-Length: %d" CRLF
				"Accept-Ranges: bytes" CRLF 
				"Cache-Control: no-cache, max-age=0" CRLF 				
				"Expires: Mon, 17 Nov 1958 00:00:01" CRLF 
				"Server: StarLet-TV PA/" __ARCH__NAME__ "/" __REVISION__ "/Build at " __DATE__ " " __TIME__ 
				CRLF CRLF};


DWORD	pid;					/* PID of process				*/
int	exit_flag, 				/* Global 'stop working' flag			*/
	idle_loops;				/* A global idle flag				*/


#define	IOBUFSZ		0xFFFF			/* An I/O buffers size				*/
						/* An I/O size alignet to MPEG TS packet size	*/
#define	IOREADSZ	((IOBUFSZ/MPEG2TS$K_PKTSZ) * MPEG2TS$K_PKTSZ)
#define	IOBUFCNT	(512+1024)		/* A total number of buffers			*/
#define	RETRYCOUNT	13			/* Initial retry count			*/
#define	IOTMO		((55*1000)/RETRYCOUNT)	/* I/O timeout in milliseconds			*/
#define	MAXDEVIATION	120			/* A maximum deviation of the sequence number	*/
#define BUFSIZE		1024			/* Size of buffer in Named Pipe				*/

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
 *  Description: format a message string and send it over name pipe to the STM-Tray process.
 *
 * Input:
 *	fmt:	A format string
 *	...	Format string arguments
 * Output:
 *	NONE
 * Return:
 *	NONE
 *
 *--
 */
int	log2tray	(
	const char *	fmt,
			...
			)
{
va_list arglist;
char	out[BUFSIZE];
unsigned olen = 0, status;
HANDLE	stm_tray_hnd = INVALID_HANDLE_VALUE;

	/* Format variable part of string line	*/
	va_start (arglist, fmt);
	olen += vsnprintf(out, sizeof(out), fmt, arglist);
	va_end (arglist);

	/* Add NUL-char at end of record	*/
	out[olen++] = '\0';

	/* Open pipe, write message to pipe, close pipe	*/
	if ( (stm_tray_hnd = CreateFile(tray_pipe_name, GENERIC_WRITE, 0, NULL, OPEN_EXISTING, 0, NULL)) == INVALID_HANDLE_VALUE )          
		return $LOG(STS$K_FATAL, "Open  '%s' : %d", tray_pipe_name, status = GetLastError());

	if ( !WriteFile(stm_tray_hnd, out, olen, &status, NULL) )
		status = $LOG(STS$K_FATAL, "Write to  #%d/'%s' : %d", stm_tray_hnd, tray_pipe_name, status = GetLastError());
	else	status = SS$_NORMAL;

	CloseHandle(stm_tray_hnd);

	$IFTRACE(trace, "Sent : '%.*s' , %d octets", status, out, status);

	return	status;
}



int	send_playlist	(
		int	clnt_sd
			)
{
int	status, hlen, blen;
char	hdr[1024], body[1024];
static time_t	seq = 0;

	if ( !seq )
		seq = time(&seq);

	blen = sprintf(body, plist_fmt,  seq, duration + 2, duration + 1, cid, GetCurrentProcessId(), seq );
	hlen = sprintf(hdr, hdr_fmt, blen);

	seq++;

	if ( (status = send(clnt_sd, hdr, hlen, 0)) != hlen )
		status = $LOG(STS$K_ERROR, "[#%d] CID=%d : send (%d octets) -> %d, errno = %d", clnt_sd, cid, hlen, status, WSAGetLastError());

	if ( (status = send(clnt_sd, body, blen, 0)) != blen )
		status = $LOG(STS$K_ERROR, "[#%d] CID=%d : send (%d octets) -> %d, errno = %d", clnt_sd, cid, blen, status, WSAGetLastError());
	else	{
		status = SS$_NORMAL;
		$IFTRACE(trace, __TFAC__ "[#%d] CID=%d : Sent answer[0:%d] = \n%.*s%.*s", clnt_sd, cid, hlen, hlen, hdr, blen, body);
		}

	return	status;
}

/*
 *++
 *
 * DESCRIPTION: Loading the has been opened file by IOREADSZ chunks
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
DWORD	dTimeout = IOTMO, misscnt = 0, bcnt = 0;
struct _stm_buf	*sbuf = NULL;

	Sleep(256);	/* Expiremental */

	for ( sbuf = NULL; !exit_flag; )
		{
		if ( !sbuf )
			{
			while ( !exit_flag && !(1 & (status = $REMQHEAD(&free_bufs, &sbuf, &i))) )
				{
				EnterCriticalSection(&read_crsec);
				status = SleepConditionVariableCS(&start_reading_sign, &read_crsec, dTimeout);
				LeaveCriticalSection(&read_crsec);
			
				if ( !status && ((status = GetLastError()) != ERROR_TIMEOUT) )
					return exit_flag = $LOG(STS$K_FATAL, "[#%d] CID=%d : SleepConditionVariableCS(), errno = %d", clnt_sd, cid, status);
				}
			}

		if ( exit_flag )
			break;

		if ( !ReadFile(hFile, sbuf->buf, IOREADSZ, (LPDWORD ) &sbuf->len, NULL) ) 
			return $LOG(STS$K_ERROR, "[#%d] CID=%d : ReadFile(), errno = %d", clnt_sd, cid, GetLastError());
		else if ( !sbuf->len )	/* End-Of-File detected	*/
			{
			status = SS$_NORMAL;
			break;
			}

		bcnt += sbuf->len;

		if ( sbuf->len < IOREADSZ )
			{/* Last portion of data from the file, EOF */	
			if ( !(1 & (status = $INSQTAIL(&busy_bufs, sbuf, &i))) )			
				return	exit_flag = $LOG(STS$K_FATAL, "[#%d] CID=%d : Insert to busy buffers pool, status = %08x", clnt_sd, cid, status);

			break;
			}

		/*
		 * Check a data in the buffer for a consecutive zero octets (we don't expect so in the real multimedia stream),
		 * for performance reason  stepping by 4 bytes.
		 */
		for (i = MPEG2TS$K_PKTSZ, iptr = (int *) &sbuf->buf[IOREADSZ - i*sizeof(int)]; i && !(*iptr); i--, iptr++);

		if ( i )
			{
			/* Put ready buffer into the 'ready buffers pool'	*/
			if ( !(1 & (status = $INSQTAIL(&busy_bufs, sbuf, &i))) )
				return	exit_flag = $LOG(STS$K_ERROR, "[#%d] CID=%d : Insert to busy buffers pool, status = %08x", clnt_sd, cid, status);
			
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
			return	$LOG(STS$K_ERROR, "[#%d] CID=%d : '%s' - stop reading file after %d attempts (zero-blocks).", clnt_sd, cid, fname, RETRYCOUNT);

		/*
		 * Move file pointer back to previous position (before read first buffer),
		 * wait 0,5 seconds for incoming data from a network ...
		 */
		if ( INVALID_SET_FILE_POINTER == (status = SetFilePointer(hFile, -sbuf->len, 0, FILE_CURRENT)) )
			$LOG(STS$K_ERROR, "[#%d] CID=%d : SetFilePointer() -> %d, errno = %d", clnt_sd, cid, status, GetLastError());

		bcnt -= sbuf->len;

		$LOG(STS$K_WARN, "[#%d] CID=%d : '%s' - waiting %d milliseconds ... (%d/%d)", clnt_sd, cid, fname, IOTMO, misscnt, RETRYCOUNT);

		Sleep(IOTMO); /* Sleep ... and wait that new data will be received and stored in the file ...*/
		}

	return	$LOG(STS$K_SUCCESS, "[#%d] CID=%d : Loaded from '%s' %d octets", clnt_sd, cid, fname, bcnt);
}


/*
 *++
 *
 * DESCRIPTION: Transmit a file to remote client over TCP-connection. This routine is supposed to be
 *	used in the HLS mode to performs sync I/O.
 *
 *  INPUT:
 *      hFile[in] - handle of file, which will be read
 *	fname[in] - name of current processed file
 *
 *
 *  RETURN VALUE:
 *      status code (See StarLet.h ->STS$K Codes)
 *
 *--
 */
int	send_hls_chunk	(HANDLE hFile, char* fname)
{
int status = STS$K_SUCCESS, len, *iptr, i;
DWORD	misscnt = 0, bcnt = 0;
char	buf[IOREADSZ];

	/* Send HTTP's header MP2TS */
	len = sprintf(buf, ans_hls, chunklen = GetFileSize(hFile, &chunklen));
	$IFTRACE(trace, __TFAC__  "[#%d] CID=%d : ---------\n%.*s", clnt_sd, cid, len, buf);

	if ( (len != (status = send(clnt_sd, buf, len, 0))) )
		return	exit_flag = $LOG(STS$K_ERROR, "[#%d] CID=%d : Error send header, send(%d octets) -> %d, errno = %d", 
				cid, clnt_sd, len, status, GetLastError());

	/* Send content body ...*/
	while ( !exit_flag )
		{
		if ( !ReadFile(hFile, buf, IOREADSZ, (LPDWORD ) &len, NULL) ) 
			return $LOG(STS$K_ERROR, "[#%d] CID=%d : ReadFile(), errno = %d", clnt_sd, cid, GetLastError());
		else if ( !len )	/* End-Of-File detected	*/
			{
			status = SS$_NORMAL;
			break;
			}

		bcnt += len;

		if ( len < IOREADSZ )
			{/* Last portion of data from the file, EOF */	
			if ( len != (status = send(clnt_sd, buf, len, 0)) )
				status = $LOG(STS$K_ERROR, "[#%d] CID=%d : send (%d octets), errno = %d", clnt_sd, cid, len, GetLastError());
			else	status = SS$_NORMAL;

			break;
			}

		/*
		 * Check a data in the buffer for a consecution of zero octets (we don't expect so in the real multimedia stream),
		 * for performance reason  stepping by 4 bytes.
		 */
		for (i = MPEG2TS$K_PKTSZ, iptr = (int *) &buf[IOREADSZ - i*sizeof(int)]; i && !(*iptr); i--, iptr++);

		if ( i )
			{
			if ( len != (status = send(clnt_sd, buf, len, 0)) )
				{
				status = $LOG(STS$K_INFO, "[#%d] CID=%d : send (%d octets) -> %d, errno = %d", clnt_sd, cid, len, status, GetLastError());
				break;
				}

			misscnt = 0;
			continue;
			}

		/* 
		 * If we have got the data from the file into the two buffer and zero-bytes was took place
		 * we have to wait some time and re-read current fragment from file - but no more then RETRYCOUNT times
		 */
		if ( ++misscnt > RETRYCOUNT )
			{
			$LOG(STS$K_ERROR, "[#%d] CID=%d : '%s' - skip block after %d attempts.", clnt_sd, cid, fname, misscnt);

			if ( len != (status = send(clnt_sd, buf, len, 0)) )
				{
				status = $LOG(STS$K_ERROR, "[#%d] CID=%d : send (%d octets) -> %d, errno = %d", clnt_sd, cid, len, status, GetLastError());
				break;
				}

			misscnt = 0;

			continue;
			}

		/*
		 * Move file pointer back to previous position (before read first buffer),
		 * wait 0,5 seconds for incomming data from a network ...
		 */
		if ( INVALID_SET_FILE_POINTER == (status = SetFilePointer(hFile, -len, 0, FILE_CURRENT)) )
			$LOG(STS$K_ERROR, "[#%d] CID=%d : SetFilePointer() -> %d, errno = %d", clnt_sd, cid, status, GetLastError());

		bcnt	-= len;

		$LOG(STS$K_WARN, "[#%d] CID=%d : '%s' - waiting %d milliseconds ... (%d/%d)", clnt_sd, cid, fname, IOTMO, misscnt, RETRYCOUNT);

		Sleep(IOTMO); /* Sleep ... and wait that new data will be received and stored in the file ...*/
		}

	$LOG(status , "[#%d] CID=%d : Loaded from '%s' %d from %d octets", clnt_sd, cid, fname, bcnt, chunklen);

	return	status;
}

/*
 *++
 *
 * DESCRIPTION:
 *      Read file of videofragment (HLS's chunk)  in specified directory and send it to client directly over TCP.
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
DWORD WINAPI send_hls	(void *arg)
{	
char    *dirname = (char*)arg, fname[MAX_PATH] = {0}, PathMask[MAX_PATH], FileMask[MAX_PATH], Buffer[1024 * 128], 
	FileName[MAX_PATH] = {0};
int	status = 0, fseq = 0, noff = 0, bcnt, boff = 0;
WIN32_FIND_DATA fspec = {0}, fspec2 = {0};	
FILE_NOTIFY_INFORMATION* pInfo = NULL;
HANDLE	hFile, hDir;
OVERLAPPED RDCOverlapped;

	$LOG(STS$K_SUCCESS, "[#%d] CID=%d : Scaning '%s' ...", clnt_sd, cid, dirname);

	/*
	 * Make a full and short file specification
	 */
	sprintf(PathMask, "%s\\%d---*.dat", dirname, cid);
	sprintf(FileMask, "%d---*.dat", cid);

	/*
	 * Scan directory for latest <cid>---*.dat files ...
	 */
	if ( INVALID_HANDLE_VALUE == (hFile = FindFirstFile(PathMask, &fspec)) && ((status = GetLastError()) != ERROR_FILE_NOT_FOUND) ) 
		return exit_flag = $LOG(STS$K_FATAL,	"[#%d] CID=%d : FindFirstFile('%s'), errno = %d", clnt_sd, cid, PathMask, status);	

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
	 * Is there has been found file - send it to VT ...
	 */
	if ( fname[0] && ((hFile = CreateFile(fname, GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE, NULL, 
			OPEN_EXISTING, 0, NULL)) != INVALID_HANDLE_VALUE) ) // FILE_FLAG_NO_BUFFERING | FILE_FLAG_SEQUENTIAL_SCAN
		{
		if ( 2 == sscanf(fname, "%d---%d.dat", &fseq, &fseq) )
			$LOG(STS$K_INFO, "[#%d] CID=%d : '%s', Seq. No = %d", clnt_sd, cid, fname, fseq);
	
		$LOG(STS$K_INFO, "[#%d] CID=%d : Loading '%s' ..., idle_loops = %d", clnt_sd, cid, fname, idle_loops);
		idle_loops = 0;

		if ( !(1 & send_hls_chunk(hFile, fname)) )
			exit_flag = $LOG(STS$K_ERROR, "[#%d] CID=%d : Error while reading from file '%s', errno = %d", clnt_sd, cid, fname, GetLastError());

		CloseHandle(hFile);

		return	SS$_NORMAL;
		}

	$LOG(STS$K_INFO, "[#%d] CID=%d : Start waiting new files ...", clnt_sd, cid);

	/*
	 * Now we will wait new files via Win32 API notify mechanism
	 * For realize it we need to open target dir with flag FILE_LIST_DIRECTORY 
	 * and wait notifications by using ReadDirectoryChanges(...)
	 */
	if ( (hDir = CreateFile(dirname, FILE_LIST_DIRECTORY, FILE_SHARE_READ | FILE_SHARE_WRITE, 
			NULL, OPEN_EXISTING, FILE_FLAG_BACKUP_SEMANTICS | FILE_FLAG_OVERLAPPED, NULL)) == INVALID_HANDLE_VALUE )  
		return exit_flag = $LOG(STS$K_FATAL, "[#%d] CID=%d : CreateFile('%s'), errno = %d", clnt_sd, cid, dirname, GetLastError());

	memset(&RDCOverlapped, 0,  sizeof(RDCOverlapped));
	RDCOverlapped.hEvent = CreateEvent(NULL, FALSE, FALSE, NULL);

	if ( !ReadDirectoryChangesW(hDir, &Buffer, sizeof(Buffer), FALSE, FILE_NOTIFY_CHANGE_LAST_WRITE,
			&bcnt, &RDCOverlapped, NULL) )
		return exit_flag = $LOG(STS$K_FATAL, "[#%d] CID=%d : ReadDirectoryChangesW('%s'), errno = %d", clnt_sd, cid, PathMask, GetLastError());

	$LOG(STS$K_INFO, "[#%d] CID=%d : Delay %d sec ... ", clnt_sd, cid, delay);
	Sleep(delay * 1000);	

	/*
	 * Wait new files via notify mechanism
	 */
	while ( !exit_flag )
	{
		if ( (status = WaitForSingleObject(RDCOverlapped.hEvent, duration * 1000)) == WAIT_TIMEOUT )
			{
			return	$LOG(STS$K_ERROR,  "[#%d] CID=%d : No new files", clnt_sd, cid);
			break;
			}
		else if ( status == WAIT_FAILED )
			return exit_flag = $LOG(STS$K_ERROR, "[#%d] CID=%d : WaitForSingleObject(), errno = %d", clnt_sd, cid, GetLastError());

		for (boff = noff = 0; !noff; boff += pInfo->NextEntryOffset)
			{		 
			pInfo = (FILE_NOTIFY_INFORMATION*)&Buffer[boff];
			noff = (pInfo->NextEntryOffset == 0);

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
					$LOG(STS$K_WARN, "[#%d] CID=%d : %d out of range [%d; %d], reset sequence %d to = %d", 
						clnt_sd, cid, status, fseq - MAXDEVIATION, fseq + MAXDEVIATION, fseq, status);

					fseq = status;
					}
				else if ( fseq > status )
					{
					$LOG (STS$K_ERROR, "[#%d] CID=%d : %d out of sequence (expected > %u)", clnt_sd, cid, status, fseq);
					continue;
				}
				else	{
					$LOG(STS$K_INFO, "[#%d] CID=%d : Current Seq. No = %d, new Seq. No = %d", clnt_sd, cid, fseq, status);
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
					$LOG(STS$K_ERROR, "[#%d] CID=%d : Opening file '%s', errno = %d", clnt_sd, cid, fname, status);

				continue;
				}					
			
			/*
			 *  Reading file to stream buffer
			 */
			$LOG(STS$K_INFO, "[#%d] CID=%d : Loading '%s', idle_loops = %d", clnt_sd, cid,  fname, idle_loops);
			idle_loops = 0;

			if ( !(1 & send_hls_chunk(hFile, fname)) )
				exit_flag = $LOG(STS$K_ERROR, "[#%d] CID=%d : Reading from file '%s', errno = %d", clnt_sd, cid, fname, GetLastError());

			CloseHandle(hFile);

			break;
			} 

		if ( !ReadDirectoryChangesW(hDir, &Buffer, sizeof(Buffer), FALSE, FILE_NOTIFY_CHANGE_LAST_WRITE, &bcnt, &RDCOverlapped, NULL) )
			return exit_flag = $LOG(STS$K_FATAL, "[#%d] CID=%d : ReadDirectoryChangesW('%s'), errno = %d", pid,  cid, dirname, GetLastError());	
	}

	return $LOG(exit_flag, "[#%d] CID=%d : Scanning thread for '%s' was stopped", clnt_sd, cid, PathMask);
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
char    *dirname = (char*)arg, fname[MAX_PATH] = {0}, PathMask[MAX_PATH], FileMask[MAX_PATH], Buffer[1024 * sizeof(DWORD)], 
	FileName[MAX_PATH] = {0};
int	status = 0, fseq = 0, noff = 0;
WIN32_FIND_DATA fspec = {0}, fspec2 = {0};	
FILE_NOTIFY_INFORMATION* pInfo = NULL;
HANDLE	hFile, hDir;
OVERLAPPED RDCOverlapped;
DWORD	bcnt, boff = 0;

	$LOG(STS$K_SUCCESS, "[#%d] CID=%d : Start scanning thread for '%s' ...", clnt_sd, cid, $ASCPTR(&vcache));

	/*
	 * Now we will wait new files via WINAPI notify mechanism
	 * For realize it we need to open target dir with flag FILE_LIST_DIRECTORY 
	 * and wait notifications by using ReadDirectoryChanges(...)
	 */
	if ( (hDir = CreateFile(dirname, FILE_LIST_DIRECTORY, FILE_SHARE_READ | FILE_SHARE_WRITE, 
			NULL, OPEN_EXISTING, FILE_FLAG_BACKUP_SEMANTICS | FILE_FLAG_OVERLAPPED, NULL)) == INVALID_HANDLE_VALUE )  
		return exit_flag = $LOG(STS$K_FATAL, "[#%d] CID=%d : CreateFile('%s'), errno = %d", clnt_sd, cid, dirname, GetLastError());

	memset(&RDCOverlapped, 0,  sizeof(RDCOverlapped));
	RDCOverlapped.hEvent = CreateEvent(NULL, FALSE, FALSE, NULL);

	if ( !ReadDirectoryChangesW(hDir, &Buffer, sizeof(Buffer), FALSE, FILE_NOTIFY_CHANGE_LAST_WRITE, &bcnt, &RDCOverlapped, NULL) )
		return exit_flag = $LOG(STS$K_FATAL, "[#%d] CID=%d : ReadDirectoryChangesW('%s'), errno = %d", clnt_sd, cid, PathMask, GetLastError());

	/*
	 * Make a full and short file specification
	 */
	sprintf(PathMask, "%s\\%d---*.dat", dirname, cid);
	sprintf(FileMask, "%d---*.dat", cid);

	/*
	 * Scan directory for existen latest <cid>---*.dat files ...
	 */
	if ( INVALID_HANDLE_VALUE == (hFile = FindFirstFile(PathMask, &fspec)) && ((status = GetLastError()) != ERROR_FILE_NOT_FOUND) ) 
		return exit_flag = $LOG(STS$K_FATAL, "[#%d] CID=%d : FindFirstFile('%s'), errno = %d", clnt_sd, cid, PathMask, status);	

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
		if ( 2 == sscanf(fname, "%d---%d", &fseq, &fseq) )
			$LOG(STS$K_INFO, "[#%d] CID=%d : '%s', Seq. No = %d", clnt_sd, cid, fname, fseq);

		$LOG(STS$K_INFO, "[#%d] CID=%d : Loading '%s' ..., idle_loops = %d", clnt_sd, cid, fname, idle_loops);
		idle_loops = 0;

		if ( !(1 & read_stream_file(hFile, fname)) )
			$LOG(STS$K_ERROR, "[#%d] CID=%d : Error while reading from file '%s', errno = %d", clnt_sd, cid, fname, GetLastError());

		CloseHandle(hFile);
		$LOG(STS$K_INFO, "[#%d] CID=%d : Transferring '%s' finished", clnt_sd, cid, fname);
		}
	else	{
		$LOG(STS$K_INFO, "[#%d] CID=%d : Delay %d sec ... ", clnt_sd, cid, delay);
		Sleep(delay * 1000);	
		}

	$LOG(STS$K_INFO, "[#%d] CID=%d : Start waiting new files ...", clnt_sd, cid);
	
	/*
	 * Wait new files via notify mechanism
	 */
	while ( !exit_flag )
	{
		if ( (status = WaitForSingleObject(RDCOverlapped.hEvent, duration * 1000)) == WAIT_TIMEOUT )
			continue;
		else if ( status == WAIT_FAILED )
			return exit_flag = $LOG(STS$K_ERROR, "[#%d] CID=%d : WaitForSingleObject(), errno = %d", clnt_sd, cid, GetLastError());

		for (boff = noff = 0; !noff; boff += pInfo->NextEntryOffset)
			{		 
			pInfo = (FILE_NOTIFY_INFORMATION*)&Buffer[boff];
			noff = (pInfo->NextEntryOffset == 0);

			//$IFTRACE(trace, __TFAC__ "[#%d] CID=%d : +boff = %d, pInfo->Action = %d, ", clnt_sd, cid, boff, pInfo->Action);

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
					$LOG(STS$K_WARN, "[#%d] CID=%d : %d out of range [%d; %d], reset sequence %d to = %d", 
						clnt_sd, cid, status, fseq - MAXDEVIATION, fseq + MAXDEVIATION, fseq, status);

					fseq = status;
					}
				else if ( fseq > status )
					{
					$LOG (STS$K_ERROR, "[#%d] CID=%d : %d out of sequence (expected > %u)", clnt_sd, cid, status, fseq);
					continue;
					}
				else	{
					$LOG(STS$K_INFO, "[#%d] CID=%d : Current Seq. No = %d, new Seq. No = %d", clnt_sd, cid, fseq, status);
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
					$LOG(STS$K_ERROR, "[#%d] CID=%d : Opening file '%s', errno = %d", clnt_sd, cid, fname, status);

				continue;
				}					
			
			/*
			 *  Reading file to stream buffer
			 */
			$LOG(STS$K_INFO, "[#%d] CID=%d : Loading '%s', idle_loops = %d", clnt_sd, cid,  fname, idle_loops);
			idle_loops = 0;

			if ( !(1 & read_stream_file(hFile, fname)) )
				$LOG(STS$K_ERROR, "[#%d] CID=%d : Reading from file '%s', errno = %d", clnt_sd, cid, fname, GetLastError());

			CloseHandle(hFile);
			$LOG(STS$K_INFO, "[#%d] CID=%d : Transferring '%s' finished.", clnt_sd, cid, fname);
			} 

		if ( !ReadDirectoryChangesW(hDir, &Buffer, sizeof(Buffer), FALSE, FILE_NOTIFY_CHANGE_LAST_WRITE, &bcnt, &RDCOverlapped, NULL) )
			return exit_flag = $LOG(STS$K_FATAL, "[#%d] CID=%d : ReadDirectoryChangesW('%s'), errno = %d", pid,  cid, dirname, GetLastError());	
		}

	WakeConditionVariable(&start_sending_sign);
	return $LOG(exit_flag, "[#%d] CID=%d : Scanning thread for '%s' was stopped", clnt_sd, cid, PathMask);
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
int status = 0, i, clnt_sd = *(int*) arg, bcnt = 0, continuity_counter = 0;
DWORD dTimeout = IOTMO;
struct _stm_buf	*sbuf = NULL;
char	null_mpeg2ts[MPEG2TS$K_PKTSZ];

	$LOG(STS$K_SUCCESS, "[#%d] CID=%d : Start sending video data on net I/O chan = %d ...", clnt_sd, cid, clnt_sd);

	/* Send HTTP's header of answer to client	*/
	i = sizeof(ans)-1;
	if ( (i != (status = send(clnt_sd, ans, i, 0))) )
		return	exit_flag = $LOG(STS$K_ERROR, "[#%d] CID=%d : send(%d octets) -> %d, errno = %d", 
			clnt_sd, cid, i, status, GetLastError());

	/*
	 * 
	 */
	memset (null_mpeg2ts, 0xff, MPEG2TS$K_PKTSZ);

	while ( !exit_flag )
		{
		/*
		 * Get a buffer with data, waiting if need ...
		 */
		while ( !exit_flag &&  !(1 & $REMQHEAD(&busy_bufs, &sbuf, &i)) )
			{
			/* Construct header of the MPEG2TS Null frame		*/
			null_mpeg2ts[0]	= MPEG2TS$K_SYNCBYTE;
			null_mpeg2ts[1]	= 0x1F;
			null_mpeg2ts[2]	= 0xFF;
			null_mpeg2ts[3]	= continuity_counter = (0x0F & (continuity_counter++));

			send(clnt_sd, null_mpeg2ts, MPEG2TS$K_PKTSZ, 0);

			$IFTRACE(trace, __TFAC__ "[#%d] CID=%d : Sent MPEG2TS Null frame, count #%d", clnt_sd, cid, continuity_counter);
			$LOG(STS$K_WARN, "[#%d] CID=%d : Sent MPEG2TS Null frame, count #%d", clnt_sd, cid, continuity_counter);

			/*
			 * Start waiting for any busy buffer
			 */
			EnterCriticalSection(&send_crsec);
			status = SleepConditionVariableCS(&start_sending_sign, &send_crsec, dTimeout);
			LeaveCriticalSection(&send_crsec);

			if ( !status && ((status = GetLastError()) != ERROR_TIMEOUT) )
				{
				exit_flag = $LOG(STS$K_ERROR, "[#%d] CID=%d : SleepConditionVariableCS(), errno = %d", clnt_sd, cid, status);
				break;
				}
			}

		/* Send portion to Video-Terminal	*/
		continuity_counter	= 0;

		if ( sbuf->len != (status = send(clnt_sd, sbuf->buf, sbuf->len, 0)) )
			{
			exit_flag = $LOG(STS$K_ERROR, "[#%d] CID=%d : send(%d octets) -> %d, errno = %d", clnt_sd, cid, sbuf->len, status, GetLastError());
			break;
			}
	
		bcnt += status;

		/* Return buffer to free buffers pool	*/
		if ( !(1 & (status = $INSQTAIL(&free_bufs, sbuf, &i))) )
			{
			exit_flag = $LOG(STS$K_ERROR, "[#%d] CID=%d : Insert to busy buffers pool error -> %d", clnt_sd, cid, status);
			break;
			}

		/*
		 * Number of free buffers 50% / 75% / 90% / 100% - send signal
		 */
		if ( (i == (IOBUFCNT/2-1)) || (i == (IOBUFCNT-IOBUFCNT/4-1)) || (i == (IOBUFCNT-IOBUFCNT/10-1)) || (i == (IOBUFCNT-1)) )
			{
			WakeConditionVariable(&start_reading_sign);
			// $IFTRACE(trace, __TFAC__ "[#%d] CID=%d : Start READing!!! Ready buffers count = %d", clnt_sd, cid, i+1);
			}
		}	

	WakeConditionVariable(&start_reading_sign);
	return $LOG(STS$K_INFO, "[#%d] CID=%d : Streaming thread has been stopped, %d octets sent", clnt_sd, cid, bcnt);	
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

#if	0

**  Description:
**	Read from network socket HTTP URL-encoded formed request with timeout

**  Input:
**	sd	- socket descriptor
**	buf	- a buffer to accept received request
**	bufsz	- a size of the buffer
**
**  Output:
**	retlen	- a length of the HTTP request w/o termination CRLFCRLF sequence
**
**  Returns:
**	Condition code: SS$_NORMAL - on success
**
*/


int	read_request	(
			int	sd,
			char *	buf,
			int	bufsz,
			int *	retlen
			)
{
int	status, len, stv = 0, __tmo__ = 2 * duration;
char	*cp;

#ifndef	WIN32
struct pollfd pfd = {sd, POLLIN, 0};
#else
fd_set	fdr;
struct timeval	tmos = {__tmo__, 0};
#endif

	$IFTRACE(trace, __TFAC__ "[#%d] CID=%d : Start waiting HTTP URL-Encoded request (timeout = %d seconds) ...", sd, cid, tmos.tv_sec);

	for ( *retlen = len = 0, cp = buf;  len < bufsz; )
		{
		/*
		 * Wait for data or disconection ...
		*/
#ifndef	WIN32
		if( 0 >  (status = poll(&pfd, 1, tmo)) )
#else
		FD_ZERO(&fdr);
		FD_SET(sd, &fdr);

		tmos.tv_sec = __tmo__;

		if ( 0 > (status = select(sd + 1, &fdr, NULL, NULL, &tmos)) )
#endif
			return	$LOG(STS$K_FATAL, "[#%d] poll/select() -> %d, errno = %d", sd, errno, status);

		//$IFTRACE(trace, __TFAC__ "select() -> %d, errno = %d", status, errno);

#ifndef	WIN32
	#error	"No poll() result catching code!!!!"
#else
		if ( !FD_ISSET(sd, &fdr) )
			break;
#endif

		if ( 0 < (status = recv(sd, cp, bufsz - len, 0)) )
			{
			cp	+= status;
			len	+= status;

			/* <CR><LF><CR><LF> ? */
			if ( (len >= sizeof(CRLFCRLF_LW))
				&& (status = ((*((int *) (cp - sizeof(CRLFCRLF_LW)))) == CRLFCRLF_LW)) )
				{
				*retlen = (len - sizeof(CRLFCRLF_LW));

				$IFTRACE(trace, __TFAC__ "Received from client buf[0:%u]\n%.*s", len, len, buf);

				return	STS$K_SUCCESS;
				}

			continue;
			}

		$IFTRACE(trace, __TFAC__ "recv() -> %d, errno = %d", status, GetLastError());

		if ( status <= 0 )
			break;
		}

	return	$LOG(STS$K_ERROR, "[#%d] Did not get HTTP URL-encoded request in %d seconds (got %d octets)", sd, __tmo__, len);
}

#endif

void	sig_handler (int signo)
{
	if ( (signo == SIGTERM) || (signo == SIGINT) || (signo == SIGSEGV) )
		exit_flag = $LOG(STS$K_INFO, "Get the %d/%x signal, set exit_flag!", signo, signo);
	else	$LOG(STS$K_INFO, "Get the %d/%x signal, set exit_flag!", signo, signo);

	exit(signo);
}


/*
 * Main function: start scanning and streaming threads
 */
int main (int argc, char *argv[])
{
int status, i;
HANDLE scan_tid, strm_tid;
WSADATA WsaData;
char	sema_name [MAX_PATH], buf[1024];
HANDLE	sema_hnd;
time_t	stime, etime;

	$LOG(STS$K_INFO, "Rev: " __REVISION__ "/"  __ARCH__NAME__   ", Starting ... (built  at "__DATE__ " " __TIME__ ")");

	/*
	 * Establishing signal handler
	 */
	if ( (signal(SIGTERM, sig_handler)) == SIG_ERR )
		$LOG(STS$K_ERROR, "Error establishing signal's handler, error = %d", errno);
	if ( (signal(SIGINT, sig_handler)) == SIG_ERR )
		$LOG(STS$K_ERROR, "Error establishing signal's handler, error = %d", errno);
	if ( (signal(SIGSEGV, sig_handler)) == SIG_ERR )
		$LOG(STS$K_ERROR, "Error establishing signal's handler, error = %d", errno);

	/*
	 * Process command line arguments
	 */
	__starlet$getparams(argc, argv, optstbl);

	delay	= $RANGE(delay, 2, 17);
	duration= duration ? $RANGE(duration, 7, 67) : 55;

	__starlet$showparams(optstbl);

	/**
	*/
	init_security_attributes_allow_all (&sa);

	sprintf(sema_name, "Global\\StarLet-TV-CID=%d", cid);

	if ( !(sema_hnd = CreateSemaphore(&sa.sa, 1, 1, sema_name)) )
		return	$LOG(STS$K_ERROR, "CreateSemaphore(%s), errno = %d", sema_name, GetLastError());

	$LOG(STS$K_INFO, "[#%d] CID=%d : Started, sema = %s/%d", clnt_sd, cid, sema_name, sema_hnd);

	/*
	 * Initialize WSA
	 */
	if ( WSAStartup(MAKEWORD(2, 2), &WsaData) != NO_ERROR )
		return $LOG(STS$K_FATAL, "[#%d] CID=%d : WSAStartup(2.2), errno = %d", clnt_sd, cid, GetLastError());


	if ( hls )
		{
		if ( !chunk )
			/* Send M3U8	*/
			status = send_playlist(clnt_sd);
			/* Send chunk	*/
		else	status = send_hls($ASCPTR(&vcache));
		}
	else	{
		/*
		 * Free buffer pool initialization
		 */
		for (i = 0; i < IOBUFCNT; i++)
			$INSQTAIL(&free_bufs, &_stm_buf_area[i], &status);

		/*
		 * Start directory changes scanning thread
		 */
		InitializeCriticalSection(&read_crsec);
		if ( (scan_tid = CreateThread(NULL, 0, read_stream, (void*)$ASCPTR(&vcache), 0, NULL)) == NULL )
			{
			closesocket(clnt_sd);
			return $LOG(STS$K_FATAL, "[#%d] CID=%d : Creation scanning thread, errno = %d", clnt_sd, cid, GetLastError());
			}

		/*
		 * Start streaming thread
		 */
		InitializeCriticalSection(&send_crsec);
		if ( (strm_tid = CreateThread(NULL, 0, send_stream, (void*)&clnt_sd, 0, NULL)) == NULL )
			{
			closesocket(clnt_sd);
			return $LOG(STS$K_FATAL, "[#%d] CID=%d : Creation streaming thread, errno = %d", clnt_sd, cid, GetLastError());
			}
		}

	if ( !hls )
		{
		/* Looping ... waiting for something ... */
		while ( !exit_flag && ((idle_loops++)  < (2 * duration)) )
			{
			Sleep(2 * 1000);
			}

		/* We must set exit_flag to stop threads by normal procedure */
		if ( !exit_flag )
			exit_flag = $LOG(STS$K_WARN, "[#%d] CID=%d : Stop main loop at %d idle loop.", clnt_sd, cid, idle_loops);

		WaitForSingleObject(scan_tid, 5 * 1000);
		WaitForSingleObject(strm_tid, 5 * 1000);	
	
		DeleteCriticalSection(&read_crsec);
		DeleteCriticalSection(&send_crsec);
		}

	closesocket(clnt_sd);

	return	$LOG(STS$K_INFO, "[#%d] CID=%d : Stopped, idle_loops (2 * duration) = %d, exit_flag = %d", clnt_sd, cid, idle_loops, exit_flag);
}