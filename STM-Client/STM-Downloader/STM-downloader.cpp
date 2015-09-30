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
 *			-spool
 *			-keep
 *			-trace
 *			-port_min
 *			-port_max
 *			-time_update
 *
 *	-host=192.168.2.166  -spool=torrent/ -keep=59 -trace=1 -port_min=7881 -port_max=7889 -time_update=5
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
 * libTorrent stuff
 */
#include "libtorrent/entry.hpp"
#include "libtorrent/bencode.hpp"
#include "libtorrent/session.hpp"
#include "libtorrent/alert_types.hpp"

/*
 * Defines and icnludes for enable extend trace and logging
 */
#define		__TRACE__						/* Enable $TRACE facility macro				*/
#define		_DEBUG							/* Turn ON additional debuging output of the $LOG	*/
#define		__FAC__	"STM-Downloader"				/* Enable empty FAC prefix				*/
#include	"/media/sf_Works/Demos/Streaming-System/StarLet.h"	/* Trace and logging utils				*/
#include	"/media/sf_Works/Demos/Streaming-System/STM-defines.h"

/*
 * Declarations for use command line arguments
 */
struct	_runparams			/* Configuration vector */
{
	ASC		host,		/* An host address for RPC communication		*/
			spool;		/* A directory root to keep accumulated files		*/
	time_t		keep;		/* A time to keep torrent files in seconds		*/
	unsigned int	trace,		/* Produce extensible diagnostic output			*/
			port_min,	/* Bottom border of rang listen ports for libTorrent	*/
			port_max,	/* Top border of rang listen ports for libTorrent	*/
			time_update;	/* Interval for update torrent files			*/

}
runparams =
{
		{$ASCINI("192.168.2.166")},
		{$ASCINI("../torrent/")},
		59,
		1,
		7881,
		7889,
		5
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
		{"spool",	&runparams.spool,	sizeof(runparams.spool.sts),	OPTS$K_STR},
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
	"		-spool\n"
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
PROC_INFO downloader;			/* Information about Downloader process		*/
std::list<char*> ids;			/* List of content_ids				*/
session s;				/* libTorrent Engine				*/
error_code ec;				/* Store errors of working Engine		*/
int exit_flag;				/* Downloader working flag			*/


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
	FD_SET(downloader.fd, &read_s);
	time_out.tv_sec = runparams.time_update; // one second for select
	time_out.tv_usec = 0;			 //

	/*
	** Check if new content_id exist in pipe
	*/
	if ( (status = select(downloader.fd + 1, &read_s, NULL, NULL, &time_out)) > 0 )
	{
		/*
		** Read it
		*/
		if ( (bytes = read(downloader.fd, content_id, STMS_K_MAXCIDLEN)) == -1 )
		{
			/*
			** Close named pipe and remove it
			*/
			close(downloader.fd);
			remove(DWN_NP_NAME);
			return $LOG(STS$K_FATAL, "Error while reading from Named pipe  \"%s\" : %s",	DWN_NP_NAME,
													strerror(errno));
		}
		else if ( bytes )		
			return $LOG(STS$K_SUCCESS, "Received new content_id : \"%s\"", content_id);
	}
	else if ( status == -1 )
	{
		close(downloader.fd);
		remove(DWN_NP_NAME);
		return $LOG(STS$K_FATAL, "Error while using 'select()' to Named pipe : %s",	DWN_NP_NAME,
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
DIR	*dir;
struct dirent *dent;
struct ::stat	sb;
time_t	now, past;
char	buf[256];


	// NOT REALIZED YET

	while( !exit_flag )
	{
		sleep(5);
	}

	return NULL;

	/*
	 * Try to open a spool's directory structure to reading
	 */
	if ( (dir = opendir ($ASCPTR(&runparams.spool))) )
	{
		time(&now);
		past	= now - runparams.keep;
		while ( dent = readdir (dir) )
		{
			//if ( strncasecmp (dent->d_name, $ASCPTR(&runparams.cid), $ASCLEN(&runparams.cid)) )
			//	continue;

			/*
			 * Construct a full file specification
			 */
			sprintf(buf, "%.*s%s", $ASC(&runparams.spool), dent->d_name);

			if ( ::stat(buf, &sb) )
				$LOG (STS$K_ERROR, "stat('%s') ->%d", buf, errno);
			else
			{
				if ( (sb.st_mtime < past) )
				{
					if ( unlink(buf) )
						$LOG (STS$K_ERROR, "unlink('%s') ->%d", buf, errno);
					else	$TRACE ("Deleted : '%s'", buf);
				}
			}
		}

		closedir (dir);
	}
	else	$LOG(STS$K_WARN, "opendir ('%.*s') -> %d", $ASC(&runparams.spool), errno);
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
int start_downloader()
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

	$LOG(STS$K_SUCCESS, "%s", "was started");

	/*
	 * Save process information
	 */
	downloader.pid = getpid();
	downloader.ppid = getppid();	

	/*
	 * Open named pipe for get new content_ids
	 */
	if ( (downloader.fd = open(DWN_NP_NAME, O_RDONLY | O_NONBLOCK)) == -1 )
		return $LOG(STS$K_FATAL, "Cannot open Named pipe  \"%s\" : %s", DWN_NP_NAME, strerror(errno));

	$TRACE("STM-Downloader-Named pipe \"%s\" is opened", DWN_NP_NAME);

	/*
	 * Create ONC RPC context
	 */
	if ( (clnt = clnt_create($ASCPTR(&runparams.host), STMREG_PROG, STMREG_VERS_1, "udp")) == NULL )
	{
		$LOG(STS$K_ERROR, "%s. Trying to use TCP", clnt_spcreateerror("UDP"));

		if ( (clnt = clnt_create($ASCPTR(&runparams.host), STMREG_PROG, STMREG_VERS_1, "tcp")) == NULL )
		{
			close(downloader.fd);
			return $LOG(STS$K_FATAL, "%s", clnt_spcreateerror("TCP"));
		}
	}

	$TRACE("STM-Downloader-%s", "RPC client context was created");

	/*
	 * Create libTorent session and start listen
	 */
	s.listen_on(std::make_pair(runparams.port_min, runparams.port_max), ec);
	if ( ec.value() != 0 )
	{
		close(downloader.fd);
		clnt_destroy (clnt);
		return $LOG(STS$K_FATAL, "Error while create libTorrent session : %s", ec.message().c_str());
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
						close(downloader.fd);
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

			$TRACE("STM-Downloader-RPC : torrent updated, received %d bytes\n%.255s...", ans.ti.TI_len, ans.ti.TI_val);

			/*
			 * Construct torrent params and add it to session
			 */
			sprintf(&path[0], "%s%s", $ASCPTR(&runparams.spool), &CID[0]);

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

	close(downloader.fd);
	clnt_destroy (clnt);
	s.abort();

	return $LOG(status, "%s", "was stopped");
}


/*
 * Main function - parse command line arguments and start STM-Downloader
 */
int main(int argc, char* argv[])
{
struct sigaction act;		/* struct for redefine signal handler   */
int status = 0;
pthread_t	purge_thd;	/* thread, which will delete old torrents
				from libTorrnet Engine			*/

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

/* ONLY FOR DEBUG
 *-----------------------------------------------------------------------------------------------------
 *
 * Create named pipe for sending content_id`s to STM-Downloader
 *
	remove("/tmp/stm-dwnldr-pipe");
	if ( mkfifo("/tmp/stm-dwnldr-pipe", 0777) )
		return $LOG(STS$K_ERROR, "Named pipe \"%s\" creation failed : %s",	DWN_NP_NAME,
											strerror(errno));
 *
 *-----------------------------------------------------------------------------------------------------
 * END OF DEBUG
 */

	/*
	 * Is there a minimum arguments?
	 */
/*	if ( argc < 2 )
	{
		usage();
		exit(EXIT_FAILURE);
	}
*/

	/*
	 * Process command line arguments
	 */
	getparams(argc, argv);
	exit_flag = 0;

	/*
	 * Create thread which will remove old torrent files
	 * from libTorrent Engine
	 */
	if ( pthread_create(&purge_thd, NULL, rem_old_torrents, NULL) )
	{
		$LOG(STS$K_FATAL, "Starting purge thread failure : %s", strerror(errno));
		$LOG(STS$K_FATAL, "%s", "was not started");
		exit(EXIT_FAILURE);
	}

	/*
	 * Launch downloader main function
	 */
	status = start_downloader();
	pthread_join(purge_thd, NULL);

	exit((status == STS$K_SUCCESS) ? EXIT_SUCCESS : EXIT_FAILURE);
}




