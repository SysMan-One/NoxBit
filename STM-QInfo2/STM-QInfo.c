#define	__MODULE__	"STM-QINFO"

/*
*++
*
*  Environment: Unix, OpenVMS, Windows
*
*  Abstract: Streaming-System project
*
*  Description: This module contains set of routines to implement STM Query Info application level
*	protocol. It's supposed to be used between client/side and server/side  ...
*	This API hide network level and data encoding/decoding and data encapsulation/decapsulation procedures
*	to simplify build interoperation of client-server.
*
*	{TBS}
*
*
*  Author: Ruslan R. Laishev
*
*  Environment: M$ Windoze and other *ix-ish ...
*
*  Creation date: 15-DEC-2015
*
*  Modification history:
*	30-MAR-2016	RRL	Redesign routines.
*	 6-APR-2016	RRL	Fixed bug in the _stmqr$connect() with socket descriptors exhousting
*				if connect() fail.
*	 8-APR-2016	RRL	Fixed possible memory leak in the _stmqr$read_pdu(),
*				added to _stmqr$connect() an ability of the connect to port range.
*	20-APR-2016	RRL	Rewrote some PDU's manipulation routines to use staticaly allocated buffers.
*	26-APR-2016	RRL	Some changes to compiling under Windoze.
*	27-APR-2016	RRL	Fixed a bug with using non-reenterant gethostbyname () in the _stmqr$connect ().
*	 5-MAY-2016	RRL	Fixed compilation problem in the _stmqr$connect () under Windoze.
*	 2-AUG-2016	RRL	Some cosmetic changes to prevent warning compilation under Win32;
*				fixed incorrect loop's condition in the __read_n_byte() and error handling under Win32;
*	15-NOV-2016	RRL	Changed POSIX-branch stmqr$connect () to using I/O connect's timeout and replacing gethostbyname() shit
*				with getaddrinfo() shit.
*	24-NOV-2016	RRL	Reduced a number of diagnostic messages.
*	22-DEC-2016	RRL	Fixed incorrect call in the _stmqr$connect (); removed has been commented stuff;
*				added some logging in the _stmqr$connect ();
*	26-DEC-2016	RRL	Added explicite set/clear Non-Blocking IO mode in the _stmqr$read/send routines.
*	10-JAN-2017	RRL	Improved error handling in the _stmqr$connect ().
*	26-JAN-2017	RRL	Improved error handling to close connection in case of "Got PDU with unrecognized .code = 0, .len = 0"
*	10-FEB-2017	RRL	Correct diagnostic messages.
*
*	17-FEB-2017	RRL	Recoded ___read_n_bytes () to exclude using socket in NONBLOCK mode,
*				changed logic to handling I/O timeout;
*
*	18-FEB-2017	RRL	Fixed incorrect poll's timeout in the ___read_n_bytes()
*
*	 4-MAR-2017	RRL	Removed a 'retry count' logic in the ___read_n_bytes();
*
*	11-APR-2017	RRL	Improved socket/select error handling to fixing a consuming CPU after droping of
*				TCP-connection with the QI server.
*
*	17-MAY-2017	RRL	Cosmetic changes to allow compiling under C++.
*
*	25-MAY-2017	RRL	Fixed error handling in ___read_n_bytes ();
*
*	30-MAY-2017	RRL	Fixed ___read_n_bytes () : treate status == 0 is returned by recv() as "remote peer shutdown connection".
*
*	 5-JUN-2017	RRL	Added handling of break poll() by  EINTR in the ___read_n_bytes ();
*
*	 6-JUN-2017	RRL	Refactoring error handling of the recv() in the ___read_n_bytes ();
*
*	19-JUL-2017	RRL	Replaced inet_ntoa() with inet_ntop() in the PIOSIX branch of the code.
*--
*/

#include	<stdlib.h>
#include	<string.h>
#include        <stdio.h>
#include	<errno.h>

#if WIN32
	#include	<WinSock2.h>

	#define		errno	WSAGetLastError()

	#ifdef	_DEBUG
		#define __TRACE__	1
	#endif
#else
	#include	<arpa/inet.h>
	#include	<netinet/in.h>
	#include	<sys/types.h>
	#include	<sys/socket.h>
	#include	<netdb.h>
	#include	<fcntl.h>
	#include	<unistd.h>
	#include	<time.h>
	#include	<poll.h>
	#include	<pthread.h>

	extern int	h_errno;
#endif


#include	<openssl/sha.h>

#ifndef	WIN32
#pragma GCC diagnostic push
#pragma GCC diagnostic ignored  "-Wparentheses"
#pragma GCC diagnostic ignored  "-Wformat"
#pragma GCC diagnostic ignored  "-Wpointer-sign"
#pragma GCC diagnostic ignored  "-Wsign-compare"
#pragma GCC diagnostic ignored  "-Wimplicit-function-declaration"
#endif


#define		__FAC__	"STMQIR"	/* Enable empty FAC prefix	*/
#define		__TFAC__ __FAC__ ": "	/* Special prefix for $TRACE	*/
#include	"StarLet.h"		/* Trace and logging utils	*/
#include	"STM-QInfo.h"


static const int on	= 1, off = 0,
		iotmo	= 23;		/* network I/O timeout		*/


extern	int	trace;

#ifndef		WIN32

static inline int	__set_nonbio_flag	(
		int	sd,
		int	flag
			)
{
int	status;

	if ( 0 > (status = fcntl(sd, F_GETFL, 0)) )
		return	$LOG(STS$K_FATAL, "fcntl(%d, F_GETFL) -> %d, errno = %d", sd, status, errno);

	if ( flag && !(status & O_NONBLOCK) )
		{
		if ( 0 > (status = fcntl(sd, F_SETFL, status | O_NONBLOCK)) )
			return	$LOG(STS$K_FATAL, "fcntl(%d, F_SETFL, 0x%08x) -> %d, errno = %d", sd, errno, status | flag, errno);
		}
	else if ( !flag && (status & O_NONBLOCK) )
		{
		if ( 0 > (status = fcntl(sd, F_SETFL, status & (~O_NONBLOCK))) )
			return	$LOG(STS$K_FATAL, "fcntl(%d, F_SETFL, 0x%08x) -> %d, errno = %d", sd, errno, status & (~O_NONBLOCK), errno );
		}

	return	STS$K_SUCCESS;
}


static void *	__get_in_addr(struct sockaddr *sa)
{
	if (sa->sa_family == AF_INET)
		return &(((struct sockaddr_in*)sa)->sin_addr);

	return &(((struct sockaddr_in6*)sa)->sin6_addr);
}


/**
 * @brief _stmqr$connect - Initialize a context for network service, establish a connection
 *	to specified remote  address and port. If there is a 'portend' parameter is take place:
 *	then connect(host:port), connect(host:port+1) .... connect(host:portend).
 *
 * @param ctx	-	a created context , supposed to be used in all sequentive calls
 * @param host	-	A remote host IP address or name
 * @param port	-	A TCP port number
 * @param portend -	A highest TCP port number to try
 *
 * @return
 *	Condition code, see STS$K_* constants.
 */

int	_stmqr$connect	(
			int *	sd,
		char	*	host,
		unsigned	port,
		unsigned	portend
			)
{
int	status, i;
struct pollfd pfd = {0, POLLOUT, 0};
struct addrinfo hints, *adilist = NULL, *adip = NULL;
char	buf[512], service[32] = {0}, tmp[128];
struct	sockaddr_in	lsock;

	/*
	 * If there is a port range has been defined by 'portend'
	 * try to connect() in loop ...
	 */
	if ( portend )
		{
		for ( i = $MIN(port, portend); i < $MAX(port, portend); i++ )
			if ( 1 & (status  = _stmqr$connect(sd, host, i, 0)) )
				return	status;
		}

	/*
	 * Initialize socket structure
	 */
	memset(&hints, 0, sizeof (hints) );
	hints.ai_family = AF_UNSPEC;
	hints.ai_socktype = SOCK_STREAM;
	hints.ai_protocol = IPPROTO_TCP;

	sprintf(service, "%d", port);

	if ( status = getaddrinfo(host, service, &hints, &adilist) )
		return	$LOG(STS$K_ERROR, "Cannot resolve %s:%u, %s", host, port, gai_strerror(status));

	/*
	 * Create handle of socket
	 */
	if ( 0 > (pfd.fd = socket(AF_INET, SOCK_STREAM, 0)) )
		return	$LOG(STS$K_FATAL, "socket(AF_INET, SOCK_STREAM) -> %d", errno);

	if ( !( 1 & __set_nonbio_flag (pfd.fd, on)) )
		{
		close (pfd.fd);
		return	$LOG(STS$K_FATAL, "fcntl(%d) -> %d", pfd.fd, errno);
		}

	/*
	 * Try to connect to remote host
	 */
	for(adip = adilist; adip; adip = adip->ai_next)
		{
		inet_ntop(adip->ai_family, __get_in_addr((struct sockaddr *)adip->ai_addr), buf, sizeof (buf));

		$IFTRACE (trace, "[#%d] Connecting to %s (%s:%d) ...", pfd.fd, host, buf, port);

		if ( 0 > (status = connect(pfd.fd, adip->ai_addr, adip->ai_addrlen))
			&& (errno != EINPROGRESS) && (errno != EALREADY) )
			$LOG(STS$K_ERROR, "connect(%s:%d) -> sd = %d, errno = %d", buf , port, status, errno);
		else	{
			/* Start waiting for establishing TCP-connection ... */
			if( 0 >  (status = poll(&pfd, 1, iotmo * 1000)) )
				$LOG(STS$K_ERROR, "poll(%d, POLLIN | POLLOUT | POLLPRI) -> status = %d, %d", pfd.fd, status, errno);
			else if ( (status == 1) && (pfd.revents == POLLOUT) )
				{
				//$TRACE("status = %d, errno = %d, pfd.revents = %08x, POOLIN = %08x", status, errno, pfd.revents, POLLOUT);
				status = 0;
				break;
				}
			else	{
				$IFTRACE(trace, "sd=%d, status = %d, errno = %d, pfd.revents = %08x, POLLOUT = %08x",
					pfd.fd, status, errno, pfd.revents, POLLOUT);

				status = $LOG(STS$K_ERROR, "[#%d] Connection request to %s (%s:%d) timeout.", pfd.fd, host, buf, port);
				errno = ETIMEDOUT;
				}
			}
		}

	freeaddrinfo(adilist);

	/*
	 * Check result of establishing of TCP-connection
	 */
	if ( status )
		{
		close(pfd.fd);
		return STS$K_ERROR;
		}

	if ( !( 1 & __set_nonbio_flag (pfd.fd, off)) )
		{
		close (pfd.fd);
		return	$LOG(STS$K_FATAL, "fcntl(%u) -> %d", pfd.fd, errno);
		}

	i = sizeof(struct sockaddr);
	getsockname (pfd.fd, (struct sockaddr *) &lsock,  (socklen_t *) &i);

	$IFTRACE(trace, "[#%d] Connected to %s (%s:%d -> %s:%d)", pfd.fd, host,
		inet_ntop(AF_INET, &lsock.sin_addr, tmp, sizeof (tmp)), ntohs(lsock.sin_port), buf, port);

	*sd = pfd.fd;

	return	STS$K_SUCCESS;
}

#else		/* if WIN32	*/

inline int	__set_nonbio_flag
			(
			int	sd,
			int	flag
			)
{
int	status;

	if ( 0 > (status = ioctlsocket(sd, FIONBIO, (DWORD*) &flag)) )
		return	$LOG(STS$K_ERROR, "fcntl/ioctlsocket(%d, %s) -> %d",
				sd, status, flag ? "ON" : "OFF", errno);

	return	STS$K_SUCCESS;
}


/**
 * @brief _stmqr$connect - Initialize a context for network service, establish a connection
 *	to specified remote  address and port. If there is a 'portend' parameter is take place:
 *	then connect(host:port), connect(host:port+1) .... connect(host:portend).
 *
 * @param ctx	-	a created context , supposed to be used in all sequentive calls
 * @param lsock	-	A local socket structure filled by this routine
 * @param host	-	A remote host IP address or name
 * @param port	-	A TCP port number
 * @param portend -	A highest TCP port number to try
 *
 * @return
 *	Condition code, see STS$K_* constants.
 */
int	_stmqr$connect	(
			int *	chan,
		char	*	host,
		unsigned	port,
		unsigned	portend
			)
{
int	status, sd, i, herror = 0;
struct hostent *hp = NULL, hpbuf = {0};
struct sockaddr_in rsock = {0};
char	buf[2048];

#ifdef	WIN32
WSADATA WsaData;
	if ( (WSAStartup(MAKEWORD(2, 2), &WsaData)) != NO_ERROR )
		return	$LOG(STS$K_ERROR, "WSAStartup() -> %d", errno);
#endif

	/*
	 * If there is a port range has been defined by 'portend'
	 * try to connect() in loop ...
	 */
	if ( portend )
		{
		for ( i = $MIN(port, portend); i < $MAX(port, portend); i++ )
			if ( 1 & (status = _stmqr$connect(chan, host, i, 0)) )
				return	status;
		}

	/*
	 * Create handle of socket
	 */
	if ( 0 > (sd = socket(AF_INET, SOCK_STREAM, 0)) )
		return	$LOG(STS$K_ERROR, "socket(AF_INET, SOCK_STREAM) -> %d", errno);

	/*
	 * Initialize socket structure
	 */
	memset( &rsock, 0, sizeof(rsock) );
	rsock.sin_family = AF_INET;
	rsock.sin_port   = htons(port);

	if ( -1 !=  (status = inet_addr(host)) )
		rsock.sin_addr.s_addr = status;
	else if ( hp = gethostbyname(host) )
		rsock.sin_addr.s_addr = *((int *)hp->h_addr);
	else	return  $LOG(STS$K_ERROR, "Cannot convert '%s' to internal representative, errno = %d",
			host, errno);

	/*
	 * Try to connect a remote host
	 */
	for (i = 1; i < 13; i++)
		{
		$LOG(STS$K_INFO, "Connecting to %s (%s:%u) ...", host, inet_ntoa(rsock.sin_addr), port);

		if ( !(status = connect(sd, (struct sockaddr *) &rsock, sizeof(struct sockaddr_in))) )
			break;

		$LOG(STS$K_ERROR, "connect(%s:%u) -> %d", inet_ntoa(rsock.sin_addr), port, errno);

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
	if ( !status )
		$LOG(STS$K_INFO, "[#%d] Connected to %s (%s:%u)", sd, host, inet_ntoa(rsock.sin_addr), port);
	else	{
		closesocket(sd);
		return STS$K_ERROR;
		}


#if	0	//???
	/*
	 * Set socket mode to non-BLOCKED mode to performs a timeout handling
	 */
	if ( 0 > ioctlsocket(sd, FIONBIO, (DWORD*) &on) )
		{
		closesocket(sd);
		return	$LOG(STS$K_ERROR, "fcntl/ioctlsocket(%d, O_NONBLOCK/FIONBIO) -> %d", sd, errno);
		}

	if ( setsockopt(sd, SOL_SOCKET, SO_KEEPALIVE, (char *) &on, sizeof(on)) == -1 )
		$LOG(STS$K_ERROR, "setsockopt(%d, SO_KEEPALIVE) -> %d", sd, errno);
#endif

	*chan = sd;

	return	STS$K_SUCCESS;
}
#endif

/**
 * @brief _stmqr$init_svc - Initialize a context for network service, create listening socket with
 *	binding to specified local address and port.
 *
 * @param chan	-	a socked descriptor to be returned on success
 * @param lsock	-	A local socket structure
 *
 * @return
 *	Condition code, see STS$K_* constants.
 */

int	_stmqr$init_svc	(
		int	*	chan,
	struct sockaddr_in *	lsock
			)
{
#ifdef	WIN32
WSADATA WsaData;
	if ( (WSAStartup(MAKEWORD(2, 2), &WsaData)) != NO_ERROR )
		return	$LOG(STS$K_ERROR, "WSAStartup() -> %d", errno);
#endif

	/*
	 * Create an TCP socket and checking that creation is success,
	 *	otherwise return bad status and save error code
	 */
	if ( ( *chan = socket(AF_INET, SOCK_STREAM, 0) ) == -1 )
		return $LOG(STS$K_FATAL, "socket() :  %s", strerror(errno));

	if ( setsockopt(*chan, SOL_SOCKET, SO_REUSEADDR, (char *) &on, sizeof(on)) == -1 )
		$LOG(STS$K_WARN, "setsockopt(%d, SO_REUSEADDR) : %s", *chan, strerror(errno));

	/*
	 * Trying to bind created TCP socket to specific port
	 *	if bind fails - save error code and return bad status
	 */
	if ( bind(*chan, (struct sockaddr *) lsock, sizeof(struct sockaddr)) == -1 )
		{
#if	WIN32
		closesocket(*chan);
#else
		close(*chan);
#endif
		return $LOG(STS$K_FATAL,"bind(%d, port = %d) : %s", *chan, ntohs(lsock->sin_port) , strerror(errno));
		}

	/*
	 * Switching socket to listening mode
	 */
	if( listen(*chan, 13) == -1 )
		{
#if	WIN32
		closesocket(*chan);
#else
		close(*chan);
#endif
		return $LOG(STS$K_FATAL, "listen(%d) : %s", *chan, strerror(errno));
		}

	return	STS$K_SUCCESS;
}

/**
 * @brief _stmqr$shut - Shutdown network context.
 *
 * @param ctx	-	a conntext to be shutdown
 *
 * @return
 *	Condition code, see STS$K_* constants.
 */
int	_stmqr$shut	(
			int	chan
			)
{
#ifndef	WIN32
	shutdown(chan, SHUT_RDWR);
#else
	shutdown(chan, SD_BOTH);
#endif

#if	WIN32
		closesocket(chan);
#else
		close(chan);
#endif

	return	STS$K_SUCCESS;
}


#if 0

int ___read_http_req
			(
			int	sd,
			int	tmo,
			char *	buf,
			int	bufsz,
			int *	retlen
			)
{
int	status, i;

	/*
	* Reading byte-by-byte HTTP's header up to termination sequence: <CR><LF><CR><LF>
	*/
	for (i = 0; i < bufsz; )
		{
		if ( 0 > (status = recv(sd, &buf[i], 1, 0)) )
		else if ( status != 1 )
			{
			status = $LOG(STS$K_ERROR, "Receiving header from client %s:%d failure : %d, status = %d, chan = %d",
					inet_ntoa(remote.sin_addr), ntohs(remote.sin_port), WSAGetLastError(), status, client_sock);
			$TRACE(__TFAC__ "chan = %d closed", client_sock);
			closesocket(client_sock);
			break;
			}

		if ( ( i >= 4 ) && ( buf[i-3] == '\r' ) && ( buf[i-2] == '\n' )
				&& ( buf[i-1] == '\r' ) && ( buf[i] == '\n' ) )
			{
			buf[i] = '\0';
			break;
			}

		/* Adjust a current position to the first free byte in the buffer */
		i++;
		}

	*retlen = i;

	return	STS$
}
#endif

/**
 * @brief ___read_n_bytes - read n bytes from the network buffer, wait if not all data has been get
 *		but no more then 13 loops with specified timeout.
 *
 * @param sd	-	 Socket descriptor
 * @param tmo	-	A poll's timeout, seconds
 * @param buf	-	A buffer to accept data
 * @param bufsz	-	A number of bytes must be read
 *
 * @return
 *	Condition code, see STS$K_* constants.
 */
//inline static
int ___read_n_bytes
			(
			int	sd,
			int	tmo,
			char *	buf,
			int	bufsz
			)
{
int	status, restbytes = bufsz;
time_t	now, etime;
#ifndef	WIN32
struct pollfd pfd = {sd, POLLIN, 0};
#else
fd_set	fds, fde;
struct timeval	tmos = {0, 0};
#endif

	/* Set I/O timeout to a minimal interval*/
	tmo	= $MAX(tmo, 1);

	/* Compute an end of I/O operation time	*/
	etime = tmo + time(&now);

	for ( restbytes = bufsz; restbytes; )
		{
		/*
		 * Check firstly that  data has been ready to be fetched
		 * from socket's buffer.
		*/
#ifndef	WIN32
		if( 0 >  (status = poll(&pfd, 1, tmo * 1000)) && (errno != EINTR) )
#else
		/* Prepare FD sets to checked for I/O readability and errors	*/
		FD_ZERO(&fds);
		FD_SET(sd, &fds);

		FD_ZERO(&fde);
		FD_SET(sd, &fde);

		tmos.tv_sec = tmo;

		if ( 0 > (status = select(sd + 1, &fds, NULL, &fde, &tmos)) )
#endif
			return	$LOG(STS$K_ERROR, "[#%d] poll/select() -> %d, errno = %d, requested %d octets, rest %d octets", sd, status, errno, bufsz, restbytes);
		else if ( (status < 0) && (errno == EINTR) )
			{
			$LOG(STS$K_WARN, "[#%d] poll/select() -> %d, errno = %d, requested %d octets, rest %d octets", sd, status, errno, bufsz, restbytes);
			continue;
			}


		/* Do we reach an end of I/O time ?	*/
		if ( etime < time(&now) )
			{
			$LOG(STS$K_ERROR, "[#%d] Timeout (%d seconds) has been reached", sd, tmo);
			break;
			}

		/* Check result of poll/select	*/
#ifndef	WIN32

		/* Unexpected events ?!			*/
		if ( pfd.revents & (~POLLIN) )
			return	$LOG(STS$K_FATAL, "[#%d] poll() -> %d, .revents = %08x(%08x), errno = %d",
					sd, status, pfd.revents, pfd.events, errno);

		if ( !(pfd.revents & POLLIN) )
			continue;
#else
		if ( FD_ISSET(sd, &fde) )
			return	$LOG(STS$K_FATAL, "[#%d] select() -> %d, errno = %d", sd, status, errno);

		if ( !FD_ISSET(sd, &fds) )
			continue;
#endif

		/*
		 * Retrieve data from socket buffer
		 */
		if ( (status = recv(sd, buf, restbytes, 0)) == restbytes )
			return	STS$K_SUCCESS;	/* We has been received a requested amount of data */


		if ( 0 >= status )
			{
#ifndef	WIN32
			$LOG(STS$K_ERROR, "[#%d] recv(%d octets) -> %d, .revents = %08x(%08x), errno = %d",
					sd, restbytes, status, pfd.revents, pfd.events, errno);
#else
			$LOG(STS$K_ERROR, "[#%d] recv(%d octets) -> %d, errno = %d", sd, restbytes, status, errno);

#endif
			break;
			}

		/* Advance buffer pointer and decrease expected byte counter */
		restbytes -= status;
		buf	+= status;
		}

	return	$LOG(STS$K_ERROR, "[#%d] Did not get requested %d octets in %d seconds, rest %d octets", sd, bufsz, tmo, restbytes);
}

/**
 * @brief _stmqr$read_pdu - Read from network buffer a Protocol Data Unit,
 *	get firstly word-length-prefix, check buffers space  for whole PDU, read PDU into the has been allocated
 *	block.
 *
 * @param ctx	-	a STMQR network context
 * @param pdu	-	an address to received PDU, by reference
 *
 * @return
 *	STS$K_WARN	- No error, no data available
 *	Condition code, see STS$K_* constants.
 */
int	_stmqr$read_pdu	(
		int		chan,
		STMQR_PDU *	pdu,
	unsigned short		maxlen
			)
{
int	status;
unsigned short len;

	/*
	 * Try to read word-length-prefix
	 */
	if ( !(1 & (status = ___read_n_bytes (chan, iotmo, (char *) &len, sizeof(len)))) )
		return	status;

	len	= ntohs(len);

	if ( maxlen < (sizeof(pdu->len) + sizeof(pdu->code) + len ) )
		return	$LOG(STS$K_ERROR, "[#%d] Not enough space (%d octets) to place whole PDU (%d octets) ",
			chan, maxlen, sizeof(pdu->len) + sizeof(pdu->code) + len);

	pdu->len = len;

	/*
	 * Read from socket rest part of the PDU: request code, TLVs ...
	 */
	if ( !(1 & (status = ___read_n_bytes (chan, iotmo, (char *) &pdu->code, len + sizeof(pdu->code)))) )
		return	status;

	pdu->code	= ntohl(pdu->code);

	return	STS$K_SUCCESS;
}


/**
 * @brief _stmqr$send_pdu - Send Protocol Data Unit, converting field from host to NBO,
 *		release a memory has been allocated for PDU.
 *
 * @param ctx	-	a STMQR network context
 * @param pdu	-	an address of PDU to be sent
 *
 * @return
 *	Condition code, see STS$K_* constants.
 */
int	_stmqr$send_pdu	(
		int		chan,
		STMQR_PDU *	pdu
			)
{
int	status, len = pdu->len + STMQR$K_PDU_HDRSZ;


	/*
	 * Host -> NBO
	 */
	pdu->len = htons(pdu->len);
	pdu->code= htonl(pdu->code);

#if	WIN32
	if ( (status = send(chan, (char *) pdu, len, 0)) != len )
#else
	if ( (status = send(chan, (char *) pdu, len, MSG_NOSIGNAL )) != len )
#endif
		return	$LOG(STS$K_ERROR, "[#%d] send(%d octets) -> %d, errno = %d", chan, len, status,  errno);

	return	STS$K_SUCCESS;
}



/**
 * @brief _stmqr$pdu2ile - Extract TLV-encoded data from the PDU with selecting only field has
 *			been presented by 'items'.
 *
 * @param pdu	-	A Protocol Data Unit as is
 * @param items	-	An items list element with attrubutes to be extracted from PDU
 *
 * @return
 *	Condition code, see STS$K_* constants.
 */
int	_stmqr$pdu2ile	(
		STMQR_PDU *	pdu,
		ILE3	*	items
			)
{
int	len = 0, runlen = 0;
STMQR_TLV	*tlv;

	/* Empty list is OK!	*/
	if ( !pdu->len )
		return	STS$K_SUCCESS;

	/*
	 * PDU illformed ?
	 */
	if ( pdu->len < STMQR_TLV_SZ )
		return	$LOG(STS$K_ERROR, "Illegal size, %u len", pdu->len);

	/*
	 * Run over Item List Element ...
	 */
	for ( ; items->code; items++ )
		{
		if ( items->retlen )
			*items->retlen = 0;

		for ( tlv = (STMQR_TLV *) &pdu->tlv, runlen = 0; runlen < pdu->len; )
			{
			/*
			 * Validate length of the TLV
			 */
			len = ntohs(tlv->len);

			if ( (runlen + STMQR_TLV_SZ + len) >  pdu->len )
				return	$LOG(STS$K_ERROR, "TLV length (%d) is out of PDU", len);

			/*
			 * Is the Tag of the TLV-encoded element is matched to ILE's code ?
			 */
			if ( ntohs(tlv->tag) == items->code )
				{
				/*
				 * Just copy value into the output buffer
				 */
				memcpy(items->ptr, &tlv->val, $MIN(items->len, len));

				if ( items->retlen )
					*items->retlen = $MIN(items->len, len);

				/*
				 * Add NIL byte in the string buffer if there is free space
				 **/
				if ( items->retlen && (*items->retlen < items->len) )
					items->ptr [*items->retlen] = '\0';

				break;
				}

			runlen	+= len + STMQR_TLV_SZ;
			tlv	= (STMQR_TLV *) (((char *) tlv) + len + STMQR_TLV_SZ);
			}
		}

	return	STS$K_SUCCESS;
}

/**
 * @brief _stmqr$ile2pdu - encapsulate a tagged data from ILE to PDU. Memory allocation for a new PDU
 *			is performed into this routine.
 *
 * @param pdu	-	A n address of the new created PDU
 * @param items	-	Items List  to be encapsulated to the PDU
 * @return
 */

int	_stmqr$ile2pdu	(
		STMQR_PDU *	pdu,
		ILE2	*	items,
		unsigned short maxlen
			)
{
int	len = 0;
STMQR_TLV	*tlv;
ILE2 *	ilep;

	/*
	 * Compute a summary necessary space for PDU, allocate memory for new PDU
	 */
	if ( items )
		for (ilep = items; ilep->code; ilep++)
			len	+= STMQR_TLV_SZ + ilep->len;

	if ( maxlen < (len + STMQR$K_PDU_HDRSZ) )
		$LOG(STS$K_ERROR, "Not enough space (%d octets) to place whole PDU (%d octets) ", maxlen, len + STMQR$K_PDU_HDRSZ);

	pdu->len	= len;

	if ( items )
		for ( tlv = &pdu->tlv[0]; items->code; items++ )
			{
			tlv->tag = htons(items->code);
			tlv->len = htons(items->len);

			memcpy(&tlv->val, items->ptr, items->len);

			tlv	= (STMQR_TLV *) (((char *) tlv) + items->len + STMQR_TLV_SZ);
			}

	return	STS$K_SUCCESS;
}


#ifdef	WIN32
//#define	_STM_QINFO_DEBUG_	1
#endif

#if	_STM_QINFO_DEBUG_


void	main	(void)
{
int	status, exit_flag = 0;
struct sockaddr_in	lsock;
STMQR_CTX *ctx;
STMQR_PDU *ppdu;
char	nonce [ 128 ], welcome [1024], cid[] = "MatchTV", ti[1024];
short	tilen = 0, lenwel = 0, nonlen = 0;
ILE3	in_items [] = {
		{STMQR$ATTR_WELCOME, sizeof(welcome), welcome, &lenwel},
		{STMQR$ATTR_NONCE, sizeof(nonce), nonce, &nonlen},  $ILENULL};

time_t	since = 0;

	/*
	 * Connect to remote server
	 */
	status = _stmqr$connect(&ctx, &lsock, "185.74.220.78", STMQR$K_PORT);

	/*
	 * I. Authentication phase
	 *
	 * After of connection we expect a set of attributes from server as an initation of the authentication phase
	 * We expect:
	 *	Welcome message - its a just welcome message , no more
	 *	NoNonce - it's has been randomly generated sequence of octets
	 */
	status = _stmqr$read_pdu (ctx, &ppdu);
	status = _stmqr$pdu2ile (ppdu, in_items);
	free(ppdu);

	$TRACE("Welcome[0:%u] = '%.*s'", lenwel, lenwel, welcome);
	$TRACE("NoOnce %u octets", nonlen);
	$DUMPHEX(nonce, nonlen);

	{ /* I.1 Generate a SHA1 digest = f(user, nonce, password) */
	char	user [] = "Darth SysMan", pass [] = "MyC00lestPazzword", digest[SHA_DIGEST_LENGTH];
	SHA_CTX	sha;

	SHA1_Init(&sha);
	SHA1_Update (&sha, user, sizeof(user)-1);
	SHA1_Update (&sha, pass, sizeof(pass)-1);
	SHA1_Update (&sha, nonce, nonlen);
	SHA1_Final (digest, &sha);

	{
	ILE2	authreq_items [] = {
		{STMQR$ATTR_USER, sizeof(user) - 1, user},
		{STMQR$ATTR_DIGEST, sizeof(digest), digest}, $ILENULL };

	status = _stmqr$ile2pdu (&ppdu, authreq_items);
	}

	ppdu->code = STMQR$REQ_AUTH;
	status = _stmqr$send_pdu (ctx, ppdu);
	}

	/*
	 * So, at this point we expect that authentication is OK,
	 * in any other case communication problem is will be take place
	 */



	/*
	 * Get Torrent Info in loop ...
	 */
	while ( !exit_flag )
		{
#ifdef	WIN32
		Sleep(3 * 1000);
#else
		for (status = 3; status = sleep(status); );
#endif

		{
		ILE2	tireq_items [] = {
				{STMQR$ATTR_CID, sizeof(cid) - 1, cid},
				{STMQR$ATTR_SINCE, sizeof(since), &since},
				$ILENULL};

		ILE3	tians_items [] = {
				{STMQR$ATTR_TINFO, sizeof(ti), ti, &tilen},
				{STMQR$ATTR_SINCE, sizeof(since), &since, NULL},
				$ILENULL};

		tilen = 0;

		$TRACE("Request: since = %I64d, cid [0:%u] = '%.*s'", since, sizeof(cid) - 1, sizeof(cid) - 1, cid);

		status = _stmqr$ile2pdu (&ppdu, tireq_items);
		ppdu->code = STMQR$REQ_GETI;
		status = _stmqr$send_pdu (ctx, ppdu);

		if ( 1 & (status = _stmqr$read_pdu (ctx, &ppdu)) )
			{
			status = _stmqr$pdu2ile (ppdu, tians_items);
			$TRACE("Answer: code = %08x, since = %I64d, ti [0:%u] = '%.*s'", ppdu->code, since, tilen , $MIN(tilen, 32), ti);

			free(ppdu);
			}
		else if ( status != STS$K_WARN )
			break;
		}

		}

	_stmqr$shut(ctx);

}

#endif	/* _STM_QINFO_SVC_ */
