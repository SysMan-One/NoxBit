#define	__MODULE__	"STM-DWNLD"
#define	__REVISION__	"X.54-01"

/*
 *++
 *
 * ENVIRONMENT: MS Windows
 *
 * ABSTRACT: Streaming-System project
 *
 * DESCRIPTION: STM-Downloader module: contains implementation of downloader,
 *              which using libTorrent for download TV stream using bittorrent protocol
 *
 * AUTHOR: Artem R. Laishev
 *
 * CREATION DATE: 31-AUG-2015
 *
 * USAGE:
 *	STM-Downloader	<options list>
 *	options:	-host
 *			-dir
 *			-dldr_pipe_name
 *			-keep
 *			-trace
 *			-port_min
 *			-port_max
 *			-time_update
 *
 *	-host=192.168.2.238  -dir=C:\Temp\torrent -dldr_pipe_name=\\.\pipe\dwnldr-pipe -keep=300 -trace=1 -port_min=7881 -port_max=7889 -time_update=5
 *
 *	      185.74.220.78
 *
 * MODIFICATION HISTORY:
 *
 *	15-SEP-2015	ARL	Added libTorrent engine for downloading
 *	24-SEP-2015	ARL	Added run params and its parsing
 *	27-OCT-2015	RRL	Moved RPC Initialization from main() to downloader ();
 *				some other cosmetic changes.
 *	19-NOV-2015	ARL	Added DEBUG functions show_peers, save_torrent and show_alerts
 *				Fully adopted for WIN32 platform
 *				Added conversion of time_t to FileTime for compare current time with LastWriteFileTime in purge_files thread
 *	25-NOV-2015	ARL	Changed displaying statistic of downloading torrents.
 *	03-DEC-2015	ARL	sleep() in downloader function after every loop iteration changed to SleepConditionVariable().
 *				Added WakeConditionVariable to read_pipe thread after receiving new cid.
 *	09-DEC-2015	ARL	Change mode of space allocation for files - all space allocated after adding torrent.
 *	11-DEC-2015	ARL	Changed displaying statistic about downloading files.
 *	 6-SEP-2016	RRL	Fixed a bug in the qi_auth() with runs over the string terminators.
 *	 8-SEP-2016	RRL	Fixed a bug in the qi_auth() with status checking.
 *	 9-SEP-2016	RRL	Delta Telecom day!!!! 25 years of the mobiles in the Russia!
 *				added tstamp into the 'struct _cid' to maintain 'last update time' for the CID;
 *				redesign a logic of the read_pipe() to reduce depth levels;
 *				redesign a logic of the downloader() to simplify an execution flow,
 *				added an expiration checks for the CID;
 *				redesign a logic to stop downloading CID on Hypervisor's request;
 *				replaced hardcoded digits with global 'keep' parameter;
 *	12-SEP-2016	RRL	Added a logic to prevent calling purging and monitoring routines too frequently.
 *	13-SEP-2016	RRL	Fixed an ACCVIO in the downloader() due '++it' operation after cids.erase(it);
 *				some other code non-principal cleanuping;
 *	15-SEP-2016	RRL	purge_files() - cleanuping from non-sence diagnostics and error messages.
 *	02-NOV-2016	RRL	Fixed incorrect scanf() of QI addr and port in qi_auth function.
 *	28-NOV-2016	RRL	Changed settings.torrent_connect_boost = 32 -> 5;
 *	30-NOV-2013	RRL	'uid' now is a global variable, changed peer_id to be more uniqe;
 *				removed unused code,
 *				added to log peer id.
 *	 1-DEC-2016	RRL	Added /PEER_ID=<peer_id option string>;
 *	 2-DEC-2016	RRL	Improved Peer Id generation, fixed diagnostic messages.
 *	 8-DEC-2016	RRL	Correct alerts setting for session to produce a more extensible diagnostics.
 *	16-DEC-2016	RRL	Improved a peer id generation by using OpenSSL's routine;
 *				correct an alert set to reduce unusable information.
 *	20-DEC-2016	RRL	Improved error diagnostics;
 *				fixed a logic bug ith the qi_auth() with  connection to next  QI from the list.
 *	30-DEC-2016	RRL	Added a logic to check that STM-Agent for the CID - is up and running;
 *				improved error handling and diagnostic messages;
 *				fixed a problem with consuming CPU by main thread;
 *				added CID.rsock member for debug purpose;
 *				resolved incorrect decativation of the CID;
 *	26-JAN-2017	RRL	Resolved incorrect decativation of the CID; added a additional field tswoff into the PCID structure;
 *	27-JAN-2017	RRL	Reduced keep interval from 120 to 67 seconds.
 *
 *	17-FEB-2017	RRL	Fixed a connection bug has been introduced uninitialized addr/sport variables in the qi_auth();
 *	
 *	20-FEB-2017	RRL	Added some more diagnostic messages.
 *
 *	 6-APR-2017	RRL	Hardcoded name of named pipe;
 *
 *	12-APR-2017	RRL	Use session_settings settings (min_memory_usage()) in hope to reduce memory usage;
 *				changed defaults of timeouts of peer communication;
 *
 *	13-APR-2017	RRL	Revision X.54: 
 *				аdded options /PRESETS, /UPRATE, /DOWNRATE, /MAXPEERS;
 *				added routine getparams() to retrieve options from registry:
 *				set exit_flag on alert = 1037;
 *
 *	20-APR-2017	RRL	Correct handling of non-active translation;
 *				added some more logging.
 *
 *	26-MAY-2017	RRL	Revision X.54-01:
 *				Added piece of code magicaly has been losen from qi_auth() to restore UID/Password from the registry;
 *				correct error handling in the downloader();
 *				disabled aborting process by "set exit_flag on alert = 1037;"
 *--
 */
#include	<stdio.h>
#include	<stdlib.h>
#include	<string.h>
#include	<list>
#include	<WinSock2.h>
#include	<openssl/sha.h>
#include	<openssl/rand.h>

/*
 * libTorrent
 */
#include	"libtorrent/session.hpp"
#include	"libtorrent/error_code.hpp"
#include	"libtorrent/peer_info.hpp"

/*
 * Which registry key in HKLM should we get config info from?
 */
#define REG_KEY		"SOFTWARE\\NoxBit"
#define REG_UID		"UserName"
#define REG_PWD		"Password"
#define REG_VER		"Version"
#define REG_GUID	"GUID"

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
#define		__TRACE__		/* Enable $TRACE facility macro				*/
#define		__FAC__	"DWNLD"		/* Enable empty FAC prefix				*/
#define		__TFAC__ __FAC__": "	/* Special prefix for $TRACE				*/
#include	"StarLet.h"		/* Trace and logging utils				*/
#include	"STM-QInfo.h"		/* Query TI API module					*/

/*
 * Declarations for use command line arguments
 */					
					/* Name of Named Pipe					*/
const char dldr_pipe_name []  = {"\\\\.\\pipe\\dwnldr-pipe"};

					/* A host address for RPC communication			*/
ASC	qiaddrs = {$ASCINI("50.7.141.10,185.74.223.182,185.74.223.183")},	
	vcache = {$ASCINI(".\\vcache")},/* A directory root to keep accumulated files		*/
	speer_id = {0},			/* Bit Torrent's Peer Id				*/
	pass = {$ASCINI("KuC1w0n")};

int	keep = 67,			/* A time to keep torrent and *.dat files in seconds	*/
	trace = 0,			/* Produce extensible diagnostic output			*/
	port_min = 6881,		/* Bottom border of rang listen ports for libTorrent	*/
	port_max = 6889,		/* Top border of rang listen ports for libTorrent	*/
	time_update = 5,		/* Interval for update torrent files on QI-Server	*/
	uid = 999,
	preset = 0,			/* 0 - default, 1 - min memory usage, 2 - high performance*/
	uprate = 0, downrate = 0, maxpeers = 0;

OPTS optstbl [] =
{
		{$ASCINI("host"),	&qiaddrs,	sizeof(qiaddrs.sts),	OPTS$K_STR},
		{$ASCINI("keep"),	&keep, 0,				OPTS$K_INT},
		{$ASCINI("trace"),	&trace,	0,				OPTS$K_OPT},
		{$ASCINI("port_min"),	&port_min, 0,				OPTS$K_INT},
		{$ASCINI("port_max"),	&port_max, 0,				OPTS$K_INT},
		{$ASCINI("time_update"),&time_update, 0,			OPTS$K_INT},
		{$ASCINI("peer_id"),	&speer_id,	sizeof(speer_id.sts),	OPTS$K_STR},

		{$ASCINI("presets"),	&preset, 0,				OPTS$K_INT},

		{$ASCINI("uprate"),	&uprate,	0,			OPTS$K_INT},
		{$ASCINI("downrate"),	&downrate,	0,			OPTS$K_INT},
		{$ASCINI("maxpeers"),	&maxpeers,	0,			OPTS$K_INT},

		{$ASCINI("UserName"),	&uid,	0,				OPTS$K_INT},
		{$ASCINI("Password"),	&pass,	sizeof(pass.sts),		OPTS$K_STR},

		{$ASCINI("CachePath"),	&vcache,	sizeof(vcache.sts),	OPTS$K_STR},
		{$ASCINI("dir"),	&vcache,	sizeof(vcache.sts),	OPTS$K_STR},


		OPTS_NULL
};

const char tor_states[8][24] =
{
		"queued_for_checking",
		"checking_files",
		"downloading_metadata",
		"downloading",
		"finished",
		"seeding",
		"allocating",
		"checking_resume_data"
};

int tor_states_sz = $ARRSZ(tor_states);

/*
 * Globals
 */
using namespace libtorrent;			/* For except libTorrent::<some_class/method>			*/
HANDLE	hPipe;					/* Descriptor of Named Pipe					*/

#pragma	pack(push)
#pragma	pack(1)

typedef struct _cid
{
	int	cid,				/* Content_id							*/
		qi_sd,				/* QI socket descriptor						*/
		state;				/* 1 - CID is active						*/
	ASC	qi_ip;				/* List of QI ip addresses					*/
	WSAPROTOCOL_INFO wsapi;			/* Protocol info structure for create shared socket		*/

	time_t	tstamp,				/* A time stamp of the CID					*/
		tswoff;				/* A time stamp of the 'switched off'				*/
struct sockaddr_in	rsock;			/* A QI remote socket						*/
} CID;

#pragma	pack(pop)

const int cid_sz = offsetof(CID, tstamp);	/* A length of the data to be got over pipe to Downloader	*/

std::list<CID> cids;				/* Contains list of content_ids and associated Agents processes	*/
CONDITION_VARIABLE	cids_sign;		/* Used to performs signal for purge_files thread		*/
CRITICAL_SECTION	cids_lock;		/* Synchronization of pipe thread and downloader		*/

session s;					/* Torrent Engine Session					*/
session_settings settings;			/* Session for libTorrent session				*/
error_code ec;					/* Store errors of working Engine				*/
int exit_flag = 0;				/* Downloader working flag					*/

/*
 * Converts UNIX time_t to WIN FileTime
 */
void UnixTimeToFileTime(time_t t, LPFILETIME pft)
{
// Note that LONGLONG is a 64-bit value
LONGLONG ll;

	ll = Int32x32To64(t, 10000000) + 116444736000000000;
	pft->dwLowDateTime = (DWORD)ll;
	pft->dwHighDateTime = ll >> 32;
}


/*
 * DEBUG function - save torrent file to disk
 */
int save_torrent(torrent_handle &th, char* ti, short tilen)
{
int status = STS$K_SUCCESS;

#if 0
HANDLE hFile;
char filename[MAX_PATH];
DWORD bytes;


	sprintf(filename, "%s\\%s.torrent", $ASCPTR(&dir), th.name().substr(0, th.name().length()-4).c_str());

	hFile = CreateFile(filename, GENERIC_WRITE, 0, NULL, CREATE_NEW, 0, NULL);

	if ( (hFile == INVALID_HANDLE_VALUE) && (GetLastError() == ERROR_FILE_EXISTS) ) 
		return status;
	else if ( hFile == INVALID_HANDLE_VALUE )
		return $LOG(STS$K_ERROR, "CreateFile('%s') -> %d", filename, GetLastError());

	if ( WriteFile(hFile, ti, tilen, &bytes, NULL) )
	{	$IFTRACE(trace, __TFAC__ "Written [0:%d] to '%s'", bytes, filename);}
	else status = $LOG(STS$K_ERROR, "WriteFile('%s') -> %d", filename, GetLastError());
	
	CloseHandle(hFile);
#endif
	return status;
}


/*
 *
 *  DESCRIPTION:
 *      Check if any new data available on named pipe and read it
 *
 *  INPUT:
 *	NONE
 *
 *  OUTPUT:
 *	Add/remove content_id to/from cids list
 *
 *  RETURN VALUE:
 *	NONE
 *
 *
 */
DWORD WINAPI read_pipe(void *arg)
{
DWORD status, bytes;
char *tmp;
CID	cid_info;

	$LOG(STS$K_INFO, "Waiting for first CID ...");

	while ( !exit_flag )
	{
		if ( !(status = ReadFile(hPipe, &cid_info, cid_sz, &bytes, NULL)) )		
			exit_flag = $LOG(STS$K_FATAL, "Reading from Named Pipe failure : %d", GetLastError());
		else if ( bytes != cid_sz )
			{
			$LOG(STS$K_ERROR, "Illegal data length via Named Pipe failure (got %d, expected %d) : %d", 
				bytes, cid_sz, GetLastError());			
			continue;
			}

		time(&cid_info.tstamp);

		$IFTRACE(trace, __TFAC__ "[#%d] CID=%d, QI='%.*s', state = %d - got to be %s",
				cid_info.qi_sd, cid_info.cid, $ASC(&cid_info.qi_ip), cid_info.state,
				cid_info.state ? "loaded" : "unloaded");

		EnterCriticalSection(&cids_lock);

		/* 
		 * Is the CID has been downloaded already ?
		 */
		status = 1;

		if ( !cids.empty() )
			{
			for (std::list<CID>::iterator pcid = cids.begin(); (pcid != cids.end()) && !exit_flag; pcid++)
				{
				$IFTRACE(trace, __TFAC__ "cid_info.qi_sd=%d vs pcid->cid=%d", cid_info.qi_sd, pcid->cid);

				if ( !(status = (pcid->cid - cid_info.cid)) )
					{
					/*
					** Save a state of the CID and fix a time when this CID is switched off
					*/
					pcid->tswoff = (pcid->state = cid_info.state) ? 0  : time(&pcid->tswoff);
					pcid->tstamp = (cid_info.state) ? time(&cid_info.tstamp) : pcid->tstamp;

					/* Just ignore has been received CID,
					 * close channel, break loop ...
					 */
					_stmqr$shut(cid_info.qi_sd);

					$IFTRACE(trace & pcid->state, __TFAC__ "[#%d] CID=%d, QI='%.*s', state = %d - already here on [#%d], skip.",
						cid_info.qi_sd, pcid->cid, $ASC(&pcid->qi_ip), pcid->state, pcid->qi_sd);

					$IFTRACE(trace & (!pcid->state), __TFAC__ "[#%d] CID=%d, QI='%.*s', state = %d - should be switched off.",
						pcid->qi_sd, pcid->cid, $ASC(&pcid->qi_ip), pcid->state, pcid->qi_sd);


					break;						
					}
				}
			}

		/*
		 * Add new content_id 
		 */
		if ( status && cid_info.qi_sd && cid_info.state )
			{
			/* 
			 * Create shared socket
			 */
			if ( (cid_info.qi_sd = WSASocket(AF_INET, SOCK_STREAM, IPPROTO_TCP, &cid_info.wsapi, 0, 0)) != INVALID_SOCKET )
				{						
				/* Retrieve and save remote socket for logging and debugging purpose */
				status = sizeof(struct sockaddr);
				getpeername(cid_info.qi_sd, (struct sockaddr *) &cid_info.rsock, (int *) &status);

				cids.push_back(cid_info);

				if ( s.is_paused() )
					s.resume();

				$LOG(STS$K_INFO, "[#%d] CID=%d started downloading, QI=%s:%d", 
					cid_info.qi_sd, cid_info.cid,
					inet_ntoa(cid_info.rsock.sin_addr), ntohs(cid_info.rsock.sin_port));

				}
			else $LOG(STS$K_FATAL, "Create shared QI socket failure : %d", WSAGetLastError());					
			}

		/* Unlock CID's list , and signaling to waiters .... */
		LeaveCriticalSection(&cids_lock);
		WakeConditionVariable(&cids_sign);
	}

	WakeConditionVariable(&cids_sign);

	return exit_flag;
}


/*
 *
 *  DESCRIPTION:
 *      Remove old *.dat/*.torrent files
 *
 *  INPUT:
 *	NONE
 *
 *  OUTPUT:
 *	NONE
 *
 *  RETURN VALUE:
 *	NONE
 *
 */
int	purge_files	(void)
{
int status = 0, i = 0;
char	buf[MAX_PATH], FileMask[MAX_PATH];
WIN32_FIND_DATAA fspec;
HANDLE hFind;
time_t now;
FILETIME ft;

	sprintf(FileMask, "%.*s" __PATH_SEPARATOR_S "*---*.*", $ASC(&vcache));

	if ( (hFind = FindFirstFile(FileMask, &fspec)) != INVALID_HANDLE_VALUE ) 
		{
		do	{
			/*
			 * Construct a full file specification
			 */
			sprintf(buf, "%.*s" __PATH_SEPARATOR_S "%s", $ASC(&vcache), fspec.cFileName);
			
			if ( !strstr(fspec.cFileName, ".dat") && !strstr(fspec.cFileName, ".torrent") )
				continue;

			time(&now);				
			UnixTimeToFileTime(now - keep, &ft);

			if ( CompareFileTime(&ft, &fspec.ftLastWriteTime) >= 0 )
				if ( !DeleteFile(buf) && (ERROR_SHARING_VIOLATION != (status = GetLastError())) )
					$LOG (STS$K_ERROR, "DeleteFile('%s') : errno = %d", buf, status);
			}
		while ( FindNextFile(hFind, &fspec) && !exit_flag );
		}
	else if ( GetLastError() != ERROR_FILE_NOT_FOUND) 
		return $LOG(STS$K_ERROR, "FindFirstFile('%.*s') failure : %d", $ASC(&vcache), GetLastError());

	FindClose(hFind);

	return STS$K_SUCCESS;
}


/*
 *
 *  DESCRIPTION:
 *      Output statistic of all active torrents
 *
 *  INPUT:
 *	NONE
 *
 *  OUTPUT:
 *	NONE
 *
 *  RETURN VALUE:
 *	NONE
 *
 */
int	purge_torrents	(void)
{
std::vector<torrent_handle> ths = s.get_torrents();
torrent_status st;
int i = 0, cid = 0, status;
time_t now;
std::vector<libtorrent::peer_info> peers;
std::list<CID>::iterator pcid;
char	sema_name [MAX_PATH];
HANDLE	sema_hnd;
	
	if ( ths.empty() )
		return STS$K_SUCCESS;

	time(&now);

	EnterCriticalSection(&cids_lock);

	for (pcid = cids.begin(); (pcid != cids.cend()) && !exit_flag; ++pcid)
		{
		/*
		* Staget I : check for inactive and too old torrents
		*/
		if ( !pcid->state && pcid->tswoff && (pcid->tswoff < (now - keep)) )
			{
			$LOG(STS$K_WARN, "[#%d]  CID=%d : Removed has not been updated for the past %d seconds, state = %d",
				pcid->qi_sd, pcid->cid, keep, pcid->state);				

			_stmqr$shut(pcid->qi_sd);
			pcid = cids.erase(pcid);

			continue;
			}

		if ( pcid->state && (pcid->tstamp < (now - 13)) )
			{
			/*
			** We expect that 13 seconds is enough time to start the STM-Agent for the CID
			** Check an existing semaphore for the CID, and killing torrents has not served by
			** died STM-Agents
			*/
			sprintf(sema_name, "Global\\StarLet-TV-CID=%d", pcid->cid);
	
			if ( !(sema_hnd = OpenSemaphore(NULL, FALSE, sema_name))
					&& (GetLastError() != ERROR_ACCESS_DENIED) )
				{
				$LOG(STS$K_ERROR, "[#%d]  CID=%d : Removed due missing STM-Agent (%s), errno = %d", pcid->qi_sd, pcid->cid, sema_name, GetLastError());

				_stmqr$shut(pcid->qi_sd);
				pcid = cids.erase(pcid);

				continue;
				}

			CloseHandle(sema_hnd);
			}
		}

	LeaveCriticalSection(&cids_lock);

	/*
	 * Check for expired torrents/.dat files
	 */
	for (std::vector<torrent_handle>::iterator th = ths.begin(); (th != ths.end()) && !exit_flag; ++th, i++)
		{
		st = th->status();

#if	0
		$IFTRACE(trace, __TFAC__ "#%-2d %-40s Size: %9I64d bytes  Dn: %9I64d (%8d b/s)  Up: %9I64d (%8d b/s)  Time: %3d sec", i,
			st.name.c_str (), st.total_wanted, st.all_time_download, st.download_rate, st.all_time_upload, st.upload_rate, (st.completed_time ? st.completed_time - st.added_time : -1));

		(*th).get_peer_info(peers);

		for (std::vector<peer_info>::const_iterator pi = peers.begin(); pi != peers.end(); pi++)trace
			$IFTRACE(trace, __TFAC__ "%15s:%-5u, fl: %08.8x, s: %08.8x, Dn: %9I64d bytes, Up: %9I64d bytes, UA:'%s'",
				pi->ip.address().to_string(ec).c_str (), pi->ip.port(), pi->flags, pi->source,
				pi->total_download, pi->total_upload, pi->client.c_str() );
#endif
		/*
		 * Remove old torrent
		 */
		if ( (now - keep) >= st.added_time ) // && st.is_finished && torrent does_not_seeding
			s.remove_torrent(*th);
		}

	return STS$K_SUCCESS;
}


/*
 *++
 *
 *  DESCRIPTION:
 *	Performs connection and authentications to QI
 *
 *  INPUT:
 *	cid_info[out]	-	pointer where will be store QI session channel
 *
 *  OUTPUT:
 *	Save session channel
 *
 *  RETURN VALUE:
 *	Status code (See StarLet.h -> Logging facility (STS$K codes)
 *
 *--
 */
int	qi_auth	(CID *cid_info)
{
int  status, i, chan = 0, port = 0;
STMQR_PDU pdu;
char  nonce[128], welcome[1024], *qi, *ctx, qilist[256] = {0}, addr[128], sport[32] = {0};
unsigned short  tilen = 0, lenwel = 0, nonlen = 0;
ILE3  in_items [] = {	{STMQR$ATTR_WELCOME, sizeof(welcome), welcome, &lenwel},
			{STMQR$ATTR_NONCE, sizeof(nonce), nonce, &nonlen},  $ILENULL};

	$IFTRACE(trace, __TFAC__ "qi_ip[0:%u] = '%.*s', peer id [0:%u] = '%.*s'", 
			$ASCLEN(&cid_info->qi_ip), $ASC(&cid_info->qi_ip),
			$ASCLEN(&speer_id), $ASC(&speer_id));

	strncpy(qilist, $ASCPTR(&cid_info->qi_ip), $ASCLEN(&cid_info->qi_ip));

	/*
	 * Connect to remote server
    	 */
	cid_info->qi_sd = 0;
	
	for ( status = STS$K_FATAL, ctx = NULL; ; status = STS$K_FATAL )
		{
		if ( !( qi = strtok_s(ctx ? NULL : qilist, ",", &ctx)) )
			return	$LOG(STS$K_ERROR, "Illformed QI List");

		$IFTRACE(trace, __TFAC__ "qi:%s", qi);

		addr [0] = sport[0] = '\0';

		if ( ! (status = sscanf(qi, "%127[^:\n]:%5[0-9^\n]", addr, sport)) )
			continue;
		if ( !addr[0] )
			continue;

		port = atoi(sport);
		port = port ? port : STMQR$K_PORT;

		$IFTRACE(trace, __TFAC__ "%s:%d, status = %d", addr, port, status);

		/* 
		 * If connection is established break loop, 
		 * in other case get a next IP from list and try ...
		 */
		if ( 1 & (status = _stmqr$connect(&chan, addr, port, port)) )
			break;
		}

	if ( !(1 & status) ) 
		return $LOG(status, "Cannot connect to '%s:%d'", addr, port);

	cid_info->qi_sd = chan;

	$LOG(STS$K_SUCCESS, "[#%d] ReConnected to '%s:%d'", chan, addr, port);

	/* Retrieve and save remote socket for logging and debugging purpose */
	status = sizeof(struct sockaddr);
	getpeername(cid_info->qi_sd, (struct sockaddr *) &cid_info->rsock, (int *) &status);


	/*
	* I. Authentication phase
	*
	* After of connection we expect a set of attributes from server as an initiation of the authentication phase
	* We expect:
	*  Welcome message - its a just welcome message , no more
	*  NoNonce - it's has been randomly generated sequence of octets
	*/
	if ( !(1 & (status = _stmqr$read_pdu(chan, &pdu, sizeof(pdu)))) )
		return $LOG(STS$K_FATAL, "[#%d] Error reading 'welcome', status = %d, errno = %d",chan,  status, errno);

	status = _stmqr$pdu2ile(&pdu, in_items);

	{ /* I.1 Generate a SHA1 digest = f(user, nonce, password) */
	HKEY stms_key;
	DWORD type, len;
	int uid;	
	char  buf[128],
	digest[SHA_DIGEST_LENGTH], snonce[SHA_DIGEST_LENGTH*2];
	
	/*
	 * Open Registry key for getting UID and password 
	 */
	if ( ERROR_SUCCESS != (status = RegOpenKeyEx(HKEY_LOCAL_MACHINE, REG_KEY, 0, KEY_READ, &stms_key)) )
		return	$LOG(STS$K_ERROR, "Registry key 'HKLM\\" REG_KEY "' not found, status = %d", status);

	/*
	 * Get UID
	 */
	len = sizeof(uid); 
	if ( (status = RegQueryValueEx(stms_key, REG_UID, NULL, &type, (LPBYTE)&uid, &len)) != ERROR_SUCCESS || type != REG_DWORD ) 
		{ 	
		RegCloseKey(stms_key);	
		return	$LOG(STS$K_ERROR, "Registry key 'HKLM\\" REG_KEY "\\" REG_UID "' not found, status = %d", status);
		} 


	$IFTRACE(trace, "UID = %d", uid);


	/*
	 * Get password SHA1 digest
	 */	
	len = sizeof(buf);
	if ( (status = RegQueryValueEx(stms_key, REG_PWD, NULL, &type, (LPBYTE)buf, &len)) != ERROR_SUCCESS || type != REG_SZ ) 
		{ 		
		RegCloseKey(stms_key);	
		return	$LOG(STS$K_ERROR, "Registry key 'HKLM\\" REG_KEY "\\" REG_PWD "' not found, status = %d", status);
		}

	RegCloseKey(stms_key);	

	{
	unsigned  _uid = htonl(uid);
	SHA_CTX  sha;
	ILE2  out [] = {
		{STMQR$ATTR_UID, sizeof(_uid), (char*)&_uid},
		{STMQR$ATTR_DIGEST, sizeof(digest), digest}, 
		{STMQR$ATTR_PID, $ASCLEN(&speer_id), $ASCPTR(&speer_id)},
		$ILENULL };

	/* SHA1 (SHA1(UID + pwd) + NoOnce)  */
	SHA1_Init(&sha);
	SHA1_Update(&sha, buf, SHA_DIGEST_LENGTH * 2);

	__starlet$bin2hex(nonce, snonce, nonlen);

	SHA1_Update(&sha, snonce, nonlen * 2);
	SHA1_Final((unsigned char*)digest, &sha);

	/*
	 * From PDU and send to network ...
	 */
	status = _stmqr$ile2pdu(&pdu, out, sizeof(pdu));
	pdu.code = STMQR$REQ_AUTH;
	if ( !(1 & (status = _stmqr$send_pdu(chan, &pdu))) )
		return	$LOG(status, "[#%d] Sending authentication request is failed", chan);

	/*
	 * Wait and read an answer, check Authentication condition status
	 */
	if ( !(1 & (status = _stmqr$read_pdu(chan, &pdu, sizeof(pdu)))) )
		return	$LOG(status, "[#%d] Reading an answer to authentication request is failed", chan);

	$IFTRACE(trace, __TFAC__ "[#%d] <-Answer: code = %08x", chan, pdu.code);
	}
	}

#if	0
	/*
	*
	* After of connection we expect a set of attributes from server as an initiation of the authentication phase
	* We expect:
	*  Welcome message - its a just welcome message , no more
	*  NoNonce - it's has been randomly generated sequence of octets
	*/
	if ( !(1 & (status = _stmqr$read_pdu(chan, &pdu, sizeof(pdu)))) )
		return $LOG(status, "[#%d] Error reading 'welcome', errno = %d", chan, errno);

	status = _stmqr$pdu2ile(&pdu, in_items);

	{ /* I.1 Generate a SHA1 digest = f(user, nonce, password) */
	char digest[SHA_DIGEST_LENGTH], snonce[SHA_DIGEST_LENGTH*2];
	unsigned  _uid = htonl(uid);
	SHA_CTX  sha;
	ILE2  out [] = {
		{STMQR$ATTR_UID, sizeof(_uid), (char*)&_uid},
		{STMQR$ATTR_DIGEST, sizeof(digest), digest}, 
		{STMQR$ATTR_PID, $ASCLEN(&speer_id), $ASCPTR(&speer_id)},
		$ILENULL };

	/* SHA1 (SHA1(UID + pwd) + NoOnce)  */
	SHA1_Init(&sha);
	SHA1_Update(&sha, $ASCPTR(&pass), $ASCLEN(&pass));

	__starlet$bin2hex(nonce, snonce, nonlen);

	SHA1_Update(&sha, snonce, nonlen * 2);
	SHA1_Final((unsigned char*)digest, &sha);

	/*
	 * Form PDU and send to network ...
	 */
	$IFTRACE(trace, __TFAC__ "[#%d] ->Auth, UID=%d, CID=%d", chan, uid, cid_info->cid);

	status = _stmqr$ile2pdu(&pdu, out, sizeof(pdu));
	pdu.code = STMQR$REQ_AUTH;
	if ( !(1 & (status = _stmqr$send_pdu(chan, &pdu))) )
		return	$LOG(status, "[#%d] Sending authentication request is failed", chan);

	/*
	 * Wait and read an answer, check Authentication condition status
	 */
	if ( !(1 & (status = _stmqr$read_pdu(chan, &pdu, sizeof(pdu)))) )
		return	$LOG(status, "[#%d] Reading an answer to authentication request is failed", chan);

	$IFTRACE(trace, __TFAC__ "[#%d] <-Auth: code = %08x", chan, pdu.code);
	}
#endif


	return pdu.code;
}

/*
 *++
 *
 *  DESCRIPTION:
 *	Send specific request to QI info server
 *
 *  INPUT:
 *	chan[in]	-	QI socket descriptor 
 *	cid[in]		-	target cid
 *
 *  OUTPUT:
 *	NONE
 *
 *  RETURN VALUE:
 *	Status code (See StarLet.h -> Logging facility (STS$K codes)
 *
 *--
 */
int	start_cid (int chan, int cid)
{
int status = 0, _cid;
STMQR_PDU pdu;
ILE2  out [] = {{STMQR$ATTR_CID, sizeof(_cid), (char *)&_cid}, $ILENULL};

	$IFTRACE(trace, __TFAC__ "[#%d] CID=%d : ->StartCID ?", chan, cid);

	_cid = htonl(cid);

	status = _stmqr$ile2pdu(&pdu, out, sizeof(pdu));

	pdu.code = STMQR$REQ_STARTCID;

	if ( !(1 & (status = _stmqr$send_pdu(chan, &pdu))) )
		return	$LOG(status, "[#%d] CID=%d : Sending of StartCID request is failed", chan, cid);
	
	if ( !(1 & (status = _stmqr$read_pdu(chan, &pdu, sizeof(pdu)))) )
		return	$LOG(status, "[#%d] CID=%d : Answer to StartCID request is failed", chan, cid);

	$IFTRACE(trace, __TFAC__ "[#%d] CID=%d : <-StartCID: code = %08x", chan, cid, pdu.code);
	
	return pdu.code;
}


/*
 *
 *  DESCRIPTION:
 *      Main downloader function, create torrent session, open named pipe and start downloading torrents
 *
 *  INPUT:
 *      NONE
 *
 *  OUTPUT:
 *	NONE
 *
 *  RETURN VALUE:
 *	Status code (See StarLet.h -> Logging facility (STS$K codes))
 *
 */
DWORD WINAPI downloader(void *arg)
{
int status = 0, retlen = 0, allocation_mode = libtorrent::storage_mode_allocate;
char ti[STMQR$ATTR_TILEN];
unsigned short tilen = 0;
DWORD dUpdateTimeout = time_update * 1000;
STMQR_PDU pdu;
add_torrent_params tp;	/* add torrent to session	*/
torrent_handle th;
ILE3  in [] = {{STMQR$ATTR_TINFO, sizeof(ti), ti, &tilen}, $ILENULL};
time_t	curtime;
std::list<CID>::iterator pcid, oldpcid;
char	sema_name [MAX_PATH];
HANDLE	sema_hnd;

	$LOG(STS$K_SUCCESS, "Downloader thread is starting ...");

	/* Construct default torrent's params	*/
	tp.save_path = $ASCPTR(&vcache);
	tp.storage_mode = libtorrent::storage_mode_allocate;	/* Allocate disk space for whole file	*/
	tp.flags = add_torrent_params::flag_sequential_download;/* Sequential download of pieces	*/

	/*
	 * Main loop of waiting new content_ids and requesting new/updating exist torrents 
	 */
	while ( !exit_flag )
		{
		time(&curtime);	/* Loop begin time stamp	*/

		EnterCriticalSection(&cids_lock);

		for (pcid = cids.begin(); (pcid != cids.cend()) && !exit_flag; ++pcid)
			{
			/*
			** Do we need to restore a session to the QI-server ?
			** (If channel is 0 - connect and login at QI server)
			*/
			if ( !pcid->qi_sd )
				{
				if ( !(1 & (qi_auth(&(*pcid)))) )
					{
					$LOG(STS$K_FATAL, "[#%d Authentication to QI failed, removed CID=%d", pcid->qi_sd, pcid->cid);				

					_stmqr$shut(pcid->qi_sd);
					pcid->qi_sd = 0;

					pcid = cids.erase(pcid);

					continue;
					}
				else if ( !(1 & start_cid(pcid->qi_sd, pcid->cid)) )
					{
					$LOG(STS$K_INFO, "[#%d] Error Start CID=%d, removed.", pcid->qi_sd, pcid->cid);

					_stmqr$shut(pcid->qi_sd);
					pcid->qi_sd = 0;

					pcid = cids.erase(pcid);

					continue;
					}
				}

			/*
			** Stage II: a request TI for the CID
			*/
			$IFTRACE(trace, __TFAC__ "[#%d] : -> GetTI: CID=%d (state=%d), QI = %s:%d", 
				pcid->qi_sd, pcid->cid, pcid->state, inet_ntoa(pcid->rsock.sin_addr), ntohs(pcid->rsock.sin_port));

			pdu.len = tilen = 0;
			pdu.code = STMQR$REQ_GETI;

			if ( !(1 & (status = _stmqr$send_pdu(pcid->qi_sd, &pdu)))
				|| !(1 & (status = _stmqr$read_pdu(pcid->qi_sd, &pdu, sizeof(pdu)))) )
				{
				$LOG(status, "[#%d] Error GetTI CID=%d", pcid->qi_sd, pcid->cid);

				_stmqr$shut(pcid->qi_sd);
				pcid->qi_sd = 0;

				continue;
				}

			status = _stmqr$pdu2ile(&pdu, in);

			$IFTRACE(trace & pdu.code, __TFAC__ "[#%d] : <- GetTI: code = %08x, ti [0:%u] = '%.*s' ...", 
				pcid->qi_sd, pdu.code, tilen , $MIN(tilen, 32), ti);			

			/* Do not trying to add empty torrent */
			if ( !tilen )
				continue;

			time(&pcid->tstamp);
		
			/* Add new torrent to the LibTorrent engine to downloading ... */
			tp.ti = new torrent_info(ti, tilen, ec);
			th = s.add_torrent(tp, ec);

			if ( ec.value() != 0 )
				{
				$LOG(STS$K_ERROR, "Error while adding torrent to libTorrent session : %s", ec.message().c_str());
				continue;
				}

			th.set_sequential_download(true);

			save_torrent(th, ti, tilen);
			}

		if ( !exit_flag )
			status = SleepConditionVariableCS(&cids_sign, &cids_lock, dUpdateTimeout);
			
		LeaveCriticalSection(&cids_lock);

		if ( !exit_flag && !status && ((status = GetLastError()) != ERROR_TIMEOUT) )
			status = $LOG(STS$K_ERROR, "SleepConditionVariableCS() -> %d", status);
		}
		
	return	exit_flag = $LOG(STS$K_INFO, "Downloader thread was stopped, exit_flag = %d, status = %d", exit_flag, status);	
}
/*
*   Description: read configuration values from Windows registry
*
*   Input:
*	opts:	an options keyword=value_buffer table to be read
*
*   Output:
*	opts:	filled by has been read values
*
*   Returns:
*	Condition code, see STS$
*/
static	DWORD	getparams	(
		OPTS * opts
			)
{
DWORD	type, len, status;
OPTS	*optp;
HKEY	stms_key;
char	buf[1024];

	/*
	 * Open Registry NoxBit key
	 */
	if ( ERROR_SUCCESS != (status = RegOpenKeyEx(HKEY_LOCAL_MACHINE, REG_KEY, 0, KEY_READ, &stms_key)) )
		return	$LOG(STS$K_ERROR, "Registry key 'HKLM\\" REG_KEY "' not found, status = %d, errno = %d", status, GetLastError());

	/*
	* Main option's processing loop ...
	*/
	for (type = len = 0, optp = opts; $ASCLEN(&optp->name); optp++)
		{
		if ( !$ASCLEN(&optp->name) )
			continue;

		/*
		** Lookup the key in the registry, get the value in the local buffer
		*/
		len = sizeof(buf); 
		if ( (status = RegQueryValueEx(stms_key, $ASCPTR(&optp->name), NULL, &type, (LPBYTE) buf, &len)) != ERROR_SUCCESS ) 
			{ 	
			$IFTRACE(trace, __TFAC__ "Registry key 'HKLM\\" REG_KEY "\\%.*s' not found, status = %d, errno = %d", 
				$ASC(&optp->name), status, GetLastError() );
			continue;
			} 

		/* Process the value according option type	*/
		switch ( optp->type )
			{
			case	OPTS$K_PORT:
				if ( type == REG_DWORD )
					* ((unsigned short  *) optp->ptr) = * ((unsigned short *) buf);
				break;

			case	OPTS$K_OPT:
				* ((int *)optp->ptr) = 1;
				break;

			case	OPTS$K_INT:
				if ( type == REG_DWORD )
					* ((int *) optp->ptr) = * ((unsigned int *) buf);
				break;

			case	OPTS$K_PWD:
			case	OPTS$K_STR:
				if ( type == REG_SZ )
					{
					((ASC *)optp->ptr)->len  = (unsigned char) $MIN(len, optp->sz);
					memcpy( ((ASC *)optp->ptr)->sts, buf, ((ASC *)optp->ptr)->len);
					((ASC *)optp->ptr)->sts[((ASC *)optp->ptr)->len] = '\0';
					}
				break;

			default:
				$LOG(STS$K_ERROR, "Unrecognized option's '%.*s' internal type : 0x%X", $ASC(&optp->name), optp->type);
			}
		}

	RegCloseKey(stms_key);	

	return	STS$K_SUCCESS;
}


/*
 * Main function - parse command line arguments and start STM-Downloader
 */
int	main	(int argc, char* argv[])
{
HANDLE		dwnldr_tid,		/* Downloader thread			*/
		pipe_tid;		/* Get content_id from pipe thread	*/
int	status = 0;
std::deque<alert*> alerts;
WSADATA WsaData;
time_t	lasttime = 0, nowtime = 0;
char	buf[256];
CID	cid = {0};

	$LOG(STS$K_INFO, "Rev: " __ARCH__NAME__ "/" __REVISION__ ", Starting ... (built  at "__DATE__ " " __TIME__ " with CC %u)", _MSC_FULL_VER);

	/* Retrieve has been saved options from registry ...	*/
	getparams(optstbl);

	/*
	 * Process command line arguments
	 */
	__starlet$getparams(argc, argv, optstbl);
	__starlet$showparams(optstbl);	
	
	/*
	 * Open named pipe for get new Content Id
	 */
	if ( (hPipe = CreateFile(dldr_pipe_name, GENERIC_READ, 0, NULL, OPEN_EXISTING, 0, NULL)) == INVALID_HANDLE_VALUE )          
		return $LOG(STS$K_FATAL, "Cannot open Named pipe  '%s', errno = %d", dldr_pipe_name, GetLastError());

	$IFTRACE(trace, __TFAC__ "Named pipe '%s' is opened", dldr_pipe_name);	

	/*
	 * Initialize WSA
	 */
	if ( WSAStartup(MAKEWORD(2, 2), &WsaData) != NO_ERROR )
		return $LOG(STS$K_FATAL, "WSAStartup(2.2) :  %d", GetLastError());
	$IFTRACE(trace, __TFAC__ "WSA Initialization (v2.2) : SUCCESS");

	InitializeCriticalSection(&cids_lock);
	InitializeConditionVariable(&cids_sign);

	/*
	 * Create libTorent session and start listen
	 */
	if ( trace )
		{
		s.set_alert_mask (alert::error_notification
			| alert::peer_notification
			//| alert::port_mapping_notification
			//| alert::storage_notification
			| alert::tracker_notification
			| alert::debug_notification
			| alert::status_notification
			| alert::progress_notification
			| alert::ip_block_notification
			//| alert::performance_warning
			//| alert::dht_notification
			//| alert::stats_notification
			);
		}
	else	s.set_alert_mask (alert::error_notification);

	/* We don't need consume resources for high latency facilities	*/
	s.stop_dht();
	s.stop_lsd ();

	s.start_natpmp ();
	s.start_upnp ();

	s.listen_on(std::make_pair(port_min, port_max), ec);
	if ( ec.value() != 0 )
		return $LOG(STS$K_FATAL, "Error while create P2P session : %s", ec.message().c_str());

	$LOG( STS$K_SUCCESS, "P2P session start listening on port: %d", s.listen_port ());

	//session_settings settings = s.settings();
	session_settings settings ;

	switch (preset)
		{
		case 1:
			settings = min_memory_usage();
			break;
		case 2:
			settings = high_performance_seed();
			break;
		}

	/* Configurable limits ...	*/
	settings.upload_rate_limit = uprate;
	settings.download_rate_limit = downrate;

	if ( maxpeers )
		{
		s.set_max_uploads (maxpeers);
		s.set_max_connections (maxpeers);
		s.set_max_half_open_connections (maxpeers);
		}

	settings.peer_timeout = 13;
	settings.peer_connect_timeout = 7;

	settings.allow_multiple_connections_per_ip = true;
	settings.ignore_limits_on_local_network = true;
	settings.announce_to_all_trackers = true;
	settings.announce_to_all_tiers = true;
	settings.torrent_connect_boost = 32;

	settings.local_upload_rate_limit = settings.local_download_rate_limit = 0;
	settings.rate_limit_utp = false;

	settings.user_agent = "StarLet-TV PA/" __ARCH__NAME__ "/" __REVISION__ "/built at " __DATE__ " " __TIME__ ;
	settings.always_send_user_agent = true;

	settings.choking_algorithm = session_settings::auto_expand_choker;
	//settings.disk_cache_algorithm = session_settings::avoid_readback;
	//settings.disk_cache_algorithm = session_settings::lru;
	
	settings.volatile_read_cache = false;
	settings.mixed_mode_algorithm = session_settings::prefer_tcp;
#if 1
	settings.enable_outgoing_utp = false;
	settings.enable_incoming_utp = false;
	settings.enable_outgoing_tcp = true;
	settings.enable_incoming_tcp = true;
#endif
	settings.active_downloads = 16;
	settings.active_seeds = 2*16;
	settings.upnp_ignore_nonrouters = true;	 

	s.set_settings(settings);

	/* If Peer Id is not set by CLI option - generate and set it	*/
	{
	if ( !$ASCLEN(&speer_id) )
		{
		unsigned	r[2], i;
		for (i = 1024; i && !RAND_bytes((unsigned char *) &r, sizeof(r)); i--);
		$ASCLEN(&speer_id) = (unsigned char) sprintf($ASCPTR(&speer_id), "%X%XSTM$", r[0], r[1]);
		}

	peer_id	pid ($ASCPTR(&speer_id));
	s.set_peer_id (pid);
	}

	$LOG(STS$K_INFO, "Start listening on port: %d, peer id  = '%.*s', agent = '%s'", s.listen_port (), $ASC(&speer_id), settings.user_agent.c_str());

	/*
	 * Launch thread which receive content_ids from pipe
	 */
	if ( (pipe_tid = CreateThread(NULL, 0, read_pipe, NULL, 0 , NULL)) == NULL )
		return $LOG(STS$K_FATAL, "Starting pipe thread failure : %d", GetLastError());

	/*
	 * Launch downloader main function thread
	 */
	if ( (dwnldr_tid = CreateThread(NULL, 0, downloader, NULL, 0, NULL)) == NULL )
		return $LOG(STS$K_FATAL, "Starting downloader thread failure : %d", GetLastError());

	/*
	 * Display diagnostic and remove old files
	 */
	while ( !exit_flag )
		{
		/*
		** Keep this sleep to prevent consuming CPU by main loop !!!
		*/
		Sleep(1500);	

		/*
		** We don't want to calling follows routines too frequently ...
		*/
		if ( (time(&nowtime) - 5) > lasttime )
			{
			lasttime = nowtime;
			purge_torrents();
			purge_files();
			}

		/*
		 * Display alerts ...
		 */	
		alerts.clear();
		s.wait_for_alert(libtorrent::time_duration(7000));
		s.pop_alerts(&alerts);

		for (std::deque<alert*>::iterator a = alerts.begin(); (a != alerts.end()) && !exit_flag; ++a)
			{
			switch( (*a)->type() )
				{
				//case	1037:	/* 1037: udp_error_alert 'UDP error: —делана попытка выполнить операцию на объекте, не €вл€ющемс€ сокетом from: 0.0.0.0' */
					//exit_flag = $LOG(STS$K_FATAL, "%d: %s '%s'", (*a)->type(), (*a)->what(),  (*a)->message().c_str());														
					//break;

				//case	651:	//torrent_finished					
				case	717:
				case	733:	// block_downloading_alert
				case	1308:
				case	1392:	//lsd_peer_alert: 1392
				//case	614:	//peer_disconnected_alert:
				//case	598:	//peer_connect_alert:
				case	501:	//tracker_announce_alert
				case	667:	//piece_finished_alert
				case	1351:	//cache_flushed_alert: ' - '
				//case	153:	//torrent_removed_alert: ' -  removed'
					break;

				case	1553:
					$LOG(STS$K_INFO, "-----------------------------------------------------");

				default:
					$LOG(STS$K_INFO, "%d: %s '%s'", (*a)->type(), (*a)->what(),  (*a)->message().c_str());														
				}
			}
		}

	$LOG(STS$K_INFO, "Main loop has been broken, exit_flag = %d", exit_flag);

	/*
	 *  Wait exiting of Downloader thread
	 */
	TerminateThread(pipe_tid, 0);
	WaitForSingleObject(dwnldr_tid, 10000);

	/*
	 * Clean all resources
	 */	
	CloseHandle(hPipe);
	DeleteCriticalSection(&cids_lock);	
	s.abort();
	s.~session();
	
	ExitProcess( $LOG(STS$K_INFO, "Stopped, exit_flag = %d", exit_flag) );
}

