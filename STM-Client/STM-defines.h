/*
** ++
**
**	ENVIRONMENT: Linux
**
**	ABSTRACT:   Some useful defines for STM-CLient process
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


/*
** System includes
*/
#include <sys/socket.h>
#include <sys/types.h>
#include <sys/wait.h>
#include <signal.h>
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


/*
** Defines and icnludes for enable extend trace and logging
*/
#define     __TRACE__           /* Enable $TRACE facility macro                     */
#define		_DEBUG              /* Turn ON additional debuging output of the $LOG	*/
#define     __FAC__	""          /* Enable empty FAC prefix                          */
#include    "../StarLet.h"      /* Trace and logging utils                          */


/*
** User defines: maximum size of one chunk, name of named pipe etc
*/
#define     MAX_CHUNK_SZ        4096
#define     MAX_CHUNK_COUNT     50
#define     TORRENT_NP_NAME     "stm-dwnldr-pipe"
#define     MAIN_NP_NAME        "stm-main-pipe"
#define     MAIN_NP_SIZE        256
#define     ARR_MAX_SIZE        256


/*
** Contains one chunk of video stream (aka size prefixed string)
*/
typedef struct chunk
{
    unsigned int size;
    char data[MAX_CHUNK_SZ];
}
CHUNK;


/*
** Contains process information
*/
typedef struct proc_info
{
    pid_t pid, ppid;                /* pid of process and parent pid                        */
    int fd;                         /* descriptor of named pipe, corresponding this process */
    char pipe_name[ARR_MAX_SIZE];   /* name of named pip                                    */
    char content_id[ARR_MAX_SIZE];  /* content_id                                           */
}
PROC_INFO;


/*
** Structure for send/receive data between threads of STM-agent process
*/
typedef struct stream_buffer
{
    int count;
    int top, end;
    CHUNK chunks[MAX_CHUNK_COUNT];
}
STM_BUFFER;


/*
** Implementation of list which contains socket descriptors
*/
typedef struct sock_list
{
    int client_sock;
    sock_list *next, *prev;

}
SOCK_LIST;


/*
** functions for starting downloader and streaming processes
*/
int start_stream_agent(char* content_id, int client_sock);
//void* start_stream_agent(void *arg);
int start_downloader(char* init_id);


#endif // STMDEFINES_H
