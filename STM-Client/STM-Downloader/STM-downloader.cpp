#define	__MODULE__	"STM-DWNLD"
#define	__REVISION__	"X.54-04"


/*
 *++
 *
 * ENVIRONMENT: Unix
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
 *      05-OCT-2016	ARL	Back port from Win32
 *	12-OCT-2016	ARL	Named pipe changed to Unix Domain Sockets.
 *	14-FEB-2017	RRL	Fixed trouble has been introduced by usage SCM_RIGHTS;
 *				removed some unused stuff, improved of comments formats;
 *				using poll-ing in the read_cid() to prevent blocking whole process by I/O
 *				during shutdown.
 *
 *	17-FEB-2017	RRL	Fixed a connection bug has been introduced uninitialized addr/sport variables in the qi_auth();
 *
 *	22-FEB-2017	RRL	Added handling of the EACCES/sem_open in the purge_torrents () to prevent errnously stoping
 *				downloading of the CID.
 *
 *	31-MAR-2017	RRL	Added __REVISION__ module's attribute;
 *				increment revision level to X.54;
 *				added functionality to support options: /LOGFILE, /LOGSIZE, /UPRATE, /DOWNRATE,
 *				/MAXPEERS;
 *				added peerid code to designate MIPS32 platform;
 *
 *	12-APR-2017	RRL	Added special error handling in the _stmqr$connect ().
 *
 *	27-MAY-2017	RRL	Disabled of abort process due 1037 alert.
 *
 *	 1-JUN-2017	RRL	Memory leaking problem fight : s.set_alert_mask (0) ;
 *
 *	 4-FEB-2018	RRL	Correct compilation & linking problem.
 *
 *	 7-FEB-2018	RRL	X.54-03 : Changed sig_handler() to ignore SIGCONT signal.
 *
 *	 8-FEB-2018	RRL	Recoded signal handling.
 *
 *	 9-MAR-2018	RRL	X.54-04 : Ingoring SIGINT - we dont'w know when and who sending it.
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
#include	<semaphore.h>

#include	<list>
#include	<openssl/sha.h>
#include	<openssl/rand.h>

/*
 * libTorrent
 */
#include	"libtorrent/session.hpp"
#include	"libtorrent/session_settings.hpp"
#include	"libtorrent/error_code.hpp"
#include	"libtorrent/peer_info.hpp"


/*
 * Defines and includes for enable extend trace and logging
 */
#define		__TRACE__			/* Enable $TRACE facility macro			*/
#define		__FAC__	"DWNLD"			/* Enable empty FAC prefix			*/
#define		__TFAC__ __FAC__ ": "		/* Special prefix for $TRACE		*/
#include	"StarLet.h"			/* Trace and logging utils			*/
#include	"STM-QInfo.h"			/* Query TI module				*/

/*
 * Declarations for use command line arguments
 */
ASC	qiaddrs = {$ASCINI("50.7.141.10,185.74.223.182,185.74.223.183")},	/* A host address for RPC communication		*/
	vcache = {$ASCINI("/tmp/vcache")},		/* A directory root to keep accumulated files	*/
	pass = {$ASCINI("KuC1w0n")},
	speer_id = {0},		/* Bit Torrent's Peer Id				*/
	logfile = {0};		/* Log file name					*/

int	stm_dldr_ctl,
	keep = 67,		/* A time to keep torrent and *.dat files in seconds	*/
	trace = 0,		/* Produce extensible diagnostic output			*/
	port_min = 6881,	/* Bottom border of rang listen ports for libTorrent	*/
	port_max = 6889,	/* Top border of rang listen ports for libTorrent	*/
	time_update = 5,	/* An interval of request for TI on QI			*/
	uid = 999,
	logsize = 0,
	preset = 0,
	uprate = 0, downrate = 0, maxpeers = 0;


OPTS optstbl [] =
{
	{$ASCINI("host"),	&qiaddrs,	sizeof(qiaddrs.sts),	OPTS$K_STR},
	{$ASCINI("config"),	NULL,	0,				OPTS$K_CONF},
	{$ASCINI("uid"),	&uid, 0,				OPTS$K_INT},
	{$ASCINI("pass"),	&pass, sizeof(pass.sts),		OPTS$K_PWD},

	{$ASCINI("dir"),	&vcache,	sizeof(vcache.sts),	OPTS$K_STR},
	{$ASCINI("pipe_fd"),	&stm_dldr_ctl,	0,			OPTS$K_INT},
	{$ASCINI("keep"),	&keep,		0,			OPTS$K_INT},
	{$ASCINI("trace"),	&trace,		0,			OPTS$K_OPT},
	{$ASCINI("port_min"),	&port_min,	0,			OPTS$K_INT},
	{$ASCINI("port_max"),	&port_max,	0,			OPTS$K_INT},
	{$ASCINI("time_update"),&time_update,	0,			OPTS$K_INT},
	{$ASCINI("peer_id"),	&speer_id,	sizeof(speer_id.sts),	OPTS$K_STR},

	{$ASCINI("logfile"),	&logfile, sizeof(logfile.sts),		OPTS$K_STR},
	{$ASCINI("logsize"),	&logsize,	0,			OPTS$K_INT},

	{$ASCINI("uprate"),	&uprate,	0,			OPTS$K_INT},
	{$ASCINI("downrate"),	&downrate,	0,			OPTS$K_INT},
	{$ASCINI("maxpeers"),	&maxpeers,	0,			OPTS$K_INT},

	{$ASCINI("presets"),	&preset, 0,				OPTS$K_INT},

	OPTS_NULL
};

const char tor_states[8][24] =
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

int tor_states_sz = $ARRSZ(tor_states);

/*
 * Globals
 */
using namespace libtorrent;		/* For except libTorrent::<some_class/method>	*/
//int pipe_fd;				/* Descriptor of named pipe			*/

#pragma	pack(push)
#pragma	pack(1)

typedef struct __cid__
{
	int	cid,			/* Content_id					*/
		qi_sd,			/* QI socket descriptor				*/
		state;			/* 1 - CID is active				*/
	ASC	qi_ip;			/* List of QI ip addresses			*/

	/* --- Variable part of the structure follows --- */

	time_t	tstamp,			/* A time stamp of the CID			*/
		tswoff;			/* A time stamp of the 'switched off'		*/
struct sockaddr_in	rsock;		/* A QI remote socket				*/
} CID;

#pragma	pack(pop)

const int cid_sz = offsetof(CID, tstamp);/* A length of the data to be got over pipe to Downloader	*/

std::list<CID> cids;			/* Contains list of content_ids and associated Agents processes	*/
pthread_cond_t	cids_sign;		/* Used to performs signal for purger thread	*/
pthread_mutex_t cids_lock = PTHREAD_MUTEX_INITIALIZER;

session s;				/* Torrent Engine Session			*/
session_settings settings;		/* Session for libTorrent session		*/
error_code ec;				/* Store errors of working Engine		*/
int	exit_flag = 0;			/* Downloader working flag			*/



/*
 * Signal handler for catching finish signal from STM-Hypervisor
 */
void signal_handler(int sig, siginfo_t *siginfo, void *context)
{

	$LOG(STS$K_INFO, "Recieved signal %d, signo = %d, errno = %d, code=%d",
		sig, siginfo->si_signo, siginfo->si_errno, siginfo->si_code);

	if ( sig == SIGUSR1 )
		{
		$LOG(STS$K_INFO, "Set /TRACE=%s", (trace != trace) ? "ON" : "OFF");
		return;
		}
	else if ( (sig == SIGTERM) || (sig == SIGINT) || (sig == SIGSEGV) )
		exit_flag = $LOG(STS$K_INFO, "Get the %d/%x (%s) signal, set exit_flag!", siginfo->si_signo, siginfo->si_signo, strsignal(siginfo->si_signo));
	else	$LOG(STS$K_INFO, "Get the %d/%x (%s) signal", siginfo->si_signo, siginfo->si_signo, strsignal(siginfo->si_signo));

	if ( sig == SIGCONT )
		return;

	exit_flag = 1;
}


/*
 * DEBUG function - save torrent file to disk
 */
int save_torrent(torrent_handle &th, char* ti, short tilen)
{
#if 0

FILE *file;
struct stat sb;
char filename[NAME_MAX];
int bytes;

	sprintf(filename, "%s/%s.torrent", $ASCPTR(&dir), th.name().substr(0, th.name().length()-4).c_str());

	if ( !stat(filename, &sb) )
		return STS$K_SUCCESS;
	else if ( errno != ENOENT )
		return $LOG(STS$K_ERROR, "stat('%s') error -> %d", filename, errno);

	if ( (file = fopen(filename, "wb")) )
	{
		$TRACE(__TFAC__ "Created '%s'", filename);
		if ( bytes = fwrite(ti, 1, tilen, file) )
			$TRACE(__TFAC__ "Written [0:%d] to '%s'", bytes, filename);
		else $TRACE(__TFAC__ "Writing to '%s' failure -> %d", filename, errno);

		fclose(file);
		$TRACE(__TFAC__ "Closed '%s'", filename);
	}
	else $TRACE(__TFAC__ "Creation '%s' failure -> %d", filename, errno);

#endif
	return STS$K_SUCCESS;
}


int	read_cid	(CID *cid_info)
{
int status;
struct iovec vector;
struct msghdr msg;	/* the complete message */
union	{		/* This is a control message to pass only one socket descriptor */
	struct cmsghdr cmh;
	char   cmdata[CMSG_SPACE(sizeof(int))];
} __pdu;
struct cmsghdr *cmsg = (struct cmsghdr *) &__pdu ;
struct pollfd pfd = {stm_dldr_ctl, POLLIN, 0};

	/* Set up the iovec for receiving CID information */
	vector.iov_base = cid_info;
	vector.iov_len = cid_sz;

	/* The message we're expecting to receive */
	msg.msg_name	= NULL;
	msg.msg_namelen	= 0;
	msg.msg_iov	= &vector;
	msg.msg_iovlen	= 1;

	cmsg->cmsg_len	= sizeof(__pdu);
	msg.msg_control = cmsg;
	msg.msg_controllen = cmsg->cmsg_len;

	/* Use polling to exclude blocking of process on I/O operation	*/
	while ( !exit_flag  && (0 <=  (status = poll(&pfd, 1, 5 * 1000))) )
		if ( status = (pfd.revents & POLLIN) )
			break;

	if ( status <= 0 )
		return	$LOG(STS$K_ERROR, "[#%d] poll(POLLIN) -> %d, %d", pfd.fd, status, errno);

	if ( (status = recvmsg(stm_dldr_ctl, &msg, 0)) != vector.iov_len )
		return	$LOG(STS$K_FATAL, "[#%d] recvmsg(%d octets) -> %d, errno = %d", stm_dldr_ctl, vector.iov_len, status, errno);

	/* We expect transfering socket descriptor from STM-Hypervisor */
	if ( cmsg->cmsg_type == SCM_RIGHTS )
		memcpy(&cid_info->qi_sd, CMSG_DATA(cmsg), sizeof(cid_info->qi_sd));
	else	return exit_flag = $LOG(STS$K_ERROR, "[#%d] Unexpected cmsg_type = %d", stm_dldr_ctl, cmsg->cmsg_type);

	return	SS$_NORMAL;
}

/*
 *
 *  DESCRIPTION:
 *      Check if any new data available on named pipe and read it
 *
 *  INPUT:
 *	NONE
 *
 *  OUTPUT:
 *	Add/remove content_id to/from cids list
 *
 *  RETURN VALUE:
 *	NONE
 *
 *
 */
void	*read_pipe	(void *arg)
{
int status;
CID cid_info;

	while ( !exit_flag )
		{
		$IFTRACE(trace, "[#%d] Waiting for CID ...", stm_dldr_ctl);

		if ( !(1 & read_cid(&cid_info)) )
			{
			exit_flag = STS$K_FATAL;
			return NULL;
			}

		time(&cid_info.tstamp);

		$IFTRACE(trace, __TFAC__ "[#%d] CID=%d, QI='%.*s', state = %d",
			cid_info.qi_sd, cid_info.cid, $ASC(&cid_info.qi_ip), cid_info.state);

		status = pthread_mutex_lock(&cids_lock);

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
					/*
					** Save a state of the CID and fix a time when this CID is switched off
					*/
					pcid->tswoff = (pcid->state = cid_info.state) ? 0  : time(&pcid->tswoff);
					pcid->tstamp = (cid_info.state) ? time(&cid_info.tstamp) : pcid->tstamp;

					/*
					 * _stmqr$shut(cid_info.qi_sd);
					 * this channel should be closed in the purge_torrents()
					 **/

					$IFTRACE(trace & pcid->state, __TFAC__ "[#%d] CID=%d, QI='%.*s', state = %d - already here on [#%d], skip.",
						cid_info.qi_sd, pcid->cid, $ASC(&pcid->qi_ip), pcid->state, pcid->qi_sd);

					$IFTRACE(trace & (!pcid->state), __TFAC__ "[#%d] CID=%d, QI='%.*s', state = %d - should be switched off.",
						pcid->qi_sd, pcid->cid, $ASC(&pcid->qi_ip), pcid->state, pcid->qi_sd);

					break;
					}
				}
			}

		/*
		 * Add new content_id
		 */
		if ( status && cid_info.qi_sd && cid_info.state )
			{
			/* Retreive and save remote socket for logging and debuging purpose */
			status = sizeof(struct sockaddr);
			getpeername(cid_info.qi_sd, (struct sockaddr *) &cid_info.rsock, (socklen_t *) &status);

			cids.push_back(cid_info);

			if ( s.is_paused() )
				s.resume();

			$LOG(STS$K_INFO, "[#%d] CID=%d started downloading, QI=%s:%d",
				cid_info.qi_sd, cid_info.cid,
				inet_ntoa(cid_info.rsock.sin_addr), ntohs(cid_info.rsock.sin_port));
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
 *      Remove old *.dat / *.torrent files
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
int	purge_files	(void)
{
DIR	*dirname;
struct dirent *dent;
struct stat	sb;
time_t	now, past;
char	buf[NAME_MAX];

	if ( !(dirname = opendir($ASCPTR(&vcache))) )
		return	$LOG(STS$K_ERROR, "opendir ('%.*s') -> %d", $ASC(&vcache), errno);

	time(&now);
	past = now - keep;

	while ( (dent = readdir(dirname)) && !exit_flag )
		{
		if ( !strstr(dent->d_name, ".dat") && !strstr(dent->d_name, ".torrent"))
			continue;

		/*
		 * Construct a full file specification
		 */
		sprintf(buf, "%.*s" __PATH_SEPARATOR_S "%s", $ASC(&vcache), dent->d_name);

		if ( stat(buf, &sb) )
			$LOG (STS$K_ERROR, "stat('%s') ->%d", buf, errno);
		else if ( sb.st_mtime < past )
			{
			if ( unlink(buf) )
				$LOG (STS$K_ERROR, "unlink('%s') -> %d", buf, errno);
			else	$IFTRACE(trace, __TFAC__ "Deleted file '%s'", buf);
			}
		}

	closedir(dirname);

	return	STS$K_SUCCESS;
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
int	purge_torrents	(void)
{
std::vector<torrent_handle> ths = s.get_torrents();
torrent_status st;
int	i = 0, status;
time_t	now;
std::vector<libtorrent::peer_info> peers;
std::list<CID>::iterator pcid;
char	sema_name [NAME_MAX];
sem_t	*sema_hnd;

	if ( ths.empty() )
		return	STS$K_SUCCESS;

	status = pthread_mutex_lock (&cids_lock);

	time(&now);

	for (pcid = cids.begin(); (pcid != cids.end()) && !exit_flag; ++pcid)
		{
		/*
		* Stage I : check for inactive and too old torrents
		*/
		if ( !pcid->state && pcid->tswoff && (pcid->tswoff < (now - keep)) )
			{
			$LOG(STS$K_WARN, "[#%d]  CID=%d : Removed has not been updated for the past %d seconds, state = %d",
				pcid->qi_sd, pcid->cid, keep, pcid->state);

			sprintf(sema_name, "/StarLet-TV-CID=%d", pcid->cid);
			if ( status = sem_unlink(sema_name) )
				$LOG(STS$K_ERROR, "Unlinking '%s' -> %d, errno = %d", sema_name, status, errno);

			_stmqr$shut(pcid->qi_sd);
			pcid = cids.erase(pcid);

			continue;
			}

		if ( pcid->state && (pcid->tstamp < (now - 13)) )
			{
			/*
			** We expect that 13 seconds is enough time to start the STM-Agent for the CID
			** Check an existen semaphore for the CID, and killing torrents has not served by
			** died STM-Agents
			*/
			sprintf(sema_name, "/StarLet-TV-CID=%d", pcid->cid);

			if ( !(sema_hnd = sem_open(sema_name, 0, 0, 0)) && (errno != EACCES) )
				{
				$IFTRACE(trace, __TFAC__ "No STM-Agent for the CID=%d (%s), errno = %d", pcid->cid, sema_name, errno);

				_stmqr$shut(pcid->qi_sd);
				pcid = cids.erase(pcid);

				continue;
				}

			sem_close(sema_hnd);
			}
		}

	status = pthread_mutex_unlock(&cids_lock);

	/*
	 * Check for expired torrents/dat files
	 */
	time(&now);

	for (std::vector<torrent_handle>::iterator th = ths.begin(); (th != ths.end()) && !exit_flag; th++, i++)
		{
		st = th->status();

#if 0
		$IFTRACE(trace, __TFAC__ "#%-3d %-24s Size:%9d bytes  Dn:%9d (%8d b/s)  Up:%9d (%8d b/s)  Time: %3d sec", i,
			st.name.c_str (), st.total_wanted, st.all_time_download, st.download_rate, st.all_time_upload, st.upload_rate,
			(st.completed_time ? st.completed_time - st.added_time : -1));

		(*th).get_peer_info(peers);

		for (std::vector<peer_info>::const_iterator pi = peers.begin(); pi != peers.end(); pi++)
			$IFTRACE(trace, __TFAC__ "%15s:%-5u, fl:%08.8x, s:%08.8x, Dn:%9d octets, Up:%9d octets, UA:'%s'",
				pi->ip.address().to_string(ec).c_str (), pi->ip.port(), pi->flags, pi->source,
				pi->total_download, pi->total_upload, pi->client.c_str() );
#endif
		/*
		 * Remove old torrent
		 */
		if ( (now - keep) > st.added_time ) // && st.is_finished && torrent does_not_seeding
			s.remove_torrent(*th);
		}

	return	STS$K_SUCCESS;
}


/*
 *++
 *
 *  DESCRIPTION:
 *	Perform connection and authentications to QI
 *
 *  INPUT:
 *	cid_info[out]	-	pointer where will be store QI session channel
 *
 *  OUTPUT:
 *	Save session channel
 *
 *  RETURN VALUE:
 *	Status code (See StarLet.h -> Logging facility (STS$K codes)
 *
 *--
 */
int	qi_auth		(CID *cid_info)
{
int  status, chan = 0, port = 0;
STMQR_PDU pdu;
char  nonce[128], welcome[1024], *qi, *ctx, qilist[256] = {0}, addr[128], sport[32] = {0};
unsigned short lenwel = 0, nonlen = 0;
ILE3  in_items [] = {	{STMQR$ATTR_WELCOME, sizeof(welcome), welcome, &lenwel},
			{STMQR$ATTR_NONCE, sizeof(nonce), nonce, &nonlen},  $ILENULL};

	$IFTRACE(trace, __TFAC__ "qi_ip[0:%u] = '%.*s', peer id [0:%u] = '%.*s'",
		$ASCLEN(&cid_info->qi_ip), $ASC(&cid_info->qi_ip),
		$ASCLEN(&speer_id), $ASC(&speer_id));

	strncpy(qilist, $ASCPTR(&cid_info->qi_ip), $ASCLEN(&cid_info->qi_ip));

	/*
	 * Connect to remote server
	 */
	cid_info->qi_sd = 0;

	for ( status = STS$K_FATAL, ctx = NULL; ; status = STS$K_FATAL )
		{
		if ( !( qi = strtok_r(ctx ? NULL : qilist, ",", &ctx)) )
			return	$LOG(STS$K_ERROR, "Illformed QI List");

		$IFTRACE(trace, __TFAC__ "qi:%s", qi);

		addr [0] = sport[0] = '\0';

		if ( ! (status = sscanf(qi, "%127[^:\n]:%5[0-9^\n]", addr, sport)) )
			continue;
		if ( !addr[0] )
			continue;

		port = atoi(sport);
		port = port ? port : STMQR$K_PORT;

		$IFTRACE(trace, __TFAC__ "%s:%d, status = %d", addr, port, status);

		/*
		 * If connection is established break loop,
		 * in other case get a next IP from list and try ...
		 */
		if ( 1 & (status = _stmqr$connect(&chan, addr, port, port)) )
			break;

		/* Special checking for C RTL on Android */
		if ( !ctx )
			break;
		}

	if ( !(1 & status) )
		return $LOG(status, "Cannot connect to '%s:%d'", addr, port);

	cid_info->qi_sd = chan;


	/* Retrive and save remote socket for logging and debuging purpose */
	status = sizeof(struct sockaddr);
	getpeername(cid_info->qi_sd, (struct sockaddr *) &cid_info->rsock, (socklen_t *) &status);

	/*
	* I. Authentication phase
	*
	* After of connection we expect a set of attributes from server as an initiation of the authentication phase
	* We expect:
	*  Welcome message - its a just welcome message , no more
	*  NoNonce - it's has been randomly generated sequence of octets
	*/
	if ( !(1 & (status = _stmqr$read_pdu(chan, &pdu, sizeof(pdu)))) )
		return $LOG(status, "[#%d] Error reading 'welcome', errno = %d", chan, errno);

	status = _stmqr$pdu2ile(&pdu, in_items);

	{ /* I.1 Generate a SHA1 digest = f(user, password) */
	int	_uid = htonl(uid);
	char	buf[128], digest[SHA_DIGEST_LENGTH], snonce[SHA_DIGEST_LENGTH*2];
	SHA_CTX  sha;
	ILE2  out [] = {
		{STMQR$ATTR_UID, sizeof(_uid), (char*)&_uid},
		{STMQR$ATTR_DIGEST, sizeof(digest), digest},
		{STMQR$ATTR_PID, $ASCLEN(&speer_id), $ASCPTR(&speer_id)},
		$ILENULL };

	/* UID + pwd */
	SHA1_Init(&sha);
	SHA1_Update(&sha, buf, sprintf(buf, "%d%.*s", uid, $ASC(&pass)) );
	SHA1_Final((unsigned char *) digest, &sha);

	__starlet$bin2hex(digest, buf, SHA_DIGEST_LENGTH);

	/* SHA1 (SHA1(UID + pwd) + NoOnce)  */
	SHA1_Init(&sha);
	SHA1_Update(&sha, buf, SHA_DIGEST_LENGTH * 2);

	__starlet$bin2hex(nonce, snonce, nonlen);

	SHA1_Update(&sha, snonce, nonlen * 2);
	SHA1_Final((unsigned char*)digest, &sha);

	/*
	 * Form PDU and send to network ...
	 */
	$IFTRACE(trace, __TFAC__ "[#%d] ->Auth, UID=%d, CID=%d, Peer Id = '%.*s'", chan, uid, cid_info->cid, $ASC(&speer_id));

	status = _stmqr$ile2pdu(&pdu, out, sizeof(pdu));
	pdu.code = STMQR$REQ_AUTH;
	if ( !(1 & (status = _stmqr$send_pdu(chan, &pdu))) )
		return	$LOG(status, "[#%d] Sending authentication request is failed", chan);

	/*
	 * Wait and read an answer, check Authentication condition status
	 */
	if ( !(1 & (status = _stmqr$read_pdu(chan, &pdu, sizeof(pdu)))) )
		return	$LOG(status, "[#%d] Reading an answer to authentication request is failed", chan);

	$IFTRACE(trace, __TFAC__ "[#%d] <-Auth: code = %08x", chan, pdu.code);
	}

	return pdu.code;
}


/*
 *++
 *
 *  DESCRIPTION:
 *
 *  INPUT:
 *
 *  OUTPUT:
 *
 *  RETURN VALUE:
 *	Status code (See StarLet.h -> Logging facility (STS$K codes)
 *
 *--
 */
int	start_cid	(int chan, int cid)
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

	if ( !(1 & (status = _stmqr$send_pdu(chan, &pdu))) )
		return	$LOG(status, "[#%d] Sending of StartCID request", chan);

	if ( !(1 & (status = _stmqr$read_pdu(chan, &pdu, sizeof(pdu)))) )
		return	$LOG(status, "[#%d] Answer to StartCID request", chan);

	$IFTRACE(trace, __TFAC__ "[#%d] <-StartCID: code = %08x", chan, pdu.code);

	return pdu.code;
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
void	*downloader	(void *arg)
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
pthread_mutex_t	__mtx = PTHREAD_MUTEX_INITIALIZER;

	$LOG(STS$K_SUCCESS, "Downloader thread is starting ...");

	/* Construct torrent params and add it to session */
	tp.save_path = $ASCPTR(&vcache);
	tp.storage_mode = libtorrent::storage_mode_allocate;
	tp.flags = add_torrent_params::flag_sequential_download;

	/*
	 * Main loop of waiting new Content Id and requesting new/updating exist torrents
	 */
	while ( !exit_flag )
		{
		time(&curtime);

		status = pthread_mutex_lock(&cids_lock);

		for (pcid = cids.begin(); (pcid != cids.end()) && !exit_flag; ++pcid)
			{
			/*
			** Do we need to restore a session to the QI-server ?
			** (If channel is 0 - connect and login at QI server)
			*/
			if ( !pcid->qi_sd )
				{
				if ( !(1 & (qi_auth(&(*pcid)))) )
					{
					$LOG(STS$K_ERROR, "[#%d] Authentication to QI failed", pcid->qi_sd);

					_stmqr$shut(pcid->qi_sd);
					pcid->qi_sd = 0;

					continue;
					}
				else if ( !(1 & start_cid(pcid->qi_sd, pcid->cid)) )
					{
					$LOG(STS$K_INFO, "[#%d] Error Start CID=%d", pcid->qi_sd, pcid->cid);

					_stmqr$shut(pcid->qi_sd);
					pcid->qi_sd = 0;

					continue;
					}
				}
			/*
			** Stage II: a request TI for the CID
			*/
			$IFTRACE(trace, __TFAC__ "[#%d] -> GetTI: CID=%d (state=%d), QI = %s:%d",
				pcid->qi_sd, pcid->cid, pcid->state, inet_ntoa(pcid->rsock.sin_addr), ntohs(pcid->rsock.sin_port));

			pdu.len = tilen = 0;
			pdu.code = STMQR$REQ_GETI;

			if ( !(1 & (status = _stmqr$send_pdu(pcid->qi_sd, &pdu)))
				|| !(1 & (status = _stmqr$read_pdu(pcid->qi_sd, &pdu, sizeof(pdu)))) )
				{
				$LOG(status, "[#%d] Error GetTI CID=%d", pcid->qi_sd, pcid->cid);

				_stmqr$shut(pcid->qi_sd);
				pcid->qi_sd = 0;

				continue;
				}

			status = _stmqr$pdu2ile(&pdu, in);

			$IFTRACE(trace & pdu.code, __TFAC__ "[#%d] <- GetTI: code = %08x, ti [0:%u] = '%.*s' ...",
				pcid->qi_sd, pdu.code, tilen , $MIN(tilen, 32), ti);

			/* Do not trying to add empty torrent */
			if ( !tilen )
				continue;

			time(&pcid->tstamp);

			/* Add new torrent to the LibTorrent engine to downloading ... */
			tp.ti = new torrent_info(ti, tilen, ec);
			th = s.add_torrent(tp, ec);

			if ( ec.value() != 0 )
				{
				$LOG(STS$K_ERROR, "Error while adding torrent to libTorrent session : %s", ec.message().c_str());
				continue;
				}

			th.set_sequential_download(true);

			save_torrent(th, ti, tilen);
			}

		status = pthread_mutex_unlock(&cids_lock);

		if ( exit_flag )
			break;

		/* Performs a waiting of condition or timeout */
		if ( status = clock_gettime(CLOCK_REALTIME, &stime) )
			$LOG(STS$K_FATAL, "clock_gettime() -> %d", status);

		__starlet$add_time(&stime, &delta, &etime);

		pthread_mutex_lock(&__mtx);

		if ( (status = pthread_cond_timedwait(&cids_sign, &__mtx, &etime)) && (status != ETIMEDOUT) )
			$LOG(STS$K_ERROR, "pthread_cond_timedwait() -> %d, errno = %d", status, errno);

		pthread_mutex_unlock(&__mtx);

		if ( !exit_flag && status && (status != ETIMEDOUT) )
			status = $LOG(STS$K_ERROR, "pthread_cond_timedwait() -> %d", errno);
		}

	exit_flag = $LOG(STS$K_INFO, "Downloader thread was stopped, exit_flag = %d, status = %d", exit_flag, status);
	return NULL;
}


/*
 * Main function - parse command line arguments and start STM-Downloader
 */
int main	(int argc, char* argv[])
{
int	status;
struct sigaction act;		/* Struct for redefine signal handler   */
pthread_t	dwnldr_tid,	/* Downloader thread			*/
		pipe_tid;
time_t	lasttime = 0, nowtime = 0;
std::deque<alert*>alerts;

	$LOG(STS$K_INFO, "Rev: " __REVISION__ "/"  __ARCH__NAME__   ", Starting ... (built  at "__DATE__ " " __TIME__ " with CC " __VERSION__ ")");

	/*
	 * Process command line arguments
	 */
	__starlet$getparams(argc, argv, optstbl);

	/*
	 * Log file name generation
	*/
	if ( $ASCLEN(&logfile) )
		{
		char	buf[1024];

		sprintf(buf, $ASCPTR(&logfile), __MODULE__, getpid ());

		__starlet$setlogfile(buf);
		}

	__starlet$showparams(optstbl);

	/*
	 * Register own signal handler for receiving SIGUSR1 signal form STM-Hypervisor
	 *  Use the sa_sigaction field because the handles has two additional parameters
	 *  The SA_SIGINFO flag tells sigaction() to use the sa_sigaction field, not sa_handler
	 *  The SA_RESTART flag tells sigaction() to recall interrupted system call after process signal
	 */
	signal(SIGPIPE, SIG_IGN);	/* We don't want to crash the server due fucking unix shit */
	signal(SIGCONT, SIG_IGN);	/* We don't want to crash the server due fucking unix shit */
	signal(SIGINT, SIG_IGN);	/* We don't want to crash the server due fucking unix shit */

	memset(&act, 0, sizeof(act));
	act.sa_sigaction = &signal_handler;
	act.sa_flags = SA_SIGINFO;	// | SA_RESTART;

	if ( sigaction(SIGUSR1, &act, NULL) == -1 )
		$LOG(STS$K_ERROR, "Error establishing signal's handler, error = %d", errno);
	if ( sigaction(SIGTERM, &act, NULL) == -1 )
		$LOG(STS$K_ERROR, "Error establishing signal's handler, error = %d", errno);
	if ( sigaction(SIGSEGV, &act, NULL) == -1 )
		$LOG(STS$K_ERROR, "Error establishing signal's handler, error = %d", errno);
/*
	if ( sigaction(SIGINT, &act, NULL) == -1 )
		$LOG(STS$K_ERROR, "Error establishing signal's handler, error = %d", errno);
*/

	$IFTRACE(trace, __TFAC__ "Signal handler registered");

	/*
	 * Create libTorent session and start listen
	 */
	if ( trace )
		{
		s.set_alert_mask (alert::error_notification
			| alert::peer_notification
			//| alert::port_mapping_notification
			//| alert::storage_notification
			| alert::tracker_notification
			| alert::debug_notification
			| alert::status_notification
			| alert::progress_notification
			| alert::ip_block_notification
			//| alert::performance_warning
			//| alert::dht_notification
			//| alert::stats_notification
			);
		}
	else	s.set_alert_mask (0);

	/* We don't need consume resources by high latency facilities	*/
	s.stop_dht();
	s.stop_lsd ();

	s.start_natpmp ();
	s.start_upnp ();

	s.listen_on(std::make_pair(port_min, port_max), ec);
	if ( ec.value() != 0 )
		return $LOG(STS$K_FATAL, "Error while create P2P session : %s", ec.message().c_str());

	$LOG( STS$K_SUCCESS, "P2P session start listening on port: %d", s.listen_port ());

	//session_settings settings = s.settings();
	session_settings settings ;

	switch (preset)
		{
		case 1:
			settings = min_memory_usage();
			break;
		case 2:
			settings = high_performance_seed();
			break;
		}

	/* Configurable limits ...	*/
	settings.upload_rate_limit = uprate;
	settings.download_rate_limit = downrate;

	if ( maxpeers )
		{
		s.set_max_uploads (maxpeers);
		s.set_max_connections (maxpeers);
		s.set_max_half_open_connections (maxpeers);
		}

	settings.peer_timeout = 13;
	settings.peer_connect_timeout = 7;

	settings.allow_multiple_connections_per_ip = true;
	settings.ignore_limits_on_local_network = true;
	settings.announce_to_all_trackers = true;
	settings.announce_to_all_tiers = true;
	settings.torrent_connect_boost = 32;

	settings.local_upload_rate_limit = settings.local_download_rate_limit = 0;
	settings.rate_limit_utp = false;

	settings.user_agent = "StarLet-TV PA/" __REVISION__ "/" __ARCH__NAME__ "/built at " __DATE__ " " __TIME__ ;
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
	settings.active_seeds = 2*16;
	settings.upnp_ignore_nonrouters = false;
	settings.handshake_timeout = 55;

	s.set_settings(settings);

	/* If Peer Id is not set by CLI option - generate and set it	*/
	{
	if ( !$ASCLEN(&speer_id) )
		{
		unsigned	r[2], i;
		for (i = 1024; i && !RAND_bytes((unsigned char *) &r, sizeof(r)); i--);

		$ASCLEN(&speer_id) = (unsigned char) sprintf($ASCPTR(&speer_id), "%X%X" __AGENT__CODE__ , r[0], r[1]);
		}

	peer_id	pid ($ASCPTR(&speer_id));
	s.set_peer_id (pid);
	}

	$LOG(STS$K_INFO, "Start listening on port: %d, peer id  = '%.*s', agent = '%s'", s.listen_port (), $ASC(&speer_id), settings.user_agent.c_str());

	/*
	 * Launch thread which receive content_ids from pipe
	 */
	if ( status = pthread_create(&pipe_tid, NULL, read_pipe, NULL) )
		return $LOG(STS$K_FATAL, "Starting pipe thread failure -> %d, errno = %d", status, errno);

	/*
	 * Launch downloader main function thread
	 */
	if ( pthread_create(&dwnldr_tid, NULL, downloader, NULL) )
		return $LOG(STS$K_FATAL, "Starting downloader failure -> %d, errno = %d", status, errno);

	/*
	 * Display diagnostic and remove old files
	 */
	while ( !exit_flag )
		{
		/*
		** Keep this sleep to prevent consuming CPU by main loop !!!
		*/
		for (status = 2; status = ::sleep(status); );

		/*
		** We don't want to calling follows routines too frequently ...
		*/
		if ( (time(&nowtime) - 5) > lasttime )
			{
			lasttime = nowtime;
			purge_torrents();
			purge_files();
			}

		/*
		 * Display alerts ...
		 */
		if ( !trace )
			continue;

		s.wait_for_alert(libtorrent::time_duration(3000));
		s.pop_alerts(&alerts);

		for (std::deque<alert*>::iterator a = alerts.begin(); (a != alerts.end()) && !exit_flag; ++a)
			{
			switch( (*a)->type() )
				{
				//case	1037:	/* 1037: udp_error_alert 'UDP error: Сделана попытка выполнить операцию на объекте, не являющемся сокетом from: 0.0.0.0' */
				//	exit_flag = $LOG(STS$K_FATAL, "%d: %s '%s'", (*a)->type(), (*a)->what(),  (*a)->message().c_str());
				//	break;

				//case	651:	//torrent_finished
				case	717:
				case	733:	// block_downloading_alert
				case	1308:
				case	1392:	//lsd_peer_alert: 1392
				//case	614:	//peer_disconnected_alert:
				//case	598:	//peer_connect_alert:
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

	$LOG(STS$K_INFO, "Main loop has been broken, exit_flag = %d", exit_flag);

	/*
	 *  Wait threads...
	 */
	pthread_join(pipe_tid, NULL);
	pthread_join(dwnldr_tid, NULL);

	/*
	 * Clean all resources
	 */
	close(stm_dldr_ctl);
	s.abort();
	s.~session();

	return	$LOG(STS$K_INFO, "Stopped, exit_flag = %d", exit_flag);
}
