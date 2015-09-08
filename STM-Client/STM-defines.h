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


#define     __TRACE__           /* Enable $TRACE facility macro				*/
#define		_DEBUG              /* Turn ON additional debuging output of the $LOG	*/
#include "../__Utils.h"


#define     MAX_CHUNK_SZ        4096
#define     MAX_CHUNK_COUNT     10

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


int start_stream_agent(int client_sock);
void* scan_dir(void *arg);


#endif // STMDEFINES_H
