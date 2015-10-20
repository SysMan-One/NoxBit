/*
*++
*
*  Environment: Unix, OpenVMS, Windows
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
* 		-spool=./
		-trace
		-seeder
		-rescan=13
*
*
*  Modification history:
*
*	16-SEP-2015	RRL	Added processing of command line options;
*				added checking of torrent data file status and purging torrents with missing files.
*	24-SEP-2015	RRL	Replaced select() with poll(), some code cleanuping from unused stuff.
*	29-SEP-2015	RRL	Changed scanner () to get new file information from inotify's event;
*				moved old torrents deletion from scanner() to purger().
*	 9-OCT-2015	RRL	Added path separator validation of the .spool parameter.
*	15-OCT-2015	RRL	Fixed a bug with incorrect processing of events.
*	20-OCT-2015	RRL	Code reorganizing to move out of command line arguments processing.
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
#endif

/*
 * LibTorrent stuff
 */
#include	"libtorrent/entry.hpp"
#include	"libtorrent/bencode.hpp"
#include	"libtorrent/session.hpp"
#include	"libtorrent/socket.hpp" // tcp::endpoint
#include	"libtorrent/peer_info.hpp"


#define		_DEBUG		/* Turn ON additional debuging output of the $LOG	*/
#define		__TRACE__	/* Enable $TRACE facility macro				*/
#define		__FAC__	"%STMPUSH"
#include	"StarLet.h"	/* StarLet$Utils ...					*/

/*
 * Globals
 */
int	exit_flag = 0;		/* Global flag supposed to set when need to stop process correctly*/

#define	STMS$K_PORTMIN	6881	/* A port range is supposed to be used as main port of the	*/
#define	STMS$K_PORTMAX	16881	/* STM-Pusher							*/

typedef struct	_runparams	{ /* A global configuration vector */
	ASC		spool;	/* A directory root to keep accumulated files	*/

	unsigned	trace,	/* Produce extensible diagnostic output		*/
			seeder;	/* Start in seeder mode				*/
	time_t		rescan;	/* An interval to rescan .torrent files		*/
	} RUNPARAMS;

RUNPARAMS runparams = {
		{$ASCINI("")},
		1,
		1,
		13
};

/*
 * Command line arguments table
 */
OPTS	optstbl [] = {
		{$ASCINI("spool"),	&runparams.spool, sizeof(runparams.spool.sts),		OPTS$K_STR},
		{$ASCINI("trace"),	&runparams.trace, sizeof(runparams.trace),		OPTS$K_OPT},
		{$ASCINI("seeder"),	&runparams.seeder, sizeof(runparams.seeder),		OPTS$K_OPT},
		{$ASCINI("rescan"),	&runparams.rescan, sizeof(runparams.rescan),		OPTS$K_INT},
		OPTS_NULL	/* EOL	*/
};

/*
 * Globals
 */
using namespace libtorrent;
session s;

bool yes(libtorrent::torrent_status const&) { return true; }


/*
 * Description: initiali scan a 'spool' directory for .torrent files, load-up it,
 *	start monitoring for file events to catch new .torrent file and start recsaning/reload on this event.clear
 *
 * Implicit input:
 *	runparams:	a configuration vector
 *
 * Implicit output:
 *	s:		added new torrent's object into the session object
 *
 * Return:
 *	NONE
 */
void	*	scanner	(void *)
{
int	status, wd, i;
DIR	*dir;
struct dirent *dent;
error_code ec;
char buf [1024 + sizeof(struct inotify_event) + NAME_MAX + 1 ];
struct inotify_event *event = (struct inotify_event *) &buf;
struct pollfd pfd = {0, POLLIN, 0};

	/*
	 * File monitoring initialization
	 */
	if ( 0 > (pfd.fd = inotify_init()) )
		status = $LOG(STS$K_FATAL, "inotify_init() -> %d", errno);
	else  if ( 0 > (wd = inotify_add_watch(pfd.fd, $ASCPTR(&runparams.spool), IN_CLOSE_WRITE)) )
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
	if ( !(dir = opendir ($ASCPTR(&runparams.spool))) )
		{
		$LOG(STS$K_ERROR, "opendir(%s) -> %d", $ASCPTR(&runparams.spool), errno);

		exit_flag = status;
		return	NULL;
		}

	/*
	 * Run over files in the directory, select .torrent, open, read, load-up into the torrent engine
	 */
	while ( dent = readdir (dir) )
		{
		if ( !strstr(dent->d_name, ".torrent") )
			continue;

		/*
		 * Initalize a new torrent object
		 */
		add_torrent_params tp;
		tp.save_path = $ASCPTR(&runparams.spool);
		tp.name = $ASCPTR(&runparams.spool);
		tp.name += dent->d_name;
		tp.flags |= add_torrent_params::flag_seed_mode;
		tp.flags |= add_torrent_params::flag_super_seeding;
		tp.flags |= add_torrent_params::flag_upload_mode;
		tp.flags |= add_torrent_params::flag_duplicate_is_error;
		tp.flags |= add_torrent_params::flag_super_seeding;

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
			$LOG(STS$K_SUCCESS, "Loaded '%s'", tp.name.c_str ());
		}

	closedir(dir);

	/*
	 * Now we wait for file creation events and process only new files
	 */
	while ( !exit_flag )
		{
		/*
		 * If it is not first loop, then we start monitoring for file events;
		 * at the time we catch a fact of event, and we ignoring a file name in the event
		 */
		if( 0 >  (status = poll(&pfd, 1, runparams.rescan * 1000)) )
			{
			$LOG(STS$K_ERROR, "poll() -> %d", errno);
			continue;
			}

//		$TRACE("pfd.fd = %d, pfd.events = %0x, pfd.revents = %0x", pfd.fd, pfd.events, pfd.revents);

		if( !(pfd.revents & POLLIN) )
			continue;

		/*
		 * Read event's information into the bufer
		 */
		while ( 0 < (status = read(pfd.fd, buf, sizeof(buf))) )
			{
			event = (struct inotify_event *) &buf;

//			$TRACE("read(pfd.fd) -> %d bytes, event.name[0:%u] = %.*s",
//					status, event->len, event->len, event->name);

//			if ( status != (event->len + sizeof(struct inotify_event)) )
//				$TRACE("read(pfd.fd) -> %d bytes, event.len = %d", status, event->len);


			for ( i = 0, event = (struct inotify_event *) &buf;
				(char *) event < (buf + status);
				event = (struct inotify_event *) (((char *) event) + event->len + sizeof(struct inotify_event)), i++ )
				{
//				$TRACE("[%u] event.name[0:%u] = '%.*s'", i, event->len, event->len, event->name);

				if ( !strstr(event->name, ".torrent") )
					continue;

//				$TRACE("New/Updated file in '%s' is  '%.*s'", $ASCPTR(&runparams.spool), event->len, event->name);

				/*
				 * Initalize a new torrent object
				 */
				add_torrent_params tp;

				tp.save_path = $ASCPTR(&runparams.spool);
				tp.name = $ASCPTR(&runparams.spool);
				tp.name += event->name;
				tp.flags |= add_torrent_params::flag_seed_mode;
				tp.flags |= add_torrent_params::flag_super_seeding;
				tp.flags |= add_torrent_params::flag_upload_mode;
				//tp.flags |= add_torrent_params::flag_duplicate_is_error;
				tp.flags |= add_torrent_params::flag_super_seeding;

				/*
				* Load torrent's intormation from a given file
				*/
				tp.ti = new torrent_info(tp.name, ec);
				if (ec)
					{
					$LOG(STS$K_FATAL, " torrent_info('%s') - %s", tp.name.c_str (), ec.message().c_str());
					continue;
					}
				/*
				 * Load Up new torrent to session, to be served
				 */
				s.add_torrent(tp, ec);
				if ( ec )
					$LOG(STS$K_FATAL, "add_torrent('%s') -> %s", tp.name.c_str (), ec.message().c_str());
				else	$TRACE("Loaded '%s'", tp.name.c_str ());
				}
			}
		}

	/*
	 * Something went wrong ... set global exit_flag !!!
	 */
	$TRACE("status = %d, exit_flag = %d", status, exit_flag);
	exit_flag = status;
	return	NULL;
}

std::string print_endpoint(libtorrent::tcp::endpoint const& ep)
{
error_code ec;
char buf[200];
address const& addr = ep.address();

	snprintf(buf, sizeof(buf), "%s:%d", addr.to_string(ec).c_str(), ep.port());
}

int	show_peers(torrent_handle &h)
{
std::vector<libtorrent::peer_info> peers;
char buf[200];
error_code ec;
address  addr;

	h.get_peer_info(peers);

	for (std::vector<peer_info>::const_iterator i = peers.begin(); i != peers.end(); ++i)
		{
		addr = i->ip.address();

		$TRACE("PEER: %s:%u", addr.to_string(ec).c_str (), i->ip.port());
		}


	return	STS$K_SUCCESS;
}


/*
 * Description: check torrent status, unload torrents with deleted files.
 *
 * Implicit input:
 *	runparams:	a configuration vector
 *
 * Implicit output:
 *	s:		removed torrent's object from the session object
 *
 * Return:
 *	NONE
 */
void	*	purger	(void *)
{
int	status;
error_code ec;
std::vector<torrent_handle> ths;
struct stat sb;
char	fspec[NAME_MAX];

	/*
	 * Check for expired and non-existent torrents
	 */
	for ( ths = s.get_torrents(); !exit_flag; ths = s.get_torrents() )
		{
		for (std::vector<torrent_handle>::iterator i = ths.begin(); i != ths.end(); ++i)
			{
			torrent_status st = i->status(torrent_handle::query_save_path | torrent_handle::query_name);

			show_peers (*i);


			sprintf(fspec, "%s%s", st.save_path.c_str (), st.name.c_str ());
			/*
			 * Query 'stat block' for the data file othe torrent
			 */
			if ( stat(fspec, &sb) )
				{
				/*
				 * In case of any error - remove this torrent, assume that it has been deleted,
				 * we request to delete torrent's files also
				 */
				$TRACE("\tstat('%s') -> %d,\nst_size = %u, total_upload = %u, all_time_upload = %u, num_connections = %u, num_seeds = %u,"\
						"num_peers = %u, num_uploads = %u, num_connections = %u, upload_rate = %u",
						fspec, errno,
						sb.st_size,
						st.total_upload, st.all_time_upload, st.num_connections, st.num_seeds,
						st.num_peers, st.num_uploads, st.num_connections,
						st.upload_rate);

				s.remove_torrent(*i);
				$TRACE("Removed '%s'", fspec);
				}
			}

		/*
		 * Sleep for chunk delta time
		 */
		for (status = runparams.rescan + 3; status = ::sleep(status); );
		}

	/*
	 * Something went wrong ... set global exit_flag !!!
	 */
	exit_flag = status;
	return	NULL;
}


/*
 *  Description: check run-time parameters.
 *
 *  Implicit input:
 *	runparams:	a parameters vector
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
	if ( runparams.spool.sts[runparams.spool.len - 1] != __PATH_SEPARATOR )
		runparams.spool.sts[runparams.spool.len++] = __PATH_SEPARATOR;

	return	STS$K_SUCCESS;
}



int main(int argc, char* argv[])
{
int	status;
pthread_t	stid, ptid;


//	if (argc != 2)
//		return	$LOG(STS$K_INFO, "Usage: %s <options-list>\n" \
//			"t\t\to stop the client, press return ...\n", argv[0]);

	$LOG(STS$K_INFO, "Starting ... (build  at "__DATE__ " " __TIME__ " with CC " __VERSION__ ")");

	/*
	 * Process command line arguments
	 */
	if ( ! (1 & (status = __starlet$getparams(argc, argv, optstbl))) )
		return	status;

	if ( ! (1 & (status = chkparams ())) )
		return	status;

	/*
	 * Initalize session
	 */
	error_code ec;

	s.listen_on(std::make_pair(STMS$K_PORTMIN, STMS$K_PORTMAX), ec);
	if (ec)
		return $LOG(STS$K_FATAL, "Failed to open listen socket (in %u-%u range): %s\n",
			STMS$K_PORTMIN, STMS$K_PORTMAX, ec.message().c_str());
	else	$LOG(STS$K_SUCCESS, "Start listening on port = %u", s.listen_port ());

	/*
	 * Start
	 */
	 if ( status = pthread_create(&stid, 0, scanner, 0 ))
		return	$LOG(STS$K_FATAL, "pthread_create() -> %d", status);

	 if ( status = pthread_create(&ptid, 0, purger, 0 ))
		 return	$LOG(STS$K_FATAL, "pthread_create() -> %d", status);

	 while ( !exit_flag )
		 {
		 /*
		  * Do something ...
		  */
		 ::sleep (13);
		 }

	 /*
	  * Wait for exiting threads ...
	  */
	 if ( status = pthread_join (stid, NULL ))
		 $LOG(STS$K_ERROR, "pthread_join() -> %d", status);

	 if ( status = pthread_join (ptid, NULL ))
		 $LOG(STS$K_ERROR, "pthread_join() -> %d", status);

	 return	STS$K_SUCCESS;
}
