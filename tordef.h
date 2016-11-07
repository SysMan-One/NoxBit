/********************************************************************************************************************************/
/* Created:  3-Nov-2016 17:56:21 by OpenVMS SDL EV2-3      */
/* Source:  03-NOV-2016 17:56:19 SYSMAN$DKA100:[LAISHEV.WORK.BIT-TORRENT]TORDEF.SDL;8 */
/********************************************************************************************************************************/
/*** MODULE TORDEF IDENT TORDEF-1-X ***/
#ifndef __TORDEF_LOADED
#define __TORDEF_LOADED 1
 
#pragma __nostandard			 /* This file uses non-ANSI-Standard features */
#pragma __member_alignment __save
#pragma __nomember_alignment
#ifdef __INITIAL_POINTER_SIZE			 /* Defined whenever ptr size pragmas supported */
#pragma __required_pointer_size __save		 /* Save the previously-defined required ptr size */
#pragma __required_pointer_size __short		 /* And set ptr size default to 32-bit pointers */
#endif
 
#ifdef __cplusplus
    extern "C" {
#define __unknown_params ...
#define __optional_params ...
#else
#define __unknown_params
#define __optional_params ...
#endif
 
#ifndef __struct
#if !defined(__VAXC)
#define __struct struct
#else
#define __struct variant_struct
#endif
#endif
 
#ifndef __union
#if !defined(__VAXC)
#define __union union
#else
#define __union variant_union
#endif
#endif
 
/*++                                                                        */
/* Facility:                                                                */
/*	BitTorrent                                                          */
/*                                                                          */
/* Abstract:                                                                */
/*	The BitTorrent Data types & structures definitions based on:        */
/*		http://www.bittorrent.org/beps/bep_0001.html                */
/*		http://xbtt.sourceforge.net/tracker/                        */
/*		http://www.libtorrent.org/udp_tracker_protocol.html         */
/*		https://wiki.theory.org/index.php/BitTorrentSpecification   */
/*                                                                          */
/*	                                                                    */
/* Author:                                                                  */
/*	Ruslan R. Laishev                                                   */
/*                                                                          */
/*  Creation Date: 17-AUG-2015                                              */
/*                                                                          */
/* Modification History:                                                    */
/*                                                                          */
/*	10-NOV-2015	RRL	Added general request header structure.     */
/*                                                                          */
/*--                                                                        */
/* General TCP/IP primitives , data & structure definitions                 */
/*++                                                                        */
/*	UDP Torrent Tracker section                                         */
/*--                                                                        */
#define TOR$K_PORT 2710                 /* Default UDP/HTTP port number     */
#define ACT$TOR$_CONNECT 0
#define ACT$TOR$_ANNOUNCE 1
#define ACT$TOR$_SCRAPE 2
#define ACT$TOR$_ERROR 3
#define EVT$TOR$_NONE 0
#define EVT$TOR$_COMPLETED 1
#define EVT$TOR$_STARTED 2
#define EVT$TOR$_STOPPED 3
/*	General request header                                              */
#define RQH$K_SZ 16
	
#ifdef __NEW_STARLET
typedef struct _tor$_rqh {
    unsigned __int64 rqh$q_cid;         /* 64-bit integer       connection_id   0x41727101980 */
    unsigned int rqh$l_act;             /* 32-bit integer       action  0   */
    unsigned int rqh$l_tid;             /* 2-bit integer        transaction_id */
    } TOR$_RQH;
#else	    /* __OLD_STARLET */
struct tor$_rqh {
    unsigned int rqh$q_cid [2];         /* 64-bit integer       connection_id   0x41727101980 */
    unsigned int rqh$l_act;             /* 32-bit integer       action  0   */
    unsigned int rqh$l_tid;             /* 2-bit integer        transaction_id */
    } ;
#endif	    /* #ifdef __NEW_STARLET */
/*	Connection request                                                  */
	
#ifdef __NEW_STARLET
typedef struct _tor$_creq {
    unsigned __int64 creq$q_cid;        /* 64-bit integer	connection_id	0x41727101980 */
    unsigned int creq$l_act;            /* 32-bit integer	action	0   */
    unsigned int creq$l_tid;            /* 2-bit integer	transaction_id */
    } TOR$_CREQ;
#else	    /* __OLD_STARLET */
struct tor$_creq {
    unsigned int creq$q_cid [2];        /* 64-bit integer	connection_id	0x41727101980 */
    unsigned int creq$l_act;            /* 32-bit integer	action	0   */
    unsigned int creq$l_tid;            /* 2-bit integer	transaction_id */
    } ;
#endif	    /* #ifdef __NEW_STARLET */
/*	Connection answer                                                   */
	
#ifdef __NEW_STARLET
typedef struct _tor$_cans {
    unsigned int cans$l_act;            /* 32-bit integer	action      */
    unsigned int cans$l_tid;            /* 32-bit integer	transaction_id  */
    unsigned __int64 cans$q_cid;        /* 64-bit integer	connection_id  */
    } TOR$_CANS;
#else	    /* __OLD_STARLET */
struct tor$_cans {
    unsigned int cans$l_act;            /* 32-bit integer	action      */
    unsigned int cans$l_tid;            /* 32-bit integer	transaction_id  */
    unsigned int cans$q_cid [2];        /* 64-bit integer	connection_id  */
    } ;
#endif	    /* #ifdef __NEW_STARLET */
/*	Annnounce request                                                   */
#define AREQ$M_AUTH 0x1
#define AREQ$M_REQS 0x2
	
#ifdef __NEW_STARLET
typedef struct _tor$_areq {
    unsigned __int64 areq$q_cid;        /* 64-bit integer	connection_id	0x41727101980 */
    unsigned int areq$l_act;            /* 32-bit integer	action	1   */
    unsigned int areq$l_tid;            /* 2-bit integer	transaction_id */
    unsigned char areq$b_info_hash [20]; /* 20-byte string	info_hash   */
    unsigned char areq$b_peer_id [20];  /* 20-byte string	peer_id     */
    unsigned __int64 areq$q_downloaded; /* 64-bit integer	downloaded  */
    unsigned __int64 areq$q_left;       /* 64-bit integer	left        */
    unsigned __int64 areq$q_uploaded;   /* 64-bit integer	uploaded    */
    unsigned int areq$l_event;          /* 32-bit integer	event       */
    IP4_ADDR areq$r_ip4;                /* 32-bit integer	IP address	0 */
    unsigned int areq$l_key;            /* 32-bit integer	key         */
    int areq$l_num_want;                /* 32-bit integer	num_want	-1 */
    unsigned short int areq$w_port;     /* 16-bit integer	port        */
    __union  {
        short int areq$w_opts;
        __struct  {
            unsigned areq$v_auth : 1;
            unsigned areq$v_reqs : 1;
            unsigned areq$v_fill_2_ : 6;
            } areq$r_fill_1_;
        } areq$r_fill_0_;
    } TOR$_AREQ;
 
#if !defined(__VAXC)
#define areq$w_opts areq$r_fill_0_.areq$w_opts
#define areq$v_auth areq$r_fill_0_.areq$r_fill_1_.areq$v_auth
#define areq$v_reqs areq$r_fill_0_.areq$r_fill_1_.areq$v_reqs
#endif		/* #if !defined(__VAXC) */
 
#else	    /* __OLD_STARLET */
struct tor$_areq {
    unsigned int areq$q_cid [2];        /* 64-bit integer	connection_id	0x41727101980 */
    unsigned int areq$l_act;            /* 32-bit integer	action	1   */
    unsigned int areq$l_tid;            /* 2-bit integer	transaction_id */
    unsigned char areq$b_info_hash [20]; /* 20-byte string	info_hash   */
    unsigned char areq$b_peer_id [20];  /* 20-byte string	peer_id     */
    unsigned int areq$q_downloaded [2]; /* 64-bit integer	downloaded  */
    unsigned int areq$q_left [2];       /* 64-bit integer	left        */
    unsigned int areq$q_uploaded [2];   /* 64-bit integer	uploaded    */
    unsigned int areq$l_event;          /* 32-bit integer	event       */
    union ip4_addr areq$r_ip4;          /* 32-bit integer	IP address	0 */
    unsigned int areq$l_key;            /* 32-bit integer	key         */
    int areq$l_num_want;                /* 32-bit integer	num_want	-1 */
    unsigned short int areq$w_port;     /* 16-bit integer	port        */
    __union  {
        short int areq$w_opts;
        __struct  {
            unsigned areq$v_auth : 1;
            unsigned areq$v_reqs : 1;
            unsigned areq$v_fill_2_ : 6;
            } areq$r_fill_1_;
        } areq$r_fill_0_;
    } ;
 
#if !defined(__VAXC)
#define areq$w_opts areq$r_fill_0_.areq$w_opts
#define areq$v_auth areq$r_fill_0_.areq$r_fill_1_.areq$v_auth
#define areq$v_reqs areq$r_fill_0_.areq$r_fill_1_.areq$v_reqs
#endif		/* #if !defined(__VAXC) */
 
#endif	    /* #ifdef __NEW_STARLET */
#define AANS$K_SZ 20
	
#ifdef __NEW_STARLET
typedef struct _tor$_aans {
    unsigned int aans$l_act;            /* 32-bit integer	action	1   */
    unsigned int aans$l_tid;            /* 32-bit integer	transaction_id */
    unsigned int aans$l_delta;          /* 32-bit integer	interval    */
    unsigned int aans$l_leechers;       /* 32-bit integer	leechers    */
    unsigned int aans$l_seeders;        /* 32-bit integer	seeders     */
    __struct  {
        IP4_ADDR aans$r_addr;           /* 20 + 6 * n	32-bit integer	IP address */
        unsigned short int aans$w_port; /* 24 + 6 * n	16-bit integer	TCP port */
        } aans$r__s [1];
    } TOR$_AANS;
 
#if !defined(__VAXC)
#define aans$r_addr aans$r_addr
#define aans$w_port aans$w_port
#endif		/* #if !defined(__VAXC) */
 
#else	    /* __OLD_STARLET */
struct tor$_aans {
    unsigned int aans$l_act;            /* 32-bit integer	action	1   */
    unsigned int aans$l_tid;            /* 32-bit integer	transaction_id */
    unsigned int aans$l_delta;          /* 32-bit integer	interval    */
    unsigned int aans$l_leechers;       /* 32-bit integer	leechers    */
    unsigned int aans$l_seeders;        /* 32-bit integer	seeders     */
    __struct  {
        union ip4_addr aans$r_addr;     /* 20 + 6 * n	32-bit integer	IP address */
        unsigned short int aans$w_port; /* 24 + 6 * n	16-bit integer	TCP port */
        } aans$r__s [1];
    } ;
 
#if !defined(__VAXC)
#define aans$r_addr aans$r_addr
#define aans$w_port aans$w_port
#endif		/* #if !defined(__VAXC) */
 
#endif	    /* #ifdef __NEW_STARLET */
/*	Scrape request                                                      */
#define SREQ$K_SZ 16
	
#ifdef __NEW_STARLET
typedef struct _tor$_sreq {
    unsigned __int64 sreq$q_cid;        /* 64-bit integer	connection_id	0x41727101980 */
    unsigned int sreq$l_act;            /* 32-bit integer	action	1   */
    unsigned int sreq$l_tid;            /* 32-bit integer	transaction_id */
    __struct  {
        unsigned char sreq$b_info_hash [20];
        } sreq$r__s [1];
    } TOR$_SREQ;
 
#if !defined(__VAXC)
#define sreq$b_info_hash sreq$b_info_hash
#endif		/* #if !defined(__VAXC) */
 
#else	    /* __OLD_STARLET */
struct tor$_sreq {
    unsigned int sreq$q_cid [2];        /* 64-bit integer	connection_id	0x41727101980 */
    unsigned int sreq$l_act;            /* 32-bit integer	action	1   */
    unsigned int sreq$l_tid;            /* 32-bit integer	transaction_id */
    __struct  {
        unsigned char sreq$b_info_hash [20];
        } sreq$r__s [1];
    } ;
 
#if !defined(__VAXC)
#define sreq$b_info_hash sreq$b_info_hash
#endif		/* #if !defined(__VAXC) */
 
#endif	    /* #ifdef __NEW_STARLET */
	
#ifdef __NEW_STARLET
typedef struct _tor$_sans {
    unsigned int sans$l_act;            /* 32-bit integer	action	1   */
    unsigned int sans$l_tid;            /* 32-bit integer	transaction_id */
    __struct  {
        unsigned int sans$l_seeders;
        unsigned int sans$l_completed;
        unsigned int sans$l_leechers;
        } sans$r__s [1];
    } TOR$_SANS;
 
#if !defined(__VAXC)
#define sans$l_seeders sans$l_seeders
#define sans$l_completed sans$l_completed
#define sans$l_leechers sans$l_leechers
#endif		/* #if !defined(__VAXC) */
 
#else	    /* __OLD_STARLET */
struct tor$_sans {
    unsigned int sans$l_act;            /* 32-bit integer	action	1   */
    unsigned int sans$l_tid;            /* 32-bit integer	transaction_id */
    __struct  {
        unsigned int sans$l_seeders;
        unsigned int sans$l_completed;
        unsigned int sans$l_leechers;
        } sans$r__s [1];
    } ;
 
#if !defined(__VAXC)
#define sans$l_seeders sans$l_seeders
#define sans$l_completed sans$l_completed
#define sans$l_leechers sans$l_leechers
#endif		/* #if !defined(__VAXC) */
 
#endif	    /* #ifdef __NEW_STARLET */
/*                                                                          */
	
#ifdef __NEW_STARLET
typedef struct _tor$_err {
    unsigned int err$l_act;             /* 32-bit integer	action	1   */
    unsigned int err$l_tid;             /* 32-bit integer	transaction_id */
    unsigned char err$b_msg [1];
    } TOR$_ERR;
#else	    /* __OLD_STARLET */
struct tor$_err {
    unsigned int err$l_act;             /* 32-bit integer	action	1   */
    unsigned int err$l_tid;             /* 32-bit integer	transaction_id */
    unsigned char err$b_msg [1];
    } ;
#endif	    /* #ifdef __NEW_STARLET */
/*	General request structure                                           */
	
#ifdef __NEW_STARLET
typedef struct _tor$_req {
    unsigned __int64 req$q_cid;         /* 64-bit integer       connection_id   0x41727101980 */
    unsigned int req$l_act;             /* 32-bit integer       action  0   */
    unsigned int req$l_tid;             /* 2-bit integer        transaction_id */
    __union  {
        TOR$_CREQ req$r_creq;
        TOR$_AREQ req$r_areq;
        TOR$_SREQ req$r_sreq;
        } req$r__reqdata;
    } TOR$_REQ;
 
#if !defined(__VAXC)
#define req$r_creq req$r__reqdata.req$r_creq
#define req$r_areq req$r__reqdata.req$r_areq
#define req$r_sreq req$r__reqdata.req$r_sreq
#endif		/* #if !defined(__VAXC) */
 
#else	    /* __OLD_STARLET */
struct tor$_req {
    unsigned int req$q_cid [2];         /* 64-bit integer       connection_id   0x41727101980 */
    unsigned int req$l_act;             /* 32-bit integer       action  0   */
    unsigned int req$l_tid;             /* 2-bit integer        transaction_id */
    __union  {
        struct tor$_creq req$r_creq;
        struct tor$_areq req$r_areq;
        struct tor$_sreq req$r_sreq;
        } req$r__reqdata;
    } ;
 
#if !defined(__VAXC)
#define req$r_creq req$r__reqdata.req$r_creq
#define req$r_areq req$r__reqdata.req$r_areq
#define req$r_sreq req$r__reqdata.req$r_sreq
#endif		/* #if !defined(__VAXC) */
 
#endif	    /* #ifdef __NEW_STARLET */
 
#pragma __member_alignment __restore
#ifdef __INITIAL_POINTER_SIZE			 /* Defined whenever ptr size pragmas supported */
#pragma __required_pointer_size __restore		 /* Restore the previously-defined required ptr size */
#endif
#ifdef __cplusplus
    }
#endif
#pragma __standard
 
#endif /* __TORDEF_LOADED */
 
