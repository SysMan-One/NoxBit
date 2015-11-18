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
 *	18-NOV-2015	ARL	Added DEBUG functions: show_peers, show_alerts and save_torrent
 *
 *
 *
 *--
 */
#include <stdio.h>
#include <stdlib.h>
#include <errno.h>
#include <fcntl.h>
#include <sys/wait.h>
#include <sys/stat.h>
#include <sys/prctl.h>
#include <unistd.h>
#include <arpa/inet.h>
#include <string.h>
#include <poll.h>
#include <pthread.h>
#include <list>

/*
 * libTorrent
 */
#include	"libtorrent/session.hpp"
#include	"libtorrent/error_code.hpp"
#include	"libtorrent/peer_info.hpp"


/*
 * Defines and icnludes for enable extend trace and logging
 */
#define		__TRACE__			/* Enable $TRACE facility macro				*/
#define		_DEBUG				/* Turn ON additional debuging output of the $LOG	*/
#define		__FAC__	"DWNLD"			/* Enable empty FAC prefix				*/
#define		__TFAC__ "DWNLD:"		/* Special prefix for $TRACE				*/
#include	"StarLet.h"			/* Trace and logging utils				*/
#include	"STM-RPC/STM_Reqs.h"		/* For using RPC					*/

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
		{$ASCINI("/tmp/torrent")},
		{$ASCINI("/tmp/dwnldr-pipe")},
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
session_settings settings;		/* Setting for libtorrent session		*/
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
	exit_flag = $LOG(STS$K_SUCCESS, "Recevied signal, set exit_flag!");
	pthread_cond_broadcast(&start_purge_sign);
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
		$TRACE(__TFAC__ "Created '%s'", filename);
		if ( bytes = fwrite(ans.ti.TI_val, 1, ans.ti.TI_len, file) )
			$TRACE(__TFAC__ "Written [0:%d] to '%s'", bytes, filename);
		else $TRACE(__TFAC__ "Writing to '%s' failure : %s", filename, strerror(errno));

		fclose(file);
		$TRACE(__TFAC__ "Closed '%s'", filename);
	}
	else $TRACE(__TFAC__ "Creation '%s' failure : %s", filename, strerror(errno));

#endif
	return STS$K_SUCCESS;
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
				return $LOG(STS$K_FATAL, "read ('%.*s') -> %d : %s", $ASC(&runparams.pipe_name), bytes, strerror(errno));

			*retlen = bytes;
			return STS$K_SUCCESS;
		}
		else if ( pfd.revents & POLLHUP )
			return $LOG(STS$K_FATAL, "Hypervisor was broken, aborting");
	}
	else if ( status == -1 )
		return $LOG(STS$K_FATAL, "poll ('%.*s') -> %d : %s", $ASC(&runparams.pipe_name), status, strerror(errno));

	return	STS$K_WARN;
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
char	buf[NAME_MAX];
int	status;
struct	timespec stime = {0, 0}, etime = {0, 0}, delta = {iotmo, 0};
pthread_mutex_t sleep_mutex = PTHREAD_MUTEX_INITIALIZER;

	$LOG(STS$K_SUCCESS, "Purger for '%.*s' was started", $ASC(&runparams.dir));

	while ( !exit_flag )
	{
		if ( (dir = opendir($ASCPTR(&runparams.dir))) )
		{
			time(&now);
			past = now - runparams.keep;

			while ( (dent = readdir(dir)) && !exit_flag )
			{
				if ( !strstr(dent->d_name, ".dat") && !strstr(dent->d_name, ".torrent") )
					continue;

				/*
				 * Construct a full file specification
				 */
				sprintf(buf, "%.*s/%s", $ASC(&runparams.dir), dent->d_name);

				if ( stat(buf, &sb) )
					$LOG (STS$K_ERROR, "stat('%s') ->%d", buf, strerror(errno));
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
		else $LOG(STS$K_ERROR, "opendir ('%.*s') : %s", $ASC(&runparams.dir), strerror(errno));

		/*
		 * Waiting timeout or signal for stopping
		 */
		if ( status = clock_gettime(CLOCK_MONOTONIC, &stime) )
			$LOG(STS$K_ERROR, "clock_gettime -> %d", status );

		__starlet$add_time (&stime, &delta, &etime);

		pthread_mutex_lock(&sleep_mutex);
		status = pthread_cond_timedwait(&start_purge_sign, &sleep_mutex, &etime);
		pthread_mutex_unlock(&sleep_mutex);

		if ( status && (status != ETIMEDOUT) )
			$LOG( STS$K_ERROR, "pthread_cond_timedwait() -> %d", status);
	}

	$LOG(STS$K_SUCCESS, "Purger for '%.*s' was stopped, status = %d, exit_flag = %d", $ASC(&runparams.dir), status, exit_flag);
	return	NULL;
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
void* tor_monitor(void *arg)
{
std::vector<torrent_handle> ths;
torrent_status st;
int	status, tot, rem;
struct	timespec stime = {0, 0}, etime = {0, 0}, delta;
pthread_mutex_t sleep_mutex = PTHREAD_MUTEX_INITIALIZER;
time_t	now, past;
struct tm *tor_add_ptr, *tor_compl_ptr;
char	lfmt [32] = {"%02u-%02u-%04u %02u:%02u:%02u"}, a_out[128], c_out[128];
unsigned a_olen, c_olen;

	$LOG(STS$K_SUCCESS, "Starting torrents statistic monitor...");

	/*
	 * Check for expired torrents/dat files
	 */
	for (ths = s.get_torrents(); !exit_flag; ths = s.get_torrents())
	{	
		show_alerts();

		if ( ths.empty() )
			continue;

$TRACE(__TFAC__ "Statistic for torrents -------------------------------------------------------------\n"
"No | Name | Size | Added time | Completed time | Status | Download speed | Downloaded | Upload speed | Uploaded | Seeds | Peers |");

		tot = rem  = 0;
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
			 * No | Name | Size | Added time | Completed time | Status | Download speed | Downloaded | Upload speed | Uploaded | Seeds | Peers |
			 */
			printf("%d | %s | %d bytes | %.*s | %.*s | %s | %d byte/s | %d bytes | %d byte/s | %d bytes | %d | %d |\n",
					tot + 1, st.name.c_str (), st.total_wanted, a_olen, a_out, c_olen, c_out, tor_states[st.state],
					st.download_rate, st.all_time_download, st.upload_rate, st.all_time_upload, st.num_seeds, st.num_peers);

			#ifdef __SHOW_PEERS
				show_peers(*it);
			#endif

			/*
			 * Remove old torrent
			 */
			time(&now);
			past = now - runparams.keep;

			if ( past > st.added_time ) // && st.is_finished && torrent does_not_seeding
			{
				s.remove_torrent(*it);
				rem++;
			}
		}

		/*
		 * Waiting timeout or signal for stopping
		 */
		if ( status = clock_gettime(CLOCK_MONOTONIC, &stime) )
		{
			status = $LOG(STS$K_ERROR, "clock_gettime -> %d", status );
			break;
		}

		delta = {iotmo, 0};

		__starlet$add_time (&stime, &delta, &etime);

		pthread_mutex_lock(&sleep_mutex);
		status = pthread_cond_timedwait(&start_purge_sign, &sleep_mutex, &etime);
		pthread_mutex_unlock(&sleep_mutex);

		if ( status && (status != ETIMEDOUT) )
			status = $LOG( STS$K_ERROR, "pthread_cond_timedwait() -> %d", status);

	}

	$LOG(STS$K_SUCCESS,  "Stop torrents statistic monitor.");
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

add_torrent_params tp;	/* add torrent to session	*/
torrent_handle th;
struct sockaddr_in remhost = {0};
int	netchan = RPC_ANYSOCK;

	inet_aton($ASCPTR(&runparams.host), &remhost.sin_addr);
	remhost.sin_family = AF_INET;
	remhost.sin_port = 0;

	$LOG(STS$K_SUCCESS, "Downloader was started");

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
					$LOG(STS$K_FATAL, "clnttcp_create() : %s", clnt_spcreateerror("TCP"));
					continue;
				}
			}
			$TRACE(__TFAC__ "RPC client context was reinitialized, clnt = %08x, %s", clnt, clnt_spcreateerror(""));
		}

		/*
		 * Check new content_id on pipe
		 */
		memset(cid, 0, STMS_K_MAXCIDLEN);
		if ( (status = read_from_pipe(cid, &retlen)) == STS$K_FATAL )
			break;
		else if ( status == STS$K_SUCCESS )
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

			/* Construct torrent params and add it to session */
			tp.save_path = $ASCPTR(&runparams.dir);
			tp.flags = add_torrent_params::flag_sequential_download;
			tp.flags |= add_torrent_params::flag_duplicate_is_error;
			tp.ti = new torrent_info(ans.ti.TI_val, ans.ti.TI_len, ec);

			/* Trying to add new torrent to libTorrent session */
			th = s.add_torrent(tp, ec);
			if ( (ec.value() != 0) && (ec.value() != 19) )
				$LOG(STS$K_ERROR, "Error while adding torrent to libTorrent session : %s", ec.message().c_str());

			save_torrent(th, ans);

		}

		/* Nothing to do - sleep ... */
		for ( status = runparams.time_update; status = ::sleep(status); );
	}

	clnt_destroy (clnt);	
	exit_flag = $LOG(status, "Downloader was stopped, exit_flag = %d, status = %d", exit_flag, status);
	pthread_cond_broadcast(&start_purge_sign);
	return NULL;
}


/*
 * Main function - parse command line arguments and start STM-Downloader
 */
int main(int argc, char* argv[])
{
struct sigaction act;		/* Struct for redefine signal handler   */
pthread_t	purge_tid,	/* Remove old *.dat files		*/
		dwnldr_tid,	/* Downloader thread			*/
		stats_tid;	/* Output statistic thread		*/
pthread_condattr_t condattr;	/* Attributes for purger condition	*/
int status;

	/*
	 * Process command line arguments
	 */
	__starlet$getparams(argc, argv, optstbl);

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
	 * Set condition attributes
	 */
	if ( status = pthread_condattr_init (&condattr) )
		return $LOG(STS$K_FATAL, "pthread_condattr_init() -> %d", status);

	if ( status = pthread_condattr_setclock(&condattr, CLOCK_MONOTONIC) )
		return $LOG(STS$K_FATAL, "pthread_condattr_setclock() -> %d", status);

	if ( status = pthread_cond_init(&start_purge_sign, &condattr) )
		return $LOG(STS$K_FATAL, "pthread_cond_init() -> %d", status);

	/*
	 * Create torrent folder
	 */
	status = mkdir($ASCPTR(&runparams.dir), 0777);
	if ( status && (errno != EEXIST) )
		return $LOG(STS$K_FATAL, "Cannot create directory '%s' : %s", $ASCPTR(&runparams.dir), strerror(errno));
	else	$LOG(STS$K_SUCCESS, "Directory '%.*s' was created", $ASC(&runparams.dir));

	/*
	 * Open named pipe for get new content_ids
	 */
	if ( (pipe_fd = open($ASCPTR(&runparams.pipe_name), O_RDONLY | O_NONBLOCK)) == -1 )
		return $LOG(STS$K_FATAL, "Cannot open Named pipe  '%.*s' : %s", $ASC(&runparams.pipe_name), strerror(errno));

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
	settings.user_agent = "STM-Client_Linux";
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
	 * Launch downloader main function thread
	 */
	if ( pthread_create(&dwnldr_tid, NULL, downloader, NULL) )
		return $LOG(STS$K_FATAL, "Starting downloader failure : %s", strerror(errno));

	/*
	 * Launch monitor for torrents (display statistic and remove old torrents)
	 */
	if ( pthread_create(&stats_tid, NULL, tor_monitor, NULL) )
		return $LOG(STS$K_FATAL, "Starting torrents monitor failure : %s", strerror(errno));

	/*
	 * Create thread which will remove dat files
	 */
	if ( pthread_create(&purge_tid, NULL, purger, NULL) )
		return $LOG(STS$K_FATAL, "Starting *.dat files purger failure : %s", strerror(errno));

	/*
	 *  Wait threads...
	 */
	pthread_join(dwnldr_tid, NULL);
	pthread_join(stats_tid, NULL);
	pthread_join(purge_tid, NULL);

	/*
	 * Clean all resources
	 */
	s.abort();
	close(pipe_fd);
	remove($ASCPTR(&runparams.pipe_name));
	rmdir($ASCPTR(&runparams.dir));
	return STS$K_SUCCESS;
}

