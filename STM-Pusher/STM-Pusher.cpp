#define	__MODULE__	"STM-PUSHER"
#define	__REVISION__	"X.54-01"

/*
*++
*
*  Environment: Unix, Windows
*
*  Abstract: Streaming-System project
*
*  Description: An utility to perform load-up and seeding torrents. A general logic of works:
*
*	1 - load-up torrents from a given 'spool' directory
*	2 - monitoring file events for the 'spool'
*	3 - on event - check and load-up a fresh torrent
*	4 - performs purging of old torrents
*
*
*  Author: Ruslan R. Laishev
*
*  Environment: M$ Windoze and other *ix-ish ...
*
*  Creation date: 11-SEP-2015
*
*  Usage:
*	$STM-Pusher <options list>
*
*  Modification history:
*
*	16-SEP-2015	RRL	Added processing of command line options;
*				added checking of torrent data file status and purging torrents with missing files.
*	24-SEP-2015	RRL	Replaced select() with poll(), some code cleanuping from unused stuff.
*	29-SEP-2015	RRL	Changed loader () to get new file information from inotify's event;
*				moved old torrents deletion from loader() to unloader().
*	 9-OCT-2015	RRL	Added path separator validation of the .spool parameter.
*	15-OCT-2015	RRL	Fixed a bug with incorrect processing of events.
*	20-OCT-2015	RRL	Code reorganizing to move out of command line arguments processing.
*	12-NOV-2015	RRL	Improving performance by using initial session setting, disabled DHT and LSD,
*				added internal libtorrent's diagnostincs (alerting);
*				moved unloader() from thread to main loop to reduce a process quant slicing.
*	25-NOV-2015	RRL	Added -log=<logfile> option.
*	14-DEC-2015	RRL	Replaced strstr() with __starlet$pattern_match ().
*	28-DEC-2015	RRL	Fixed bug with the using __starlet$pattern_match ().
*	 4-APR-2016	RRL	Changes in the options processing stuff. Some code cleaning.
*	31-MAY-2016	RRL	Added signal handler to correct shutdown the process;
*				fixed a logic bug in the chkparams() with the path validation.
*	21-JUN-2016	RRL	Adeed CLI option 'logsize', rename 'log' to 'logfile'.
*	26-JUL-2016	RRL	Added purge() routine to performs old files deletion.
*	15-SEP-2016	RRL	Some code cleanuping, correct logic bug in the sig_handler () of switching TRACE mode.
*	24-OCT-2016	RRL	Added configurable options for TCP/UDP ports range: portmin, portmax.
*	14-NOV-2016	RRL	Added a logic to restart process due some memory leacking problem.
*	28-NOV-2016	RRL	Changed to settings (min_memory_usage());
*	29-NOV-2016	RRL	Added /MAX_UP /MAX_CONN options.
*	 5-DEC-2016	RRL	Some code reorganazing.
*	 8-DEC-2016	RRL	Increased restart interval from 7200 second to 2 * 7200.
*	30-DEC-2016	RRL	Added sleep() in the main loop to prevent CPU consuming.
*
*	18-JUL-2017	RRL	X.54-01: Added option /[NO]LOGGING;
*				clean fron unused and uneeded stuff.
*
*--
*/

#include	<stdio.h>
#include	<stdlib.h>
#include	<time.h>
#include	<string.h>

#if WIN32
	#include	<windows.h>
	#include	<WinSock.h>
#else
	#include	<pthread.h>
	#include	<errno.h>
	#include	<fcntl.h>
	#include	<dirent.h>
	#include	<unistd.h>
	#include	<sys/inotify.h>
	#include	<poll.h>
	#include	<signal.h>
#endif

/*
 * LibTorrent stuff
 */
#include	"libtorrent/entry.hpp"
#include	"libtorrent/bencode.hpp"
#include	"libtorrent/session.hpp"
#include	"libtorrent/socket.hpp" // tcp::endpoint
#include	"libtorrent/peer_info.hpp"


#ifndef	WIN32
#pragma GCC diagnostic push
#pragma GCC diagnostic ignored  "-Wparentheses"
#pragma GCC diagnostic ignored  "-Wformat"
#pragma GCC diagnostic ignored  "-Wpointer-sign"
#pragma GCC diagnostic ignored  "-Wsign-compare"
#pragma GCC diagnostic ignored  "-Wwrite-strings"
#endif

//#define		_DEBUG		/* Turn ON additional debuging output of the $LOG	*/
//#define		__TRACE__	/* Enable $TRACE facility macro				*/

#define		__FAC__	"STMPUSH"
#define		__TFAC__ __FAC__ ": "
#include	"StarLet.h"	/* StarLet$Utils ...					*/

/*
 * Globals
 */
int	exit_flag = 0;		/* Global flag supposed to set when need to stop process correctly*/

#define	STMS$K_PORTMIN	6881	/* A port range is supposed to be used as main port of the	*/
#define	STMS$K_PORTMAX	6889	/* STM-Pusher							*/

ASC		flog = {$ASCINI("")},	/* Log file name			*/
				/* A directory root to keep accumulated files	*/
		t4fspec = {0},	/* A file name to accamulate the statistic in T4 format		*/

		spool = {$ASCINI("/tmp/")};

unsigned	trace = 0,	/* Produce extensible diagnostic output		*/

		max_up = -1,	/* Sets the maximum number of peers that's unchoked at the same time on this torrent. */
		max_conn = -1,	/* Sets the maximum number of connection this torrent will open.*/

		portmin = STMS$K_PORTMIN,
		portmax = STMS$K_PORTMAX,

		logsize = 0,	/* A limit log file size in octets		*/
		logging = 1;	/* /[NO]LOGGING					*/

time_t		rescan = 13,	/* An interval to rescan .torrent files		*/
		keep = 120;	/* Remove files oldest than <keep> seconds	*/

/*
 * Command line arguments table
 */
OPTS	optstbl [] = {
		{$ASCINI("config"),	NULL,	0,		OPTS$K_CONF},

		{$ASCINI("logfile"),	&flog, sizeof(flog.sts),OPTS$K_STR},
		{$ASCINI("logsize"),	&logsize, 0,		OPTS$K_INT},
		{$ASCINI("logging"),	&logging, 0,		OPTS$K_INT},

		{$ASCINI("spool"),	&spool, 0,		OPTS$K_STR},
		{$ASCINI("trace"),	&trace, 0,		OPTS$K_OPT},
		{$ASCINI("rescan"),	&rescan, 0,		OPTS$K_INT},

		{$ASCINI("portmin"),	&portmin, 0,		OPTS$K_INT},
		{$ASCINI("portmax"),	&portmax, 0,		OPTS$K_INT},

		{$ASCINI("keep"),	&keep, 0,		OPTS$K_INT},

		{$ASCINI("max_up"),	&max_up, 0,		OPTS$K_INT},
		{$ASCINI("max_conn"),	&max_conn, 0,		OPTS$K_INT},

		{$ASCINI("t4"),		&t4fspec, sizeof(t4fspec.sts),		OPTS$K_STR},

		OPTS_NULL	/* EOL	*/
};

/*
 * Globals
 */
using namespace libtorrent;
session s;

bool yes(libtorrent::torrent_status const&) { return true; }


/*
 * Description: initialy scan a 'spool' directory for .torrent files, load-up it,
 *	start monitoring for file events to catch new .torrent file and start recsaning/reload on this event.clear
 *
 * Implicit input:
 *	runp:	a configuration vector
 *
 * Implicit output:
 *	s:		added new torrent's object into the session object
 *
 * Return:
 *	NONE
 */
void *	loader	(void *arg)
{
int	status, wd, i;
DIR	*dir;
struct dirent *dent;
error_code ec;
char buf [1024 + sizeof(struct inotify_event) + NAME_MAX + 1 ];
struct inotify_event *event = (struct inotify_event *) &buf;
struct pollfd pfd = {0, POLLIN, 0};

	$LOG (STS$K_INFO, "Starting Loader ...");

	/*
	 * File monitoring initialization
	 */
	if ( 0 > (pfd.fd = inotify_init()) )
		status = $LOG(STS$K_FATAL, "inotify_init() -> %d", errno);
	else  if ( 0 > (wd = inotify_add_watch(pfd.fd, $ASCPTR(&spool), IN_CLOSE_WRITE)) )
		status = $LOG(STS$K_FATAL, "inotify_add_watch() -> %d", errno);
	else if ( 0 > fcntl(pfd.fd, F_SETFL, O_NONBLOCK) )
		status = $LOG(STS$K_ERROR, "fcntl(O_NONBLOCK) -> %d", errno);
	else	status = STS$K_SUCCESS;

	if ( !(1 & status) )
		{
		exit_flag = status;
		return	NULL;
		}

	/*
	 * Prepare to scan directory
	 */
	if ( !(dir = opendir ($ASCPTR(&spool))) )
		{
		$LOG(STS$K_ERROR, "opendir(%s) -> %d", $ASCPTR(&spool), errno);

		exit_flag = status;
		return	NULL;
		}

	/*
	 * Run over files in the directory, select .torrent, open, read, load-up into the torrent engine
	 */
	for  (i = 0; dent = readdir (dir); )
		{
		if ( !__starlet$pattern_match (dent->d_name, "*.torrent") )
			continue;

		/*
		 * Initalize a new torrent object
		 */
		add_torrent_params tp;

		tp.save_path = $ASCPTR(&spool);
		tp.name = $ASCPTR(&spool);
		tp.name += dent->d_name;

		tp.flags = add_torrent_params::flag_seed_mode;
		tp.flags |= add_torrent_params::flag_upload_mode;

		tp.max_connections = max_conn;
		tp.max_uploads = max_up;

		//tp.flags |= add_torrent_params::flag_super_seeding;
		//tp.flags |= add_torrent_params::flag_upload_mode;
//		tp.flags |= add_torrent_params::flag_duplicate_is_error;

		/*
		* Load torrent's intormation from a given file
		*/
		tp.ti = new torrent_info(tp.name, ec);
		if (ec)
			{
			$LOG(STS$K_FATAL, "'%s' - %s", tp.name.c_str (), ec.message().c_str());
			continue;
			}

		/*
		 * Load Up new torrent to session, to be served
		 */
		s.add_torrent(tp, ec);
		if ( ec && (errors::duplicate_torrent != ec.value ()) )
			$LOG(STS$K_FATAL, "%s", ec.message().c_str());
		else if ( !ec )
			{
			$IFTRACE(trace, __TFAC__  "Loaded'%s'", tp.name.c_str ());
			i++;
			}
		}

	closedir(dir);

	$LOG(STS$K_INFO, "Initialy loaded %u torrents.", i);

	/*
	 * Now we wait for file creation events and process only new files
	 */
	while ( !exit_flag )
		{
		/*
		 * If it is not first loop, then we start monitoring for file events;
		 * at the time we catch a fact of event, and we ignoring a file name in the event
		 */
		if( 0 >  (status = poll(&pfd, 1, rescan * 1000)) )
			{
			$LOG(STS$K_ERROR, "poll() -> %d", errno);
			continue;
			}

		if( !(pfd.revents & POLLIN) )
			continue;

		/*
		 * Read event's information into the buffer
		 */
		while ( !exit_flag && (0 < (status = read(pfd.fd, buf, sizeof(buf)))) )
			{
			event = (struct inotify_event *) &buf;

			for ( i = 0, event = (struct inotify_event *) &buf;
				(char *) event < (buf + status);
				event = (struct inotify_event *) (((char *) event) + event->len + sizeof(struct inotify_event)), i++ )
				{
				if ( !__starlet$pattern_match (event->name, "*.torrent") )
					continue;

				/*
				 * Initalize a new torrent object
				 */
				add_torrent_params tp;

				tp.save_path = $ASCPTR(&spool);
				tp.name = $ASCPTR(&spool);
				tp.name += event->name;

				tp.flags = add_torrent_params::flag_seed_mode;
				tp.flags |= add_torrent_params::flag_upload_mode;

				tp.max_connections = max_conn;
				tp.max_uploads = max_up;

				/*
				* Load torrent's intormation from a given file
				*/
				tp.ti = new torrent_info(tp.name, ec);
				if (ec)
					{
					$LOG(STS$K_FATAL, "torrent_info('%s') - %s", tp.name.c_str (), ec.message().c_str());
					continue;
					}

				/*
				 * Load Up new torrent to session, to be served
				 */
				s.add_torrent(tp, ec);
				if ( ec )
					$LOG(STS$K_FATAL, "add_torrent('%s') -> %s", tp.name.c_str (), ec.message().c_str());
				else	$IFTRACE(trace, __TFAC__  "Loaded '%s'", tp.name.c_str ());
				}
			}
		}

	/*
	 * Something went wrong ... set global exit_flag !!!
	 */
	$LOG(STS$K_INFO, "Stop Loader: status = %d, exit_flag = %d.", status, exit_flag);
	exit_flag = exit_flag ? exit_flag : status;

	return	NULL;
}

int	show_peers(torrent_handle &th)
{
std::vector<libtorrent::peer_info> peers;
error_code ec;
int	i = 0;

	th.get_peer_info(peers);

	for (std::vector<peer_info>::const_iterator p = peers.begin(); p != peers.end(); p++, i++)
		{
		if ( !i)
			$IFTRACE(trace, __TFAC__  "Begin dump of peer table -------------------------------------------------------------");

		$IFTRACE(trace, __TFAC__  "\t[#%03.3u]: %s:%u, flags = %08.8x, source = %08.8x, client = '%s'",
			i, p->ip.address().to_string(ec).c_str (), p->ip.port(), p->flags, p->source, p->client.c_str());
		}
	if ( i )
		$IFTRACE(trace, __TFAC__  "------------------------------------------- End of dump of peer table");


	return	STS$K_SUCCESS;
}


/*
 * Description: check torrent status, unload torrents with deleted files.
 *
 * Implicit input:
 *	runp:	a configuration vector
 *
 * Implicit output:
 *	s:		removed torrent's object from the session object
 *
 * Return:
 *	NONE
 */


const char t4hdr [] =	"STM-Pusher - Torrents statistics,\r\n%02d-%02d-%04d,\r\n%02d:%02d:%02d,\r\n",
	t4rechdr [] =	"$$$ START COLUMN HEADERS $$$" CRLF \
			"Sample Date" CRLF \
			"Sample Time" CRLF \
			"TTH" CRLF \
			"CID" CRLF \
			"Uploaded (octets)" CRLF \
			"Peers (count)" CRLF \
			"Seeds (count)" CRLF \
			"Complete (count)" CRLF \
			"Uploads (count)"  CRLF \
			"$$$ END COLUMN HEADERS $$$" CRLF ,
	t4rec []  =	"%02d-%02d-%04d, %02d:%02d:%02d, %40.40s, %d, %d, %d, %d, %d, %d\r\n";


/*
 *
 */

#ifndef	SHA_DIGEST_LENGTH
	#define	SHA_DIGEST_LENGTH	20
#endif
int	_t4_stat	(torrent_status &ts)
{
static	FILE	*t4fout = NULL;
struct tm _tm;
struct timespec now;
char	stth[2*SHA_DIGEST_LENGTH + 1];
int	cid = 0;

	if ( !$ASCLEN(&t4fspec) )
		return	SS$_NORMAL;

	clock_gettime(CLOCK_REALTIME, &now);
	localtime_r((time_t *)&now, &_tm);

	if ( !t4fout )
		{
		if ( !(t4fout = fopen($ASCPTR(&t4fspec), "a")) )
			return $LOG(STS$K_ERROR, "Error open T4 file '%.*s', errno = %d.", $ASC(&t4fspec), errno);

		/* Skip writting of the file header for existen file */
		if ( !ftell(t4fout) )
			{
			fprintf(t4fout, t4hdr,
					_tm.tm_mday, _tm.tm_mon + 1, 1900 + _tm.tm_year,
					_tm.tm_hour, _tm.tm_min, _tm.tm_sec);

			fprintf(t4fout, t4rechdr);

			fflush(t4fout);
			}
		}

	if ( !ts.total_upload )
		return	SS$_NORMAL;

	__starlet$bin2hex ((char *) &ts.info_hash[0], stth, SHA_DIGEST_LENGTH);

	sscanf(ts.name.c_str (), "%d", &cid);

	fprintf(t4fout, t4rec,
			_tm.tm_mday, _tm.tm_mon + 1, 1900 + _tm.tm_year,
			_tm.tm_hour, _tm.tm_min, _tm.tm_sec,
			stth, cid, ts.total_upload, ts.num_peers, ts.num_seeds, ts.num_complete, ts.num_uploads);

	fflush(t4fout);

	return	SS$_NORMAL;
}


void	unloader	(void)
{
int	i = 0;
error_code ec;
std::vector<torrent_handle> ths = s.get_torrents();
struct stat sb;
char	fspec[NAME_MAX];

	/*
	 * Check for expired and non-existent torrents
	 */
	ths = s.get_torrents();

	for (std::vector<torrent_handle>::iterator th = ths.begin(); th != ths.end(); th++, i++)
		{

#if 0
		/*
		 * Dump peer table for torrent
		 */
		std::vector<libtorrent::peer_info> peers;

		(*th).get_peer_info(peers);

		$IFTRACE(trace, __TFAC__  "Start dump of peer table >>>>>>>>>>>>>>>>>>>>>>>>>>>");

		for (std::vector<peer_info>::const_iterator p = peers.begin(); p != peers.end(); p++, i++)
			{
			$IFTRACE(trace, __TFAC__  "\t[#%03.3u]: %s:%u, flags = %08.8x, source = %08.8x, client = '%s'",
				i, p->ip.address().to_string(ec).c_str (), p->ip.port(), p->flags, p->source, p->client.c_str());
			}


		$IFTRACE(trace, __TFAC__  "<<<<<<<<<<<<<<<<<<<<<<<<<<< End of dump of peer table");
#endif

		torrent_status ts = th->status(torrent_handle::query_save_path | torrent_handle::query_name);

#if	0
		$IFTRACE(trace, __TFAC__ "[#%03.3u]: name = '%s', total_upload = %u, all_time_upload = %u, num_connections = %u, num_seeds = %u,"\
			"num_peers = %u, num_uploads = %u, num_connections = %u, upload_rate = %u, error = '%s'",
			i,
			st.name.c_str (),
			st.total_upload, st.all_time_upload, st.num_connections, st.num_seeds,
			st.num_peers, st.num_uploads, st.num_connections,
			st.upload_rate,
			st.error.c_str ());
#endif

		/*
		 * Query 'stat block' for the data file of the torrent
		 */
		sprintf(fspec, "%s%s", ts.save_path.c_str (), ts.name.c_str ());

		if ( stat(fspec, &sb) )
			{
			if ( $ASCLEN(&t4fspec) )
			       _t4_stat (ts);

			/*
			 * In case of any error - remove this torrent, assume that it has been deleted,
			 * we request to delete torrent's files also
			 */
			s.remove_torrent(*th);
			}
		}
}



/*
 *++
 *  Description:  Performs scan a spool' directory for old files to be deleted.
 *--
 */
void	purger		(void)
{
DIR	*dir;
struct dirent *dent;
struct stat	sb;
time_t	now, past;
char	buf[1024];

	/*
	 * Try to open a spool's directory structure to reading
	 */
	if ( (dir = opendir ($ASCPTR(&spool))) )
		{
		time(&now);
		past	= now - keep;

		while ( dent = readdir (dir) )
			{
			if ( !__starlet$pattern_match (dent->d_name, "*---*.*") )
				continue;

			/*
			 * Construct a full file specification
			 */
			sprintf(buf, "%.*s%s", $ASC(&spool), dent->d_name);

			if ( !stat(buf, &sb) )
				{
				if ( (sb.st_mtime < past) )
					{
					if ( unlink(buf) )
						$IFTRACE(trace, __TFAC__ "unlink('%s') ->%d", buf, errno);
					}
				}
			}

		closedir (dir);
		}
	else	$LOG(STS$K_WARN, "opendir ('%.*s') -> %d", $ASC(&spool), errno);
}


/*
 *  Description: check run-time parameters.
 *
 *  Implicit input:
 *	runp:	a parameters vector
 *
 *  Output:
 *	NONE.
 *
 *  Return:
 *	condition code
 *
 */
int	chkparams	(void)
{

	/*
	 * Check and add path separator at end of directory specification
	 */
	if ( spool.sts[spool.len - 1] != __PATH_SEPARATOR )
		{
		spool.sts[spool.len++]	= __PATH_SEPARATOR;
		spool.sts[spool.len]	= '\0';
		}

	portmin = $MAX(0, portmin);
	portmax = $MAX(0, portmax);

	portmin = $MIN(portmin, portmax);
	portmax = $MAX(portmin, portmax);

	return	STS$K_SUCCESS;
}

void	sig_handler (int signo)
{
static	unsigned signalcounts = 0;

	if ( signo == SIGUSR1 )
		{
		$LOG(STS$K_INFO, "Set /TRACE=%s", (trace = !trace) ? "ON" : "OFF");
		return;
		}
	else if ( signo == SIGUSR2 )
		{
		exit_flag = 0xff;
		$LOG(STS$K_INFO, "Got restart command ...");
		return;
		}
	else if ( (signo == SIGTERM) || (signo == SIGINT) || (signo == SIGSEGV) )
		exit_flag = $LOG(STS$K_FATAL, "Get the %d/%x (%s) signal, set exit_flag!", signo, signo, strsignal(signo));
	else	$LOG(STS$K_INFO, "Get the %d/%x (%s) signal, set exit_flag!", signo, signo, strsignal(signo));

	if ( ++signalcounts > 13 )
		exit(0);
}


int	main	(
	int	argc,
	char*	argv[]
		)
{
int	status;
pthread_t	stid;
error_code ec;
std::deque<alert*> alerts;
time_t	rtime, now;

	$LOG(STS$K_INFO, "Rev: " __REVISION__ "/"  __ARCH__NAME__   ", Starting ... (built  at "__DATE__ " " __TIME__ " with CC " __VERSION__ ")");

	/*
	* Process command line arguments
	*/
	if ( ! (1 & (status = __starlet$getparams(argc, argv, optstbl))) )
		return	status;

	if ( ! (1 & (status = chkparams ())) )
		return	status;

	if ( $ASCLEN(&flog) )
		__starlet$setlogfile($ASCPTR(&flog));

	__starlet$showparams(optstbl);

	/*
	* Initalize BitTorrent session
	*/
	if ( trace )
		{
		s.set_alert_mask ( alert::error_notification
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
			| alert::stats_notification
			);
		}
	else if (logging) s.set_alert_mask (alert::error_notification);

	s.stop_natpmp ();
	s.stop_upnp ();

	s.stop_dht ();	/* Stop unused features to reduce resources usage	*/
	s.stop_lsd ();


	/* Initalize and start network listener	*/
	s.listen_on(std::make_pair(portmin, portmax), ec);
	if (ec)
		return $LOG(STS$K_FATAL, "Failed to open listen socket (in %u-%u range): %s\n",
			portmin, portmax, ec.message().c_str());
	else	$LOG(STS$K_SUCCESS, "Start listening on port = %u", s.listen_port ());

	s.set_max_uploads (8192);

	/* Set session level parameters for optimal quality */
	//session_settings settings (high_performance_seed());
	session_settings settings (min_memory_usage());

	settings.allow_multiple_connections_per_ip = true;
	settings.ignore_limits_on_local_network = true;
	settings.announce_to_all_trackers = true;
	settings.announce_to_all_tiers = true;

	settings.upload_rate_limit = settings.download_rate_limit = 0;
	settings.local_upload_rate_limit = settings.local_download_rate_limit = 0;
	settings.rate_limit_utp = 0;
	settings.listen_queue_size = 512;
	//settings.seeding_outgoing_connections = false;
	settings.upnp_ignore_nonrouters = true;
	settings.smooth_connects = false;
	settings.connection_speed = 0;
	settings.announce_double_nat = true;
	settings.local_service_announce_interval = 13;
	settings.dht_announce_interval = 13;

	settings.always_send_user_agent = true;
	settings.user_agent = "StarLet-TV Pusher/" __ARCH__NAME__ "/" __REVISION__ "/built at " __DATE__ " " __TIME__ ;

	//settings.active_downloads = -1;
	settings.active_seeds = -1;

	//settings.enable_outgoing_utp = false;
	//settings.enable_incoming_utp = false;
	//settings.enable_outgoing_tcp = false;
	//settings.enable_incoming_tcp = false;

	s.set_settings(settings);

	{
	char spid[32];
	struct timespec stime = {0, 0};

	clock_gettime(CLOCK_REALTIME, &stime);

	sprintf(spid, "%XStarLet$%X", getpid(), stime.tv_nsec);

	peer_id	pid (spid);
	s.set_peer_id (pid);
	}

	s.start_natpmp ();
	s.start_upnp ();

	/*
	 * Establishning a signals handler
	 */
	if ( (signal(SIGTERM, sig_handler)) == SIG_ERR )
		$LOG(STS$K_ERROR, "Error establishing singal's handler, error = %d", errno);
	if ( (signal(SIGINT, sig_handler)) == SIG_ERR )
		$LOG(STS$K_ERROR, "Error establishing singal's handler, error = %d", errno);
	if ( (signal(SIGSEGV, sig_handler)) == SIG_ERR )
		$LOG(STS$K_ERROR, "Error establishing singal's handler, error = %d", errno);
	if ( (signal(SIGUSR1, sig_handler)) == SIG_ERR )
		$LOG(STS$K_ERROR, "Error establishing singal's handler, error = %d", errno);
	if ( (signal(SIGUSR2, sig_handler)) == SIG_ERR )
		$LOG(STS$K_ERROR, "Error establishing singal's handler, error = %d", errno);

	/*
	 * Start
	 */
	if ( status = pthread_create(&stid, 0, loader, 0 ))
		return	$LOG(STS$K_FATAL, "pthread_create() -> %d", status);

	/*
	* Planning a restart time
	*/
	time(&rtime);
	rtime += 2 * 7200;

	while ( !exit_flag )
		{
		/* To prevent consuming CPU!!!	*/
		for(status = 3; status = ::sleep(status); );

		/* Rewind logfile ... */
		__starlet$rewindlogfile(logsize);

		/*
		 * Display alerts ...
		 */
		s.wait_for_alert(libtorrent::time_duration(7000));
		s.pop_alerts(&alerts);

		for (std::deque<alert*>::iterator  a = alerts.begin(); a != alerts.end(); ++a)
			{
			if ( ! (trace & logging) )
				continue;

			switch( (*a)->type() )
				{
#if	0
				case	153:	// torrent_removed_alert
				case	1351:	// cache_flushed_alert
				case	717:
				case	733:
				case	1308:
				case	1200:	// portmap_log_alert
				case	383:	// tracker_error_alert
					break;
#endif
				case	1553:	// add_torrent_alert
					$IFLOG(logging, STS$K_WARN, "-----------------------------------------------------");

				default:
					$IFLOG(logging, STS$K_WARN, "%d: %s '%s'", (*a)->type(), (*a)->what(),  (*a)->message().c_str());
				}
			}

		/* Purge/unload has been expiried torrents, dump some statistics */
		if ( keep )
			purger ();

		unloader();

		/*
		 * Is the time to restart ?
		 */
		time(&now);
		if ( rtime > now )
			continue;

		exit_flag = 0xff;
		}

	$LOG(STS$K_INFO, "Stopping ..., exit_flag = %d/%x", exit_flag, exit_flag);

	s.abort();
	s.~session();

	/*
	* Wait for exiting threads ...
	*/
	if ( status = pthread_join (stid, NULL ))
		$LOG(STS$K_ERROR, "pthread_join() -> %d", status);

	status = $LOG(STS$K_INFO, "Stop program, exit_flag = %d", exit_flag);

	return	(exit_flag == 0xff) ? exit_flag : status;
}
