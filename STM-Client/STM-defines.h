/*
** ++
**
**	ENVIRONMENT: Linux
**
**	ABSTRACT:
**
**	AUTHOR: Artem R. Laishev
**
**	CREATION DATE: 31-AUG-2015
**
**	MODIFICATION HISTORY:
**
**		NONE
**
** --
**/
#ifndef STMDEFINES_H
#define STMDEFINES_H

#include <sys/socket.h>
#include <sys/types.h>
#include <sys/stat.h>
#include <sys/prctl.h>
#include <fcntl.h>
#include <dirent.h>
#include <unistd.h>
#include <netinet/in.h>
#include <arpa/inet.h>
#include <netdb.h>
#include <string.h>
#include <fcntl.h>
#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <pthread.h>
#include <list>
#include <map>

#define     __TRACE__           /* Enable $TRACE facility macro                     */
#define		_DEBUG              /* Turn ON additional debuging output of the $LOG	*/
#define	__FAC__	""              /* Enable empty FAC prefix                          */
#include "../StarLet.h"


#define     MAX_CHUNK_SZ        4096
#define     MAX_CHUNK_COUNT     10
#define     NAMEDPIPE_NAME      "/tmp/stm-dwnldr-pipe"
#define     NAMEDPIPE_SIZE      256

/*
** Contains one chunk of video stream
*/
typedef struct chunk
{
    unsigned int size;
    char data[MAX_CHUNK_SZ];
} CHUNK;

/*
** Structure for send/receive data between threads of STM-agent process
*/
typedef struct stream_buffer
{
    int count;
    int top, end;
    CHUNK chunks[MAX_CHUNK_COUNT];
} STM_BUFFER;


int start_stream_agent(char* content_id, int client_sock);
int start_downloader(char *content_id);



#endif // STMDEFINES_H
