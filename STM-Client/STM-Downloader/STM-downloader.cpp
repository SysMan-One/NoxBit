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
 * AUTHOR: Ruslan R. Laishev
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
 *
 *
 *
 *--
 */
#include	<sys/types.h>
#include	<sys/stat.h>
#include	<unistd.h>
#include	<string.h>
#include	<poll.h>
#include	<pthread.h>
#include	<list>

/*
 * libTorrent
 */
#include "libtorrent/session.hpp"


/*
 * Defines and icnludes for enable extend trace and logging
 */
#define		__TRACE__			/* Enable $TRACE facility macro				*/
#define		_DEBUG				/* Turn ON additional debuging output of the $LOG	*/
#define		__FAC__	"STM-Downloader"	/* Enable empty FAC prefix				*/
#define		__TFAC__ "STM-Downloader-"	/* Special prefix for $TRACE				*/
#include	"StarLet.h"			/* Trace and logging utils				*/
#include	"STM-RPC/STM_Reqs.h"		/* For using RPC					*/

/*
 * Declarations for use command line arguments
 */
struct	_runparams			/* Configuration vector */
{
	ASC		host,		/* A host address for RPC communication			*/
			dir,		/* A directory root to keep accumulated files		*/
			pipe_name;	/* Name of Named Pipe					*/
	time_t		keep;		/* A time to keep torrent files in seconds		*/
	unsigned int	trace,		/* Produce extensible diagnostic output			*/
			port_min,	/* Bottom border of rang listen ports for libTorrent	*/
			port_max,	/* Top border of rang listen ports for libTorrent	*/
			time_update;	/* Interval for update torrent files on RPC		*/

}
runparams =
{
		{$ASCINI("185.74.220.78")},
		{$ASCINI("/tmp/torrent")},
		{$ASCINI("/tmp/stm-dwnldr-pipe")},
		60,
		1,
		7881,
		7889,
		10,
};

#define OPTS$K_INT	0		/* Integer parameter type		*/
#define OPTS$K_STR	1		/* Parameter is string			*/
#define OPTS$K_OPT	2		/* Presence - is ON, missing - OFF	*/

struct opts
{
		char	name[16];	/* Options name							*/
		void	*ptr;		/* A pointer to buffer which will accept an option's value	*/
		size_t	sz;		/* A size of target buffer					*/
		int	type;		/* Value type, see OPTS$K_* constants				*/
} optstbl [] =
{
		{"host",	&runparams.host,	sizeof(runparams.host.sts),	OPTS$K_STR},
		{"dir",		&runparams.dir,		sizeof(runparams.dir.sts),	OPTS$K_STR},
		{"pipe_name",	&runparams.pipe_name,	sizeof(runparams.pipe_name.sts),OPTS$K_STR},
		{"keep",	&runparams.keep,	sizeof(runparams.keep),		OPTS$K_INT},
		{"trace",	&runparams.trace,	sizeof(runparams.trace),	OPTS$K_INT},
		{"port_min",	&runparams.port_min,	sizeof(runparams.port_min),	OPTS$K_INT},
		{"port_max",	&runparams.port_max,	sizeof(runparams.port_max),	OPTS$K_INT},
		{"time_update",	&runparams.time_update,	sizeof(runparams.time_update),	OPTS$K_INT},
};

const int optslen = sizeof(optstbl) / sizeof(optstbl[0]);

const char _usage [] =
{
	"STM-Downloader	<options list>\n"
	"  options:	-host\n"
	"		-dir\n"
	"		-pipe_name\n"
	"		-keep\n"
	"		-trace\n"
	"		-port_min\n"
	"		-port_max\n"
	"		-time_update\n"
};

/*
 * Globals
 */
using namespace libtorrent;		/* For except libTorrent::<some_class/method>	*/
int pipe_fd;				/* descriptor of named pipe			*/
std::list<char*> ids;			/* List of content_ids				*/
session s;				/* libTorrent Engine				*/
error_code ec;				/* Store errors of working Engine		*/
int	exit_flag = 0;			/* Downloader working flag			*/

#define	IOTMO	5000			/* I/O Timeouts in miliseconds			*/


/*
 * Output usage syntaxis
 */
void usage ()
{
	puts(_usage);
}


/*
 * Signal handler for catching finish signal from STM-hypervisor
 */
void signal_handler(int sig, siginfo_t *siginfo, void *context)
{
	exit_flag = 1;
}


/*
 *
 *  DESCRIPTION:
 *	Processing command line arguments to extract parameters according of options table;
 *	performs basic syntax checking, copy options values to local storage for using at run-time.
 *
 *  INPUT:
 *	argc[in] - an argument count
 *	argv[in] - an array of command line options
 *
 *  OUTPUT:
 * 	Fills the 'runparams' vector by option
 *
 *  RETURN VALUE:
 *	Always STS$K_SUCCESS (see StarLet.h)
 *
 */
int getparams (int argc, char *argv[])
{
int	i, j, argslen, status;
char	*argp, *valp;

	/*
	 * We expect to see options in form: -<options_name>=<options_value>
	 */
	for (i = 1; i < argc; i++)
	{
		$TRACE(__TFAC__ "Processing argument #%u/%u = '%s'", i, argc, argv[i]);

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
		else
		{
			argslen = strlen(argp);
			valp = NULL;
		}

		/*
		 * Get value of option
		 */
		for (j = 0; j < optslen; j++)
		{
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
			case OPTS$K_INT:
				*((int *)optstbl[j].ptr) = atoi(valp);
				$TRACE(__TFAC__ "%s=%d", optstbl[j].name, * ((int *) optstbl[j].ptr));
				break;

			case OPTS$K_STR:
				((ASC *)optstbl[j].ptr)->len  = (unsigned char) strlen(valp);
				strncpy( ((ASC *)optstbl[j].ptr)->sts, valp, ((ASC *)optstbl[j].ptr)->len);
				$TRACE(__TFAC__ "%s='%s'", optstbl[j].name, $ASCPTR(optstbl[j].ptr));
				break;

			case OPTS$K_OPT:
				* ((int *)optstbl[j].ptr) = 1;
				$TRACE(__TFAC__ "%s=%s", optstbl[j].name, "ON");
				break;

			default:
				$LOG(STS$K_ERROR, "Skip unrecognized option's internal type : %x", optstbl[j].type);
		}
	}
	return	STS$K_SUCCESS;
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

	*retlen = 0;

	/*
	** Check if new content_id exist in pipe
	*/
	if ( (status = poll(&pfd, 1, IOTMO)) > 0 )
	{
		/*
		** Read it
		*/
		if ( (bytes = read(pipe_fd, content_id, STMS_K_MAXCIDLEN)) == -1 )
		{
			/*
			** Close named pipe and remove it
			*/
			close(pipe_fd);
			remove($ASCPTR(&runparams.pipe_name));
			return $LOG(STS$K_FATAL, "read ('%s') : %s", $ASCPTR(&runparams.pipe_name), strerror(errno));
		}
		else if ( bytes )
		{
			/*
			 * Got content id, store a length of the string, and add a NUL byte
			 */
			$TRACE(__TFAC__ "Received new content_id[0:%u] = '%.*s'", bytes, bytes, content_id);
			content_id[*retlen = bytes] = '\0';
			return STS$K_SUCCESS;
		}
	}
	else if ( status == -1 )
	{
		close(pipe_fd);
		remove($ASCPTR(&runparams.pipe_name));
		return $LOG(STS$K_FATAL, "poll ('%s') : %s", $ASCPTR(&runparams.pipe_name), strerror(errno));
	}

	/*
	** No data available but all good, return status - Warning
	*/
	return STS$K_WARN;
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
void*	purger (void *arg)
{
DIR	*dir;
struct dirent *dent;
struct stat	sb;
time_t	now, past;
char	buf[NAME_MAX], *dir_name = (char*)arg;

	$TRACE(__TFAC__ "Purge thread for \"%s\" was started", dir_name);

	while ( !exit_flag )
	{
		/*
		 * Try to open a spool's directory structure to reading
		 */
		dir = opendir(dir_name);
		if ( dir )
		{
			time(&now);
			past = now - runparams.keep;

			while ( (dent = readdir(dir)) && !exit_flag )
			{
				if ( !strstr(dent->d_name, ".dat") )
					continue;

				/*
				 * Construct a full file specification
				 */
				sprintf(buf, "%s/%s", dir_name, dent->d_name);

				if ( stat(buf, &sb) )
					$LOG (STS$K_ERROR, "stat('%s') ->%d", buf, errno);
				else
				{
					if ( (sb.st_mtime < past) )
					{
						if ( unlink(buf) )
							$LOG (STS$K_ERROR, "unlink('%s') : %s", buf, strerror(errno));
						else	$TRACE(__TFAC__ "Deleted : '%s'", buf);
					}
				}
			}

			closedir (dir);
		}
		else
		{
			$LOG(STS$K_WARN, "opendir (\"%s\") : %s", dir_name, strerror(errno));
			break;
		}

		/*
		 * Sleep for chunk delta time
		 */
		sleep(5);
	}

	$TRACE(__TFAC__ "Purge thread for \"%s\" was stopped", dir_name);

	return	NULL;
}


/*
 *
 *  DESCRIPTION:
 *      Removes old torrents from libTorrent session
 *	(old torrent means that *.dat file, corresponding this torrent does not exist)
 *	Processed in separate thread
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
void* rem_old_torrents (void *arg)
{
std::vector<torrent_handle> ths;
torrent_status st;
time_t	now, past;

	$LOG(STS$K_SUCCESS, "%s", "Purger was started");

	/*
	 * Check for expired and non-existent torrents
	 */
	for (ths = s.get_torrents(); !exit_flag; ths = s.get_torrents())
	{
		for (std::vector<torrent_handle>::iterator it = ths.begin(); (it != ths.end()) && !exit_flag; ++it)
		{
			st = it->status();
			time(&now);
			past = now - runparams.keep;

			if ( (past >= st.completed_time) && st.is_finished /* && torrent does_not_seeding */)
			{

				$TRACE(__TFAC__ "Stats for %s:\n"
					"total_download = %u, all_time_download = %u\n"
					"total_upload = %u, all_time_upload = %u, num_connections = %u\n"
					"num_seeds = %u, num_peers = %u, num_uploads = %u",
					st.name.c_str (),
					st.total_download, st.all_time_download,
					st.total_upload, st.all_time_upload, st.num_connections,
					st.num_seeds, st.num_peers, st.num_uploads);

				s.remove_torrent(*it);

				$TRACE(__TFAC__ "Torrent '%s' removed", st.name.c_str());
			}
		}

		/*
		 * Sleep for save CPU ticks
		 */
		::sleep(1);
	}

	$LOG(STS$K_SUCCESS, "%s", "Purger was stopped");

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
 *	NONE
 *
 *  RETURN VALUE:
 *	Status code (See StarLet.h -> Logging facility (STS$K codes)
 *
 */
void* start_downloader(void *arg)
{
int status = 0, retlen = 0;
char *tmp, path[PATH_MAX];

/*
** Declarations for use ONC RPC
*/
CLIENT *clnt;
char cid [STMS_K_MAXCIDLEN], ti [STMS_K_MAXTILEN];
req_get_ti  req = { {STMS_K_MAXCIDLEN, cid} , 0};
ans_get_ti  ans = { 0, {STMS_K_MAXTILEN, ti}};

add_torrent_params tp;		/* add torrent to session	*/
session_status s_status;	/* statisctic of session	*/

	$LOG(STS$K_SUCCESS, "%s", "Downloader was started");

	/*
	 * Open named pipe for get new content_ids
	 */
	if ( (pipe_fd = open($ASCPTR(&runparams.pipe_name), O_RDONLY | O_NONBLOCK)) == -1 )
	{
		$LOG(STS$K_FATAL, "Cannot open Named pipe  '%s' : %s", $ASCPTR(&runparams.pipe_name), strerror(errno));
		return NULL;
	}

	$TRACE(__TFAC__ "Named pipe '%s' is opened", $ASCPTR(&runparams.pipe_name));

	/*
	 * Create ONC RPC context
	 */
	if ( (clnt = clnt_create($ASCPTR(&runparams.host), STMREG_PROG, STMREG_VERS_1, "udp")) == NULL )
	{
		$LOG(STS$K_ERROR, "%s. Trying to use TCP", clnt_spcreateerror("UDP"));

		if ( (clnt = clnt_create($ASCPTR(&runparams.host), STMREG_PROG, STMREG_VERS_1, "tcp")) == NULL )
		{
			close(pipe_fd);
			$LOG(STS$K_FATAL, "%s", clnt_spcreateerror("TCP"));
			return NULL;
		}
	}

	$TRACE(__TFAC__ "RPC client context was created");

	/*
	 * Create libTorent session and start listen
	 */
	s.listen_on(std::make_pair(runparams.port_min, runparams.port_max), ec);
	if ( ec.value() != 0 )
	{
		close(pipe_fd);
		clnt_destroy (clnt);
		$LOG(STS$K_FATAL, "Error while create libTorrent session : %s", ec.message().c_str());
		return NULL;
	}

	$TRACE(__TFAC__ "libTorrent session start listen on port range %d-%d", runparams.port_min, runparams.port_max);

	/*
	 * Main cycle of waiting new content_ids and requesting new/updating exist torrents
	 */
	while ( !exit_flag )
	{
		/*
		 * Check new content_id on pipe
		 */
		memset(cid, 0, STMS_K_MAXCIDLEN);
		if ( (status = read_from_pipe(cid, &retlen)) == STS$K_FATAL )
			break;
		else if ( status == STS$K_SUCCESS )
		{
			/*
			 * If recieved content_id already exist - remove it or add to list
			 */
			status = 0;
			for (std::list<char*>::iterator itf = ids.begin(); (itf != ids.end()) && !exit_flag; ++itf)
			{
				if ( !strcmp((*itf), cid) )
				{
					status = 1;
					free(*itf);
					ids.remove(*itf);
					$TRACE(__TFAC__ "Content_id '%s' removed", cid);
					break;
				}
			}

			/*
			 * Add new content_id
			 */
			if ( !status )
			{
				//TODO check malloc
				tmp = (char*)malloc(retlen + 1);
				strncpy(tmp, cid, retlen);
				ids.push_back(tmp);
				$TRACE(__TFAC__ "Content_id '%s' added", cid);
			}
		}

		if ( ids.empty() )
		{
			$TRACE(__TFAC__ "Waiting content_id...");
			continue;
		}

		/*
		 * Updating torrent files
		 */
		for (std::list<char*>::iterator it = ids.begin(); (it != ids.end()) && !exit_flag; ++it )
		{
			/*
			 * Request torrent info, corresponding 'content_id'
			 */
			memset(&req, 0, sizeof(req));
			req.cid.CID_len = strlen(*it);
			req.cid.CID_val = *it;
			memset(&ans, 0, sizeof(ans));

			/*
			 * Trying to get update torrent
			 */
			for (int i = 0; (i < 13) && !exit_flag; i++)
			{
				/*
				 * Torrent received SUCCESS
				 */
				if ( (status = stms_get_ti_1(&req, &ans, clnt)) == RPC_SUCCESS )
				{
					status = STS$K_SUCCESS;
					break;
				}

				$LOG(STS$K_ERROR, "%s", clnt_sperror(clnt, ""));

				/*
				 * Retry on timeout
				 */
				if ( status == RPC_TIMEDOUT )
					continue;

				/*
				 * Something wrong with connection, recreate context
				 */
				if ( (clnt = clnt_create($ASCPTR(&runparams.host), STMREG_PROG, STMREG_VERS_1, "udp")) == NULL )
				{
					$LOG(STS$K_ERROR, "%s. Trying to use TCP", clnt_spcreateerror("UDP"));

					if ( (clnt = clnt_create($ASCPTR(&runparams.host), STMREG_PROG, STMREG_VERS_1, "tcp")) == NULL )
					{
						close(pipe_fd);
						status = $LOG(STS$K_FATAL, "%s", clnt_spcreateerror("TCP"));
						break;
					}
				}
				$TRACE(__TFAC__ "RPC client context was recreated");
			}

			/*
			 * If creation context failed
			 */
			if ( status == STS$K_FATAL )
				break;

			/*
			 * If no torrent/updated torrent on server side
			 */
			if ( ans.status == STS$K_WARN )
			{
				$TRACE(__TFAC__ "RPC : No torrent/updated torrent '%s'  on server", *it);
				continue;
			}

			$TRACE(__TFAC__ "Torrent '%s' updated, received %d bytes...", *it, ans.ti.TI_len);

			/*
			 * Construct torrent params and add it to session
			 */
			sprintf(path, "%s", $ASCPTR(&runparams.dir));

			$TRACE(__TFAC__ "Path '%s'", path);


			tp.save_path = path;

//			tp.flags |= add_torrent_params::flag_duplicate_is_error;
			tp.flags |= add_torrent_params::flag_sequential_download;
			tp.ti = new torrent_info(ans.ti.TI_val, ans.ti.TI_len, ec);

			/*
			 * Trying to add new torrent to libTorrent session
			 */
			s.add_torrent(tp, ec);
			if ( (ec.value() != 0) /*&& (ec.value() != 19 duplicate_torrent)*/ )
				$LOG(STS$K_ERROR, "Error while adding torrent to libTorrent session : %s", ec.message().c_str());
		}

		/*
		 * Update statistic about libTorrent session
		 */
		if ( !s.wait_for_alert(time_duration(1000)) )
			continue;

		s_status = s.status();

		$TRACE(__TFAC__ "Session status:\n"
			"Download rate: %d byte/s,   Upload rate: %d byte/s\n"
			"Total download: %d bytes,   Total upload: %d bytes\n"
			"Peers: %d\n",
				s_status.download_rate,
				s_status.upload_rate,
				s_status.total_download,
				s_status.total_upload,
				s_status.num_peers);
	}

	close(pipe_fd);
	clnt_destroy (clnt);
	s.abort();

	$LOG(status, "Downloader  was stopped");
	return NULL;
}


/*
 * Main function - parse command line arguments and start STM-Downloader
 */
int main(int argc, char* argv[])
{
struct sigaction act;		/* struct for redefine signal handler   */
pthread_t	purger_tid,	/* thread, which will delete old torrents
				from libTorrnet Engine			*/
		dwnldr_tid;	/* downloader thread			*/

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

	/*
	 * Is there a minimum arguments?
	 */
	if ( argc < 2 )
	{
		usage();
		printf("Used default parameters\n\n");
	}
	else
	{
		/*
		 * Process command line arguments
		 */
		memset(&runparams, '\0', sizeof(runparams));
		getparams(argc, argv);
	}

	/*
	 * Create thread which will remove old torrent files
	 * from libTorrent Engine
	 */
	if ( pthread_create(&purger_tid, NULL, rem_old_torrents, NULL) )
		$LOG(STS$K_FATAL, "Starting purger failure : %s", strerror(errno));

	/*
	 * Launch downloader main function
	 */
	if ( pthread_create(&dwnldr_tid, NULL, start_downloader, NULL) )
		return $LOG(STS$K_FATAL, "Starting downloader failure : %s", strerror(errno));

	/*
	 *  Wait threads...
	 */	
	pthread_join(dwnldr_tid, NULL);
	pthread_join(purger_tid, NULL);

	return STS$K_SUCCESS;
}




