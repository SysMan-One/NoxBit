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
	ASC		spool;			/* A directory root to keep accumulated files	*/

	unsigned	trace,			/* Produce extensible diagnostic output		*/
			seeder;			/* Start in seeder mode				*/
	time_t		rescan;			/* An interval to rescan .torrent files		*/
	} RUNPARAMS;

RUNPARAMS runparams = {
		{$ASCINI("")},
		1,
		1,
		13
};

#define OPTS$K_INT	0		/* Integer parameter type		*/
#define OPTS$K_STR	1		/* Parameter is string			*/
#define OPTS$K_OPT	2		/* Presence - is ON, missing - - OFF	*/

struct opts	{
		char	name[16];	/* Options name				*/
		void *	ptr;		/* A pointer to buffer which will accept an option's value	*/
		size_t	sz;		/* A size of target buffer		*/
		int	type;		/* Value type, see OPTS$K_* constants	*/
	} optstbl [] = {
		{"spool",	&runparams.spool, sizeof(runparams.spool.sts),		OPTS$K_STR},
		{"trace",	&runparams.trace, sizeof(runparams.trace),		OPTS$K_OPT},
		{"seeder",	&runparams.seeder, sizeof(runparams.seeder),		OPTS$K_OPT},
		{"rescan",	&runparams.rescan, sizeof(runparams.rescan),		OPTS$K_INT},
};
const int optslen = sizeof(optstbl) / sizeof(optstbl[0]);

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
int	status, wd, iflag = 0, i;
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

		$TRACE("pfd.fd = %d, pfd.events = %0x, pfd.revents = %0x", pfd.fd, pfd.events, pfd.revents);

		if( !(pfd.revents & POLLIN) )
			continue;

		/*
		 * Read event's information into the bufer
		 */
		while ( 0 < (status = read(pfd.fd, buf, sizeof(buf))) )
			{
			event = (struct inotify_event *) &buf;

			$TRACE("read(pfd.fd) -> %d bytes, event.name[0:%u] = %.*s",
					status, event->len, event->len, event->name);

			if ( status != (event->len + sizeof(struct inotify_event)) )
				$TRACE("read(pfd.fd) -> %d bytes, event.len = %d", status, event->len);


			for ( i = 0, event = (struct inotify_event *) &buf;
				(char *) event < (buf + status);
				event = (struct inotify_event *) (((char *) event) + event->len + sizeof(struct inotify_event)), i++ )
				{
				$TRACE("[%u] event.name[0:%u] = '%.*s'", i, event->len, event->len, event->name);

				if ( !strstr(event->name, ".torrent") )
					continue;

				$TRACE("New/Updated file in '%s' is  '%.*s'", $ASCPTR(&runparams.spool), event->len, event->name);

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
				$TRACE("\tstat('%s') -> %d,\ntotal_upload = %u, all_time_upload = %u, num_connections = %u, num_seeds = %u,"\
						"num_peers = %u, num_uploads = %u, num_connections = %u",
						fspec, errno,
						st.total_upload, st.all_time_upload, st.num_connections, st.num_seeds,
						st.num_peers, st.num_uploads, st.num_connections);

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
 *
 *  Description: processing command line arguments to extract parameters according of options table;
 *		performs basic syntax checking, copy options values to local storage for using at run-time.
 *  Input:
 *	argc:	an argument count
 *	argv:	an array of command line options
 *
 *  Output:
 *	fills the 'runparams' vector by option
 *
 *  Return:
 *	SS$_NORMAL
 *
 */
int	getparams	(
		int	argc,
		char *	argv[]
			)
{
int	i, j, argslen, status;
char	*argp, *valp;

	/*
	* We expect to see opts in form: -<options_name>=<options_value>
	*/
	for ( i = 1; i < argc; i++ )
		{
		$TRACE("Processing argument #%u/%u = '%s'", i, argc, argv[i]);

		if ( *(argp = argv[i]) != '-')
			{
			$LOG(STS$K_ERROR, "Option must be started with a '-', skip : '%s'", argv[i]);
			continue;
			}

		if ( valp = strchr(++argp, '=') )
			{
			argslen = valp - argp;
			valp++;
			}
		else	{
			argslen = strlen(argp);
			valp = NULL;
			}

		/*
		*
		*/
		for (j = 0; j < optslen; j++)
			{
			//$TRACE("argp='%s' vs optstbl[%u].name='%s', argslen=%u",argp, j, optstbl[j].name, argslen );
			if ( !(status = strncasecmp (argp, optstbl[j].name, argslen)) )
				break;
			}

		if ( !(j < optslen) )
			{
			$LOG(STS$K_ERROR, "Skip unrecognized option: %s", argv[i]);
			continue;
			}

		switch ( optstbl[j].type )
			{
			case OPTS$K_OPT:
				* ((int *)optstbl[j].ptr) = 1;
				$TRACE("%s=%s", optstbl[j].name, "ON");
				break;

			case	OPTS$K_INT:
				* ((int *) optstbl[j].ptr) = atoi(valp);
				$TRACE("%s=%d", optstbl[j].name, * ((int *) optstbl[j].ptr));
				break;

			case	OPTS$K_STR:
				((ASC *)optstbl[j].ptr)->len  = (unsigned char) strlen(valp);
				strncpy( ((ASC *)optstbl[j].ptr)->sts, valp, ((ASC *)optstbl[j].ptr)->len);
				$TRACE("%s='%.*s'", optstbl[j].name, $ASC(optstbl[j].ptr));
				break;

			default:
				$LOG(STS$K_ERROR, "Skip unrecognized option's internal type : %x", optstbl[j].type);
			}
		}
	return	STS$K_SUCCESS;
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
	if ( ! (1 & (status = getparams(argc, argv))) )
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
