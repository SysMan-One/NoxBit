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
*	3 - on event - check and load-up a fresh torrents
*	4 - performs purging of old torrents
*
*
*  Author: Ruslan R. Laishev
*
*  Environment: M$ Windoze and other *ix-ish ...
*
*  Creation date: 15-SEP-2015
*
*  Usage:
*	$STM-Pusher <options list>
* 		-spool=./
		-pref=stm
		-trace
		-seeder
		-rescan=13
*
*
*  Modification history:
*
*	12-SEP-2015	RRL	Added processing of command line options;
*				added checking of torrent data file status and purging torrents with missing files.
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
	ASC		spool,			/* A directory root to keep accumulated files	*/
			pref;			/* A multimedia files preffix			*/

	unsigned	trace,			/* Produce extensible diagnostic output		*/
			seeder;			/* Start in seeder mode				*/
	time_t		rescan;			/* An interval to rescan .torrent files		*/
	} RUNPARAMS;

RUNPARAMS runparams = {
		{$ASCINI("./")},
		{$ASCINI("stm-")},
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
		{"pref",	&runparams.pref, sizeof(runparams.pref.sts),		OPTS$K_STR},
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
int	status, ifd, wd = IN_CLOSE_WRITE, iflag = 0;
DIR	*dir;
struct dirent *dent;
error_code ec;
char buf [1024 + sizeof(struct inotify_event) + NAME_MAX + 1 ];
struct inotify_event *event = (struct inotify_event *) &buf;
fd_set	infdset;
struct stat	sb;

	/*
	 * File monitoring initialization
	 */
	if ( 0 > (ifd = inotify_init()) )
		status = $LOG(STS$K_FATAL, "inotify_init() -> %d", errno);
	else  if ( 0 > (wd = inotify_add_watch(ifd, $ASCPTR(&runparams.spool), IN_CLOSE_WRITE)) )
		status = $LOG(STS$K_FATAL, "inotify_add_watch() -> %d", errno);
	else if ( 0 > fcntl(ifd, F_SETFL, O_NONBLOCK) )
		status = $LOG(STS$K_ERROR, "fcntl(O_NONBLOCK) -> %d", errno);
	else	status = STS$K_SUCCESS;


	/*
	 * Scan directory for torrent files and load-up it
	 */
	while ( (1 & status) && !exit_flag )
		{
		if ( iflag )
			{
			/*
			 * If it is not first loop, then we start monitoring for file events;
			 * at the time we catch a fact of event, and we ignoring a file name in the event
			 */
			FD_ZERO(&infdset);
			FD_SET(ifd, &infdset);

			struct timeval tmo = { .tv_sec = 13, .tv_usec = 0};

			if( 0 >  (status = select(ifd + 1, &infdset, NULL, NULL, &tmo)) )
				$LOG(STS$K_ERROR, "select() -> %d", errno);
			else if( (FD_ISSET(ifd, &infdset)) )
				{
				while (status >= 0)
					{
					if ( 0 > (status = read(ifd, buf, sizeof(buf))) )
						$LOG(STS$K_FATAL, "read() -> %d", errno);
					else	$TRACE("New file in '%s' : '%.*s'", $ASCPTR(&runparams.spool), event->len, event->name);
					}
				}
			}

		/*
		 * Try to open a spool's directory structure to reading
		 */
		if ( (dir = opendir ($ASCPTR(&runparams.spool))) )
			{
			iflag = 1;

			while ( dent = readdir (dir) )
				{
				if ( !strstr(dent->d_name, ".torrent") )
					continue;

				$TRACE("Processing file: '%s'", dent->d_name);

				/*
				 * Initalize a new torrent object
				 */
				add_torrent_params tp;
				//tp.save_path = $ASCPTR(&runparams.spool);
				tp.name = $ASCPTR(&runparams.spool);
				tp.flags |= add_torrent_params::flag_seed_mode;
				tp.flags |= add_torrent_params::flag_super_seeding;
				tp.flags |= add_torrent_params::flag_upload_mode;
				tp.flags |= add_torrent_params::flag_duplicate_is_error;
				tp.flags |= add_torrent_params::flag_super_seeding;

				/*
				* Load torrent's intormation from a given file
				*/
				tp.ti = new torrent_info(dent->d_name, ec);
				if (ec)
					$LOG(STS$K_FATAL, "%s", ec.message().c_str());

				/*
				* Load Up new torrent to session, to be served
				*/
				s.add_torrent(tp, ec);
				if ( ec && (errors::duplicate_torrent == ec.value ()) )
					{
					//delete	tp.ti;
					//delete	tp;
					}
				else if ( ec )
					$LOG(STS$K_FATAL, "%s", ec.message().c_str());
				else if ( !ec )
					$LOG(STS$K_SUCCESS, "Loaded '%s'", dent->d_name);
				}

			closedir(dir);
			}
		/*
		 * Dump to sys$output all has been loadded torrents
		 */
		{
		std::vector<torrent_handle> ths = s.get_torrents();

		for (std::vector<torrent_handle>::iterator i = ths.begin(); i != ths.end(); ++i)
			{
			struct stat sb;
			char fspec[NAME_MAX];
			torrent_handle& h = *i;
			torrent_status st = h.status(torrent_handle::query_save_path | torrent_handle::query_name);

			sprintf(fspec, "%s/%s", st.save_path.c_str (), st.name.c_str ());

			$TRACE("path = '%s, name = '%s', fspec = '%s' ", st.save_path.c_str (), st.name.c_str (), fspec);


			/*
			 * Query 'stat block' for the data file othe torrent
			 */
			if ( stat(fspec, &sb) )
				{
				$TRACE("stat('%s') -> %d", fspec, errno);

				/*
				 * In case of any error - remove this torrent, assume that it has been deleted,
				 * we request to delete torrent's files also
				 */
				s.remove_torrent(h, session::delete_files);
				if ( ec )
					$LOG(STS$K_FATAL, "s.remove_torrent(%s) -> %s", fspec, ec.message().c_str());
				else	$TRACE("Removed '%'", fspec);
				}
			}
		}

		status = STS$K_SUCCESS;
		}

	/*
	 * Something went wrong ... set global exit_flag !!!
	 */
	exit_flag = status;

	pthread_exit(&status);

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
				$TRACE("%s='%.*s'", optstbl[j].name, $ASCP(optstbl[j].ptr));
				break;

			default:
				$LOG(STS$K_ERROR, "Skip unrecognized option's internal type : %x", optstbl[j].type);
			}
		}
	return	STS$K_SUCCESS;
}

int main(int argc, char* argv[])
{
int	status;
pthread_t	stid;

//	if (argc != 2)
//		return	$LOG(STS$K_INFO, "Usage: %s <options-list>\n" \
//			"t\t\to stop the client, press return ...\n", argv[0]);

	/*
	 * Process command line arguments
	 */
	if ( ! (1 & (status = getparams(argc, argv))) )
		return	status;


	/*
	 * Initalize session
	 */
	error_code ec;

	s.listen_on(std::make_pair(STMS$K_PORTMIN, STMS$K_PORTMAX), ec);
	if (ec)
		return $LOG(STS$K_FATAL, "Failed to open listen socket (in %u-%u range): %s\n",
			STMS$K_PORTMIN, STMS$K_PORTMAX, ec.message().c_str());

	/*
	 * Start
	 */
	 if ( status = pthread_create(&stid, 0, scanner, 0 ))
		return	$LOG(STS$K_FATAL, "pthread_create() -> %d", status);

	/*
	 * Wait for the user to end
	 */
	char a;
	scanf("%c\n", &a);


	return 0;
}

