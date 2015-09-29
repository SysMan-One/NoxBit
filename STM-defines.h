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

#ifdef __cplusplus
extern "C" {
#endif

#include	"STM-RPC/STM_Reqs.h"


/*
** User defines: maximum size of one chunk, name of named pipe etc
*/
#define     MAX_BUF_SZ		4096
#define     MAX_BUF_COUNT	50
#define     DWN_NP_NAME		"/tmp/stm-dwnldr-pipe"
#define     ARR_MAX_SIZE        64


/*
** Header of answer which will be sent to client
*/
static const char ans[] = {
				"HTTP/1.1 200 OK\r\n"
				"Version: HTTP/1.1\r\n"
				"Content-Type: application/octet-stream\r\n"
				"\r\n"
			  };

/*
** Store chunk of any data with prefix field 'len' in bytes
*/
typedef struct buffer
{
    unsigned int len;
    char data[MAX_BUF_SZ];
}
BUFFER;


/*
** Contains process information
*/
typedef struct proc_info
{
    pid_t pid, ppid;			/* pid of process and parent pid                        */
    int fd;				/* store descriptor of named pipe for Downloader or
						socket descriptor for Agents			*/
    char content_id[STMS_K_MAXCIDLEN];	/* content_id                                           */
}
PROC_INFO;


/*
** Structure for send/receive data between threads of STM-agent process
*/
typedef struct stream_buffer
{
    int count;
    int top, end;
    BUFFER chunks[MAX_BUF_COUNT];
}
STM_BUFFER;


/*
** Implementation of list which contains socket descriptors
*/
typedef struct sock_list
{
    int client_sock;
    struct sock_list *next, *prev;

}
SOCK_LIST;

#ifdef __cplusplus
}
#endif

#endif // STMDEFINES_H
