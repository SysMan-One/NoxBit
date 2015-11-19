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
 *	 9-OCT-2015	RRL	Changed read_from_pipe () to return a length of the gottent content_id;
 *				some changes in diagnostic outputs;
 *	27-OCT-2015	RRL	Moved RPC Initialization from main() to downloader ();
 *				some other cosmetic changes.
 *	19-NOV-2015	ARL	Added DENUG functions show_peers, save_torrent and show_alerts
 *				Fully adopted for WIN32 platform
 *				Added conversion of time_t to FileTime for compare current time with LastWriteFileTime in purger thread
 *
 *--
 */
#include "stdafx.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <Windows.h>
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

// only for DEBUGGING
#define		__ENABLE_ALERTS			/* Additional enabling of all alerts of libtorrent	*/
#define		__SAVE_TORRENTS			/* Allow to save torrent files to disk			*/
#define		__SHOW_PEERS			/* Output peer list of every torrent			*/

/*
 * Declarations for use command line arguments
 */
struct	_runparams			/* Configuration vector */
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

runparams =
{
		{$ASCINI("185.74.220.78")},
		{$ASCINI("T:\\TEMP\\torrent")},
		{$ASCINI("\\\\.\\pipe\\dwnldr-pipe")},
		180,
		1,
		6881,
		6889,
		10,
};

OPTS optstbl [] =
{
		{$ASCINI("host"),	&runparams.host,	sizeof(runparams.host.sts),	OPTS$K_STR},
		{$ASCINI("dir"),	&runparams.dir,		sizeof(runparams.dir.sts),	OPTS$K_STR},
		{$ASCINI("pipe_name"),	&runparams.pipe_name,	sizeof(runparams.pipe_name.sts),OPTS$K_STR},
		{$ASCINI("keep"),	&runparams.keep,	sizeof(runparams.keep),		OPTS$K_INT},
		{$ASCINI("trace"),	&runparams.trace,	sizeof(runparams.trace),	OPTS$K_OPT},
		{$ASCINI("port_min"),	&runparams.port_min,	sizeof(runparams.port_min),	OPTS$K_INT},
		{$ASCINI("port_max"),	&runparams.port_max,	sizeof(runparams.port_max),	OPTS$K_INT},
		{$ASCINI("time_update"),&runparams.time_update,	sizeof(runparams.time_update),	OPTS$K_INT},
		OPTS_NULL
};

const char _usage [] =
{
	"STM-Downloader	<options list>\n"
	"  options:	-host		- address of host for update torrents\n"
	"		-dir		- where were store temp files\n"
//	"		-pipe_name	- for internal use\n"
	"		-keep		- time to keep files before delete\n"
	"		-trace		- additional tracing\n"
	"		-port_min	- bottom border of range ports for torrent engine\n"
	"		-port_max	- top border of range ports for torrent engine\n"
	"		-time_update	- interval in seconds for update torrents\n\n"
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
CONDITION_VARIABLE start_purge_sign;		/* Used to performs signal for purger thread		*/
CRITICAL_SECTION pipe_crsec;			/* Synchronization of pipe thread and downloader	*/

#define	IOTMO	5				/* I/O Timeouts in milliseconds				*/
#define	IOWAIT	15				/* I/O Timeouts if no active torrents in milliseconds	*/
DWORD iotmo = IOWAIT;				/* Store current timeout				*/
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
 * DEBUG function - output list of peers for every torrents
 */
int show_peers(torrent_handle &th)
{
#ifdef __SHOW_PEERS

std::vector<libtorrent::peer_info> peers;
error_code ec;
int i = 0;

	th.get_peer_info(peers);
	for (std::vector<peer_info>::const_iterator p = peers.begin(); p != peers.end(); p++, i++)
	{
		if ( !i)
			$TRACE("Begin dump of peer table -------------------------------------------------------------");

		$TRACE("\t[#%03.3u]: %s:%u, flags = %08.8x, source = %08.8x, client = '%s'",
		i, p->ip.address().to_string(ec).c_str (), p->ip.port(), p->flags, p->source, p->client.c_str());
	}
		if ( i )
			$TRACE("------------------------------------------- End of dump of peer table");

#endif
	return STS$K_SUCCESS;
}


/*
 * DEBUG function - save torrent file to disk
 */
int save_torrent(torrent_handle &th, ans_get_ti ans)
{
#ifdef __SAVE_TORRENTS

HANDLE hFile;
char filename[MAX_PATH];
DWORD bytes;
int status = STS$K_SUCCESS;

	sprintf(filename, "%s\\%s.torrent", $ASCPTR(&runparams.dir), th.name().substr(0, th.name().length()-4).c_str());

	hFile = CreateFileA(filename, GENERIC_WRITE, 0, NULL, CREATE_NEW, 0, NULL);

	if ( (hFile == INVALID_HANDLE_VALUE) && (GetLastError() == ERROR_FILE_EXISTS) ) 
		return status;
	else if ( hFile == INVALID_HANDLE_VALUE )
		return $LOG(STS$K_ERROR, "CreateFile('%s') -> %d", filename, GetLastError());

	$TRACE(__TFAC__ "Created '%s'", filename);
	
	if ( WriteFile(hFile, ans.ti.TI_val, ans.ti.TI_len, &bytes, NULL) )
		$TRACE(__TFAC__ "Written [0:%d] to '%s'", bytes, filename);	
	else status = $LOG(STS$K_ERROR, "WriteFile('%s') -> %d", filename, GetLastError());
	
	CloseHandle(hFile);
	$TRACE(__TFAC__ "Closed '%s'", filename);

#endif
	return status;
}


/*
 * DEBUG function - output all alerts of libtorrent
 */
int show_alerts()
{
#ifdef __ENABLE_ALERTS

std::deque<alert*> alerts;

	s.pop_alerts(&alerts);
	for (std::deque<alert*>::iterator alrt = alerts.begin(); alrt != alerts.end(); ++alrt)
		$TRACE(__TFAC__ "ALERT - %d-%s : %s", (*alrt)->type(), (*alrt)->what(), (*alrt)->message().c_str());

#endif
	return STS$K_SUCCESS;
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
				$LOG(STS$K_ERROR, "ReadFile('%.*s') -> %d : %d", $ASC(&runparams.pipe_name), bytes, GetLastError());			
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
				}
				LeaveCriticalSection(&pipe_crsec);		
			}
		}
		else exit_flag = $LOG(STS$K_FATAL, "ReadFile('%.*s') -> %d : %d", $ASC(&runparams.pipe_name), bytes, GetLastError());
	}

	return 0;
}


/*
 *
 *  DESCRIPTION:
 *      Remove old *.dat files (Processed in separate thread)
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
DWORD WINAPI purger (void *arg)
{
char	buf[MAX_PATH], DirSpec[MAX_PATH];
int	status;
DWORD	dTimeout = iotmo * 1000;
CRITICAL_SECTION sleep_crsec;
WIN32_FIND_DATAA fspec;
HANDLE hFind;
time_t now;
FILETIME ft;

	$LOG(STS$K_SUCCESS, "Purger for '%.*s' was started", $ASC(&runparams.dir));

	/*
	 * Some initializations
	 */
	InitializeCriticalSection(&sleep_crsec);
	memset(&DirSpec, 0 , sizeof(DirSpec));
	sprintf((char*)DirSpec, "%s\\*", $ASCPTR(&runparams.dir));

	while ( !exit_flag )
	{
		if ( (hFind = FindFirstFileA((LPCSTR)DirSpec, &fspec)) != INVALID_HANDLE_VALUE ) 
		{
			do
			{
				/*
				 * Construct a full file specification
				 */
				sprintf((char*)buf, "%.*s\\%s", $ASC(&runparams.dir), fspec.cFileName);

				if ( !strstr(fspec.cFileName, ".dat") && !strstr(fspec.cFileName, ".torrent") )
					continue;

				time(&now);				
				UnixTimeToFileTime(now - runparams.keep, &ft);

				if ( CompareFileTime(&ft, &fspec.ftLastWriteTime) >= 0 )
				{
					if ( !DeleteFileA((LPCSTR)buf) )
						$LOG (STS$K_ERROR, "DeleteFile('%s') : %d", buf, status = GetLastError());
					else	$TRACE(__TFAC__ "Deleted '%s'", buf);
				}
			}
			while ( FindNextFileA(hFind, &fspec) && !exit_flag );
		}
		else if ( status != ERROR_FILE_NOT_FOUND) 
			$LOG(STS$K_ERROR, "FindFirstFile('%s') failure : %d", $ASCPTR(&runparams.dir), status = GetLastError());

		/*
		 * Waiting timeout or signal for stopping
		 */
		dTimeout = iotmo * 1000;
		EnterCriticalSection(&sleep_crsec);
		status = SleepConditionVariableCS(&start_purge_sign, &sleep_crsec, dTimeout);
		LeaveCriticalSection(&sleep_crsec);

		if ( !status && ((status = GetLastError()) != ERROR_TIMEOUT) )
			$LOG(STS$K_ERROR, "SleepConditionVariableCS() -> %d", status);
	}

	$LOG(STS$K_SUCCESS, "Purger for '%.*s' was stopped, status = %d, exit_flag = %d", $ASC(&runparams.dir), status, exit_flag);
	return	0;
}


/*
 *
 *  DESCRIPTION:
 *      Output statistic of all active torrents
 *	(Processed in separate thread)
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
DWORD WINAPI tor_monitor(void *arg)
{
std::vector<torrent_handle> ths;
torrent_status st;
int	status, tot;
time_t now;
CRITICAL_SECTION sleep_crsec;
struct tm *tor_add_ptr, *tor_compl_ptr;
char	lfmt [32] = {"%02u-%02u-%04u %02u:%02u:%02u"}, a_out[128], c_out[128];
unsigned a_olen, c_olen;
DWORD dTimeout = iotmo * 1000;

	$LOG(STS$K_SUCCESS, "Starting torrents statistic monitor ... ");
	InitializeCriticalSection(&sleep_crsec);

	/*
	 * Check for expired torrents/.dat files
	 */
	for (ths = s.get_torrents(); !exit_flag; ths = s.get_torrents())
	{
		show_alerts();

		if ( ths.empty() )
			continue;

		$TRACE(__TFAC__ "Statistic for torrents -------------------------------------------------------------\n" 
			"No | Name | Size | Added time | Completed time | Status | Download speed | Downloaded | Upload speed | Uploaded | Seeds | Peers");

		tot = 0;
		for (std::vector<torrent_handle>::iterator it = ths.begin(); (it != ths.end()) && !exit_flag; ++it, tot++)
		{
			st = it->status();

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
					tot + 1, st.name.c_str (), st.total_wanted, a_olen, a_out, c_olen, c_out, tor_states[st.state],
					st.download_rate, st.all_time_download, st.upload_rate, st.all_time_upload, st.num_seeds, st.num_peers);

			show_peers(*it);

			/*
			 * Remove old torrent
			 */
			time(&now);

			if ( (now - runparams.keep) >= st.added_time ) // && st.is_finished && torrent does_not_seeding
				s.remove_torrent(*it);
		}

		/*
		 * Waiting timeout or signal for stopping
		 */
		dTimeout = iotmo * 1000;
		EnterCriticalSection(&sleep_crsec);
		status = SleepConditionVariableCS(&start_purge_sign, &sleep_crsec, dTimeout);
		LeaveCriticalSection(&sleep_crsec);

		if ( !status && ((status = GetLastError()) != ERROR_TIMEOUT) )
			$LOG(STS$K_ERROR, "SleepConditionVariableCS() -> %d", status);
	}

	$LOG(STS$K_SUCCESS,  "Stop torrents statistic monitor.");
	return 0;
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

/*
 * Declarations for use ONC RPC
 */
char cid [STMS_K_MAXCIDLEN], ti [STMS_K_MAXTILEN];
req_get_ti  req = { {STMS_K_MAXCIDLEN, cid} , 0};
ans_get_ti  ans = { 0, {STMS_K_MAXTILEN, ti}};

add_torrent_params tp;	/* add torrent to session	*/
torrent_handle th;
struct sockaddr_in remhost = {0};
int	netchan = RPC_ANYSOCK;

	$LOG(STS$K_SUCCESS, "Downloader was started");

	unsigned long addr = inet_addr($ASCPTR(&runparams.host));
	remhost.sin_addr.s_addr = addr;
	remhost.sin_family = AF_INET;
	remhost.sin_port = 0;	

	/*
	 * Main loop of waiting new content_ids and requesting new/updating exist torrents
	 */
	while ( !exit_flag )
	{
		/* Is the RPC session need to be initialize/reinitialized */
		if ( !clnt )
		{
			if ( !(clnt = clntudp_create(&remhost, STMREG_PROG, STMREG_VERS_1, rpcretrytmo, &netchan)) )
			{
				$LOG(STS$K_ERROR, "clntudp_create() : %s. Fallback to TCP.", clnt_spcreateerror("UDP"));
				if ( !(clnt = clnttcp_create(&remhost, STMREG_PROG, STMREG_VERS_1, &netchan, 32000, 320000)) )
				{
					/* RPC stuff/session problem - set global exit_flag */
					exit_flag = $LOG(STS$K_FATAL, "clnttcp_create() : %s", clnt_spcreateerror("TCP"));
					continue;
				}
			}
			$TRACE(__TFAC__ "RPC client context was reinitialized, clnt = %08x, %s", clnt, clnt_spcreateerror(""));
		}
	
		EnterCriticalSection(&pipe_crsec);

		if ( cids.empty() )
		{
			iotmo = IOWAIT;
			$TRACE(__TFAC__ "Waiting content_id, iotmo = %d", iotmo);			
		}
		else iotmo = IOTMO;

		/*
		 * Updating torrent files
		 */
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

			/* 
			 * Construct torrent params and add it to session 
			 */
			tp.save_path = $ASCPTR(&runparams.dir);
			tp.flags = add_torrent_params::flag_sequential_download;
			tp.flags |= add_torrent_params::flag_duplicate_is_error;
			tp.ti = new torrent_info(ans.ti.TI_val, ans.ti.TI_len, ec);

			/* Trying to add new torrent to libTorrent session */
			th = s.add_torrent(tp, ec);
			if ( (ec.value() != 0) && (ec.value() != 19) )
				$LOG(STS$K_ERROR, "Error while adding torrent to libTorrent session : %s", ec.message().c_str());
			else save_torrent(th, ans);
		}
		LeaveCriticalSection(&pipe_crsec);

		/* Nothing to do - sleep...  - using libtorrent::sleep(msec) */
		sleep(runparams.time_update * 1000);
	}

	clnt_destroy(clnt);
	exit_flag = $LOG(status, "Downloader was stopped, exit_flag = %d, status = %d", exit_flag, status);
	WakeAllConditionVariable(&start_purge_sign);
	return 0;
}


/*
 * Main function - parse command line arguments and start STM-Downloader
 */
int main(int argc, char* argv[])
{
HANDLE		purge_tid,		/* Remove old *.dat files		*/
		dwnldr_tid,		/* Downloader thread			*/
		stats_tid,		/* Output statistic thread		*/
		pipe_tid;		/* Get content_id from pipe thread	*/
int status;
SECURITY_ATTRIBUTES pipe_attrs;		/*					*/

	/*
	 * Process command line arguments
	 */
	memset(optstbl, 0, sizeof(optstbl));
	$TRACE(__TFAC__ "argc = %d", argc);
	__starlet$getparams(argc, argv, optstbl);	
	
	/*
	 * Open named pipe for get new content_ids
	 */
	if ( (hPipe = CreateFileA($ASCPTR(&runparams.pipe_name), GENERIC_READ, 0, NULL, OPEN_EXISTING, 0, NULL)) == INVALID_HANDLE_VALUE )          
		return $LOG(STS$K_FATAL, "Cannot open Named pipe  '%.*s' : %d", $ASC(&runparams.pipe_name), GetLastError());

	InitializeCriticalSection(&pipe_crsec);
	$TRACE(__TFAC__ "Named pipe '%s' is opened", $ASCPTR(&runparams.pipe_name));

	/*
	 * Set alerts mask
	 */
	#ifdef __ENABLE_ALERTS
		 s.set_alert_mask (alert::all_categories & (~alert::progress_notification));
	#endif

	/*
	 * Create libTorent session and start listen
	 */
	//s.listen_on(std::make_pair(runparams.port_min, runparams.port_max), ec);
	s.listen_on(std::make_pair(0,0), ec);
	if ( ec.value() != 0 )
		return $LOG(STS$K_FATAL, "Error while create libTorrent session : %s", ec.message().c_str());

	/*
	 * Set some settings for improve Download Rate of libTorrent (experimental)
	 */
	settings = s.settings();
	settings.user_agent = "STM-Client_Win";
	settings.always_send_user_agent = true;
	settings.allow_multiple_connections_per_ip = true;
	settings.ignore_limits_on_local_network = true;
	settings.rate_limit_utp = false;
	settings.upload_rate_limit = settings.download_rate_limit = 0;
	settings.local_upload_rate_limit = settings.local_download_rate_limit = 0;
	settings.active_downloads = 32;
	settings.mixed_mode_algorithm = session_settings::prefer_tcp;
	settings.enable_outgoing_utp = false;
	settings.enable_incoming_utp = false;
	settings.enable_outgoing_tcp = true;
	settings.enable_incoming_tcp = true;
	settings.upnp_ignore_nonrouters = true;
	settings.torrent_connect_boost = 32;

	/*
	 * Start PMP, uPNP and lsd forcibly
	 */
	s.start_natpmp ();
	s.start_upnp();
	s.stop_dht();
	s.start_lsd();

	s.set_settings(settings);

	$TRACE(__TFAC__ "libTorrent session start listen on port: %d", s.listen_port());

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
	 * Launch monitor for torrents (display statistic and remove old torrents)
	 */
	if ( (stats_tid = CreateThread(NULL, 0, tor_monitor, NULL, 0 , NULL)) == NULL )
		return $LOG(STS$K_FATAL, "Starting torrents monitor failure : %d", GetLastError());

	/*
	 * Create thread which will remove *.dat files
	 */
	if ( (purge_tid = CreateThread(NULL, 0, purger, NULL, 0 , NULL)) == NULL )
		return $LOG(STS$K_FATAL, "Starting *.dat files purger failure : %d", GetLastError());

	/*
	 *  Wait threads...
	 */	
	WaitForSingleObject(dwnldr_tid, INFINITE);
	WaitForSingleObject(stats_tid, INFINITE);
	WaitForSingleObject(purge_tid, INFINITE);
	TerminateThread(pipe_tid, 0);

	/*
	 * Clean all resources
	 */
	s.abort();
	CloseHandle(hPipe);
	CloseHandle(hPipeEvent);
	return STS$K_SUCCESS;
}

