#define	__MODULE__	"STM-DWNLD"
/*
 *++
 *
 * ENVIRONMENT: Google Android
 *
 * DESCRIPTION: STM-Downloader module: contains implementation of downloader,
 *              which using libTorrent for download TV stream using bittorrent protocol
 *
 * AUTHOR: Artem R. Laishev
 *
 * CREATION DATE: 15-NOV-2016
 *
 * MODIFICATION HISTORY:
 *				NONE
 *
 *--
 */
#include	<stdio.h>
#include	<stdlib.h>
#include	<errno.h>
#include	<fcntl.h>
#include	<sys/stat.h>
#include	<pthread.h>
#include	<list>

/*
 * libTorrent
 */
#include	"libtorrent/session.hpp"
#include	"libtorrent/peer_info.hpp"


/*
 * Defines and includes for enable extend trace and logging
 */
#define		__TRACE__				/* Enable $TRACE facility macro			*/
#define		__FAC__	"DWNLD"			/* Enable empty FAC prefix				*/
#define		__TFAC__ __FAC__": "	/* Special prefix for $TRACE			*/
#include	"StarLet.h"				/* Trace and logging utils				*/
#include	"STM-QInfo.h"			/* Query TI module						*/

extern int qi_auth(int *pchan, ASC *qi_ip);

/*
 * Declarations for use command line arguments
 */
static ASC		/* A directory root to keep accumulated files	*/
				dir = {$ASCINI("/tmp/vcache")},
				/* Default password for anonymous UID			*/
				pwd = {$ASCINI("KuC1w0n")};
static time_t	keep = 120;			/* A time to keep torrent and *.dat files in seconds	*/
static int		trace = 0,			/* Produce extensible diagnostic output					*/
				port_min = 6881,	/* Bottom border of rang listen ports for libTorrent	*/
				port_max = 6889,	/* Top border of rang listen ports for libTorrent		*/
				time_update = 5,	/* Interval for update torrent files on RPC				*/
				uid = 999,
				pipe_fd = 0;

static OPTS optstbl [] =
{
		{$ASCINI("uid"),		&uid, 0,							OPTS$K_INT},
		{$ASCINI("pwd"),		&pwd, 			sizeof(pwd.sts),	OPTS$K_STR},
		{$ASCINI("dir"),		&dir,			sizeof(dir.sts),	OPTS$K_STR},
		{$ASCINI("pipe_fd"),	&pipe_fd,		0,					OPTS$K_INT},
		{$ASCINI("keep"),		&keep,			0,					OPTS$K_INT},
		{$ASCINI("trace"),		&trace,			0,					OPTS$K_OPT},
		{$ASCINI("port_min"),	&port_min,		0,					OPTS$K_INT},
		{$ASCINI("port_max"),	&port_max,		0,					OPTS$K_INT},
		{$ASCINI("time_update"),&time_update,	0,					OPTS$K_INT},

		OPTS_NULL
};



/*
 * Globals
 */
using namespace libtorrent;		/* For except libTorrent::<some_class/method>	*/
session s;						/* Torrent Engine Session						*/
session_settings settings;		/* Session for libTorrent session				*/
error_code ec;					/* Store errors of working Engine				*/
static int exit_flag = 0;		/* Downloader working flag						*/

#pragma	pack(push)
#pragma	pack(1)
typedef struct dcid
{
	int		cid,				/* Content_id						*/
			chan,				/* QI socket descriptor				*/
			state;				/* 1 - CID is active				*/
	ASC		qi_ip;				/* List of QI ip addresses			*/

	time_t	tstamp;				/* A time stamp of the CID			*/
} CID;
#pragma	pack(pop)
static const int cid_sz = offsetof(CID, tstamp);	/* A length of the data to be got over pipe to Downloader		*/
static std::list<CID> cids;					 		/* Contains list of content_ids and associated Agents processes	*/

static pthread_mutex_t cids_lock = PTHREAD_MUTEX_INITIALIZER;
pthread_cond_t	cids_sign = PTHREAD_COND_INITIALIZER;	/* Used to performs signal for purger thread	*/


/*
 *
 *  DESCRIPTION:
 *      Remove old *.dat/*.torrent files 
 *
 *  INPUT:
 *		NONE
 *
 *  OUTPUT:
 *		NONE
 *
 *  RETURN VALUE:
 *		Status code (See StarLet.h -> Logging facility (STS$K codes)
 *
 */
int purge_files()
{
DIR	*dirname;
struct dirent *dent;
struct stat	sb;
time_t	now, past;
char	buf[FILENAME_MAX];

	if ( !(dirname = opendir($ASCPTR(&dir))) )
		return	$LOG(STS$K_ERROR, "opendir ('%.*s') -> %d", $ASC(&dir), errno);

	time(&now);
	past = now - keep;

	while ( (dent = readdir(dirname)) && !exit_flag )
	{
		if ( !strstr(dent->d_name, ".dat") && !strstr(dent->d_name, ".torrent"))
			continue;

		/*
		 * Construct a full file specification
		 */
		sprintf(buf, "%.*s" __PATH_SEPARATOR_S "%s", $ASC(&dir), dent->d_name);

		if ( stat(buf, &sb) )
			$LOG (STS$K_ERROR, "stat('%s') ->%d", buf, errno);
		else
		{
			if ( (sb.st_mtime < past) )
			{
				if ( unlink(buf) )
					$LOG (STS$K_ERROR, "unlink('%s') -> %d", buf, errno);
				else	$IFTRACE(trace, __TFAC__ "Deleted file '%s'", buf);
			}
		}
	}
	closedir(dirname);

	return STS$K_SUCCESS;
}


/*
 *
 *  DESCRIPTION:
 *      Output statistic of all active torrents
 *
 *  INPUT:
 *		NONE
 *
 *  OUTPUT:
 *		NONE
 *
 *  RETURN VALUE:
 *		always STS$K_SUCCESS
 *
 */
int purge_torrents()
{
std::vector<torrent_handle> ths = s.get_torrents();
torrent_status st;
int i = 0;
time_t	now;

	if ( ths.empty() )
		return	STS$K_SUCCESS;

	/*
	 * Check for expired torrents/dat files
	 */
	for (std::vector<torrent_handle>::iterator th = ths.begin(); (th != ths.end()) && !exit_flag; th++, i++)
	{
		st = th->status();

		/*
		 * Remove old torrent
		 */
		time(&now);		

		if ( (now - keep) > st.added_time ) // && st.is_finished && torrent does_not_seeding
			s.remove_torrent(*th);
	}

	return	STS$K_SUCCESS;
}


/*
 *++
 *
 *  DESCRIPTION:
 *  	Perform START CID request to QI server
 *
 *  INPUT:
 *  	chan[in]	-	QI session socket descriptor
 *  	cid[in]		-	cid number
 *
 *  OUTPUT:
 *  	NONE
 *
 *  RETURN VALUE:
 *		Status code (See StarLet.h -> Logging facility (STS$K codes)
 *
 *--
 */
int start_cid (int chan, int cid)
{
int status = 0;
STMQR_PDU pdu;
ILE2  out [] = {{STMQR$ATTR_CID, sizeof(cid), (char *)&cid}, $ILENULL};

	/*
	 * StartCID
	 * So, at this point we expect that authentication is OK,
	 * in any other case communication problem is will be take place
	 */	

	$IFTRACE(trace, __TFAC__ "[#%d] ->StartCID, CID=%d", chan, cid);

	cid = htonl(cid);

	status = _stmqr$ile2pdu(&pdu, out, sizeof(pdu));
	pdu.code = STMQR$REQ_STARTCID;
	if ( (status = _stmqr$send_pdu(chan, &pdu)) != STS$K_SUCCESS )
		return status;
	
	if ( !(1 & (status = _stmqr$read_pdu(chan, &pdu, sizeof(pdu)))) )
		return status;

	status = pdu.code;

	$IFTRACE(trace, __TFAC__ "[#%d] <-Answer: code = %08x", chan, status);
	
	return status;
}


/*
 *
 *  DESCRIPTION:
 *      Check if any new data available on named pipe and read it
 *
 *  INPUT:
 *		NONE
 *
 *  OUTPUT:
 *		Add/remove content_id to/from cids list
 *
 *  RETURN VALUE:
 *		NONE
 *
 *
 */
void* read_pipe(void *arg)
{
int status, bytes;
CID cid_info;

	$LOG(STS$K_INFO, "Waiting for first CID ...");

	while ( !exit_flag )
	{
		if ( (bytes = recv(pipe_fd, &cid_info, cid_sz, 0)) != cid_sz )
		{
			exit_flag = $LOG(STS$K_FATAL, "recv(%d) %d bytes failure ->", pipe_fd, bytes, errno);
			return NULL;
		}

		time(&cid_info.tstamp);

		$IFTRACE(trace, __TFAC__ "[#%d] CID=%d, QI='%.*s', state = %d",
				 cid_info.chan, cid_info.cid, $ASC(&cid_info.qi_ip), cid_info.state);

		pthread_mutex_lock(&cids_lock);

		/*
		 * Is the CID has been downloaded already ?
		 */
		status = 1;

		if ( !cids.empty() )
		{
			for (std::list<CID>::iterator pcid = cids.begin(); (pcid != cids.end()) && !exit_flag; pcid++)
			{
				if ( !(status = (pcid->cid - cid_info.cid)) )
				{
					pcid->state = cid_info.state;

					/* Just ignore has been received CID,
					 * close channel, break loop ...
					 */
					_stmqr$shut(cid_info.chan);
					cids.erase(pcid);
					$LOG(STS$K_INFO, "[#%d] CID %d stopped downloading", cid_info.chan, cid_info.cid);
					break;
				}
			}
		}

	//	$LOG(STS$K_INFO, "cids size = %d, cid = %d, status = %d, cid_info.chan = %d, cid_info.state = %d", cids.size(), cid_info.cid, status, cid_info.chan, cid_info.state);

		/*
		 * Add new content_id
		 */
		if ( status && cid_info.chan && cid_info.state )
		{
			cids.push_back(cid_info);
			$LOG(STS$K_INFO, "[#%d] CID %d started downloading", cid_info.chan, cid_info.cid);

			if ( s.is_paused() )
				s.resume();
		}

		/* Unlock CID's list , and signaling to waiters .... */
		pthread_mutex_unlock(&cids_lock);
		pthread_cond_signal(&cids_sign);
	}

	pthread_cond_broadcast(&cids_sign);

	return NULL;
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
 *		NONE
 *
 *  RETURN VALUE:
 *		Status code (See StarLet.h -> Logging facility (STS$K codes)
 *
 */
void* downloader(void *arg)
{
int status = 0;
char ti[STMQR$ATTR_TILEN];
unsigned short tilen = 0;
STMQR_PDU pdu;
add_torrent_params tp;	/* add torrent to session	*/
torrent_handle th;
ILE3  in [] = {{STMQR$ATTR_TINFO, sizeof(ti), ti, &tilen}, $ILENULL};
time_t	curtime;
std::list<CID>::iterator pcid;
struct	timespec stime = {0, 0}, etime = {0, 0}, delta = {time_update, 0};

	$LOG(STS$K_SUCCESS, "Downloader thread is starting ...");

	/* Construct torrent params and add it to session */
	tp.save_path = $ASCPTR(&dir);
	tp.storage_mode = libtorrent::storage_mode_allocate;
	tp.flags = add_torrent_params::flag_sequential_download;		

	/*
	 * Main loop of waiting new content_ids and requesting new/updating exist torrents 
	 */
	while ( !exit_flag )
	{
		time(&curtime);

		pthread_mutex_lock(&cids_lock);

		for (pcid = cids.begin(); (pcid != cids.end()) && !exit_flag; ++pcid)
		{
			$IFTRACE(trace, __TFAC__ "[#%d] -> GetTI: CID=%d, QI = '%.*s', state = %d",
				pcid->chan, pcid->cid, $ASC(&pcid->qi_ip), pcid->state);

			/* Is this CID context too old or in inactive state ? */
			if ( !pcid->state || (pcid->tstamp < (curtime - keep)) )
			{
				$IFTRACE(trace, __TFAC__ "[#%d] Remove CID=%d has not been updated for the past %d seconds, state = %d",
					pcid->chan, pcid->cid, keep, pcid->state);

				_stmqr$shut(pcid->chan);
				cids.erase(pcid);
				continue;
			}

			/* If channel is 0 - connect and login at QI server */
			if ( !pcid->chan )
			{
				if ( qi_auth(&pcid->chan, &pcid->qi_ip) != STS$K_SUCCESS )
				{
					$LOG(STS$K_ERROR, "Authentication to QI failed");				

					_stmqr$shut(pcid->chan);
					pcid->chan = 0;

					continue;
				}
				else if ( start_cid(pcid->chan, pcid->cid) != STS$K_SUCCESS )
				{
					$LOG(STS$K_INFO, "[#%d] Error Start CID=%d.", pcid->chan, pcid->cid);

					_stmqr$shut(pcid->chan);
					pcid->chan = 0;

					continue;
				}
			}

			pdu.len = tilen = 0;
			pdu.code = STMQR$REQ_GETI;

			if ( !(1 & (status = _stmqr$send_pdu(pcid->chan, &pdu)))
				|| !(1 & (status = _stmqr$read_pdu(pcid->chan, &pdu, sizeof(pdu)))) )
			{
				_stmqr$shut(pcid->chan);
				pcid->chan = 0;

				continue;
			}

			status = _stmqr$pdu2ile(&pdu, in);

			$IFTRACE(trace & pdu.code, __TFAC__ "Answer: code = %08x, ti [0:%u] = '%.*s' ...", pdu.code, tilen , $MIN(tilen, 32), ti);			

			/* Do not trying to add empty torrent */
			if ( !tilen )
				continue;

			time(&pcid->tstamp);
		
			/* Trying to add new torrent to libTorrent session */
			tp.ti = new torrent_info(ti, tilen, ec);
			th = s.add_torrent(tp, ec);			

			if ( ec.value() != 0 )
			{
				$LOG(STS$K_ERROR, "Error while adding torrent to libTorrent session : %s", ec.message().c_str());
				continue;
			}

			th.set_sequential_download(true);
		}

		if ( !exit_flag )
		{
			if ( status = clock_gettime(CLOCK_MONOTONIC, &stime) )
				$LOG(STS$K_FATAL, "clock_gettime() -> %d", status);

			__starlet$add_time(&stime, &delta, &etime);

			status = pthread_cond_timedwait(&cids_sign, &cids_lock, &etime);
			sleep(2);
		}
			
		pthread_mutex_unlock(&cids_lock);

		if ( !exit_flag && status && (status != ETIMEDOUT) )
			status = $LOG(STS$K_ERROR, "pthread_cond_timedwait() -> %d", errno);
	}
		
	exit_flag = $LOG(STS$K_INFO, "Downloader thread was stopped, exit_flag = %d, status = %d", exit_flag, status);	
	return NULL;
}


/*
 * Entry point - start STM-Downloader module
 */
int start_downloader(int argc, char* argv[])
{
int status;
pthread_t	dwnldr_tid,				/* Downloader thread */
			pipe_tid;
std::deque<alert*> alerts;
pthread_condattr_t condattr;
time_t	lasttime = 0, nowtime = 0;

	/*
	 * Process command line arguments
	 */
	__starlet$getparams(argc, argv, optstbl);
	__starlet$showparams(optstbl);

	exit_flag = 0;

	/*
	 * Set condition attributes
	 */
	if ( status = pthread_condattr_init (&condattr) )
		return $LOG(STS$K_FATAL, "pthread_condattr_init() -> %d", status);

//	if ( status = pthread_condattr_setclock(&condattr, CLOCK_MONOTONIC) )
//		return $LOG(STS$K_FATAL, "pthread_condattr_setclock() -> %d", status);

	if ( status = pthread_cond_init(&cids_sign, &condattr) )
		return $LOG(STS$K_FATAL, "pthread_cond_init() -> %d", status);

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

	s.stop_dht();
	s.stop_lsd ();

	s.start_natpmp ();
	s.start_upnp ();

	s.listen_on(std::make_pair(port_min, port_max), ec);
	if ( ec.value() != 0 )
		return $LOG(STS$K_FATAL, "Error while create libTorrent session : %s", ec.message().c_str());

	$IFTRACE(trace, __TFAC__ "libTorrent session listening on port: %d", s.listen_port ());

	settings = s.settings();

	settings.allow_multiple_connections_per_ip = true;
	settings.ignore_limits_on_local_network = true;
	settings.announce_to_all_trackers = true;
	settings.announce_to_all_tiers = true;
	settings.torrent_connect_boost = 32;

	settings.upload_rate_limit = settings.download_rate_limit = 0;
	settings.local_upload_rate_limit = settings.local_download_rate_limit = 0;
	settings.rate_limit_utp = false;

	settings.user_agent = "StarLet-TV PA/Android/X.35/built at " __DATE__ " " __TIME__ ;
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
	settings.active_seeds = 16;

	settings.upnp_ignore_nonrouters = false;	 

	s.set_settings(settings);

	/*
	 * Launch thread which receive content_ids from pipe
	 */
	if ( status = pthread_create(&pipe_tid, NULL, read_pipe, NULL) )
		return $LOG(STS$K_FATAL, "Starting pipe thread failure -> %d, errno = %d", status, errno);

	/*
	 * Launch downloader main function thread
	 */
	if ( pthread_create(&dwnldr_tid, NULL, downloader, NULL) )
		return $LOG(STS$K_FATAL, "Starting downloader failure -> %d", errno);

	/*
	 * Display diagnostic and remove old files
	 */
	while ( !exit_flag )
	{	
		/*
		** We don't want to calling follows routines too frequently ...
		*/
		if ( (time(&nowtime) - 3) > lasttime )
		{
			lasttime = nowtime;
			purge_torrents();
			purge_files();
		}

		/*
		 * Display alerts ...
		 */	
		alerts.clear();
//		s.wait_for_alert(libtorrent::time_duration(7000));
		s.pop_alerts(&alerts);

		for (std::deque<alert*>::iterator a = alerts.begin(); (a != alerts.end()) && !exit_flag; ++a)
		{
			switch( (*a)->type() )
			{				
				case	651:	//torrent_finished					
				case	717:
				case	733:
				case	1308:
				case	1392:	//lsd_peer_alert: 1392
				case	614:	//peer_disconnected_alert:
				case	598:	//peer_connect_alert:
				case	501:	//tracker_announce_alert
				case	667:	//piece_finished_alert
				case	1351:	//cache_flushed_alert: ' - '
				case	153:	//torrent_removed_alert: ' -  removed'
					break;

				case	1553:
					$LOG(STS$K_INFO, "-----------------------------------------------------");

				default:
					$LOG(STS$K_INFO, "%d: %s '%s'", (*a)->type(), (*a)->what(),  (*a)->message().c_str());					
			}
		}
	}

	/*
	 *  Wait threads...
	 */
	pthread_join(dwnldr_tid, NULL);

	/*
	 * Clean all resources
	 */
	close(pipe_fd);
	s.abort();
	s.~session();

	return STS$K_SUCCESS;
}
