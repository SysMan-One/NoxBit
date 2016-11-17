#define	__MODULE__	"STM-Spreading"

/*
*++
*
*  Environment: Unix
*
*  Abstract: Streaming-System project
*
*  Description: A command line utility to performs bulk and fast transfering (.dat *.torrent) files over TCP/IP to remote
*	STM-Spreading instance.
*
*  Author: Ruslan R. Laishev
*
*  Environment: *ix-ish ...
*
*  Creation date: 19-MAY-2016
*
*  Nuts & Bolts:
*	inotify_init () -> 24 EMFILE, Too many open files
*	$ sysctl fs.inotify.max_user_instances
*	$ sysctl -w fs.inotify.max_user_instances=8192
*
*  Modification history:
*	11-AUG-2016	RRL	Added CRC32 computation and checking;
*				resolved an existen file overwritting.
*	21-SEP-2016	RRL	Improving error handling, added some more diagnostic messages, reduced logging (replaced by tracing).
*	22-SEP-2016	RRL	Cleanuping from unused stuff, fixed a logic bug with overriding has been set exit_flag.
*	11-NOV-2016	RRL	Fixed bug with send errno = 115 has been caused by incorrect state of the socket (is in NONBLOCK).
*	14-NOV-2016	RRL	Chage a logic to allow COLLECTOR and EMITER works simultaneously;
*				removed unused /RETRY CLI option;
*				added handling SIGPIPE
*
*
*--
*/

#include	<stdio.h>
#include	<stdlib.h>
#include	<time.h>
#include	<string.h>

#include	<arpa/inet.h>
#include	<netinet/in.h>
#include	<sys/types.h>
#include	<sys/socket.h>
#include	<netdb.h>
#include	<pthread.h>
#include	<errno.h>
#include	<fcntl.h>
#include	<dirent.h>
#include	<unistd.h>
#include	<openssl/sha.h>
#include	<sys/stat.h>
#include	<sys/inotify.h>
#include	<time.h>
#include	<poll.h>
#include	<signal.h>


#ifndef	WIN32
#pragma GCC diagnostic push
#pragma GCC diagnostic ignored  "-Wparentheses"
#pragma GCC diagnostic ignored  "-Wformat"
#pragma GCC diagnostic ignored  "-Wpointer-sign"
#pragma GCC diagnostic ignored  "-Wsign-compare"
#pragma GCC diagnostic ignored  "-Wimplicit-function-declaration"
#endif


#define		_DEBUG		/* Turn ON additional debuging output of the $LOG	*/
#define		__TRACE__	/* Enable $TRACE facility macro				*/
#define		__FAC__	"STM-Spreading"
#define		__TFAC__	__FAC__ ": "

#include	"StarLet.h"	/* StarLet$Utils ...					*/

/*
 * Globals
 */
const int on = 1;
const mode_t dirprot = (__S_IREAD |__S_IWRITE |__S_IEXEC) | ((__S_IREAD |__S_IEXEC) >> 3) | ((__S_IREAD |__S_IEXEC) >> 6),
	fileprot =  (__S_IREAD |__S_IWRITE) | (__S_IREAD >> 3) | (__S_IREAD >> 6) ;

volatile int	exit_flag = 0;		/* Global flag supposed to set when need to stop process correctly*/

const char usagetext [] = "\
STM-Spreading - StarLet File Transfer Facility\n\n\
Emiter:		$ STM-Spreading	/emiter - Start monitoring source directory and replicate files. \n\
		/source=<filepath> - Source file path , wildcars is allowed. Examples :\n\
			/var/cache/noxbit/*---*.*\n\
		/target=<proto://IP:port\n\
			tcp://172.16.1.24:8889\n\
\n\
		/retry=<number> - a number of retries to send file,[3]\n\
		/interval=<seconds> - a retry interval,[3]\n\
\n\
Collector:	$ STM-Spreading	/collector\n\
		/bind=<local_IP:port>\n\
		/dest=<path>\n\
\n\
\n\
		/iotmo=<seconds> - network I/O timeout,[3] \n\
		/logfile - a log file name\n\
		/logsize - a log file size limit\n\
		/detach - start as detached process\n\
\n\n\n\
Example of using:\n\
./STM-Spreading /collector /top=/var/cache/noxbit /bind=0.0.0.0:8889 /keep=13 /detach\n\
\n\n\
./STM-Spreading /emiter /source=/var/cache/noxbit/*---*.* /target=tcp://185.74.220.78:8889\n\
\n\n\
Use Control+C or kill <pid> to shutdown the process upon all threads did works.\n";

int	usage	(void)
{
	fputs (usagetext, stdout);
	fflush (stdout);

	return	STS$K_INFO;
}

/*
 * Global configuration parameters
 */
ASC		source = {$ASCINI("/var/cache/noxbit/*---*.torrent")},
		target = {$ASCINI("tcp://127.0.0.1:8889")},
		locbind = {$ASCINI("0.0.0.0:8889")},
		dest = {$ASCINI("/var/cache/noxbit/")},
		logfile = {0};

unsigned	trace = 0, emiter = 0, collector = 0, iotmo = 5,
		keep = 12, detach = 0, logsize = 0;

OPTS	optstbl [] = {
	{$ASCINI("config"),	NULL,		0,			OPTS$K_CONF},
	{$ASCINI("trace"),	&trace,		0,			OPTS$K_OPT},


	{$ASCINI("emiter"),	&emiter,	0,			OPTS$K_OPT},

	{$ASCINI("source"),	&source,	sizeof(source.sts),	OPTS$K_STR},
	{$ASCINI("target"),	&target,	sizeof(target.sts),	OPTS$K_STR},

	{$ASCINI("collector"),	&collector,	0,			OPTS$K_OPT},
	{$ASCINI("bind"),	&locbind,	sizeof(locbind.sts),	OPTS$K_STR},
	{$ASCINI("dest"),	&dest,		sizeof(dest.sts),	OPTS$K_STR},

	{$ASCINI("iotmo"),	&iotmo,		0,			OPTS$K_INT},
	{$ASCINI("logfile"),	&logfile,	sizeof(logfile.sts),	OPTS$K_STR},
	{$ASCINI("logsize"),	&logsize,	0,			OPTS$K_INT},

	{$ASCINI("detach"),	&detach,	0,			OPTS$K_OPT},

	OPTS_NULL
};


inline int	__setsockflag	(
		int	sd,
		int	flag
			)
{
int	status;

	if ( 0 > (status = fcntl(sd, F_GETFL, 0)) )
		return	$LOG(STS$K_FATAL, "fcntl(%d, F_GETFL) -> %d", sd, errno);

	if ( !(status & flag) )
		if ( 0 > (status = fcntl(sd, F_SETFL, status | flag)) )
			return	$LOG(STS$K_FATAL, "fcntl(%d, F_SETFL) -> %d", sd, errno);

	return	STS$K_SUCCESS;
}


inline int	__clrsockflag	(
		int	sd,
		int	flag
			)
{
int	status;

	if ( 0 > (status = fcntl(sd, F_GETFL, 0)) )
		return	$LOG(STS$K_FATAL, "fcntl(%d, F_GETFL) -> %d", sd, errno);

	if ( (status & flag) )
		if ( 0 > (status = fcntl(sd, F_SETFL, status  & (~flag))) )
			return	$LOG(STS$K_FATAL, "fcntl(%d, F_SETFL) -> %d", sd, errno);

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
char	buf[512], *cp;

	if ( !(emiter || collector) )
		return	$LOG(STS$K_ERROR, "Select STM-Spreading mode with /EMITER or/and /COLLECTOR!");

	if ( emiter )
		{
		if ( !$ASCLEN(&source) )
			return	$LOG(STS$K_ERROR, "Check /SOURCE option!");

		if ( !(cp = memchr ($ASCPTR(&source), __PATH_SEPARATOR, $ASCLEN(&source))) )
			return	$LOG(STS$K_ERROR, "Check /SOURCE value (mast be <path>/<filemask>!)");

		/*
		 * Check and add path separator at end of directory specification
		 */
		if ( target.sts[target.len - 1] != __PATH_SEPARATOR )
			{
			target.sts[target.len++] = __PATH_SEPARATOR;
			target.sts[target.len] = '\0';
			}

		/* tcp://172.16.1.24:8889 , udt4://172.16.1.24:8889 */
		if ( 3 > sscanf($ASCPTR(&target), "%[^:\n]://%[^:\n]:%[^/\n]/%[^\n]", buf, buf, buf, buf) )
			return	$LOG(STS$K_ERROR, "Illformed /TARGET='%.*s' option!", $ASC(&target));
		}

	iotmo	= 1000 * $RANGE(iotmo, 1, 5);

	if ( collector )
		{
		if ( !$ASCLEN(&locbind) )
			return	$LOG(STS$K_ERROR, "Check /BIND option!");

		/* 172.16.1.24:8889 */
		if ( 2 != sscanf($ASCPTR(&target), "%[^:\n]:%[^\n]", buf, buf) )
			return	$LOG(STS$K_ERROR, "Illformed /BIND='%.*s' option!", $ASC(&locbind));

		if ( !$ASCLEN(&dest) )
			return	$LOG(STS$K_ERROR, "Check /DEST option!");

		if ( dest.sts[dest.len - 1] != __PATH_SEPARATOR )
			{
			dest.sts[dest.len++] = __PATH_SEPARATOR;
			dest.sts[dest.len] = '\0';
			}
		}

	return	STS$K_SUCCESS;
}


inline	int	__shut	(
			int	chan
			)
{
	shutdown(chan, SHUT_RDWR);
	close(chan);

	return	STS$K_SUCCESS;
}




int	__connect	(
			int *	chan,
	struct sockaddr_in *	lsock,
		char	*	host,
		unsigned	port,
		unsigned	portend
			)
{
int	status, i, herror = 0;
struct hostent *hp = NULL, hpbuf = {0};
struct sockaddr_in rsock;
char	buf[2048];
struct pollfd pfd = {0, POLLIN | POLLOUT | POLLPRI, 0};

	/*
	 * If there is a port range has been defined by 'portend'
	 * try to connect() in loop ...
	 */
	if ( portend )
		{
		for ( i = $MIN(port, portend); i < $MAX(port, portend); i++ )
			if ( 1 & (status = __connect(chan, lsock, host, i, 0)) )
				return	status;
		}

	/*
	 * Initialize socket structure
	 */
	memset( &rsock, 0, sizeof(rsock) );
	rsock.sin_family = AF_INET;
	rsock.sin_port   = htons(port);

	if ( -1 !=  (status = inet_addr(host)) )
		rsock.sin_addr.s_addr = status;
	else if ( !(status = gethostbyname_r(host, &hpbuf, buf, sizeof(buf), &hp, &herror)) )
		rsock.sin_addr.s_addr = *((int *)hp->h_addr);
	else	return  $LOG(STS$K_ERROR, "Cannot convert '%s' to internal representative, status = %d, errno = %d, herror = %d",
			host, status, errno, herror);

	/*
	 * Create handle of socket
	 */
	if ( 0 > (pfd.fd = socket(AF_INET, SOCK_STREAM, 0)) )
		return	$LOG(STS$K_FATAL, "socket(AF_INET, SOCK_STREAM) -> %d", errno);

	if ( !(1 & __setsockflag (pfd.fd, O_NONBLOCK) ) )
		{
		close (pfd.fd);
		return	$LOG(STS$K_FATAL, "fcntl(%u) -> %d", pfd.fd, errno);
		}

	/*
	 * Try to connect a remote host
	 */
	for (i = 1; i < 13; i++)
		{
		$IFTRACE(trace, __TFAC__  "Connecting to %s (%s:%u) ...", host, inet_ntoa(rsock.sin_addr), port);

		if ( 0 > (status = connect(pfd.fd, (struct sockaddr *) &rsock, sizeof(struct sockaddr_in)))
			&& (errno != EINPROGRESS) )
			$LOG(STS$K_ERROR, "connect(%s:%u) -> status = %d, %d", inet_ntoa(rsock.sin_addr), port, status, errno);
		else	{
			/* Start waiting for establishing TCP-connection ... */
			if( 0 >  (status = poll(&pfd, 1, iotmo)) )
				$LOG(STS$K_ERROR, "poll(%d, POLLIN | POLLOUT | POLLPRI) -> status = %d, %d", pfd.fd, status, errno);
			else if ( (status == 1) && (pfd.revents == POLLOUT) )
				{
				//$IFTRACE(trace, __TFAC__  "status = %d, errno = %d, pfd.revents = %08x, POOLIN = %08x", status, errno, pfd.revents, POLLOUT);
				status = 0;
				break;
				}
			else	{
				status = $LOG(STS$K_ERROR, "Canceling connection request to %s (%s:%u) on timeout.", host, inet_ntoa(rsock.sin_addr), port);
				errno = ETIMEDOUT;
				}
			}

		if ( !hp )
			break;
		else if ( !hp->h_addr_list[i] )
			break;
		else if ( !(rsock.sin_addr.s_addr = *((int *)hp->h_addr_list[i])) )
			break;
		}

	/*
	 * Check result of establishing of TCP-connection
	 */
	if ( status )
		{
		close(pfd.fd);
		return STS$K_ERROR;
		}

	$IFTRACE(trace, __TFAC__  "[#%d] Connected to %s (%s:%u)", pfd.fd, host, inet_ntoa(rsock.sin_addr), port);

	status = sizeof(struct sockaddr);
	if ( getsockname (pfd.fd, (struct sockaddr*) lsock, &status) )
		 $LOG(STS$K_WARN, "getsockname(%d) -> %d", pfd.fd, errno);

	/*
	 * Reenforcing Blocking I/O
	 */
	if ( !(1 & __clrsockflag (pfd.fd, O_NONBLOCK) ) )
		{
		close (pfd.fd);
		return	$LOG(STS$K_FATAL, "fcntl(%u) -> %d", pfd.fd, errno);
		}

	*chan = pfd.fd;

	return	STS$K_SUCCESS;
}


int	__listener	(
		int	*	chan,
	struct sockaddr_in *	lsock
			)
{
	/*
	 * Create an TCP socket and checking that creation is success,
	 *	otherwise return bad status and save error code
	 */
	if ( ( *chan = socket(AF_INET, SOCK_STREAM, 0) ) == -1 )
		return $LOG(STS$K_FATAL, "socket() :  %s", strerror(errno));

	if ( setsockopt(*chan, SOL_SOCKET, SO_REUSEADDR, &on, sizeof(on)) == -1 )
		$LOG(STS$K_WARN, "setsockopt(%d, SO_REUSEADDR) : %s", *chan, strerror(errno));

	/*
	 * Trying to bind created TCP socket to specific port
	 *	if bind fails - save error code and return bad status
	 */
	if ( bind(*chan, (struct sockaddr *) lsock, sizeof(struct sockaddr)) == -1 )
		{
		close(*chan);
		return $LOG(STS$K_FATAL,"bind(%d, port = %d) : %s", *chan, ntohs(lsock->sin_port) , strerror(errno));
		}

	/*
	 * Switching socket to listening mode
	 */
	if( listen(*chan, 13) == -1 )
		{
		close(*chan);
		return $LOG(STS$K_FATAL, "listen(%d) : %s", *chan, strerror(errno));
		}

	return	STS$K_SUCCESS;
}


/**
 * @brief ___read_n_bytes - read n bytes from the network buffer, wait if not all data has been get
 *		but no more then 13 loops with specified timeout.
 *
 * @param sd	-	 Socket descriptor
 * @param tmo	-	A poll's timeout, milliseconds
 * @param buf	-	A buffer to accept data
 * @param bufsz	-	A number of bytes must be read
 *
 * @return
 *	Condition code, see STS$K_* constants.
 */
inline static int ___read_n_bytes
			(
			int	sd,
			int	tmo,
			void *	buf,
			int	bufsz
			)
{
int	status, retrycount, restbytes = bufsz;
struct pollfd pfd = {sd, POLLIN, 0};

	for ( retrycount = 13; bufsz && retrycount; )
		{
		/*
		 * We assume that sd has been  set to non-BLOCK mode, so try to get data from buffer
		 */
		if ( (status = recv(sd, buf, restbytes, 0)) == restbytes )
			return	STS$K_SUCCESS;
		else if ( (status < 0) && (errno != EAGAIN) )
			return	$LOG(STS$K_ERROR, "[#%d] recv() -> %d, requested %d octets, rest %d octets", sd, errno, bufsz, restbytes);
		else if ( status > 0 )
			{
			/*
			 * Adjust pointers & counters and jump to read from socket again
			 */
			restbytes -= status;
			buf	+= status;

			//$IFTRACE(trace, __TFAC__ "[#%d] recv() -> %d octets", sd, status);

			continue;
			}


		//$IFTRACE(trace, __TFAC__ "[#%d] recv() -> [%d/%d] octets,  errno = %d", sd, status, restbytes, errno);

		/*
		 * We don't read a requested number of byte, so we need to wait ...
		*/
		if( 0 >  (status = poll(&pfd, 1, tmo)) )
			return	$LOG(STS$K_ERROR, "[#%d] poll/select() -> %d, requested %d octets, rest %d octets", sd, errno, bufsz, restbytes);

		retrycount--;
		}


	return	$LOG(STS$K_ERROR, "[#%d] Did not get requested %d octets %d times, rest %d octets, errno = %d", sd, bufsz, 13, restbytes, errno);
}


#pragma	pack	(push)
#pragma	pack	(1)

struct	__sot {		/* Start-Of-Transfer	*/
	unsigned short	len;
	size_t		flen;
	unsigned char	namelen, name[MAXNAMLEN + 1];
};

struct	__eot {		/* End-Of-Transfer	*/
	unsigned short	len;
	int	status,
		csum;

};
#pragma	pack (pop)

int	wrk_collector	(int sd)
{
int	status, len = 0, fout, i;
char	buf[8192], *cp, destdir[MAXNAMLEN + 1];
struct	__sot	sot = {0};
struct	__eot	eot = {0};

	$IFTRACE(trace, __TFAC__  "[#%d] Start collector worker ...", sd);

	/*
	 * Set socket mode to non-BLOCKED mode to performs a timeout handling
	 */
	if ( !(1 & __setsockflag(sd, O_NONBLOCK)) )
		{
		__shut(sd);
		return	$LOG(STS$K_ERROR, "fcntl(%d, O_NONBLOCK) -> %d", sd, errno);
		}


	/* Retreive a Start-Of-Transfer	*/

	/* Read length of the header block */
	if ( !(1 & (status = ___read_n_bytes (sd, iotmo, &sot.len, 2))) )
		{
		__shut(sd);
		return	$LOG(STS$K_ERROR, "[#%d] Cannot get SOT's' length.", sd);
		}

	sot.len = ntohs(sot.len);

	/* Read header block */
	if ( !(1 & (status = ___read_n_bytes (sd, iotmo, &sot.flen, sot.len))) )
		{
		__shut(sd);
		return	$LOG(STS$K_ERROR, "[#%d] Cannot get SOT.", sd);
		}

	sot.flen = ntohl(sot.flen);

	$IFTRACE(trace, __TFAC__  "[#%d] accept emition request for '%.*s', %u octets", sd, sot.namelen, sot.name, sot.flen);

	memcpy(buf, $ASCPTR(&dest), len = $ASCLEN(&dest) );
	memcpy(buf + len, sot.name, sot.namelen);
	buf[len += sot.namelen] = '\0';

//	$LOG( STS$K_INFO, "[#%d] local file specification is '%s'", sd, buf);

	/*
	 * Extract pathname and try create directory
	 */
	if ( cp = strrchr (buf, __PATH_SEPARATOR) )
		{
		*cp = '\0';

		if ( mkdir (buf, dirprot) && (errno != EEXIST) )
			{
			__shut(sd);
			return	$LOG(STS$K_FATAL, "mkdir('%s') -> %d", buf, errno);
			}

		strncpy(destdir, buf, MAXNAMLEN);

		*cp =  __PATH_SEPARATOR;
		}

	/*
	* Create output file ...
	*/
	if ( 0 > (fout = open(buf, O_CREAT | O_WRONLY | O_EXCL, fileprot)) )
		{
		__shut(sd);
		return	$LOG(STS$K_ERROR, "open('%s') -> %d", buf, errno);
		}
	else	status = SS$_NORMAL;

	fchmod(fout, fileprot);

	/* Read block by block ... */
	for ( i = sot.flen / sizeof(buf); i && (status & 1); i-- )
		{
		if ( !(1 & (status = ___read_n_bytes (sd, iotmo, buf, sizeof(buf)))) )
			status = $LOG(STS$K_ERROR, "[#%d] read(%d octets) -> %d", sd, sizeof(buf), errno);
		else if ( sizeof(buf) != write (fout, buf, sizeof(buf)) )
			status = $LOG(STS$K_ERROR, "[#%d] write(%d octets) -> %d", sd, sizeof(buf), errno);

		eot.csum = __starlet$crc32c (eot.csum, buf, sizeof(buf));
		}

	if ( (status & 1) &&  (i = sot.flen % sizeof(buf)) )
		{
		if ( !(1 & (status = ___read_n_bytes (sd, iotmo, buf, i))) )
			status = $LOG(STS$K_ERROR, "[#%d] read(%d octets) -> %d", sd, i, errno);
		else if ( i != write (fout, buf, i) )
			status = $LOG(STS$K_ERROR, "[#%d] write(%d octets) -> %d", sd, i, errno);

		eot.csum = __starlet$crc32c (eot.csum, buf, i);
		}

	close (fout);

	/* From and send End-Of-Transfer */
	eot.len	= htons(sizeof(eot) - sizeof(eot.len) );
	eot.csum = htonl(eot.csum);
	eot.status = htonl(status);

	__clrsockflag (sd, O_NONBLOCK);

	if ( sizeof(eot)  != send(sd, &eot, sizeof(eot), 0 ) )
		status = $LOG(STS$K_ERROR, "[#%d] EOT, send(%d octets) -> %d", sd, sizeof(eot), errno);

	if ( !(1 & status) )
		$LOG( status, "[#%d] Error collecting: '%.*s' into '%s', %u octets, CRC32C=0x%08x.",
			sd, sot.namelen, sot.name, destdir, sot.flen, ntohl(eot.csum));
	else	$IFTRACE(trace, __TFAC__ "[#%d] End of collection: '%.*s' into '%s', %u octets, CRC32C=0x%08x.",
			sd, sot.namelen, sot.name, destdir, sot.flen, ntohl(eot.csum));

	__shut(sd);

	return	status;
}

int	th_collector	(void)
{
int	status, sd;
struct pollfd pfd = {0, POLLIN, 0};
struct sockaddr_in lsock, rsock;
pthread_t	ptid;
char	locip[128], port [32];
pthread_attr_t tattr;

	$LOG(STS$K_INFO, "Running collector listener thread ...");

	if ( 2 != sscanf($ASCPTR(&locbind), "%[^:\n]:%[^\n]", locip, port) )
		return	$LOG(STS$K_ERROR, "Illformed /BIND='%.*s' option!", $ASC(&locbind));

	lsock.sin_family = AF_INET;
	lsock.sin_addr.s_addr = inet_addr (locip);
	lsock.sin_port = (unsigned short) atoi(port);
	lsock.sin_port = htons(lsock.sin_port);

	if (!(1 & (status = __listener (&pfd.fd, &lsock))))
		return	status;

	$LOG(STS$K_INFO, "Start listening incomming connections on sd = %d, %s:%d ...",
		pfd.fd, inet_ntoa(lsock.sin_addr), ntohs(lsock.sin_port) );

	status = pthread_attr_init (&tattr);
	status = pthread_attr_setdetachstate (&tattr, PTHREAD_CREATE_DETACHED);

	while ( !exit_flag )
		{
		/*
		 * Wait for incoming connection requests ...
		 */
		if( 0 >  (status = poll(&pfd, 1, iotmo)) )
			{
			__shut(pfd.fd);
			return	$LOG(STS$K_ERROR, "poll(%d) -> %d", pfd.fd, errno);
			}
		else if ( !pfd.revents )
			continue;
		else if( !(pfd.revents & POLLIN) )
			{
			$LOG(STS$K_ERROR, "pool(%d) -> .revents = %08x", pfd.fd, pfd.revents);
			continue;
			}

		memset ( &rsock, 0, sizeof(rsock));
		/*
		 * Accept incoming connections requests
		 */
		status = sizeof(rsock);
		if ( ( sd = accept(pfd.fd, (struct sockaddr*)&rsock, &status) ) == -1 )
			$LOG(STS$K_FATAL, "accept (%d) -> %d", pfd.fd, errno);

		$IFTRACE(trace, __TFAC__  "Accept connection from %s:%d, sd = %d.",  inet_ntoa(rsock.sin_addr), ntohs(rsock.sin_port), sd);

		/*
		 * Start incomming connection listener ...
		 */
		if ( status = pthread_create(&ptid, &tattr, wrk_collector, sd))
			{
			$LOG(STS$K_FATAL, "pthread_create() -> %d", status);
			$LOG(STS$K_ERROR, "Cannot create processor thread for  %s:%d, sd = %d", inet_ntoa(rsock.sin_addr), ntohs(rsock.sin_port), sd);

			close(sd);
			}
		}

	return	$LOG(STS$K_INFO, "Stop collector listener thread.");
}

struct	wrk_emiter_arg	{
	char	srcpath[MAXNAMLEN + 1],
		srcfile[MAXNAMLEN + 1];
};

int	wrk_emiter	(struct wrk_emiter_arg *args)
{
int	status, len = 0, finp, i, sd;
unsigned int	csum = 0;
char	srcfspec[MAXNAMLEN], buf[8192], proto[32] = {0}, hostname[128] = {0}, port[32] = {0}, subdir[128] = {0}, *cp;
struct __sot	sot = {0};
struct __eot	eot = {0};
struct stat sb;
struct sockaddr_in rsock;

	/*
	 * Is srcfile is the .TORRENT file ? If so - make a .DAT file specification
	 * and send .DAT file before .TORRENT file
	 */
	if ( cp = strstr(args->srcfile, ".torrent") )
		{
		struct wrk_emiter_arg * args_dat;

		if ( !(args_dat = calloc(1, sizeof(struct wrk_emiter_arg))))
			return $LOG(STS$K_FATAL, "Cannot allocate a memory for Emiter argument block, errno = %d.", errno);

		memcpy(args_dat->srcpath, args->srcpath, sizeof(args->srcpath));
		len = cp - args->srcfile;
		memcpy(args_dat->srcfile, args->srcfile, len);
		args_dat->srcfile[len] = '\0';
		strcat(args_dat->srcfile, ".dat");

		if ( !(1 & (status = wrk_emiter (args_dat))) )
			{
			free(args);
			return	status;
			}
		}

	sprintf(srcfspec, "%s" __PATH_SEPARATOR_S "%s", args->srcpath, args->srcfile);

	if ( stat(srcfspec, &sb) )
		{
		free(args);
		return $LOG(STS$K_ERROR, "stat('%s') -> %d", srcfspec, errno);
		}

	$IFTRACE(trace, __TFAC__  "Start emition of '%s" __PATH_SEPARATOR_S "%s' -> '%.*s/%s', %d octets",
			args->srcpath, args->srcfile, $ASC(&target), args->srcfile, sb.st_size);

	/* tcp://172.16.1.24:8889/ , udt4://172.16.1.24:8889/spool/  */
	if ( 3 > sscanf($ASCPTR(&target), "%[^:\n]://%[^:\n]:%[^/\n]/%[^\n]", proto, hostname, port, subdir) )
		{
		free(args);
		return	$LOG(STS$K_ERROR, "Illformed /TARGET='%.*s' option!", $ASC(&target));
		}

	if ( !(1 & (status = __connect (&sd, &rsock, hostname, atoi(port), 0))) )
		{
		free(args);
		return	$LOG(STS$K_ERROR,"__connect (%s:%s) -> %d", hostname, port, errno);
		}


	if ( 0 > (finp = open(srcfspec,  O_RDONLY, 0)) )
		{
		__shut(sd);
		free(args);
		return	$LOG(STS$K_ERROR, "open('%s') -> %d", srcfspec, errno);
		}



	/*
	 * Set socket mode to BLOCKED mode
	 */
	if ( !( 1 & __clrsockflag (sd, O_NONBLOCK)) )
		$LOG(STS$K_ERROR, "[#%d] fcntl(%d, O_NONBLOCK) -> %d", sd, errno);

	/*
	 * Form and send a prolog Start-Of-Transfer block
	 */
	sot.flen = htonl(sb.st_size);
	sot.namelen = (unsigned char) sprintf(sot.name, "%s%s", subdir, args->srcfile);
	sot.len = sizeof(sot.flen) + sizeof(sot.namelen) + sot.namelen;

	len = sot.len + sizeof(sot.len);
	sot.len = htons(sot.len);

	if ( len  != send(sd, (void *) (&sot), len, 0 ) )
		status = $LOG(STS$K_ERROR, "[#%d] SOT, send(%d octets) -> %d", sd, len, errno);
	else	status = SS$_NORMAL;

	/* Read/Send block by block ... */
	for ( i = sb.st_size / sizeof(buf); i && (status & 1); i-- )
		{
		if ( sizeof(buf) != read(finp, buf, sizeof(buf)) )
			status = $LOG(STS$K_ERROR, "[#%d] read('%s') -> %d, errno = %d", sd, srcfspec, status, errno);
		else if ( sizeof(buf) !=  (status = send(sd, buf, sizeof(buf), 0 )) )
			status = $LOG(STS$K_ERROR, "[#%d] send(%d octets) -> %d, errno = %d", sd, sizeof(buf), status, errno);
		else	status = SS$_NORMAL;

		csum = __starlet$crc32c (csum, buf, sizeof(buf));
		}

	if ( (status & 1) && (i = sb.st_size % sizeof(buf)) )
		{
		if ( i != (status = read(finp, buf, i)) )
			$LOG(STS$K_ERROR, "[#%d] read('%s') -> %d, errno = %d", sd, srcfspec, status, errno);
		else if ( (status = send(sd, buf, i, 0 )) != i )
			$LOG(STS$K_ERROR, "[#%d] send( %d octets) -> %d, errno = %d", sd, i, status, errno);

		csum = __starlet$crc32c (csum, buf, i);
		}

	close (finp);

	/* Set socket mode to non-BLOCKED mode to performs a timeout handling */
	if ( !( 1 & __setsockflag (sd, O_NONBLOCK)) )
		$LOG(STS$K_ERROR, "fcntl(%d, O_NONBLOCK) -> %d", sd, errno);

	/* Waiting for final End-Of-Transfer from remote site */
	if ( !(1 & (status = ___read_n_bytes (sd, iotmo, &eot, sizeof(eot.len)))) )
		status = $LOG(STS$K_ERROR, "[#%d] EOT, read(%d octets) -> %d", sd, sizeof(status), errno);
	else	{
		eot.len = ntohs(eot.len);

		if ( !(1 & (status = ___read_n_bytes (sd, iotmo, &eot.status, eot.len))) )
			status = $LOG(STS$K_ERROR, "[#%d] EOT, read(%d octets) -> %d, errno = %d", sd, sizeof(status), status, errno);
		else if ( ! (1 & (ntohl(eot.status))) )
			status = $LOG(STS$K_ERROR, "[#%d] Collector site reported error condition = 0x%08x", sd, ntohl(eot.status));
		else if ( ntohl(eot.csum) != csum )
			status = $LOG(STS$K_ERROR, "[#%d] CRC32C Check error, local = 0x%08x != remote 0x%08x", sd, csum, ntohl(eot.csum));
		}

	if ( !(1 & status) )
		$LOG(status, "[#%d] End of emition: '%s" __PATH_SEPARATOR_S "%s' -> '%.*s%s' %d octets, CRC32C=0x%08x, status = 0x%08x.",
			sd, args->srcpath, args->srcfile, $ASC(&target), args->srcfile, sb.st_size, csum, ntohl(eot.status));
	else	$IFTRACE(trace, __TFAC__  "[#%d] End of emition: '%s" __PATH_SEPARATOR_S "%s' -> '%.*s%s' %d octets, CRC32C=0x%08x, status = 0x%08x.",
		sd, args->srcpath, args->srcfile, $ASC(&target), args->srcfile, sb.st_size, csum, ntohl(eot.status));

	__shut(sd);
	free(args);

	return	status;
}

int	th_emiter	(void)
{
int	status, wd, i, subdirlen = 0;
char buf [1024 + sizeof(struct inotify_event) + NAME_MAX + 1 ];
struct inotify_event *event = (struct inotify_event *) &buf;
struct pollfd pfd = {0, POLLIN, 0};
char	subdir[MAXNAMLEN], fspec[MAXNAMLEN], *cp;
pthread_t wetid = {0};
struct wrk_emiter_arg *args;
pthread_attr_t tattr;

	$LOG (STS$K_INFO, "Starting emiter scanner thread ...");

	status = pthread_attr_init (&tattr);
	status = pthread_attr_setdetachstate (&tattr, PTHREAD_CREATE_DETACHED);
	//pthread_attr_setstacksize(&tattr, 64000);

	/*
	 * Split 'source' to directory and file parts
	 */
	if ( !(cp = memrchr ($ASCPTR(&source), __PATH_SEPARATOR, $ASCLEN(&source))) )
		return exit_flag = $LOG(STS$K_FATAL, "Cannot split '%.*s' to path and file parts.", $ASC(&source));

	*cp = '\0';
	strcpy(subdir, $ASCPTR(&source));
	subdirlen = $MIN(MAXNAMLEN, (cp - $ASCPTR(&source)));

	cp++;
	strcpy(fspec, cp);

	$LOG (STS$K_INFO, "Scanning '%.*s' for '%s' ...", subdirlen, subdir, fspec);

	/*
	 * File monitoring initialization
	 */
	if ( 0 > (pfd.fd = inotify_init()) )
		return	exit_flag = $LOG(STS$K_FATAL, "inotify_init() -> %d", errno);
	else  if ( 0 > (wd = inotify_add_watch(pfd.fd, subdir, IN_CLOSE_WRITE)) )
		return	exit_flag = $LOG(STS$K_FATAL, "inotify_add_watch() -> %d", errno);
	else if ( 0 > fcntl(pfd.fd, F_SETFL, O_NONBLOCK) )
		return	exit_flag = $LOG(STS$K_ERROR, "fcntl(O_NONBLOCK) -> %d", errno);

	/*
	 * Now we wait for file creation events and process only new files
	 */
	while ( !exit_flag )
		{
		/*
		 * If it is not first loop, then we start monitoring for file events;
		 * at the time we catch a fact of event, and we ignoring a file name in the event
		 */
		if( 0 >  (status = poll(&pfd, 1, 13 * 1000)) )
			{
			$LOG(STS$K_ERROR, "poll(%d) -> %d", pfd.fd, errno);
			continue;
			}


		if( !(pfd.revents & POLLIN) )
			continue;

		/*
		 * Read event's information into the bufer
		 */
		while ( 0 < (status = read(pfd.fd, buf, sizeof(buf))) )
			{
			event = (struct inotify_event *) &buf;

			if ( status != (event->len + sizeof(struct inotify_event)) )
				$IFTRACE(trace, __TFAC__  "read(pfd.fd) -> %d octets, event.len = %d", status, event->len);

			for ( i = 0, event = (struct inotify_event *) &buf;
				(char *) event < (buf + status);
				event = (struct inotify_event *) (((char *) event) + event->len + sizeof(struct inotify_event)), i++ )
				{
				if ( !__starlet$pattern_match (event->name, fspec) )
					continue;

				if ( !(args = calloc(1, sizeof(struct wrk_emiter_arg))))
					exit_flag = $LOG(STS$K_FATAL, "Cannot allocate a memory for Emiter's' argument block, errno = %d.", errno);
				else	{
					memcpy(args->srcfile, event->name, $MIN(MAXNAMLEN, event->len));
					memcpy(args->srcpath, subdir, subdirlen);

					if ( status = pthread_create(&wetid, &tattr, wrk_emiter, args ))
						exit_flag = $LOG(STS$K_FATAL, "pthread_create(%s) -> %d, errno = %d", "wrk_emiter", status, errno);
					}
				}
			}
		}

	/*
	 * Something went wrong ... set global exit_flag !!!
	 */
	$LOG(STS$K_INFO, "Stop emiter thread: status = %d, exit_flag = %d.", status, exit_flag);
	return	exit_flag = exit_flag ? exit_flag : status;
}


void	sig_handler (int signo)
{
static	unsigned signalcounts = 0;

	if ( signo == SIGUSR1 )
		{
		$LOG(STS$K_INFO, "Set /TRACE=%s", (trace != trace) ? "ON" : "OFF");
		return;
		}
	else if ( (signo == SIGTERM) || (signo == SIGINT) || (signo == SIGSEGV) || (signo == SIGPIPE) )
		exit_flag = $LOG(STS$K_INFO, "Get the %d/%x (%s) signal, set exit_flag!", signo, signo, strsignal(signo));
	else	$LOG(STS$K_INFO, "Get the %d/%x (%s) signal, set exit_flag!", signo, signo, strsignal(signo));

	if ( ++signalcounts > 13 )
		exit(0);
}



int	main	(int argc, char *argv[])
{
int	status;
pthread_t etid, ctid;
pid_t pid = 0, sid = 0;

	$LOG(STS$K_INFO, "Starting ... (built  at "__DATE__ " " __TIME__ " with CC " __VERSION__ ")");

	/*
	 * Process configuration options from stdin or from given file
	*/
	if ( !(1 & (status = __starlet$getparams(argc, argv, optstbl))) )
		return	status;

	/*
	 * Check for presence mandatory parameters, validate & compute run params
	 */
	if ( ! (1 & (status = chkparams())) )
		{
		usage();
		return	status;
		}

	if ( $ASCLEN(&logfile) )
		__starlet$setlogfile($ASCPTR(&logfile));

	__starlet$showparams(optstbl);

	if ( detach )
		{
		/*
		 * Detach current process ...
		 */
		if ( 0 > (pid = fork()) )
			return	status = $LOG(STS$K_FATAL, "fork() -> %d", errno);
		else	if ( pid )
			return	status = $LOG(STS$K_SUCCESS, "Process created with PID=%d.", pid);


		umask(0);

		if ( 0 > (sid = setsid()) )
			$LOG(STS$K_FATAL, "setsid() -> %d", errno);

		// Close stdin. stdout and stderr
		close(STDIN_FILENO);
		close(STDOUT_FILENO);
		close(STDERR_FILENO);

		$LOG(STS$K_SUCCESS, "Started in detached mode SID=%d.", sid);
		}

	/*
	 * Establishing signals handlers
	 */
	if ( (signal(SIGPIPE, sig_handler)) == SIG_ERR )
		$LOG(STS$K_ERROR, "Error establishing singal's handler, error = %d", errno);
	if ( (signal(SIGTERM, sig_handler)) == SIG_ERR )
		$LOG(STS$K_ERROR, "Error establishing singal's handler, error = %d", errno);
	if ( ( signal(SIGINT, sig_handler)) == SIG_ERR )
		$LOG(STS$K_ERROR, "Error establishing singal's handler, error = %d", errno);
	if ( (signal(SIGUSR1, sig_handler)) == SIG_ERR )
		$LOG(STS$K_ERROR, "Error establishing singal's handler, error = %d", errno);

	if ( collector )
		{
		/* Create  <top> directory */
		if ( mkdir ($ASCPTR(&dest), S_IRWXU | S_IRWXG | S_IRWXO ) && (errno != EEXIST) )
			return	$LOG(STS$K_FATAL, "mkdir('%.*s') -> %d", $ASC(&dest), errno);

		if ( status = pthread_create(&ctid, 0, th_collector, 0 ))
			return	$LOG(STS$K_FATAL, "pthread_create(%s) -> %d", "collector", status);
		}

	if ( emiter )
		if ( status = pthread_create(&etid, 0, th_emiter, 0 ))
			return	$LOG(STS$K_FATAL, "pthread_create(%s) -> %d", "emiter", status);

	/*
	 */
	while ( !exit_flag )
		{
		for (status = 7; status = sleep(status); );

		__starlet$rewindlogfile(logsize);
		}

	$LOG(STS$K_INFO, "Stopping ...");

	/*
	 * Wait for exiting threads ...
	 */
	if ( emiter && (status = pthread_join (etid, NULL)) )
		$LOG(STS$K_ERROR, "pthread_join() -> %d", status);

	if ( collector && (status = pthread_join (ctid, NULL)) )
		$LOG(STS$K_ERROR, "pthread_join() -> %d", status);

	return	$LOG(STS$K_INFO, "Program stop.");
}
