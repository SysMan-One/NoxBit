/*
 *++
 *
 * ENVIRONMENT: Unix, Windows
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
 *	-host=192.168.2.166  -dir=/tmp/torrent -pipe_name=/tmp/stm-dwnldr-pipe -keep=300 -trace=1 -port_min=7881 -port_max=7889 -time_update=5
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
 *	 9-NOV-2015	RRL	Added show_peers () routine to dump peers' information.
 *	19-NOV-2015	RRL	Simplified internal structure by reducing a  number of execution threads -
 *				now purge() and tor_monitor() calling from the main loop, it will reducing a CPU quantum slicing;
 *					improved diagnostic output;
 *				expliticetly set a torrent's related parameters during session creation;
 *				disabled of using uTP protocol due a long start;
 *	21-NOV-2015	RRL	Improved error handling in the read_from_pipe().
 *	23-NOV-2015	RRL	Fixed RPC related error handling in the downloader() has caused to :
 *				"%DWNLD-E:Get Torrent Info -> 3 : : RPC: Unable to send; errno = Bad file descriptor, retry 0/13 ..."
 *				some code cleanuping from unused stuff.
 *	24-NOV-2015	RRL	Disabled using RPC over UDP due NAT/Firewall problems;
 *				added some more diagnostic, disabled temporarly sequantiel file download option.
 *	25-NOV-2015	RRL	Added -log=<logfile> option.
 *
 *
 *
 *
 *--
 */

#include	<stdio.h>
#include	<stdlib.h>
#include	<errno.h>
#include	<fcntl.h>
#include	<sys/wait.h>
#include	<sys/stat.h>
#include	<sys/prctl.h>
#include	<unistd.h>
#include	<arpa/inet.h>
#include	<string.h>
#include	<poll.h>
#include	<pthread.h>
#include	<list>
#include	<rpc/rpc.h>


/*
 * libTorrent
 */
#include	"libtorrent/session.hpp"
#include	"libtorrent/error_code.hpp"
#include	"libtorrent/peer_info.hpp"


/*
 * Defines and icnludes for enable extend trace and logging
 */
#define		__TRACE__	1	/* Enable $TRACE facility macro				*/
#define		_DEBUG			/* Turn ON additional debuging output of the $LOG	*/
#define		__FAC__	"DWNLD"		/* Enable empty FAC prefix				*/
#define		__TFAC__ "DWNLD: "	/* Special prefix for $TRACE				*/
#include	"StarLet.h"		/* Trace and logging utils				*/
#include	"STM-RPC/STM_Reqs.h"	/* For using RPC					*/

/*
 * Declarations for use command line arguments
 */
struct	_runp				/* Configuration vector */
{
	ASC		log,		/* Log file name					*/
			host,		/* A host address for RPC communication			*/
			dir,		/* A directory root to keep accumulated files		*/
			pipe_name;	/* Name of Named Pipe					*/
	time_t		keep;		/* A time to keep torrent and *.dat files in seconds	*/
	unsigned int	trace,		/* Produce extensible diagnostic output			*/
			port_min,	/* Bottom border of rang listen ports for libTorrent	*/
			port_max,	/* Top border of rang listen ports for libTorrent	*/
			time_update;	/* Interval for update torrent files on RPC		*/
}

runp =
{		{0},			/* STDOUT is default output device			*/
		{$ASCINI("185.74.220.78")},
		{$ASCINI("/tmp/vcache")},
		{$ASCINI("/tmp/stm-dwnldr-pipe")},
		60,
		1,
		7881,
		7889,
		10,
};

OPTS optstbl [] =
{
		{$ASCINI("log"),	&runp.log,	sizeof(runp.log.sts),	OPTS$K_STR},
		{$ASCINI("host"),	&runp.host,	sizeof(runp.host.sts),	OPTS$K_STR},
		{$ASCINI("dir"),	&runp.dir,	sizeof(runp.dir.sts),	OPTS$K_STR},
		{$ASCINI("pipe_name"),	&runp.pipe_name,sizeof(runp.pipe_name.sts),OPTS$K_STR},
		{$ASCINI("keep"),	&runp.keep,	sizeof(runp.keep),	OPTS$K_INT},
		{$ASCINI("trace"),	&runp.trace,	sizeof(runp.trace),	OPTS$K_OPT},
		{$ASCINI("port_min"),	&runp.port_min,	sizeof(runp.port_min),	OPTS$K_INT},
		{$ASCINI("port_max"),	&runp.port_max,	sizeof(runp.port_max),	OPTS$K_INT},
		{$ASCINI("time_update"),&runp.time_update, sizeof(runp.time_update), OPTS$K_INT},

		OPTS_NULL
};

const char _usage [] =
{
	"STM-Downloader	<options list>\n"
	"  options:	-host		- address of host for update torrents\n"
	"		-log		- log file name"
	"		-dir		- where were store temp files\n"
//	"		-pipe_name	- for internal use\n"
	"		-keep		- time to keep files before delete\n"
	"		-trace		- additional tracing\n"
	"		-port_min	- bottom border of range ports for torrent engine\n"
	"		-port_max	- top border of range pors for torrent engine\n"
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
using namespace libtorrent;		/* For except libTorrent::<some_class/method>	*/
int pipe_fd;				/* descriptor of named pipe			*/
CLIENT *clnt = NULL;			/* RPC context					*/
std::list<char*> cids;			/* List of content_ids				*/
session s;				/* Torrent Engine Session			*/
error_code ec;				/* Store errors of working Engine		*/
int	exit_flag = 0;			/* Downloader working flag			*/
pthread_cond_t	start_purge_sign;	/* Used to performs signal for purger thread	*/

#define	IOTMO	5			/* I/O Timeouts in seconds			*/
#define	IOWAIT	15			/* I/O Timeouts if no active torrents		*/
int iotmo = IOWAIT;			/* Store current timeout			*/
struct timeval rpcretrytmo = {3, 0};	/* An interval to retry to send RPC messages over UDP */


/*
 * Output usage syntaxis
 */
int usage ()
{
	puts(_usage);
	return STS$K_WARN;
}


/*
 * Signal handler for catching finish signal from STM-hypervisor
 */
void signal_handler(int sig, siginfo_t *siginfo, void *context)
{
	exit_flag = $LOG(STS$K_SUCCESS, "Recevied signal %d, signo = %d, errno = %d, code= %d, set exit_flag!",
		sig, siginfo->si_signo, siginfo->si_errno, siginfo->si_code);
}


/*
 * DEBUG function - save torrent file to disk
 */
int save_torrent(torrent_handle &th, ans_get_ti ans)
{
#if 0

FILE *file;
struct stat sb;
char filename[NAME_MAX];
int bytes;

	sprintf(filename, "%s/%s.torrent", $ASCPTR(&runparams.dir), th.name().substr(0, th.name().length()-4).c_str());

	if ( !stat(filename, &sb) )
		return STS$K_SUCCESS;
	else if ( errno != ENOENT )
		return $LOG(STS$K_ERROR, "stat('%s') error : %s", filename, strerror(errno));

	if ( (file = fopen(filename, "wb")) )
	{
		//$TRACE(__TFAC__ "Created '%s'", filename);
		if ( bytes = fwrite(ans.ti.TI_val, 1, ans.ti.TI_len, file) )
			$TRACE(__TFAC__ "Written [0:%d] to '%s'", bytes, filename);
		else $TRACE(__TFAC__ "Writing to '%s' failure : %s", filename, strerror(errno));

		fclose(file);
		//$TRACE(__TFAC__ "Closed '%s'", filename);
	}
	else $TRACE(__TFAC__ "Creation '%s' failure : %s", filename, strerror(errno));

#endif
	return STS$K_SUCCESS;
}


/*
 *
 *  DESCRIPTION:
 *      Check if any new data available on named pipe and read it
 *
 *  INPUT:
 *	content_id[out]	- array, where will be saved received content_id
 *
 *  OUTPUT:
 *	Fills the array by new content_id
 *
 *  RETURN VALUE:
 *	Status code (See StarLet.h -> Logging facility (STS$K codes)
 *	(return Warning on no new data in the pipe)
 *
 *
 */
int read_from_pipe(char *content_id, int *retlen)
{
int bytes, status;
struct pollfd pfd = {pipe_fd, POLLIN, 0};
int tmo = iotmo * 1000;

	*retlen = 0;

	/*
	 * If CID's list is not empty we set a poll() timeout interval to short time
	 */
	if ( !cids.empty() )
		tmo = 100; //Milliseconds!!!

	/*
	 * Check if new content_id exist in pipe
	 */
	if ( (status = poll(&pfd, 1, tmo)) > 0 )
	{
		if ( (pfd.revents & POLLIN) )
		{
			if ( (bytes = read(pipe_fd, content_id, STMS_K_MAXCIDLEN)) != STMS_K_MAXCIDLEN )
				return $LOG(STS$K_FATAL, "read ('%.*s') -> %d : %s", $ASC(&runp.pipe_name), bytes, strerror(errno));

			*retlen = bytes;
			return STS$K_SUCCESS;
		}
		else if ( pfd.revents & POLLHUP )
			return $LOG(STS$K_FATAL, "Hypervisor was broken, aborting");
		else	$TRACE("Unhandled pfd.revents = %08x", pfd.revents);
	}
	else if ( status == -1 )
		return $LOG(STS$K_FATAL, "poll ('%.*s') -> %d : %s", $ASC(&runp.pipe_name), status, strerror(errno));

	return	STS$K_SUCCESS;
}


/*
 *
 *  DESCRIPTION:
 *      Remove old *.dat/*.torrent files (Processed in separate thread)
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
DIR	*dir;
struct dirent *dent;
struct stat	sb;
time_t	now, past;
char	buf[NAME_MAX];

	if ( !(dir = opendir($ASCPTR(&runp.dir))) )
		return	$LOG(STS$K_ERROR, "opendir ('%.*s') : %s", $ASC(&runp.dir), strerror(errno));

	time(&now);
	past = now - runp.keep;

	while ( (dent = readdir(dir)) && !exit_flag )
	{
		if ( !strstr(dent->d_name, ".dat") && !strstr(dent->d_name, ".torrent"))
			continue;

		/*
		 * Construct a full file specification
		 */
		sprintf(buf, "%.*s" __PATH_SEPARATOR_S "%s", $ASC(&runp.dir), dent->d_name);

		if ( stat(buf, &sb) )
			$LOG (STS$K_ERROR, "stat('%s') ->%d", buf, errno);
		else
		{
			if ( (sb.st_mtime < past) )
			{
				if ( unlink(buf) )
					$LOG (STS$K_ERROR, "unlink('%s') : %s", buf, strerror(errno));
				else	$TRACE(__TFAC__ "Deleted file '%s'", buf);
			}
		}
	}
	closedir (dir);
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
int	i = 0;
std::vector<torrent_handle> ths = s.get_torrents();
torrent_status st;
time_t	now, past;
std::vector<libtorrent::peer_info> peers;
error_code ec;

	if ( ths.empty() )
		return	STS$K_SUCCESS;

	/*
	 * Check for expired torrents/dat files
	 */
	for (std::vector<torrent_handle>::iterator th = ths.begin(); (th != ths.end()) && !exit_flag; th++, i++)
	{
		st = th->status();

#ifdef	__TRACE__
		$TRACE(__TFAC__ "#%-3d %-24s Size:%9d bytes  Dn:%9d (%8d b/s)  Up:%9d (%8d b/s)  Time: %3d sec", i,
			st.name.c_str (), st.total_wanted, st.all_time_download, st.download_rate, st.all_time_upload, st.upload_rate,
			(st.completed_time ? st.completed_time - st.added_time : -1));

		(*th).get_peer_info(peers);

		for (std::vector<peer_info>::const_iterator pi = peers.begin(); pi != peers.end(); pi++)
			$TRACE(__TFAC__ "%15s:%-5u, fl:%08.8x, s:%08.8x, Dn:%9d octets, Up:%9d octets, UA:'%s'",
				pi->ip.address().to_string(ec).c_str (), pi->ip.port(), pi->flags, pi->source,
				pi->total_download, pi->total_upload, pi->client.c_str() );
#endif
		/*
		 * Remove old torrent
		 */
		time(&now);
		past = now - runp.keep;

		if ( past > st.added_time ) // && st.is_finished && torrent does_not_seeding
			s.remove_torrent(*th);
	}

	return	STS$K_SUCCESS;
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
 *	Status code (See StarLet.h -> Logging facility (STS$K codes)
 *
 */
void* downloader(void *arg)
{
int status = 0, retlen = 0;
char *tmp;

/*
 * Declarations for use ONC RPC
 */
char cid [STMS_K_MAXCIDLEN], ti [STMS_K_MAXTILEN];
req_get_ti  req = { {STMS_K_MAXCIDLEN, cid} , 0};
ans_get_ti  ans = { 0, {STMS_K_MAXTILEN, ti}};

add_torrent_params tp;
torrent_handle th;
struct sockaddr_in remhost;
int	netchan = RPC_ANYSOCK;

	inet_aton($ASCPTR(&runp.host), &remhost.sin_addr);
	remhost.sin_family = AF_INET;
	remhost.sin_port = 0;

	$LOG(STS$K_INFO, "Downloader starting ...");

	/*
	 * Main loop of waiting new content_ids and requesting new/updating exist torrents
	 */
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
					$LOG(STS$K_FATAL, "clnttcp_create() : %s, errno = %d", clnt_spcreateerror("TCP"), errno);
					continue;
				}
/*			}
*/
			$TRACE(__TFAC__ "RPC client context was reinitialized, clnt = %08x, %s", clnt, clnt_spcreateerror(""));
		}

		/*
		 * Check for Content Id in the pipe
		 */
		memset(cid, 0, STMS_K_MAXCIDLEN);
		if ( !( 1 & (status = read_from_pipe(cid, &retlen))) )
			break;

		if ( status == STS$K_SUCCESS )
		{
			/* If received content_id already exist - remove it or add to list */
			status = 0;
			for (std::list<char*>::iterator itf = cids.begin(); (itf != cids.end()) && !exit_flag; ++itf)
			{
				if ( status = !strncmp((*itf), cid, STMS_K_MAXCIDLEN) )
				{
					free(*itf);
					cids.remove(*itf);
					$TRACE(__TFAC__ "Content_id '%s' removed", cid);
					break;
				}
			}

			/* Add new content_id */
			if ( !status && retlen )
			{
				if ( !(tmp = (char*) malloc(retlen + 1)) )
					$LOG(STS$K_ERROR, "malloc(%d) error : %s", retlen + 1, strerror(errno));
				else
				{
					strncpy(tmp, cid, STMS_K_MAXCIDLEN);
					cids.push_back(tmp);
					$TRACE(__TFAC__ "Content_id '%.*s' added", retlen, cid);
				}
			}
		}

		if ( cids.empty() )
		{
			iotmo = IOWAIT;
			$TRACE(__TFAC__ "Waiting content_id, iotmo = %d", iotmo);
			continue;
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
			req.cid.CID_len = strnlen(*it, STMS_K_MAXCIDLEN);
			req.cid.CID_val = *it;

			/*  Try to get Torrent Info */
			for (int i = status = 0; (i < 13) && !exit_flag; i++)
			{
				if ( ((status = stms_get_ti_1(&req, &ans, clnt)) == RPC_SUCCESS) )
					break;

				$LOG(STS$K_ERROR, "Get Torrent Info -> %d : %s, retry %u/%u ...", status, clnt_sperror(clnt, ""), i, 13);

//				if ( status != RPC_TIMEDOUT )
//					break;
			}

			/* In case of RPC error - destroy current RPC session */
			if ( status != RPC_SUCCESS )
			{
				clnt_destroy(clnt);
				$TRACE("Shutdown RPC context, errno = %d", errno);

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
			//tp.flags = add_torrent_params::flag_sequential_download;
			tp.ti = new torrent_info(ans.ti.TI_val, ans.ti.TI_len, ec);

			/* Trying to add new torrent to libTorrent session */
			th = s.add_torrent(tp, ec);
			if ( ec.value() != 0 )
				$LOG(STS$K_ERROR, "Error while adding torrent to libTorrent session : %s", ec.message().c_str());
		}

		/* Nothing to do - sleep ... */
		for ( status = runp.time_update; status = ::sleep(status); );
	}

	clnt_destroy (clnt);
	exit_flag = $LOG(status, "Downloader is unexpectely stopped, exit_flag = %d, status = %d", exit_flag, status);
	return NULL;
}


/*
 * Main function - parse command line arguments and start STM-Downloader
 */
int main(int argc, char* argv[])
{
struct sigaction act;		/* Struct for redefine signal handler   */
pthread_t	dwnldr_tid;	/* Downloader thread			*/
int status;
std::deque<alert*> alerts;

	/*
	 * Process command line arguments
	 */
	__starlet$getparams(argc, argv, optstbl);

	if ( $ASCLEN(&runp.log) )
		__starlet$setlogfile($ASCPTR(&runp.log));

	/*
	 * Register own signal handler for recieving SIGUSR1 signal form STM-Hypervisor
	 *  Use the sa_sigaction field because the handles has two additional parameters
	 *  The SA_SIGINFO flag tells sigaction() to use the sa_sigaction field, not sa_handler
	 *  The SA_RESTART flag tells sigaction() to recall interrupted system call after process signal
	 */
	memset (&act, 0, sizeof(act));
	act.sa_sigaction = &signal_handler;
	act.sa_flags = SA_SIGINFO | SA_RESTART;
	if ( sigaction(SIGUSR1, &act, NULL) == -1 )
		return $LOG(STS$K_FATAL, "Registering signal handler failure : %s", strerror(errno));

	$TRACE(__TFAC__ "Signal handler registered");

	/*
	 * Create torrent folder
	 */
	status = mkdir($ASCPTR(&runp.dir), 0777);
	if ( status && (errno != EEXIST) )
		return $LOG(STS$K_FATAL, "Cannot create directory '%s' : %s", $ASCPTR(&runp.dir), strerror(errno));
	else	$LOG(STS$K_SUCCESS, "Directory '%.*s' was created", $ASC(&runp.dir));

	/*
	 * Open named pipe for get new content_ids
	 */
	if ( (pipe_fd = open($ASCPTR(&runp.pipe_name), O_RDONLY | O_NONBLOCK)) == -1 )
		return $LOG(STS$K_FATAL, "Cannot open Named pipe  '%.*s' : %s", $ASC(&runp.pipe_name), strerror(errno));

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
//	$TRACE(__TFAC__ "libTorrent session start listener on port range %d-%d", runp.port_min, runp.port_max);

	//s.start_dht ();
	s.stop_dht();

	s.start_lsd ();
	s.start_natpmp ();
	s.start_upnp ();

	s.listen_on(std::make_pair(0,0), ec);
	if ( ec.value() != 0 )
		return $LOG(STS$K_FATAL, "Error while create libTorrent session : %s", ec.message().c_str());

	$TRACE(__TFAC__ "libTorrent session listening on port: %d", s.listen_port ());

	session_settings settings = s.settings();
	settings.allow_multiple_connections_per_ip = true;
	settings.ignore_limits_on_local_network = true;
	settings.always_send_user_agent = true;
	settings.announce_to_all_trackers = true;
	settings.announce_to_all_tiers = true;
	settings.torrent_connect_boost = 64;

	settings.upload_rate_limit = settings.download_rate_limit = 0;
	settings.local_upload_rate_limit = settings.local_download_rate_limit = 0;
	settings.rate_limit_utp = false;

	//settings.broadcast_lsd = true;
	settings.user_agent = "StarLet TV Linux Client/X.01/built at " __DATE__ " " __TIME__ ;


	settings.choking_algorithm = session_settings::auto_expand_choker;
	settings.disk_cache_algorithm = session_settings::avoid_readback;
	settings.volatile_read_cache = false;
	settings.mixed_mode_algorithm = session_settings::prefer_tcp;

#if 1
	settings.enable_outgoing_utp = false;
	settings.enable_incoming_utp = false;
	settings.enable_outgoing_tcp = true;
	settings.enable_incoming_tcp = true;
#endif

	settings.active_downloads = 32;
	settings.active_seeds = 32;

	settings.upnp_ignore_nonrouters = true;

	s.set_settings(settings);

	/*
	 * Launch downloader main function thread
	 */
	if ( pthread_create(&dwnldr_tid, NULL, downloader, NULL) )
		return $LOG(STS$K_FATAL, "Starting downloader failure : %s", strerror(errno));

	/*
	 * Display diagnostic and remove old files
	 */
	while ( !exit_flag )
	{
		for (status = 3; status = ::sleep (status); );

		tor_monitor ();
		purger();

		/*
		 * Display alerts ...
		 */
		s.pop_alerts(&alerts);

		for (std::deque<alert*>::iterator  a = alerts.begin(); a != alerts.end(); ++a)
			switch( (*a)->type() )
			{
				case	717:
				case	733:
				case	1392:	//lsd_peer_alert: 1392
					break;
				default:
					$TRACE(__TFAC__ "%s: %d %s", (*a)->what(), (*a)->type(),  (*a)->message().c_str());
			}
	}

	/*
	 *  Wait threads...
	 */
	pthread_join(dwnldr_tid, NULL);

	/*
	 * Clean all resources
	 */
	s.abort();
	close(pipe_fd);
	remove($ASCPTR(&runp.pipe_name));
	rmdir($ASCPTR(&runp.dir));
	return STS$K_SUCCESS;
}
