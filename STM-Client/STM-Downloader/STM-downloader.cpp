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
 *	12-OCT-2016	ARL	Named pipe changed to Unix Domain Sockets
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
#include	<openssl/sha.h>

/*
 * libTorrent
 */
#include	"libtorrent/session.hpp"
#include	"libtorrent/error_code.hpp"
#include	"libtorrent/peer_info.hpp"


/*
 * Defines and includes for enable extend trace and logging
 */
#define		__TRACE__			/* Enable $TRACE facility macro			*/
#define		_DEBUG
#define		__FAC__	"DWNLD"			/* Enable empty FAC prefix			*/
#define		__TFAC__ "DWNLD: "		/* Special prefix for $TRACE			*/
#include	"StarLet.h"			/* Trace and logging utils			*/
#include	"STM-QInfo.h"			/* Query TI module				*/

/*
 * Declarations for use command line arguments
 */
/* Configuration vector */
ASC	host = {$ASCINI("50.7.141.10,185.74.220.78")},	/* A host address for RPC communication		*/
	dir = {$ASCINI("/tmp/vcache")},		/* A directory root to keep accumulated files	*/
						/* Name of Named Pipe				*/
	pipe_name = {$ASCINI("/tmp/dwnldr-pipe")};
int pipe_fd;
time_t	keep = 120;			/* A time to keep torrent and *.dat files in seconds	*/
unsigned int	trace = 1,		/* Produce extensible diagnostic output			*/
		port_min = 6881,	/* Bottom border of rang listen ports for libTorrent	*/
		port_max = 6889,	/* Top border of rang listen ports for libTorrent	*/
		time_update = 5;	/* Interval for update torrent files on RPC		*/

OPTS optstbl [] =
{
	{$ASCINI("host"),	&host,		sizeof(host.sts),	OPTS$K_STR},
	{$ASCINI("dir"),	&dir,		sizeof(dir.sts),	OPTS$K_STR},
	{$ASCINI("pipe_fd"),	&pipe_fd,	0,			OPTS$K_INT},
	{$ASCINI("keep"),	&keep,		0,			OPTS$K_INT},
	{$ASCINI("trace"),	&trace,		0,			OPTS$K_OPT},
	{$ASCINI("port_min"),	&port_min,	0,			OPTS$K_INT},
	{$ASCINI("port_max"),	&port_max,	0,			OPTS$K_INT},
	{$ASCINI("time_update"),&time_update,	0,			OPTS$K_INT},

	OPTS_NULL
};

const char _usage [] =
{
	"STM-Downloader	<options list>\n"
	"  options:	-host		- address of host for update stream-files\n"
	"		-dir		- where were store temp files\n"
//	"		-pipe_name	- for internal use\n"
	"		-keep		- time to keep files before delete\n"
	"		-trace		- additional tracing\n"
	"		-port_min	- bottom border of range ports for download-engine\n"
	"		-port_max	- top border of range ports for download-engine\n"
	"		-time_update	- interval in seconds for update stream-files\n\n"
	"example:	-keep=60 -port=6689 -host=192.168.1.1\n"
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

typedef struct _cid
{
	int	cid,			/* Content_id					*/
		chan,			/* QI socket descriptor				*/
		state;			/* 1 - CID is active				*/
	ASC	qi_ip;			/* List of QI ip addresses			*/
	time_t	tstamp;			/* A time stamp of the CID			*/
} CID;

#pragma	pack(pop)

const int cid_sz = offsetof(CID, tstamp);/* A length of the data to be got over pipe to Downloader	*/

std::list<CID> cids;			/* Contains list of content_ids and associated Agents processes	*/

session s;				/* Torrent Engine Session			*/
session_settings settings;		/* Session for libTorrent session		*/
error_code ec;				/* Store errors of working Engine		*/
int exit_flag = 0;			/* Downloader working flag			*/

pthread_mutex_t cids_lock = PTHREAD_MUTEX_INITIALIZER;
pthread_cond_t	cids_sign;		/* Used to performs signal for purger thread	*/

/*
 * Output usage syntax
 */
int usage ()
{
	puts(_usage);
	return STS$K_WARN;
}


/*
 * Signal handler for catching finish signal from STM-Hypervisor
 */
void signal_handler(int sig, siginfo_t *siginfo, void *context)
{
	exit_flag = $LOG(STS$K_SUCCESS, "Recevied signal %d, signo = %d, errno = %d, code= %d, set exit_flag!",
		sig, siginfo->si_signo, siginfo->si_errno, siginfo->si_code);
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


int read_cid(CID *cid_info)
{
int status = STS$K_SUCCESS;
struct iovec vector;        /* some data to pass with the fd */
struct msghdr msg;          /* the complete message */
struct cmsghdr *cmsg;       /* the control message, which will include the fd */

	/*
	 * Set up the iovec for receiveing cid information
	 */
	vector.iov_base = cid_info;
	vector.iov_len = cid_sz;

	/*
	 * The message we're expecting to receive
	 */
	msg.msg_name = NULL;
	msg.msg_namelen = 0;
	msg.msg_iov = &vector;
	msg.msg_iovlen = 1;

	/*
	 * Now for the control message. We have to allocate mem for the file descriptor.
	 */
	cmsg = (struct cmsghdr*) malloc(sizeof(struct cmsghdr) + sizeof(cid_info->chan));
	cmsg->cmsg_len = sizeof(struct cmsghdr) + sizeof(cid_info->chan);
	msg.msg_control = cmsg;
	msg.msg_controllen = cmsg->cmsg_len;

	if ( recvmsg(pipe_fd, &msg, 0) != vector.iov_len )
		status = $LOG(STS$K_FATAL, "recvmsg(%d, %d) failure -> %d", pipe_fd, vector.iov_len, errno);
	else /* Grab the file descriptor from the control structure */
		memcpy(&cid_info->chan, CMSG_DATA(cmsg), sizeof(cid_info->chan));

	free(cmsg);

	return status;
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
void* read_pipe(void *arg)
{
int status, bytes;
CID cid_info;
struct pollfd pfd = {pipe_fd, POLLIN, 0};

	$LOG(STS$K_INFO, "Waiting for first CID ...");

	while ( !exit_flag )
	{
		/*
		 * Check if new content_id exist in pipe
		 *
		if ( (status = poll(&pfd, 1, 1000)) > 0 )
		{
			if ( (pfd.revents & POLLIN) )
			{
				if ( (bytes = read(pipe_fd, &cid_info, cid_sz)) != cid_sz )
				{
					exit_flag = $LOG(STS$K_FATAL, "read ('%.*s') -> %d", $ASC(&pipe_name), errno);
					return NULL;
				}				
			}
			else if ( pfd.revents & POLLHUP )
			{
				exit_flag = $LOG(STS$K_FATAL, "Hypervisor was broken, aborting");
				return NULL;
			}
			else continue;
		}
		else if ( status == -1 )
		{
			exit_flag = $LOG(STS$K_FATAL, "poll ('%.*s') -> %d", $ASC(&pipe_name), errno);
			return NULL;
		}
		else continue;
*/

		if ( read_cid(&cid_info) != STS$K_SUCCESS )
		{
			exit_flag = STS$K_FATAL;
			return NULL;
		}

		time(&cid_info.tstamp);

		$IFTRACE(trace, __TFAC__ "[#%d] CID=%d, QI='%.*s', state = %d",
			cid_info.chan, cid_info.cid, $ASC(&cid_info.qi_ip), cid_info.state);

		pthread_mutex_lock(&cids_lock);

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
					pcid->state = cid_info.state;

					/* Just ignore has been received CID,
					 * close channel, break loop ...
					 */
					_stmqr$shut(cid_info.chan);
					
					$IFTRACE(trace, __TFAC__ "[#%d] CID=%d, QI='%.*s', state = %d - already here.",
							pcid->chan, pcid->cid, $ASC(&pcid->qi_ip), pcid->state);

					break;						
				}
			}
		}

		/*
		 * Add new content_id 
		 */
		if ( status && cid_info.chan && cid_info.state )
		{
			cids.push_back(cid_info);
			$LOG(STS$K_INFO, "[#%d] CID %d started downloading", cid_info.chan, cid_info.cid);

			if ( s.is_paused() )
				s.resume();		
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
 *      Remove old *.dat/*.torrent files 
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
int purge_files()
{
DIR	*dirname;
struct dirent *dent;
struct stat	sb;
time_t	now, past;
char	buf[NAME_MAX];

	if ( !(dirname = opendir($ASCPTR(&dir))) )
		return	$LOG(STS$K_ERROR, "opendir ('%.*s') -> %d", $ASC(&dir), errno);

	time(&now);
	past = now - keep;

	while ( (dent = readdir(dirname)) && !exit_flag )
	{
		if ( !strstr(dent->d_name, ".dat") && !strstr(dent->d_name, ".torrent"))
			continue;

		/*
		 * Construct a full file specification
		 */
		sprintf(buf, "%.*s" __PATH_SEPARATOR_S "%s", $ASC(&dir), dent->d_name);

		if ( stat(buf, &sb) )
			$LOG (STS$K_ERROR, "stat('%s') ->%d", buf, errno);
		else
		{
			if ( (sb.st_mtime < past) )
			{
				if ( unlink(buf) )
					$LOG (STS$K_ERROR, "unlink('%s') -> %d", buf, errno);
				else	$TRACE(__TFAC__ "Deleted file '%s'", buf);
			}
		}
	}
	closedir(dirname);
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
int purge_torrents()
{
std::vector<torrent_handle> ths = s.get_torrents();
torrent_status st;
int i = 0;
time_t	now;
std::vector<libtorrent::peer_info> peers;

	if ( ths.empty() )
		return	STS$K_SUCCESS;

	/*
	 * Check for expired torrents/dat files
	 */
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
		time(&now);		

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
int qi_auth (CID *cid_info)
{
int  status, i, chan = 0, port = 0;
struct sockaddr_in  lsock;
STMQR_PDU pdu;
char  nonce[128], welcome[1024], *qi, *ctx, qilist[256] = {0}, addr[128];
unsigned short  tilen = 0, lenwel = 0, nonlen = 0;
ILE3  in_items [] = {	{STMQR$ATTR_WELCOME, sizeof(welcome), welcome, &lenwel},
			{STMQR$ATTR_NONCE, sizeof(nonce), nonce, &nonlen},  $ILENULL};

	$IFTRACE(trace, __TFAC__ "qi_ip[0:%u] = '%.*s'", $ASCLEN(&cid_info->qi_ip), $ASC(&cid_info->qi_ip) );
	strncpy(qilist, $ASCPTR(&cid_info->qi_ip), $ASCLEN(&cid_info->qi_ip));

	/*
	 * Connect to remote server
    	 */
	cid_info->chan = 0;
	
	for ( status = STS$K_FATAL, ctx = NULL; ; status = STS$K_FATAL )
	{
		if ( !( qi = strtok_r(ctx ? NULL : qilist, ",", &ctx)) )
			return	STS$K_ERROR;

		$IFTRACE(trace, __TFAC__ "qi:%s", qi);

		if ( ! (status = sscanf(qi, "%s:%d", addr, &port)) )
			continue;
		if ( !addr[0] )
			continue;

		port = port ? port : STMQR$K_PORT;

		$IFTRACE(trace, __TFAC__ "%s:%d, status = %d", addr, port, status);

		if ( (status = _stmqr$connect(&chan, &lsock, addr, port, port)) == STS$K_SUCCESS )
			break;
	}

	if ( status != STS$K_SUCCESS ) 
		return status;

	cid_info->chan = chan;

	/*
	* I. Authentication phase
	*
	* After of connection we expect a set of attributes from server as an initiation of the authentication phase
	* We expect:
	*  Welcome message - its a just welcome message , no more
	*  NoNonce - it's has been randomly generated sequence of octets
	*/
	if ( (status = _stmqr$read_pdu(chan, &pdu, sizeof(pdu))) != STS$K_SUCCESS )
		return $LOG(STS$K_FATAL, "Error reading 'welcome', status = %d, errno = %d", status, errno);

	status = _stmqr$pdu2ile(&pdu, in_items);

#if	0
	$IFTRACE(trace, __TFAC__ "Welcome[0:%u] = '%.*s'", lenwel, lenwel, welcome);
	$IFTRACE(trace, __TFAC__ "NoOnce %u octets", nonlen);

	$DUMPHEX(nonce, nonlen);
#endif
	
	{ /* I.1 Generate a SHA1 digest = f(user, nonce, password) */
//	HKEY stms_key;
	int type, len;
	int uid;	
	char  buf[128], digest[SHA_DIGEST_LENGTH], snonce[SHA_DIGEST_LENGTH*2];
	
	/*
	 * Open Registry key for getting UID and password 
	 *
	if ( ERROR_SUCCESS != (status = RegOpenKeyEx(HKEY_LOCAL_MACHINE, REG_KEY, 0, KEY_READ, &stms_key)) )
		return	$LOG(STS$K_ERROR, "Registry key 'HKLM\\" REG_KEY "' not found, status = %d", status);

	/*
	 * Get UID
	 *
	len = sizeof(uid); 
	if ( (status = RegQueryValueEx(stms_key, REG_UID, NULL, &type, (LPBYTE)&uid, &len)) != ERROR_SUCCESS || type != REG_DWORD ) 
		{ 	
		RegCloseKey(stms_key);	
		return	$LOG(STS$K_ERROR, "Registry key 'HKLM\\" REG_KEY "\\" REG_UID "' not found, status = %d", status);
		} 

	/*
	 * Get password SHA1 digest
	 *	
	len = sizeof(buf);
	if ( (status = RegQueryValueEx(stms_key, REG_PWD, NULL, &type, (LPBYTE)buf, &len)) != ERROR_SUCCESS || type != REG_SZ ) 
		{ 		
		RegCloseKey(stms_key);	
		return	$LOG(STS$K_ERROR, "Registry key 'HKLM\\" REG_KEY "\\" REG_PWD "' not found, status = %d", status);
		}

	RegCloseKey(stms_key);	
*/
	unsigned  _uid = htonl(uid);
	SHA_CTX  sha;
	ILE2  out [] = {
		{STMQR$ATTR_UID, sizeof(_uid), (char*)&_uid},
		{STMQR$ATTR_DIGEST, sizeof(digest), digest}, $ILENULL };

	  /* UID + pwd */
/*	SHA1_Init(&sha);
	SHA1_Update(&sha, user, sprintf(user, "%d%.*s", uid, sizeof(pass) - 1, pass) );
	SHA1_Final((unsigned char*)&digest[0], &sha);

	//$BIN2HEX(digest, buf, SHA_DIGEST_LENGTH);
	__starlet$bin2hex(digest, buf, SHA_DIGEST_LENGTH);

*/	/* SHA1 (SHA1(UID + pwd) + NoOnce)  */
	SHA1_Init(&sha);
	SHA1_Update(&sha, buf, SHA_DIGEST_LENGTH * 2);

	//$BIN2HEX(nonce, snonce, nonlen);
	__starlet$bin2hex(nonce, snonce, nonlen);

	SHA1_Update(&sha, snonce, nonlen * 2);
	SHA1_Final((unsigned char*)digest, &sha);

	/*
	 * From PDU and send to network ...
	 */
	status = _stmqr$ile2pdu(&pdu, out, sizeof(pdu));
	pdu.code = STMQR$REQ_AUTH;
	if ( !(1 & (status = _stmqr$send_pdu(chan, &pdu))) )
		return status;

	/*
	 * Wait and read an answer, check Authentication condition status
	 */
	if ( !(1 & (status = _stmqr$read_pdu(chan, &pdu, sizeof(pdu)))) )
		return status;

	$IFTRACE(trace, __TFAC__ "[#%d] <-Answer: code = %08x", chan, pdu.code);
	}

	return status;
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
int start_cid (int chan, int cid)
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
	if ( (status = _stmqr$send_pdu(chan, &pdu)) != STS$K_SUCCESS )
		return status;
	
	if ( !(1 & (status = _stmqr$read_pdu(chan, &pdu, sizeof(pdu)))) )
		return status;

	status = pdu.code;

	$IFTRACE(trace, __TFAC__ "[#%d] <-Answer: code = %08x", chan, status);
	
	return status;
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
int status = 0;
char ti[STMQR$ATTR_TILEN];
unsigned short tilen = 0;
STMQR_PDU pdu;
add_torrent_params tp;	/* add torrent to session	*/
torrent_handle th;
ILE3  in [] = {{STMQR$ATTR_TINFO, sizeof(ti), ti, &tilen}, $ILENULL};
time_t	curtime;
std::list<CID>::iterator pcid;
struct	timespec stime = {0, 0}, etime = {0, 0}, delta = {time_update * 1000, 0};

	$LOG(STS$K_SUCCESS, "Downloader thread is starting ...");

	/* Construct torrent params and add it to session */
	tp.save_path = $ASCPTR(&dir);
	tp.storage_mode = libtorrent::storage_mode_allocate;
	tp.flags = add_torrent_params::flag_sequential_download;		

	/*
	 * Main loop of waiting new content_ids and requesting new/updating exist torrents 
	 */
	while ( !exit_flag )
	{
		time(&curtime);

		pthread_mutex_lock(&cids_lock);

		for (pcid = cids.begin(); (pcid != cids.end()) && !exit_flag; ++pcid)
		{
//			$IFTRACE(trace, __TFAC__ "[#%d] %08X : -> GetTI: CID=%d, QI = '%.*s', state = %d", 
//				pcid->chan, pcid, pcid->cid, $ASC(&pcid->qi_ip), pcid->state);

			/* Is this CID context too old or in inactive state ? */
			if ( !pcid->state || (pcid->tstamp < (curtime - keep)) )
			{
				$IFTRACE(trace, __TFAC__ "[#%d] %08X Remove CID=%d has not been updated for the past %d seconds, state = %d",
					pcid->chan, pcid, pcid->cid, keep, pcid->state);				

				_stmqr$shut(pcid->chan);
				cids.erase(pcid);

				pcid = cids.begin();	/* It's not a best solution but ... */

				continue;
			}

			/* If channel is 0 - connect and login at QI server */
			if ( !pcid->chan )
			{
				if ( qi_auth(&(*pcid)) != STS$K_SUCCESS )
				{
					$LOG(STS$K_ERROR, "Authentication to QI failed");				

					_stmqr$shut(pcid->chan);
					pcid->chan = 0;

					continue;
				}
				else if ( start_cid(pcid->chan, pcid->cid) != STS$K_SUCCESS )
				{
					$LOG(STS$K_INFO, "[#%d] Error Start CID=%d.", pcid->chan, pcid->cid);

					_stmqr$shut(pcid->chan);
					pcid->chan = 0;

					continue;
				}
			}

			pdu.len = tilen = 0;
			pdu.code = STMQR$REQ_GETI;

			if ( !(1 & (status = _stmqr$send_pdu(pcid->chan, &pdu)))
				|| !(1 & (status = _stmqr$read_pdu(pcid->chan, &pdu, sizeof(pdu)))) )
			{
				_stmqr$shut(pcid->chan);
				pcid->chan = 0;

				continue;
			}

			status = _stmqr$pdu2ile(&pdu, in);

			$IFTRACE(trace & pdu.code, __TFAC__ "Answer: code = %08x, ti [0:%u] = '%.*s' ...", pdu.code, tilen , $MIN(tilen, 32), ti);			

			/* Do not trying to add empty torrent */
			if ( !tilen )
				continue;

			time(&pcid->tstamp);
		
			/* Trying to add new torrent to libTorrent session */
			tp.ti = new torrent_info(ti, tilen, ec);
			th = s.add_torrent(tp, ec);			

			if ( ec.value() != 0 )
			{
				$LOG(STS$K_ERROR, "Error while adding torrent to libTorrent session : %s", ec.message().c_str());
				continue;
			}

			th.set_sequential_download(true);
		}

		if ( !exit_flag )
		{
			if ( status = clock_gettime(CLOCK_MONOTONIC, &stime) )
				$LOG(STS$K_FATAL, "clock_gettime() -> %d", status);

			__starlet$add_time(&stime, &delta, &etime);

			status = pthread_cond_timedwait(&cids_sign, &cids_lock, &etime);
		}
			
		pthread_mutex_unlock(&cids_lock);

		if ( !exit_flag && status && (status != ETIMEDOUT) )
			status = $LOG(STS$K_ERROR, "pthread_cond_timedwait() -> %d", errno);
	}
		
	exit_flag = $LOG(STS$K_INFO, "Downloader thread was stopped, exit_flag = %d, status = %d", exit_flag, status);	
	return NULL;
}


/*
 * Main function - parse command line arguments and start STM-Downloader
 */
int main(int argc, char* argv[])
{
struct sigaction act;		/* Struct for redefine signal handler   */
pthread_t	dwnldr_tid,	/* Downloader thread			*/
		pipe_tid;
std::deque<alert*> alerts;
time_t	lasttime = 0, nowtime = 0;

	/*
	 * Process command line arguments
	 */
	__starlet$getparams(argc, argv, optstbl);
	__starlet$showparams(optstbl);

	/*
	 * Register own signal handler for receiving SIGUSR1 signal form STM-Hypervisor
	 *  Use the sa_sigaction field because the handles has two additional parameters
	 *  The SA_SIGINFO flag tells sigaction() to use the sa_sigaction field, not sa_handler
	 *  The SA_RESTART flag tells sigaction() to recall interrupted system call after process signal
	 */
	memset(&act, 0, sizeof(act));
	act.sa_sigaction = &signal_handler;
	act.sa_flags = SA_SIGINFO | SA_RESTART;
	if ( sigaction(SIGUSR1, &act, NULL) == -1 )
		return $LOG(STS$K_FATAL, "Registering signal handler failure -> %d", errno);

	$TRACE(__TFAC__ "Signal handler registered");

	/*
	 * Open named pipe for get new content_ids
	 */
	//if ( (pipe_fd = open($ASCPTR(&pipe_name), O_RDONLY | O_NONBLOCK)) == -1 )
	//	return $LOG(STS$K_FATAL, "Cannot open Named pipe  '%.*s' -> %d", $ASC(&pipe_name), errno);

	//$TRACE(__TFAC__ "Named pipe '%s' is opened", $ASCPTR(&pipe_name));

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
	settings.announce_to_all_trackers = true;
	settings.announce_to_all_tiers = true;
	settings.torrent_connect_boost = 32;

	settings.upload_rate_limit = settings.download_rate_limit = 0;
	settings.local_upload_rate_limit = settings.local_download_rate_limit = 0;
	settings.rate_limit_utp = false;

	settings.user_agent = "StarLet TV win32 Peer-Agent/X.01/built at " __DATE__ " " __TIME__ ;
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
	settings.active_seeds = 16;

	settings.upnp_ignore_nonrouters = false;	 

	s.set_settings(settings);

	/*
	 * Launch thread which receive content_ids from pipe
	 */
	if ( pthread_create(&pipe_tid, NULL, read_pipe, NULL) )
		return $LOG(STS$K_FATAL, "Starting pipe thread failure -> %d", errno);

	/*
	 * Launch downloader main function thread
	 */
	if ( pthread_create(&dwnldr_tid, NULL, downloader, NULL) )
		return $LOG(STS$K_FATAL, "Starting downloader failure -> %d", errno);

	/*
	 * Display diagnostic and remove old files
	 */
	while ( !exit_flag )
	{	
		/*
		** We don't want to calling follows routines too frequently ...
		*/
		if ( (time(&nowtime) - 3) > lasttime )
		{
			lasttime = nowtime;
			purge_torrents();
			purge_files();
		}

		/*
		 * Display alerts ...
		 */	
		alerts.clear();
		s.wait_for_alert(libtorrent::time_duration(7000));
		s.pop_alerts(&alerts);

		for (std::deque<alert*>::iterator a = alerts.begin(); (a != alerts.end()) && !exit_flag; ++a)
		{
			switch( (*a)->type() )
			{				
				case	651:	//torrent_finished					
				case	717:
				case	733:
				case	1308:
				case	1392:	//lsd_peer_alert: 1392
				case	614:	//peer_disconnected_alert:
				case	598:	//peer_connect_alert:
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

	/*
	 *  Wait threads...
	 */
	pthread_join(pipe_tid, NULL);
	pthread_join(dwnldr_tid, NULL);

	/*
	 * Clean all resources
	 */	
	close(pipe_fd);
	remove($ASCPTR(&pipe_name));
	s.abort();
	s.~session();

	return STS$K_SUCCESS;
}
