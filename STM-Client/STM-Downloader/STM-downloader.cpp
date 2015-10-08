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
 *
 *
 *
 *--
 */
#include <sys/types.h>
#include <sys/stat.h>
#include <unistd.h>
#include <string.h>
#include <pthread.h>
#include <list>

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
		40,
		1,
		7881,
		7889,
		5,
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
int	exit_flag;			/* Downloader working flag			*/

/*
 * Output usage sintaxis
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
		$TRACE("STM-Downloader-Processing argument #%u/%u = '%s'", i, argc, argv[i]);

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
				$TRACE("STM-Downloader-%s=%d", optstbl[j].name, * ((int *) optstbl[j].ptr));
				break;

			case OPTS$K_STR:
				((ASC *)optstbl[j].ptr)->len  = (unsigned char) strlen(valp);
				strncpy( ((ASC *)optstbl[j].ptr)->sts, valp, ((ASC *)optstbl[j].ptr)->len);
				$TRACE("STM-Downloader-%s='%.*s'", optstbl[j].name, $ASCP(optstbl[j].ptr));
				break;

			case OPTS$K_OPT:
				* ((int *)optstbl[j].ptr) = 1;
				$TRACE("STM-Downloader-%s=%s", optstbl[j].name, "ON");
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
int read_from_pipe(char *content_id)
{
fd_set read_s;
struct timeval time_out;
int bytes, status;

	FD_ZERO(&read_s);
	FD_SET(pipe_fd, &read_s);
	time_out.tv_sec = runparams.time_update;
	time_out.tv_usec = 0;

	/*
	** Check if new content_id exist in pipe
	*/
	if ( (status = select(pipe_fd + 1, &read_s, NULL, NULL, &time_out)) > 0 )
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
			return $LOG(STS$K_FATAL, "Error while reading from Named pipe  \"%s\" : %s",	$ASCPTR(&runparams.pipe_name),
													strerror(errno));
		}
		else if ( bytes )		
			return $LOG(STS$K_SUCCESS, "Received new content_id : \"%s\"", content_id);
	}
	else if ( status == -1 )
	{
		close(pipe_fd);
		remove($ASCPTR(&runparams.pipe_name));
		return $LOG(STS$K_FATAL, "Error while using 'select()' to Named pipe : %s",	$ASCPTR(&runparams.pipe_name),
												strerror(errno));
	}

	/*
	** No data available but all good, return status - Warning
	*/
	return STS$K_WARN; //$LOG(STS$K_WARN, "%s", "No new data available from Named pipe");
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

	$TRACE("STM-Downloader-%s", "Purger thread was started");

	/*
	 * Check for expired and non-existent torrents
	 */
	for (ths = s.get_torrents(); !exit_flag; ths = s.get_torrents())
	{
		for (std::vector<torrent_handle>::iterator it = ths.begin(); it != ths.end(); ++it)
		{
			st = it->status();
			time(&now);
			past = now - runparams.keep;

			if ( (st.completed_time - past >= 0) && st.is_finished /*&& torrent does_not_seeding */)
			{

				$TRACE("STM-Downloader-Stats for %s:\n"
					"total_download = %u, all_time_download = %u\n"
					"total_upload = %u, all_time_upload = %u, num_connections = %u\n"
					"num_seeds = %u, num_peers = %u, num_uploads = %u",
					st.name.c_str (),
					st.total_download, st.all_time_download,
					st.total_upload, st.all_time_upload, st.num_connections,
					st.num_seeds, st.num_peers, st.num_uploads);

				s.remove_torrent(*it);

				$TRACE("STM-Downloader-Torrent \"%s\" was removed", st.name.c_str());
			}
		}

		/*
		 * Sleep for save CPU ticks
		 */
		::sleep(runparams.keep);
	}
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
int status = 0;
char *tmp, path[PATH_MAX];

/*
** Declarations for use ONC RPC
*/
CLIENT *clnt;
char CID [STMS_K_MAXCIDLEN], ti [STMS_K_MAXTILEN];
req_get_ti  req = { {STMS_K_MAXCIDLEN, CID} , 0};
ans_get_ti  ans = { 0, {STMS_K_MAXTILEN, ti}};

add_torrent_params tp;		/* add torrent to session	*/
session_status s_status;	/* statisctic of session	*/

	$LOG(STS$K_SUCCESS, "%s", "Downloader was started");

	/*
	 * Open named pipe for get new content_ids
	 */
	if ( (pipe_fd = open($ASCPTR(&runparams.pipe_name), O_RDONLY | O_NONBLOCK)) == -1 )
	{
		$LOG(STS$K_FATAL, "Cannot open Named pipe  \"%s\" : %s", $ASCPTR(&runparams.pipe_name), strerror(errno));
		return NULL;
	}

	$TRACE("STM-Downloader-Named pipe \"%s\" is opened", $ASCPTR(&runparams.pipe_name));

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

	$TRACE("STM-Downloader-%s", "RPC client context was created");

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

	$TRACE("STM-Downloader-libTorrent session start listen on port range %d-%d", runparams.port_min, runparams.port_max);

	/*
	 * Main cycle of waiting new contnet_ids and requesting new/updating exist torrents
	 */
	while ( !exit_flag )
	{
		/*
		 * Check new content_id on pipe
		 */
		if ( (status = read_from_pipe(&CID[0])) == STS$K_FATAL )
			break;
		else if ( status == STS$K_SUCCESS )
		{
			/*
			 * If recieved content_id already exist - remove it or add to list
			 */
			status = 0;
			for (std::list<char*>::iterator it = ids.begin(); (it != ids.end()) && !exit_flag; ++it)
			{
				if ( !strcmp((*it), &CID[0]) )
				{
					status = 1;
					free(*it);
					ids.remove(*it);
					$TRACE("STM-Downloader-Content_id \"%s\" was removed from list", &CID[0]);
					break;
				}
			}

			/*
			 * Add new content_id
			 */
			if ( !status )
			{
				tmp = (char*)malloc(sizeof(strlen(&CID[0])));
				strcpy(tmp, &CID[0]);
				ids.push_back(tmp);
				$TRACE("STM-Downloader-Content_id \"%s\" was added to list", &CID[0]);
			}
		}

		if ( ids.empty() )
		{
			$TRACE("STM-Downloader-%s", "Waiting first content_id...");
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
				$TRACE("STM-Downloader-%s", "RPC client context was re created");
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
				$TRACE("STM-Downloader-%s", "RPC : No torrent/updated torrent of server");
				continue;
			}

			$TRACE("STM-Downloader-RPC : torrent updated, received %d bytes...", ans.ti.TI_len);

			/*
			 * Construct torrent params and add it to session
			 */
			sprintf(&path[0], "%s/%s", $ASCPTR(&runparams.dir), &CID[0]);

			tp.save_path = &path[0];
			tp.flags |= add_torrent_params::flag_duplicate_is_error;
			tp.flags |= add_torrent_params::flag_sequential_download;
			tp.ti = new torrent_info(ans.ti.TI_val, ans.ti.TI_len, ec);

			/*
			 * Trying to add new torrent to libTorrent session
			 */
			s.add_torrent(tp, ec);
			if ( (ec.value() != 0) && (ec.value() != 19 /*duplicate_torrent*/) )
				$LOG(STS$K_ERROR, "Error while adding torrent to libTorrent session : %s", ec.message().c_str());
		}

		/*
		 * Update statistic about libTorrent session
		 */
		if ( !s.wait_for_alert(time_duration(1000)) )
			continue;

		s_status = s.status();

		$TRACE("STM-Downloader-Session status:\n"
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

	$LOG(status, "%s", "Downloader  was stopped");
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
	{
		$LOG(STS$K_FATAL, "Registering signal handler failure : %s", strerror(errno));		
		$LOG(STS$K_FATAL, "%s", "was not started");
		exit(EXIT_FAILURE);
	}

	/*
	 * Is there a minimum arguments?
	 */
	if ( argc < 2 )
	{
		usage();
		printf("Used default parameters");
	}
	else
	{
		/*
		 * Process command line arguments
		 */
		memset(&runparams, '\0', sizeof(runparams));
		getparams(argc, argv);
	}
	exit_flag = 0;

	/*
	 * Create thread which will remove old torrent files
	 * from libTorrent Engine
	 */
	if ( pthread_create(&purger_tid, NULL, rem_old_torrents, NULL) )
	{
		$LOG(STS$K_FATAL, "Starting purge thread failure : %s", strerror(errno));
		$LOG(STS$K_FATAL, "%s", "was not started");
		exit(EXIT_FAILURE);
	}

	/*
	 * Launch downloader main function
	 */
	if ( pthread_create(&dwnldr_tid, NULL, start_downloader, NULL) )
	{
		$LOG(STS$K_FATAL, "Starting downloader thread failure : %s", strerror(errno));
		$LOG(STS$K_FATAL, "%s", "was not started");
		exit(EXIT_FAILURE);
	}

	/*
	 *  Wait threads...
	 */
	pthread_join(purger_tid, NULL);
	pthread_join(dwnldr_tid, NULL);

	exit(EXIT_SUCCESS);
}




