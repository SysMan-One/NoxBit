#ifdef WIN32
	#pragma once
	#define WIN32_LEAN_AND_MEAN             // Exclude rarely-used stuff from Windows headers
#endif

/*
**  Abstract: An API declaration for the StarLet$Utils stuff ...
**
**  Author: Ruslan R. Laishev
**
**  Creation date: 20-AUG-2015
**
**  Modification history:
**
**	21-AUG-2015	RRL	Added $ISINRANGE macro &  routine.
**	 2-SEP-2015	RRL	Added ins/rem[queue]head/tail routines;
**				added Lock/Unlock Spinlock routines based on article at:
**				https://attractivechaos.wordpress.com/2011/10/06/multi-threaded-programming-efficiency-of-locking/
**	 4-SEP-2015	RRL	Added item_list_2 and item_list_3 defs;
**	 7-SEP-2015	RRL	Some cosmetic changes in the $ASC macros.
**	10-SEP-2015	RRL	Added facility prefix into the message is produce by %LOG() stuff.
**	11-SEP-2015	RRL	Turn off annoyng diagnostic by using GCC's pragma.
**	28-SEP-2015	RRL	Added $MOVQTAIL, $MOVQHEAD macros and corresponding routines.
**	 2-OCT-2015	RRL	According the GNUC C docs changed "__VA_ARGS__" to "## __VA_ARGS__"
**	 5-OCT-2015	RRL	Fixed bug with non-zero .head and .tail pointers in the queue in the $REM*() macros.
**	 6-OCT-2015	RRL	Added $ATOMIC_INC(val), $ATOMIC_DEC(val)
**	 7-OCT-2015	RRL	Fixed bug wit nsec addition in the __starlet$add_time();
**	 8-OCT-2015	RRL	Fixed an incorrect min/max computation in case of using expression as input: $MAX(++i, 13);
**				$MIN/$MAX is recoded by using inline routines.
**	20-OCT-2015	RRL	Added __starlet$getparams (), OPTS to performs command line arguments parsing.
**	21-OCT-2015	ARL	Fixed incorrect assigned count input of the __starlet$insqtail().
**	29-OCT-2015	RRL	Adopted for Windows.
**	 3-NOV-2015	RRL	Added #include	<sys/timeb.h> to help compilation under M$ VC++.
**	10-NOV-2015	RRL	Added defs of the OPTS$K_PORT and OPTS$K_IP4.
**	20-NOV-2015	RRL	Fixed bug in the __starlet$lockspin() under Win32
**	24-NOV-2015	RRL	Fixed '\' and "\" -> '\\' and "\\"
**	25-NOV-2015	RRL	Added __starlet$setlogfile () routine to set default file is supposed to be used for
**				output in the $TRACE/$LOG/$DUMPHEX routines.
**	27-NOV-2015	RRL	Added __starlet$pattern_match() declaration.
**	 1-DEC-2015	RRL	Fixed bug with inconsistency of returned values by $REMQ* macros due checking entries count w/o covering by lock.
**	 3-DEC-2015	RRL	Fixed bug in the __starlet$insqhead() : que->tail pointer did not modified!
**				removed redundancy 'if' from _starlet$remq*() routines;
**				added checking for NULL of returned addresses.
**	18-DEC-2015	RRL	Added __starlet$bin2hex() and $BIN2HEX routine and macro.
**	10-MAR-2016	RRL	Added definiton of CRLFCRLF sequence as 32-bits longword.
**	15-MAR-2016	RRL	Added declaration of the routine __starlet$readparams () - read configuration options from a given file;
**				added inline routines:
**				__starlet$trim() - removes leading and trailing spaces or tabs,
**				__starlet$uncomment() - removes comments;
**	19-APR-2016	RRL	Added __starlet$collapse() - Removes all spaces or tabs;
**				added source string length checking into the __starlet$trim ();
**	21-JUN-2016	RRL	Correct the "pack ()" to "pack (1)";
**				added declaration of the __starlet$rewindlogfile (int) routine.
**	 6-JUL-2016	RRL	Added: additional checks for NULL, NUL char termination into the $trim(), $collapse(), $uncomment() routines.
**	18-JUL-2016	RRL	Added: $STATUS_ERROR(code) , changed STS$K_UNDEF from 5 to 8.
**	25-JUL-2016	RRL	Added $REMQENT(), __starlet$remqent().
**	28-JUL-2016	RRL	Added $CMP_STORE_LONG(src, old_val, new_val);
**	20-NOV-2016	RRL	Added a logic to check that entry is belong (or not) to queue to be inserted in.
**	 5-DEC-2016	RRL	Added $IFLOG to performs conditional logging, expiremental.
**	22-DEC-2016	RRL	Added STS$K_SYSLOG option to send copy of message to the SYSLOG service .
**	27-DEC-2016	RRL	Added __starlet$clrqueue () routine.
**	27-JAN-2017	RRL	Closed x and y to additional brakets in the $MIN/$MAX macros.
**	28-APR-2017	RRL	Added __starlet$sub_time() routine.
**	14-JUL-2017	RRL	Added __starlet$strstr () routine declaration.
**
**	 3-MAR-2018	RRL	Added __starlet$url_encode/decode() declaration;
**				added inline routine __starlet$isunreserved(), see RFC 3986
**
*/

#if WIN32
#include	<Windows.h>
#include	<sys/timeb.h>

#define _CRT_SECURE_NO_WARNINGS	1
#endif

#ifndef	__STARLET$UTILS__
#define __STARLET$UTILS__	1

#ifdef __cplusplus
extern "C" {
#endif

#ifndef	__MODULE__
#define	__MODULE__	NULL
#endif

#include	<stddef.h>
#include	<assert.h>
#include	<time.h>
#include	<ctype.h>

#include	"ssdef.h"
#include	"libdef.h"

#ifndef	WIN32
#pragma GCC diagnostic push
#pragma GCC diagnostic ignored  "-Wparentheses"
#endif


#define	CRLFCRLF_LW	0x0a0d0a0d
#define	CRLFCRLF	"\r\n\r\n"
#define	CRLF		"\r\n"

/*
 * A Macro to compute an arrays size in elements at compilation time
 */
#define	$ARRSZ(a)	(sizeof(a)/sizeof(a[0]))


/*
	Performs a conditional atomic compare and update operation
  involving one or two longwords in the same lock region.  The value
  pointed to by source is compared with the longword old_value.  If
  they are equal, the longword new_value is conditionally stored into
  the value pointed to by dest.

  The store will not complete if the compare yields unequal values or
  if there is an intervening store to the lock region involved.  To
  be in the same lock region, source and dest must point to aligned
  longwords in the same naturally aligned 16-byte region.

  The function returns 0 if the store does not complete, and 1 if the
  store does complete.

  Syntax:

       int __CMP_STORE_LONG (volatile void *source, int old_value,
       int new_value,
       volatile void *dest);

	These built-in functions perform an atomic compare and swap. That is,
  if the current value of *ptr is oldval, then write newval into *ptr.

	The “bool” version returns true if the comparison is successful and newval
  is written. The “val” version returns the contents of *ptr before the operation.
*/
#define	$CMP_STORE_LONG(src, old_val, new_val)	__sync_bool_compare_and_swap((int *) src, (int) old_val, (int) new_val )


#pragma	pack	(push)
#pragma	pack	(1)


#if WIN32
#define inline	__inline
#endif

#ifdef WIN32
struct	timespec {
	time_t	tv_sec;
	long	tv_nsec;
};

inline static	int	____time(struct timespec *tv)
{
struct _timeb timebuffer;

	_ftime( &timebuffer );

	tv->tv_sec = timebuffer.time;
	tv->tv_nsec = timebuffer.millitm;
	tv->tv_nsec *= 1000;

	return	0;
}

#else

inline static int	____time(struct timespec *tv)
{
	clock_gettime(CLOCK_REALTIME, tv);

	return	0;
}

#endif


#ifndef	__PATH_SEPARATOR
	#ifndef	WIN32
		#define	__PATH_SEPARATOR	'/'
	#else
		#define	__PATH_SEPARATOR	'\\'
	#endif
#endif


#ifndef	__PATH_SEPARATOR_S
	#ifndef	WIN32
		#define	__PATH_SEPARATOR_S	"/"
	#else
		#define	__PATH_SEPARATOR_S	"\\"
	#endif
#endif

/*
 *
 * Item List Element
 *
 */
typedef	struct	__ile2	{
	unsigned short	code,	/* Item List Element code	*/
			len;	/* Length of data		*/
		char *	ptr;	/* Pointer to data		*/
} ILE2;

typedef	struct	__ile3	{
	unsigned short	code,	/* Item List Element code	*/
			len;	/* A size of the buffer		*/
		char *	ptr;	/* An address of buffer to accept data */
	unsigned short * retlen;/* An actual length of the data returned in the buffer */
} ILE3;


/* Macros to initialize Item List with a given values */
#define	$ILE2INI(code, len, ptr)		{code, len, (char *)ptr}
#define	$ILE3INI(ile, code, len, ptr, retlen)	{ile.code = (unsigned short) code, ile.len = (unsigned short)len, \
							ile.ptr = (char *) ptr, ile.retlen = (unsigned short *) retlen}
#define	$ILENULL	{0}

/*
 *
 * Queue & Entry types & macros definitions
 *
 */
#pragma	pack (push)
#pragma	pack	(8)

/*
** Special type is supposed to be used as a part of complex types. Typical usage is:
** struct my_buffer {
**	ENTRY	links;	// A part to be used by $INSQ/$REMQ macroses
**
**	unsigned short	buflen,
**			bufsz;
**	char	*pbuf;
**}
*/
typedef	struct	__entry	{
	struct	__entry *left,	/* References (address) to left and right elements in the queue */
			*right;	/* NULL if the element is first or last in the queue		*/
	void	*	queue;	/* A link to QUEUE structure					*/
} ENTRY;


/*
** Special data type to help organize of duble-linked lists (queues).
*/
typedef	struct	__queue	{
	ENTRY		*head, *tail;	/* An addresses of first and last element of the queue */

#if WIN32
	SRWLOCK		lock;		/* A spinlock to coordinate an access to the head and tail*/
#else
	int		lock;
#endif

	unsigned	count;		/* An actual elements/entries count in the queue	*/
} QUEUE;

/* Macro to initialize a QUEUE object with defaults. Typical usage is:
 * void ZZtop (void)
 * {
 * QUEUE que = QUEUE_INITIALIZER;
 *  ...
 * }
 */
#define	QUEUE_INITIALIZER { (ENTRY *) 0, (ENTRY *) 0, 0, 0 }

#pragma	pack	(pop)


/* Logging facility	*/
#ifndef	__FAC__
	#define	__FAC__	"UTILS"
#endif

#define STS$K_WARN	0
#define STS$K_SUCCESS	1
#define STS$K_ERROR	2
#define STS$K_INFO	3
#define STS$K_FATAL	4
#define STS$K_UNDEF	8
#define	STS$K_SYSLOG	16	/* This option forc sending message to the syslog service	*/

#define $STATUS_ERROR(code) 	( ((code) & STS$K_ERROR ) || ((code) & STS$K_FATAL) )

unsigned	starlet$log	(const char *fac, unsigned severity, const char *fmt, ...);
unsigned	starlet$logd	(const char *fac, unsigned severity, const char *fmt, const char *mod, const char *func, unsigned line, ...);


#ifdef	_DEBUG
	#define $LOG(severity, fmt, ...)	starlet$logd(__FAC__, severity, fmt, __MODULE__, __FUNCTION__ , __LINE__ , ## __VA_ARGS__)
	#define $IFLOG(f, severity, fmt, ...)	f ? starlet$logd(__FAC__, severity, fmt, __MODULE__, __FUNCTION__ , __LINE__ , ## __VA_ARGS__) : severity
#else
	#define $LOG(severity, fmt, ...)	starlet$log(__FAC__, severity, fmt, ## __VA_ARGS__)
	#define $IFLOG(f, severity, fmt, ...)	f ? starlet$logd(__FAC__, severity, fmt, __MODULE__, __FUNCTION__ , __LINE__ , ## __VA_ARGS__)	: severity

#endif



/*
 * Description: Implement spinlock logic by using GCC builtin, set the lock value to 1.
 *
 * Input:
 *	lock:	a pointer to longword, to accept a lock flag
 *
 * Return:
 *	SS$_NORMAL
 *	SS$_ABORT
 */




inline	static int __starlet$lockspin (void volatile * lock)
{
unsigned i = 0xffffffffU;


#ifdef	WIN32
int	status = 0;

	for ( ; i && !(status = TryAcquireSRWLockExclusive((SRWLOCK *) lock)); i--);

	return	status ? SS$_NORMAL : SS$_ABORT;
#else
	for ( ; i && __sync_lock_test_and_set(((int *) lock), 1); i--)
		for (; i && (* ((int *)lock)); i--);

	return	i ? SS$_NORMAL : SS$_ABORT;
#endif
}


#define	$LOCK_LONG(lock)	__starlet$lockspin(lock)


/*
 * Description: Release has been set lock flag, set the lock value to 0.
 *
 * Input:
 *	lock:	a pointer to longword, to accept a lock flag
 *
 * Return:
 *	SS$_NORMAL
 */
inline	static	int __starlet$unlockspin (void * lock)
{

#if WIN32
	ReleaseSRWLockExclusive( (SRWLOCK *) lock);
#else
	__sync_lock_release((int *)  lock);
#endif

	return	SS$_NORMAL;
}



#define	$UNLOCK_LONG(lock)	__starlet$unlockspin(lock)




/*
 * Description: Remove all entries from the given queue
 *
 * Input:
 *	que:	A pointer to QUEUE structure
 *
 * Output:
 *	count:	A count of entries in the QUEUE before cleanuping
 *
 * Return:
 *	condition code
 */
inline static int __starlet$clrqueue (void * que,  unsigned * count)
{
QUEUE * _que = (QUEUE *) que;
ENTRY *	_ent;
int	nums;

	/*
	 * Sanity check
	 */
	if ( !_que || !count )
		return	SS$_ACCVIO;

	if ( !_que->count )
		return	LIB$_QUEWASEMP;

	/*
	 * Acquire lock
	 */
	if ( !(1 & __starlet$lockspin( &_que->lock)) )
		return	SS$_CANCEL;

	/* Store entries counter */
	*count = nums = _que->count;

	/* Run over all entries, zeroing link to queue ... */
	for ( _ent = _que->head; nums; nums--, _ent = _ent->right)
		_ent->queue = NULL;

	_que->count = 0;
	_que->head = _que->tail = NULL;


	/*
	 * Release the spinlock
	 */
	return	__starlet$unlockspin(&_que->lock);
}




/*
 * Description: Insert a new entry at tail of the queue
 *
 * Input:
 *	que:	A pointer to QUEUE structure
 *	ent:	New ENTRY pointer
 *
 * Output:
 *	count:	A count of entries in the QUEUE before inserting
 *
 * Return:
 *	condition code
 */
inline static int __starlet$insqtail (void * que, void * ent, unsigned * count)
{
QUEUE * _que = (QUEUE *) que;
ENTRY *	_entold, *_entnew = (ENTRY *) ent;

	/*
	 * Sanity check
	 */
	if ( !_que || !ent || !count )
		return	SS$_ACCVIO;

	/* Check that ENTRY has not been in the a QUEUE already */
	if ( _entnew->queue == que )
		return	SS$_NORMAL;	/* Already: in the QUEUE*/
	else if ( _entnew->queue )	/*    in other QUEUE	*/
		return	SS$_ABORT;


	/*
	 * Acquire lock
	 */
	if ( !(1 & __starlet$lockspin( &_que->lock)) )
		return	SS$_CANCEL;

	*count = _que->count;

	if ( _entold = _que->tail )
		_entold->right	= _entnew;
	else	_que->head	= _entnew;

	_entnew->left	= _entold;
	_entnew->right	= NULL;
	_entnew->queue	= que;
	_que->tail	= _entnew;

	_que->count++;

	/*
	 * Release the spinlock
	 */
	return	__starlet$unlockspin(&_que->lock);
}

/*
 * Description: Insert a new entry at head of the queue
 *
 * Input:
 *	que:	A pointer to QUEUE structure
 *	ent:	New ENTRY pointer
 *
 * Output:
 *	count:	A count of entries in the QUEUE before inserting
 *
 * Return:
 *	condition code
 */
inline static int __starlet$insqhead (void * que, void * ent, unsigned * count)
{
QUEUE * _que = (QUEUE *) que;
ENTRY *	_entold, *_entnew = (ENTRY *) ent;

	/*
	 * Sanity check
	 */
	if ( !_que || !ent || !count )
		return	SS$_ACCVIO;

	/* Check that ENTRY has not been in the a QUEUE already */
	if ( _entnew->queue == que )
		return	SS$_NORMAL;	/* Already: in the QUEUE*/
	else if ( _entnew->queue )	/*    in other QUEUE	*/
		return	SS$_ABORT;

	/*
	 * Acquire lock
	 */
	if ( !(1 & __starlet$lockspin( &_que->lock)) )
		return	SS$_CANCEL;

	*count = _que->count;

	if ( _entold = _que->head )
		_entold->left	= _entnew;
	else	_que->tail = _entnew;

	_entnew->right	= _entold;
	_entnew->left	= NULL;
	_entnew->queue	= que;
	_que->head = _entnew;

	_que->count++;

	/*
	 * Release the spinlock
	 */
	return	__starlet$unlockspin(&_que->lock);
}


/*
 * Description: Remove an entry from the the current place in the queue
 *
 * Input:
 *	que:	A pointer to QUEUE structure
 *
 * Output:
 *	ent:	A removed entry
 *	count:	A count of entries in the QUEUE before inserting
 *
 * Return:
 *	condition code
 */
inline static int __starlet$remqent (void * que, void *ent, unsigned * count)
{
QUEUE * _que = (QUEUE *) que;
ENTRY *	_ent = (ENTRY *) ent, *_entleft;

	/*
	 * Sanity check
	 */
	if ( !_que || !ent || !count )
		return	SS$_ACCVIO;

	/* Check that ENTRY is belong to the QUEUE	*/
	if ( _ent->queue != que )
		return	SS$_ABORT;

	/*
	 * Acquire lock
	 */
	if ( !(1 & __starlet$lockspin( &_que->lock)) )
		return	SS$_CANCEL;

	if ( !(*count = _que->count) )
		{
		__starlet$unlockspin(&_que->lock);
		return LIB$_QUEWASEMP;
		}

	/*
	** Main work ...
	*/
	_entleft = _ent->left;
	_entleft->right = _ent->right;

	/*
	 * Reset head & tail if queue is empty
	 */
	if ( !(--_que->count) )
		_que->head = _que->tail = NULL;

	_ent->left = _ent->right = NULL;
	_ent->queue = NULL;

	/*
	 * Release the spinlock
	 */
	__starlet$unlockspin(&_que->lock);

	return	SS$_NORMAL;
}







/*
 * Description: Remove an entry from the tail of the queue
 *
 * Input:
 *	que:	A pointer to QUEUE structure
 *
 * Output:
 *	ent:	A removed entry
 *	count:	A count of entries in the QUEUE before inserting
 *
 * Return:
 *	condition code
 */
inline static int __starlet$remqtail (void * que, void **ent, unsigned * count)
{
QUEUE * _que = (QUEUE *) que;
ENTRY *	_entleft, * _entright = NULL;

	/*
	 * Sanity check
	 */
	if ( !_que || !ent || !count )
		return	SS$_ACCVIO;

	/*
	 * Acquire lock
	 */
	if ( !(1 & __starlet$lockspin( &_que->lock)) )
		return	SS$_CANCEL;

	if ( !(*count = _que->count) )
		{
		__starlet$unlockspin(&_que->lock);
		return LIB$_QUEWASEMP;
		}

	/*
	** Main work ...
	*/
	if ( _entright = _que->tail )
		{
		if ( _entleft = _entright->left )
			_entleft->right = NULL;

		_que->tail = _entleft;
		}

	*ent	= _entright;
	_entright->left = _entright->right = NULL;
	_entright->queue = NULL;

	/*
	 * Reset head & tail if queue is empty
	 */
	if ( !(--_que->count) )
		_que->head = _que->tail = NULL;

	/*
	 * Release the spinlock
	 */
	__starlet$unlockspin(&_que->lock);

#ifndef	WIN32
	assert(_entright);
#endif

	return	_entright ? SS$_NORMAL : SS$_ABORT;
}

/*
 * Description: Remove an entry from the head of the queue
 *
 * Input:
 *	que:	A pointer to QUEUE structure
 *
 * Output:
 *	ent:	A removed entry
 *	count:	A count of entries in the QUEUE before inserting
 *
 * Return:
 *	condition code
 */
inline static int __starlet$remqhead (void * que, void **ent, unsigned * count)
{
QUEUE * _que = (QUEUE *) que;
ENTRY *	_entleft = NULL, * _entright;

	/*
	 * Sanity check
	 */
	if ( !_que || !ent || !count )
		return	SS$_ACCVIO;

	/*
	 * Acquire lock
	 */
	if ( !(1 & __starlet$lockspin( &_que->lock)) )
		return	SS$_CANCEL;

	if ( !(*count = _que->count) )
		{
		__starlet$unlockspin(&_que->lock);
		return LIB$_QUEWASEMP;
		}

	/*
	** Main work ...
	*/
	if ( _entleft = _que->head )
		{
		if ( _entright = _entleft->right )
			_entright->left = NULL;

		_que->head = _entright;
		}
#ifndef	WIN32
	assert(_entleft);
#endif

	*ent	= _entleft;
	_entleft->left = _entleft->right = NULL;
	_entleft->queue = NULL;

	/*
	 * Reset head & tail if queue is empty
	 */
	if ( !(--_que->count) )
		_que->head = _que->tail = NULL;

	/*
	 * Release the spinlock
	 */
	__starlet$unlockspin(&_que->lock);

#ifndef	WIN32
	assert(_entleft);
#endif


	return	_entleft ? SS$_NORMAL : SS$_ABORT;
}

/*
 * Description: Move an existen entry at head of queue.
 *
 * Input:
 *	que:	A pointer to QUEUE structure
 *	ent:	A pointer to ENTRY to be moved at head of queue
 *
 * Output:
 *	NONE
 *
 * Return:
 *	condition code
 */
inline static int __starlet$movqhead (void * que, void **ent)
{
unsigned	i;
QUEUE * _que = (QUEUE *) que;
ENTRY *	entp, * _entleft = NULL, * _entright = NULL;

	/*
	 * Sanity check
	 */
	if ( !_que || !ent )
		return	SS$_ACCVIO;

	/*
	 * Acquire lock
	 */
	if ( !(1 & __starlet$lockspin( &_que->lock)) )
		return	SS$_CANCEL;

	if ( !(_que->count) )
		{
		__starlet$unlockspin(&_que->lock);
		return LIB$_QUEWASEMP;
		}

	/*
	 * Lookup in the queue an entry with a given address
	 */
	for (i = 0, entp = _que->head; i < _que->count; i++, entp = entp->right)
		{
		if ( entp == (ENTRY *) ent )
			break;
		}

	/*
	 * Is the entry already on head of the queue?
	 */
	if ( !i )
		return	__starlet$unlockspin(&_que->lock);

	/*
	 * Is the entry with a given address live in the queue?
	 */
	if ( !entp )
		{
		__starlet$unlockspin(&_que->lock);
		return	STS$K_ERROR;
		}

	/*
	 * Exclude has been found entry from the chain
	 */
	if ( _entleft = entp->left )
		_entleft->right = entp->right;
#ifndef	WIN32
	else	assert ( entp->left );	/* left link can be only on first entry! */
#endif


	if ( _entright= entp->right )
		_entright->left = entp->left;

	/*
	 * Put has been found entry at head of tail
	 */
	entp->right = _que->head;
	entp->left = NULL;
	_que->head = entp;

	/*
	 * Release the spinlock
	 */
	return	__starlet$unlockspin(&_que->lock);
}

/*
 * Description: Move an existen entry to end of queue.
 *
 * Input:
 *	que:	A pointer to QUEUE structure
 *	ent:	A pointer to ENTRY to be moved at head of queue
 *
 * Output:
 *	NONE
 *
 * Return:
 *	condition code
 */
inline static int __starlet$movqtail (void * que, void **ent)
{
unsigned	i;
QUEUE * _que = (QUEUE *) que;
ENTRY *	entp, * _entleft = NULL, * _entright = NULL;

	/*
	 * Sanity check
	 */
	if ( !_que || !ent )
		return	SS$_ACCVIO;

	/*
	 * Acquire lock
	 */
	if ( !(1 & __starlet$lockspin( &_que->lock)) )
		return	SS$_CANCEL;

	if ( !(_que->count) )
		{
		__starlet$unlockspin(&_que->lock);
		return LIB$_QUEWASEMP;
		}

	/*
	 * Lookup in the queue an entry with a given address
	 */
	for (i = 0, entp = _que->head; i < _que->count; i++, entp = entp->right)
		{
		if ( entp == (ENTRY *) ent )
			break;
		}

	/*
	 * Is the entry already at tail ?
	 */
	if ( i == _que->count )
		return	__starlet$unlockspin(&_que->lock);

	/*
	 * Is the entry with a given address live in the queue?
	 */
	if ( !entp )
		{
		__starlet$unlockspin(&_que->lock);
		return	STS$K_ERROR;
		}

	/*
	 * Exclude has been found entry from the chain
	 */
	if ( _entleft = entp->left )
		_entleft->right = _entright;

	if ( _entright= entp->right )
		_entright->left = _entleft;
#ifndef	WIN32
	else assert( entp->right );	/* Right link can be on the last entry ! */
#endif

	/*
	 * Put has been found entry at tail of queue
	 */
	entp->left = _que->tail;
	entp->right = NULL;
	_que->tail = entp;

	/*
	 * Release the spinlock
	 */
	return	__starlet$unlockspin(&_que->lock);
}

/*
 * A set of macros to implement good old hardcore school ... of VMS-ish double linked lists - queue,
 * all queue modifications using interlocking by using GCC spinlocks.
 *
 * Typical scenario of using:
 *
 * QUEUE	myqueue = QUEUE_INITIALIZER;
 * struct message {
 *	ENTRY		entry;	// A space reservation for stuff has been used my the queue's macros
 *	unsigned short	len;
 *	unsigned char	buf[128];
 * } messages [ 32 ];
 *
 * int	main	(void)
 * {
 * int status, count;
 *
 *	// The queue preinitialization, by inserting element from statical allocated array
 *	for (int i ; i < sizeof(messages)/sizeof(messages[0)]); i++)
 *		$INSQTAIL(&myqueue, &messages[i], &count);
 * }
 *
 */

/*	Insert a new entry into the queue at head, return condition status, count - a number of
 *	entries in the queue before addition of the new element
 */
#define	$INSQHEAD(que, ent, count)	__starlet$insqhead ((QUEUE *) que, (void *) ent, (unsigned *) count)

/*	Insert a new entry into the queue at tail, return condition status, count - a number of
 *	entries in the queue before addition of the new element
 */
#define	$INSQTAIL(que, ent, count)	__starlet$insqtail ((QUEUE *) que, (void *) ent, (unsigned *) count)

/*	Get/Remove an entry from head of the queue, return condition status, count - a number of
 *	entries in the queue before removing of the element
 */
#define	$REMQHEAD(que, ent, count)	__starlet$remqhead ((QUEUE *) que, (void **) ent, (unsigned *) count)

/*	Get/Remove an entry from tail of the queue, return condition status, count - a number of
 *	entries in the queue before removing of the element
 */
#define	$REMQTAIL(que, ent, count)	__starlet$remqtail ((QUEUE *) que, (void **)ent, (unsigned *) count)


/*	Move an entry with a given address from current position of the queue to head of the queue,
 *	return condition status;
 */
#define	$MOVQHEAD(que, ent)		__starlet$movqhead ((QUEUE *) que, (void *) ent)

/*	Move an entry with a given address from current position of the queue to tail of the queue,
 *	return condition status;
 */
#define	$MOVQTAIL(que, ent)		__starlet$movqtail ((QUEUE *) que, (void *) ent)

/*	Remove a givent entry from the queueue.
 */
#define	$REMQENT(que, ent, count)	__starlet$remqent ((QUEUE *) que, (void **)ent, (unsigned *) count)


/*	Remove all entries form the queue.
 */
#define	$CLRQUE(que, count)	__starlet$clrqueue ((QUEUE *) que, (unsigned *) count)


/* Macros to return minimal/maximum value from two given integers		*/
inline static int __starlet$min (int x, int y)
{
	return	(x < y) ? x : y;
}
#define	$MIN(x, y)	__starlet$min((int) (x), (int) (y))

inline static int __starlet$max (int x, int y)
{
	return	(x > y) ? x : y;
}
#define	$MAX(x, y)	__starlet$max((int) (x), (int) (y))

/* Return a result of checking value in the given range, 0/false - out of range, 1/true - is in range */
inline static int __starlet$isinrange (int x, int __min__, int __max__ )
{
int	left = $MIN(__min__, __max__) , right = $MAX(__min__, __max__);

	return ( (x < left) || ( x > right ) ) ? 0 : 1;
}

/* Return result of checking value between two borders: min and max	*/
#define	$ISINRANGE(x, __min__, __max__)	__starlet$isinrange(x, (__min__), (__max__))

/* Return value bound to left or right border eg. x = [min; max]	*/
inline static int __starlet$range (int x, int	__min__, int __max__ )
{
int	left = $MIN(__min__, __max__) , right = $MAX(__min__, __max__);

	x = $MAX(x, left);
	x = $MIN(x, right);

	return	x;
}

/* Return value bound to left or right border eg. x = [min; max]	*/
#define	$RANGE(x, __min__, __max__)	__starlet$range(x, __min__, __max__)

/* Tracing facility	*/
void	starlet$trace	(const char *fmt, const char *mod, const char *func, unsigned line, ...);

#ifdef	__TRACE__
	#ifndef	$TRACE
		#define $TRACE(fmt, ...)	starlet$trace(fmt, __MODULE__, __FUNCTION__, __LINE__ , ## __VA_ARGS__)
	#endif

	#ifndef	$IFTRACE
		#define $IFTRACE(cond, fmt, ...)	if ( (cond) ) starlet$trace(fmt, __MODULE__, __FUNCTION__, __LINE__ , ## __VA_ARGS__)
	#endif
#else
	#define $TRACE(fmt, ...)	{}
	#define $IFTRACE(fmt, ...)	{}

#endif

/* Counted (length-byte-prefixed) ASCII string, see VMS's ASCIC */

#define	ASC$K_SZ	255

typedef	struct _asc
{
	unsigned char	len;
	char	sts[ASC$K_SZ];
} ASC;


/* Initialize an ASCIC structure by given string	*/
#define	$ASCDECL(a,sts)	ASC a = {(unsigned char)sizeof(sts)-1,(sts)}
#define $ASCINI(a)	(unsigned char)sizeof(a)-1,(a)
#define $ASCLEN(a)	(((ASC *) a)->len)
#define $ASCPTR(a)	(((ASC *) a)->sts)
#define	$ASC(a)		(((ASC *) a)->len),(((ASC *) a)->sts)

#define	$DUMPHEX(s,l)	__starlet$dumphex(__FUNCTION__, __LINE__ , s, l)
void	__starlet$dumphex	(char *__fi, unsigned __li, void  * src, unsigned short srclen);

/*
** @RRL: Perform an addittion of two times with overflow control and handling.
*/
inline static void __starlet$add_time(struct timespec* time1, struct timespec* time2, struct timespec* result_time)
{
time_t sec = time1->tv_sec + time2->tv_sec;
long nsec = time1->tv_nsec + time2->tv_nsec;

	sec += nsec / 1000000000L;
	nsec = nsec % 1000000000L;

	result_time->tv_sec = sec;
	result_time->tv_nsec = nsec;
}


/*
** @RRL: Perform a subsctration of two times.
*/

/*
struct timespec diff(struct timespec start, struct timespec end)
{
    struct timespec temp;
    if ((end.tv_nsec-start.tv_nsec)<0) {
	temp.tv_sec = end.tv_sec-start.tv_sec-1;
	temp.tv_nsec = 1000000000+end.tv_nsec-start.tv_nsec;
    } else {
	temp.tv_sec = end.tv_sec-start.tv_sec;
	temp.tv_nsec = end.tv_nsec-start.tv_nsec;
    }
    return temp;
}
*/

inline static void __starlet$sub_time(struct timespec * time1, struct timespec* time2, struct timespec* result_time)
{
struct timespec temp;

	temp.tv_sec = time1->tv_sec - time2->tv_sec;
	temp.tv_nsec = time1->tv_nsec - time2->tv_nsec;

	*result_time = temp;
}





/*
 * INCrement , DECrement ...
 */
#define	$ATOMIC_INC(val)	__sync_fetch_and_add (&val, 1)
#define	$ATOMIC_DEC(val)	__sync_fetch_and_sub (&val, 1)

/*
 * Processing command line options stuff
 */
#define OPTS$K_INT	0		/* Integer parameter type		*/
#define OPTS$K_STR	1		/* Parameter is string			*/
#define OPTS$K_OPT	2		/* Presence - is ON, missing - - OFF	*/
#define	OPTS$K_PORT	3		/* A TCP/IP port number, NBO		*/
#define	OPTS$K_IP4	4		/* A TCP/IP IP adddres , NBO		*/
#define	OPTS$K_CONF	5		/* The options is a name of configuration
					file to be processed recursively	*/
#define OPTS$K_PWD	6		/* Parameter is password - don't show it*/


typedef struct _opts	{
		ASC	name;		/* Options name				*/
		void *	ptr;		/* A pointer to buffer which will accept an option's value	*/
		size_t	sz;		/* A size of target buffer		*/
		int	type;		/* Value type, see OPTS$K_* constants	*/
	} OPTS;

#define	OPTS_NULL { {0, 0}, NULL, 0, 0}

int	__starlet$getparams	(int, char *[], OPTS *);
int	__starlet$readparams	(int, char *[], OPTS *);
int	__starlet$readconfig	(char *, OPTS *);
int	__starlet$showparams	(OPTS *	opts);

int	__starlet$setlogfile	(const char *);
int	__starlet$rewindlogfile	(int);
int	__starlet$pattern_match	(char * str$, char * pattern$);

char *	__starlet$strstr	(char *s1, size_t s1len, char *s2, size_t s2len);

unsigned	__starlet$crc32c	(unsigned int crc, const void *buf, size_t buflen);



/**
 * @brief __starlet$bin2hex - convert a suquence of bytes from binary from
 *		to a hexadecimal string. It's expected that output buffer is
 *		enought to accept <source_length * 2> characters.
 *
 * @param srcbin	-	An address of source data buffer to convert from
 * @param dsthex	-	An address of the output buffer to accept hex-string
 * @param srcbinlen	-	A length of the source data
 *
 * @return	-	A length of the data in the output buffer
 *
 */
inline	static int __starlet$bin2hex
		(
		char * srcbin,
		char * dsthex,
		unsigned short  srcbinlen
		)
{
unsigned char    l = 0, h = 0;
int	retlen = srcbinlen * 2;

	for( ; srcbinlen; srcbinlen--, dsthex += 2, srcbin++)
		{
		h       = (*srcbin) >> 4;
		h	&= 0x0F;
		l       = (*srcbin) & 0x0F;

		*dsthex    = (h < 10) ? h + '0' : h + 'a' - 10;
		*(dsthex+1)= (l < 10) ? l + '0' : l + 'a' - 10;
		}

	return	retlen;
}

#define	$BIN2HEX(s,d,l)	__starlet$bin2hex((char*) s, (char*) d, (unsigned short) l)

/*
 *
 *  Description: removes leading and trailing spaces or tabs (HT and VT, CR, LF) from string
 *  Input:
 *	src:	a pointer to the buffer wit string to process
 *	srclen:	a length of the source buffer
 *
 *  Return:
 *	a length of the actual data in the source buffer
 *
 */
inline static int	__starlet$uncomment	(
		char	*src,
		int	srclen,
		char	marker
			)
{
int	count;
char *	cp, *cmnt = NULL;

	if ( !srclen || !src )
		return 0;

	/*
	 * Remove comments from end of string
	 */
	for (count = srclen, cp = src + (srclen - 1); count; count--, cp--)
		cmnt = *cp == marker ? cp : cmnt;

	if ( cmnt )
		{
		*cmnt = '\0';
		srclen = (int) (cmnt - src);
		}

	return	srclen;
}

/*
 *
 *  Description: removes leading and trailing spaces or tabs (HT and VT, CR, LF) from string
 *  Input:
 *	src:	a pointer to the buffer wit string to process
 *	srclen:	a length of the source buffer
 *
 *  Return:
 *	a length of the actual data in the source buffer
 *
 */
inline static int	__starlet$trim	(
		char	*src,
		int	srclen
			)
{
int	count;
char *	cp;

	if ( !srclen || !src )
		return 0;

	/*
	 * Trim all space and tabs at begin of the string ...
	 */
	for (count = 0, cp = src; isspace (*cp) && (count < srclen); count++, cp++);

	if ( count )
		{
		memmove(src, cp, srclen -= count);
		*(src + srclen) = '\0';
		}

	if ( !srclen )
		return 0;

	/*
	 * Trim spaces at end of string ...
	 */
	for (count = 0, cp = src + srclen; isspace (*(--cp)) && (count < srclen); count++);

	if ( count )
		{
		* (cp + 1) = '\0';
		srclen -= count;
		}

	return	srclen;
}

/*
 *
 *  Description: removes all spaces or tabs (HT and VT, CR, LF) from string
 *  Input:
 *	src:	a pointer to the buffer with string to process
 *	srclen:	a length of the source buffer
 *
 *  Return:
 *	a length of the actual data in the source buffer
 *
 */
inline static int	__starlet$collapse	(
		char	*src,
		int	srclen
			)
{
int	count;
char *	cp;

	if ( !srclen || !src )
		return 0;

	/*
	 * Remove all spaces or tabs
	 */
	for (count = 0, cp = src; srclen; src++, srclen--)
		if ( !isspace (*src) )
			{
			*(cp++) = *src;
			count++;
			}

	*cp = '\0';

	return	count;
}



/* Portable character check (remember EBCDIC). Do not use isalnum() because
   its behavior is altered by the current locale.
   See https://tools.ietf.org/html/rfc3986#section-2.3
*/
inline static	int __starlet$isunreserved
			(
		unsigned char in
			)
{
	return	( (in >= '0') && (in <= '9')
		|| ((in >= 'a') && (in <= 'z'))
		|| ((in >= 'A') && (in <= 'Z'))
		|| (in == '-')
		|| (in == '.')
		|| (in == '_')
		|| (in == ':')
		|| (in == '/')
		|| (in == '~') );
}

int	__starlet$url_encode	(char	*, int, char *, int, int *);
int	__starlet$url_decode	(char	*, int, char *, int, int *);



/*
*/
#define	STARLET$K_LOOKUP_NCASE	(1 << 0)
#define	STARLET$K_LOOKUP_ABBREV	(1 << 1)

typedef	struct _kwdent
{
	ASC *	kwd;
	union	{
		int	val;
		void *	ptr;
		};
} KWDENT;

inline	static	int	__starlet$lookup_key	(
			char	*src,
			int	srclen,

		KWDENT *	ktbl,
			int	ktblsz,

		KWDENT	**	kwd,

			int	flags
			)
{
int	status = STS$K_ERROR, len;
KWDENT *	k = ktbl;

	for ( k = ktbl, len = 0; ktblsz; ktblsz--, k++)
		{
		/* Exact comparing or abbreviated ? */
		if ( !(flags & STARLET$K_LOOKUP_ABBREV) )
			if ( srclen != k->kwd->len )
				continue;

		/*
		* We performs a comparing only in case when a compare length is
		* more then at previous step.
		*/
		if ( len < $MIN(srclen, k->kwd->len) )
			len = $MIN(srclen, k->kwd->len);
		else	continue;


		/* Comparing ... */
		status = (flags & STARLET$K_LOOKUP_NCASE) ?
#ifdef	WIN32

			_strnicmp
#else
			strncasecmp
#endif
			(src, k->kwd->sts, len) : memcmp(src, k->kwd->sts, len);

		if ( status )
			continue;
		}

	/* No matching ... */
	if ( status )
		return	STS$K_ERROR;

	*kwd = k;
}


#ifdef	__TRACE__
//	#define	$TRACEBACK(expr)	{if ( (expr) ) __starlet$traceback ( #expr, (expr) ); }
#endif


#ifndef	WIN32
#pragma GCC diagnostic pop
#endif

#pragma	pack (pop)

#ifdef __cplusplus
}
#endif

#endif	/*	__STARLET$UTILS__	*/
