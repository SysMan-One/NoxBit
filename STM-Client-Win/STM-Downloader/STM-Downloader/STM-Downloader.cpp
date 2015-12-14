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
 *			-pipe_name
 *			-keep
 *			-trace
 *			-port_min
 *			-port_max
 *			-time_update
 *
 *	-host=192.168.2.238  -dir=C:\Temp\torrent -pipe_name=\\.\pipe\dwnldr-pipe -keep=300 -trace=1 -port_min=7881 -port_max=7889 -time_update=5
 *
 *	      185.74.220.78
 *
 * MODIFICATION HISTORY:
 *
 *	15-SEP-2015	ARL	Added libTorrent engine for downloading
 *	24-SEP-2015	ARL	Added run params and its parsing
 *	27-OCT-2015	RRL	Moved RPC Initialization from main() to downloader ();
 *				some other cosmetic changes.
 *	19-NOV-2015	ARL	Added DENUG functions show_peers, save_torrent and show_alerts
 *				Fully adopted for WIN32 platform
 *				Added conversion of time_t to FileTime for compare current time with LastWriteFileTime in purger thread
 *	25-NOV-2015	ARL	Changed displaying statistic of downloading torrents
 *	03-DEC-2015	ARL	sleep() in downloader function after every loop iteration changed to SleepConditionVariable()
 *				Added WakeConditionVariable to read_from_pipe thread after receiving new cid
 *	09-DEC-2015	ARL	Change mode of space allocation for files - all space allocated after adding torrent
 *	11-DEC-2015	ARL	Changed displaying statistic about downloading files 
 *
 *--
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <list>

/*
 * libTorrent
 */
#include	"libtorrent/session.hpp"
#include	"libtorrent/error_code.hpp"
#include	"libtorrent/peer_info.hpp"

/*
 * Defines and includes for enable extend trace and logging
 */
#define		__TRACE__			/* Enable $TRACE facility macro				*/
#define		__FAC__	"DWNLD"			/* Enable empty FAC prefix				*/
#define		__TFAC__ "DWNLD:"		/* Special prefix for $TRACE				*/
#include	"StarLet.h"			/* Trace and logging utils				*/
#include	"STM-RPC/STM_Reqs.h"		/* ONC RPC						*/

/*
 * Declarations for use command line arguments
 */
struct	_runp				/* Configuration vector */
{
	ASC		host,		/* A host address for RPC communication			*/
			dir,		/* A directory root to keep accumulated files		*/
			pipe_name;	/* Name of Named Pipe					*/
	time_t		keep;		/* A time to keep torrent and *.dat files in seconds	*/
	unsigned int	trace,		/* Produce extensible diagnostic output			*/
			port_min,	/* Bottom border of rang listen ports for libTorrent	*/
			port_max,	/* Top border of rang listen ports for libTorrent	*/
			time_update;	/* Interval for update torrent files on RPC		*/
}

runp =
{
		{$ASCINI("185.74.220.78")},
		{$ASCINI(".\\vcache")},
		{$ASCINI("\\\\.\\pipe\\dwnldr-pipe")},
		180,
		1,
		6881,
		6889,
		10,
};

OPTS optstbl [] =
{
		{$ASCINI("host"),	&runp.host,		sizeof(runp.host.sts),		OPTS$K_STR},
		{$ASCINI("dir"),	&runp.dir,		sizeof(runp.dir.sts),		OPTS$K_STR},
		{$ASCINI("pipe_name"),	&runp.pipe_name,	sizeof(runp.pipe_name.sts),	OPTS$K_STR},
		{$ASCINI("keep"),	&runp.keep,		sizeof(runp.keep),		OPTS$K_INT},
		{$ASCINI("trace"),	&runp.trace,		sizeof(runp.trace),		OPTS$K_OPT},
		{$ASCINI("port_min"),	&runp.port_min,		sizeof(runp.port_min),		OPTS$K_INT},
		{$ASCINI("port_max"),	&runp.port_max,		sizeof(runp.port_max),		OPTS$K_INT},
		{$ASCINI("time_update"),&runp.time_update,	sizeof(runp.time_update),	OPTS$K_INT},
		OPTS_NULL
};

const char _usage [] =
{
	"STM-Downloader	<options list>\n"
	"  options:	-host		- address of host for update stream-files\n"
	"		-dir		- where were store temp files\n"
//	"		-pipe_name	- for internal use\n"
	"		-keep		- time to keep files before delete\n"
	"		-trace		- additional tracing\n"
	"		-port_min	- bottom border of range ports for download-engine\n"
	"		-port_max	- top border of range ports for download-engine\n"
	"		-time_update	- interval in seconds for update stream-files\n\n"
	"example:	-keep=60 -port=6689 -host=192.168.1.1\n"
};

const char tor_states[][24] =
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

int tor_states_sz = sizeof(tor_states)/sizeof(tor_states[0]);

/*
 * Globals
 */
using namespace libtorrent;			/* For except libTorrent::<some_class/method>		*/
HANDLE hPipe;					/* Descriptor of Named Pipe				*/
HANDLE hPipeEvent;				/* Event for Named Pipe					*/

CLIENT *clnt = NULL;				/* RPC context						*/
std::list<char*> cids;				/* List of content_ids					*/
session s;					/* Torrent Engine Session				*/
session_settings settings;			/* Session for libTorrent session			*/
error_code ec;					/* Store errors of working Engine			*/
int exit_flag = 0;				/* Downloader working flag				*/
CONDITION_VARIABLE	new_cid_sign,		/* Used to performs signal for purger thread		*/
			wait_sign;		/* For main cycle waiting				*/
CRITICAL_SECTION	pipe_crsec,		/* Synchronization of pipe thread and downloader	*/
			wait_crsec;		/* For wait_sign condition				*/

struct timeval rpcretrytmo = {3, 0};		/* An interval to retry to send RPC messages over UDP	*/


/*
 * Output usage syntactics
 */
int usage ()
{
	puts(_usage);
	return STS$K_WARN;
}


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
int save_torrent(torrent_handle &th, ans_get_ti ans)
{
int status = STS$K_SUCCESS;

#if 0
HANDLE hFile;
char filename[MAX_PATH];
DWORD bytes;


	sprintf(filename, "%s\\%s.torrent", $ASCPTR(&runp.dir), th.name().substr(0, th.name().length()-4).c_str());

	hFile = CreateFileA(filename, GENERIC_WRITE, 0, NULL, CREATE_NEW, 0, NULL);

	if ( (hFile == INVALID_HANDLE_VALUE) && (GetLastError() == ERROR_FILE_EXISTS) ) 
		return status;
	else if ( hFile == INVALID_HANDLE_VALUE )
		return $LOG(STS$K_ERROR, "CreateFile('%s') -> %d", filename, GetLastError());

	if ( WriteFile(hFile, ans.ti.TI_val, ans.ti.TI_len, &bytes, NULL) )
		$TRACE(__TFAC__ "Written [0:%d] to '%s'", bytes, filename);	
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
DWORD WINAPI read_from_pipe(void *arg)
{
DWORD status, bytes;
char cid[STMS_K_MAXCIDLEN], *tmp;

	while ( !exit_flag )
	{
		if ( status = ReadFile(hPipe, cid, STMS_K_MAXCIDLEN, &bytes, NULL) )
		{
			if ( bytes != STMS_K_MAXCIDLEN )			
				$LOG(STS$K_ERROR, "ReadFile('%.*s') -> %d : %d", $ASC(&runp.pipe_name), bytes, GetLastError());			
			else 
			{
				EnterCriticalSection(&pipe_crsec);
				/* 
				 * If received content_id already exist - remove it
				 */
				status = 0;
				for (std::list<char*>::iterator it = cids.begin(); (it != cids.end()) && !exit_flag; ++it)
				{
					if ( status = !strncmp((*it), cid, STMS_K_MAXCIDLEN) )
					{
						free(*it);
						cids.remove(*it);
						$TRACE(__TFAC__ "Content_id '%s' removed", cid);
						break;
					}
				}

				/*
				 * Add new content_id 
				 */
				if ( !status )
				{
					if ( !(tmp = (char*) malloc(bytes + 1)) )
						$LOG(STS$K_ERROR, "malloc(%d) error : %d", bytes, GetLastError());
					else
					{
						strncpy(tmp, cid, bytes);
						cids.push_back(tmp);
						$TRACE(__TFAC__ "Content_id '%.*s' added", bytes, cid);
					}

					if ( s.is_paused() )
						s.resume();
				}
				LeaveCriticalSection(&pipe_crsec);
				WakeConditionVariable(&new_cid_sign);
			}
		}
		else exit_flag = $LOG(STS$K_FATAL, "ReadFile('%.*s') -> %d : %d", $ASC(&runp.pipe_name), bytes, GetLastError());
	}

	WakeConditionVariable(&new_cid_sign);
	WakeConditionVariable(&wait_sign);
	//TerminateProcess(GetCurrentProcess(), exit_flag);
	return 0;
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
int purger ()
{
char	buf[MAX_PATH], DirSpec[MAX_PATH];
CRITICAL_SECTION sleep_crsec;
WIN32_FIND_DATAA fspec;
HANDLE hFind;
time_t now;
FILETIME ft;

	memset(&DirSpec, 0 , sizeof(DirSpec));
	sprintf((char*)DirSpec, "%s\\*", $ASCPTR(&runp.dir));

	if ( (hFind = FindFirstFileA((LPCSTR)DirSpec, &fspec)) != INVALID_HANDLE_VALUE ) 
	{
		do
		{
			/*
			 * Construct a full file specification
			 */
			sprintf((char*)buf, "%.*s" __PATH_SEPARATOR_S "%s", $ASC(&runp.dir), fspec.cFileName);
			
			if ( !strstr(fspec.cFileName, ".dat") && !strstr(fspec.cFileName, ".torrent") )
				continue;

			time(&now);				
			UnixTimeToFileTime(now - runp.keep, &ft);

			if ( CompareFileTime(&ft, &fspec.ftLastWriteTime) >= 0 )
			{
				if ( !DeleteFileA((LPCSTR)buf) )
					$LOG (STS$K_ERROR, "DeleteFile('%s') : %d", buf, GetLastError());
				else	$TRACE(__TFAC__ "Deleted '%s'", buf);
			}
		}
		while ( FindNextFileA(hFind, &fspec) && !exit_flag );
	}
	else if ( GetLastError() != ERROR_FILE_NOT_FOUND) 
		return $LOG(STS$K_ERROR, "FindFirstFile('%s') failure : %d", $ASCPTR(&runp.dir), GetLastError());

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
int tor_monitor()
{
std::vector<torrent_handle> ths = s.get_torrents();
torrent_status st;
int	status, i = 0;
time_t now;
struct tm *tor_add_ptr, *tor_compl_ptr;
char	lfmt [32] = {"%02u-%02u-%04u %02u:%02u:%02u"}, a_out[128], c_out[128];
unsigned a_olen, c_olen;
std::vector<libtorrent::peer_info> peers;

	/*
	 * Check for expired torrents/.dat files
	 */
	if ( ths.empty() )
		return STS$K_SUCCESS;

//	$TRACE(__TFAC__ "Statistic for torrents -------------------------------------------------------------\n" 
//		"No | Name | Size | Added time | Completed time | Status | Download speed | Downloaded | Upload speed | Uploaded | Seeds | Peers");

	for (std::vector<torrent_handle>::iterator th = ths.begin(); (th != ths.end()) && !exit_flag; ++th)
	{
		st = th->status();

#ifdef	__TRACE__
		$TRACE(__TFAC__ "#%-3d %-24s Size: %9I64d bytes  Dn: %9I64d (%8d b/s)  Up: %9I64d (%8d b/s)  Time: %3d sec", i,
			st.name.c_str (), st.total_wanted, st.all_time_download, st.download_rate, st.all_time_upload, st.upload_rate, (st.completed_time ? st.completed_time - st.added_time : -1));

		(*th).get_peer_info(peers);

		for (std::vector<peer_info>::const_iterator pi = peers.begin(); pi != peers.end(); pi++)
			$TRACE(__TFAC__ "%15s:%-5u, fl: %08.8x, s: %08.8x, Dn: %9I64d bytes, Up: %9I64d bytes, UA:'%s'",
				pi->ip.address().to_string(ec).c_str (), pi->ip.port(), pi->flags, pi->source,
				pi->total_download, pi->total_upload, pi->client.c_str() );
#endif

#if 0
		tor_add_ptr = localtime((const time_t*)&st.added_time);
		a_olen = sprintf(a_out, lfmt,
				tor_add_ptr->tm_mday, tor_add_ptr->tm_mon + 1, 1900+tor_add_ptr->tm_year,
				tor_add_ptr->tm_hour, tor_add_ptr->tm_min, tor_add_ptr->tm_sec);
		
		if ( st.completed_time )
		{
			tor_compl_ptr = localtime((const time_t*)&st.completed_time);
			c_olen = sprintf(c_out, lfmt,
					tor_compl_ptr->tm_mday, tor_compl_ptr->tm_mon + 1, 1900+tor_compl_ptr->tm_year,
					tor_compl_ptr->tm_hour, tor_compl_ptr->tm_min, tor_compl_ptr->tm_sec);
		}
		else c_olen = sprintf(c_out, "not yet");

		/*
		 * Output statistic of torrent
		 * No | Name | Size | Added time | Completed time | Status | Download speed | Downloaded | Upload speed | Uploaded | Seeds | Peers
		 */
		printf("%d | %s | %I64d bytes | %.*s | %.*s | %s | %d byte/s | %I64d bytes | %d byte/s | %I64d bytes | %d | %d\n",
				i++, st.name.c_str (), st.total_wanted, a_olen, a_out, c_olen, c_out, tor_states[st.state],
				st.download_rate, st.all_time_download, st.upload_rate, st.all_time_upload, st.num_seeds, st.num_peers);
#endif

		/*
		 * Remove old torrent
		 */
		time(&now);
			
		if ( (now - runp.keep) >= st.added_time ) // && st.is_finished && torrent does_not_seeding
			s.remove_torrent(*th);
	}

	return STS$K_SUCCESS;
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
int status = 0, retlen = 0;
char *tmp;
DWORD dTimeout = runp.time_update * 1000;
int allocation_mode = libtorrent::storage_mode_allocate;

/*
 * Declarations for use ONC RPC
 */
char cid [STMS_K_MAXCIDLEN], ti [STMS_K_MAXTILEN];
req_get_ti  req = { {STMS_K_MAXCIDLEN, cid} , 0};
ans_get_ti  ans = { 0, {STMS_K_MAXTILEN, ti}};

add_torrent_params tp;	/* add torrent to session	*/
torrent_handle th;
struct sockaddr_in remhost = {0};
int netchan = RPC_ANYSOCK;

	$LOG(STS$K_SUCCESS, "Downloader was started");

	unsigned long addr = inet_addr($ASCPTR(&runp.host));
	remhost.sin_addr.s_addr = addr;
	remhost.sin_family = AF_INET;
	remhost.sin_port = 0;	

	/* Main loop of waiting new content_ids and requesting new/updating exist torrents */
	while ( !exit_flag )
	{
		/* Is the RPC session need to be initialize/reinitialized */
		if ( !clnt )
		{
/*			if ( !(clnt = clntudp_create(&remhost, STMREG_PROG, STMREG_VERS_1, rpcretrytmo, &netchan)) )
			{
				$LOG(STS$K_ERROR, "clntudp_create() : %s. Fallback to TCP.", clnt_spcreateerror("UDP"));
*/
				if ( !(clnt = clnttcp_create(&remhost, STMREG_PROG, STMREG_VERS_1, &netchan, 32000, 320000)) )
				{
					/* RPC stuff/session problem - set global exit_flag */
					exit_flag = $LOG(STS$K_FATAL, "clnttcp_create() : %s", clnt_spcreateerror("TCP"));
					continue;
				}
/*			}
*/
			$TRACE(__TFAC__ "RPC client context was reinitialized, clnt = %08x, %s", clnt, clnt_spcreateerror(""));
		}
	
		EnterCriticalSection(&pipe_crsec);

		if ( cids.empty() )
		{
			if ( !s.is_paused() )  
				s.pause();
			$TRACE(__TFAC__ "Waiting first content_id..");			
		}

		/* Updating torrent files */
		for (std::list<char*>::iterator it = cids.begin(); (it != cids.end()) && !exit_flag; ++it)
		{
			/* Request torrent info, corresponding 'content_id' */
			memset(&req, 0, sizeof(req));
			memset(&ans, 0, sizeof(ans));
			req.cid.CID_len = strlen(*it);
			req.cid.CID_val = *it;

			/*  Try to get Torrent Info */
			for (int i = status = 0; (i < 13) && !exit_flag; i++)
			{

				if ( ((status = stms_get_ti_1(&req, &ans, clnt)) == RPC_SUCCESS) )
					break;
				else if ( status != RPC_TIMEDOUT )
					break;
				$LOG(STS$K_ERROR, "Get Torrent Info : %s, retry %u/%u ...", clnt_sperror(clnt, ""), i, 13);
			}

			/* In case of RPC error - destroy current RPC session */
			if ( status != RPC_SUCCESS )
			{
				clnt_destroy(clnt);
				clnt = NULL;
				break;
			}
			else if ( ans.status == STS$K_WARN )
			{
				$TRACE(__TFAC__ "RPC : No actual torrent '%s' on server", *it);
				continue;
			}

			/* Construct torrent params and add it to session */
			tp.save_path = $ASCPTR(&runp.dir);
			tp.storage_mode = (storage_mode_t)allocation_mode;
			tp.flags = add_torrent_params::flag_sequential_download;			
			tp.ti = new torrent_info(ans.ti.TI_val, ans.ti.TI_len, ec);

			/* Trying to add new torrent to libTorrent session */
			th = s.add_torrent(tp, ec);
			if ( ec.value() != 0 )
				$LOG(STS$K_ERROR, "Error while adding torrent to libTorrent session : %s", ec.message().c_str());
			else save_torrent(th, ans);
		}

		status = SleepConditionVariableCS(&new_cid_sign, &pipe_crsec, dTimeout);
		LeaveCriticalSection(&pipe_crsec);

		if ( !status && ((status = GetLastError()) != ERROR_TIMEOUT) )
			status = $LOG(STS$K_ERROR, "SleepConditionVariableCS() -> %d", status);
	}

	clnt_destroy(clnt);
	exit_flag = $LOG(status, "Downloader was stopped, exit_flag = %d, status = %d", exit_flag, status);	
	return 0;
}


/*
 * Main function - parse command line arguments and start STM-Downloader
 */
int main(int argc, char* argv[])
{
HANDLE		dwnldr_tid,		/* Downloader thread			*/
		pipe_tid;		/* Get content_id from pipe thread	*/
int status;
std::deque<alert*> alerts;

	/*
	 * Process command line arguments
	 */
	__starlet$getparams(argc, argv, optstbl);	
	
	/*
	 * Open named pipe for get new content_ids
	 */
	if ( (hPipe = CreateFileA($ASCPTR(&runp.pipe_name), GENERIC_READ, 0, NULL, OPEN_EXISTING, 0, NULL)) == INVALID_HANDLE_VALUE )          
		return $LOG(STS$K_FATAL, "Cannot open Named pipe  '%.*s' : %d", $ASC(&runp.pipe_name), GetLastError());

	InitializeCriticalSection(&pipe_crsec);
	InitializeConditionVariable(&new_cid_sign);

	InitializeCriticalSection(&wait_crsec);
	InitializeConditionVariable(&wait_sign);

	$TRACE(__TFAC__ "Named pipe '%s' is opened", $ASCPTR(&runp.pipe_name));	

	/*
	 * Create libTorent session and start listen
	 */
	s.set_alert_mask (alert::error_notification
		| alert::peer_notification
		//| alert::port_mapping_notification
		| alert::storage_notification
		| alert::tracker_notification
		| alert::debug_notification
		| alert::status_notification
		| alert::progress_notification
		| alert::ip_block_notification
		//| alert::performance_warning
		//| alert::dht_notification
		//| alert::stats_notification
		);

	//s.start_dht();
	s.stop_dht();
	s.start_lsd ();
	s.start_natpmp ();
	s.start_upnp ();

	s.listen_on(std::make_pair(0, 0), ec);
	if ( ec.value() != 0 )
		return $LOG(STS$K_FATAL, "Error while create libTorrent session : %s", ec.message().c_str());

	$TRACE(__TFAC__ "libTorrent session listening on port: %d", s.listen_port ());

	session_settings settings = s.settings();
	
	settings.allow_multiple_connections_per_ip = true;
	settings.ignore_limits_on_local_network = true;
	settings.always_send_user_agent = true;
	settings.announce_to_all_trackers = true;
	settings.announce_to_all_tiers = true;
	settings.torrent_connect_boost = 32;

	settings.upload_rate_limit = settings.download_rate_limit = 0;
	settings.local_upload_rate_limit = settings.local_download_rate_limit = 0;
	settings.rate_limit_utp = false;

	settings.user_agent = "StarLet TV win32 Client/X.01/built at " __DATE__ " " __TIME__ ;
	settings.always_send_user_agent = true;

	settings.choking_algorithm = session_settings::auto_expand_choker;
	settings.disk_cache_algorithm = session_settings::avoid_readback;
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
	settings.active_seeds = 16;

	settings.upnp_ignore_nonrouters = false;	 

	s.set_settings(settings);

	/*
	 * Launch thread which receive content_ids from pipe
	 */
	if ( (pipe_tid = CreateThread(NULL, 0, read_from_pipe, NULL, 0 , NULL)) == NULL )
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
		tor_monitor();
		purger();

		/*
		 * Display alerts ...
		 */
		s.pop_alerts(&alerts);

		for (std::deque<alert*>::iterator a = alerts.begin(); (a != alerts.end()) && !exit_flag; ++a)
			switch( (*a)->type() )
			{
				case	717:
				case	733:
				case	1392:	//lsd_peer_alert: 1392
					break;
				default:
					$TRACE(__TFAC__ "%s: %d %s", (*a)->what(), (*a)->type(),  (*a)->message().c_str());
			}

		EnterCriticalSection(&wait_crsec);
		status = SleepConditionVariableCS(&wait_sign, &wait_crsec, 3000);
		LeaveCriticalSection(&wait_crsec);

		if ( !status && ((status = GetLastError()) != ERROR_TIMEOUT) )
			status = $LOG(STS$K_ERROR, "SleepConditionVariableCS() -> %d", status);
	}		

	/*
	 *  Wait Downloader thread
	 */	
	WaitForSingleObject(dwnldr_tid, 300);
	TerminateThread(pipe_tid, 0);
	WaitForSingleObject(pipe_tid, 300);

	/*
	 * Clean all resources
	 */	
	CloseHandle(hPipe);
	s.abort();

	return STS$K_SUCCESS;
}

