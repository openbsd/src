/*	$OpenBSD: httpd.h,v 1.207 2026/12/29 12:19:06 rsadowski Exp $	*/

/*
 * Copyright (c) 2006 - 2015 Reyk Floeter <reyk@openbsd.org>
 * Copyright (c) 2006, 2007 Pierre-Yves Ritschard <pyr@openbsd.org>
 * Copyright (c) 2003, 2004 Henning Brauer <henning@openbsd.org>
 *
 * Permission to use, copy, modify, and distribute this software for any
 * purpose with or without fee is hereby granted, provided that the above
 * copyright notice and this permission notice appear in all copies.
 *
 * THE SOFTWARE IS PROVIDED "AS IS" AND THE AUTHOR DISCLAIMS ALL WARRANTIES
 * WITH REGARD TO THIS SOFTWARE INCLUDING ALL IMPLIED WARRANTIES OF
 * MERCHANTABILITY AND FITNESS. IN NO EVENT SHALL THE AUTHOR BE LIABLE FOR
 * ANY SPECIAL, DIRECT, INDIRECT, OR CONSEQUENTIAL DAMAGES OR ANY DAMAGES
 * WHATSOEVER RESULTING FROM LOSS OF USE, DATA OR PROFITS, WHETHER IN AN
 * ACTION OF CONTRACT, NEGLIGENCE OR OTHER TORTIOUS ACTION, ARISING OUT OF
 * OR IN CONNECTION WITH THE USE OR PERFORMANCE OF THIS SOFTWARE.
 */

#ifndef _HTTPD_H
#define _HTTPD_H

#include <sys/types.h>
#include <sys/socket.h>
#include <sys/queue.h>
#include <sys/tree.h>
#include <sys/time.h>

#include <net/if.h>
#include <netinet/in.h>

#include <stdarg.h>
#include <limits.h>
#include <event.h>
#include <imsg.h>
#include <tls.h>
#include <vis.h>

#include "patterns.h"

#ifndef nitems
#define nitems(_a) (sizeof((_a)) / sizeof((_a)[0]))
#endif

#define CONF_FILE		"/etc/httpd.conf"
#define HTTPD_USER		"www"
#define HTTPD_SERVERNAME	"OpenBSD httpd"
#define HTTPD_DOCROOT		"/htdocs"
#define HTTPD_ERRDOCTEMPLATE	"err" /* 3-char name */
#define HTTPD_ERRDOCROOT_MAX	(PATH_MAX - sizeof("000.html"))
#define HTTPD_INDEX		"index.html"
#define HTTPD_FCGI_SOCKET	"/run/slowcgi.sock"
#define HTTPD_LOGROOT		"/logs"
#define HTTPD_ACCESS_LOG	"access.log"
#define HTTPD_ERROR_LOG		"error.log"
#define HTTPD_MAX_ALIAS_IP	16
#define HTTPD_REALM_MAX		255
#define HTTPD_LOCATION_MAX	255
#define HTTPD_DEFAULT_TYPE	{ "bin", "application", "octet-stream", NULL }
#define HTTPD_LOGVIS		VIS_NL|VIS_TAB|VIS_CSTYLE
#define HTTPD_TLS_CERT		"/etc/ssl/server.crt"
#define HTTPD_TLS_KEY		"/etc/ssl/private/server.key"
#define HTTPD_TLS_CONFIG_MAX	511
#define HTTPD_TLS_CIPHERS	"secure"
#define HTTPD_TLS_DHE_PARAMS	"none"
#define HTTPD_TLS_ECDHE_CURVES	"default"
#define HTTPD_FCGI_NAME_MAX	512
#define HTTPD_FCGI_VAL_MAX	8192
#define HTTPD_HEADER_NAME_MAX	256
#define HTTPD_HEADER_VAL_MAX	8192
#define FD_RESERVE		5

#define SERVER_MAX_CLIENTS	1024
#define SERVER_TIMEOUT		600
#define SERVER_REQUESTTIMEOUT	60
#define SERVER_CACHESIZE	-1	/* use default size */
#define SERVER_NUMPROC		3
#define SERVER_MAXHEADERLENGTH	8192
#define SERVER_MAXHEADERS	100
#define SERVER_MAXREQUESTS	100	/* max requests per connection */
#define SERVER_MAXREQUESTBODY	1048576	/* 1M */
#define SERVER_BACKLOG		10
#define SERVER_OUTOF_FD_RETRIES	5
#define SERVER_MAX_PREFETCH	256
#define SERVER_MIN_PREFETCHED	32
#define SERVER_HSTS_DEFAULT_AGE	31536000
#define SERVER_MAX_RANGES	4
#define SERVER_DEF_TLS_LIFETIME	(2 * 3600)
#define SERVER_MIN_TLS_LIFETIME	(60)
#define SERVER_MAX_TLS_LIFETIME	(24 * 3600)

#define MEDIATYPE_NAMEMAX	128	/* file name extension */
#define MEDIATYPE_TYPEMAX	64	/* length of type/subtype */

#define CONFIG_RELOAD		0x00
#define CONFIG_MEDIA		0x01
#define CONFIG_SERVERS		0x02
#define CONFIG_AUTH		0x04
#define CONFIG_ALL		0xff

#define FCGI_CONTENT_SIZE	65535
#define FCGI_DEFAULT_PORT	"9000"

#define PROC_PARENT_SOCK_FILENO	3
#define PROC_MAX_INSTANCES	32

enum httpchunk {
	TOREAD_UNLIMITED		= -1,
	TOREAD_HTTP_HEADER		= -2,
	TOREAD_HTTP_CHUNK_LENGTH	= -3,
	TOREAD_HTTP_CHUNK_TRAILER	= -4,
	TOREAD_HTTP_NONE		= -5,
	TOREAD_HTTP_RANGE		= TOREAD_HTTP_CHUNK_LENGTH,
	TOREAD_HTTP_FINAL_CHUNK_TRAILER	= -6,
};

#if DEBUG
#define DPRINTF		log_debug
#else
#define DPRINTF(x...)	do {} while(0)
#endif

struct ctl_flags {
	uint8_t		 cf_opts;
	uint64_t	 cf_flags;
	uint8_t		 cf_tls_sid[TLS_MAX_SESSION_ID_LENGTH];
};

TAILQ_HEAD(kvlist, kv);
RB_HEAD(kvtree, kv);

struct kv {
	char			*kv_key;
	char			*kv_value;

	struct kvlist		 kv_children;
	struct kv		*kv_parent;
	TAILQ_ENTRY(kv)		 kv_entry;

	RB_ENTRY(kv)		 kv_node;
};

struct portrange {
	in_port_t		 val[2];
	uint8_t			 op;
};

struct address {
	struct sockaddr_storage	 ss;
	int			 ipproto;
	int			 prefixlen;
	struct portrange	 port;
	char			 ifname[IFNAMSIZ];
	TAILQ_ENTRY(address)	 entry;
};
TAILQ_HEAD(addresslist, address);

struct imsgev {
	struct imsgbuf		 ibuf;
	void			 (*handler)(int, short, void *);
	struct event		 ev;
	struct privsep_proc	*proc;
	void			*data;
	short			 events;
};

#define IMSG_DATA_SIZE(imsg)	((imsg)->hdr.len - IMSG_HEADER_SIZE)

enum imsg_type {
	IMSG_NONE,
	IMSG_CTL_OK,
	IMSG_CTL_FAIL,
	IMSG_CTL_VERBOSE,
	IMSG_CTL_PROCFD,
	IMSG_CTL_RESET,
	IMSG_CTL_SHUTDOWN,
	IMSG_CTL_NOTIFY,
	IMSG_CTL_END,
	IMSG_CTL_START,
	IMSG_CTL_REOPEN,
	IMSG_CFG_SERVER,
	IMSG_CFG_TLS,
	IMSG_CFG_MEDIA,
	IMSG_CFG_AUTH,
	IMSG_CFG_FCGI,
	IMSG_CFG_HEADERS,
	IMSG_CFG_HEADER_RULES,
	IMSG_CFG_DONE,
	IMSG_LOG_ACCESS,
	IMSG_LOG_ERROR,
	IMSG_LOG_OPEN,
	IMSG_TLSTICKET_REKEY
};

enum privsep_procid {
	PROC_ALL	= -1,
	PROC_PARENT	= 0,
	PROC_SERVER,
	PROC_LOGGER,
	PROC_MAX
};
extern enum privsep_procid privsep_process;

struct privsep_pipes {
	int				*pp_pipes[PROC_MAX];
};

struct privsep {
	struct privsep_pipes		*ps_pipes[PROC_MAX];
	struct privsep_pipes		*ps_pp;

	struct imsgev			*ps_ievs[PROC_MAX];
	const char			*ps_title[PROC_MAX];
	uint8_t				 ps_what[PROC_MAX];

	unsigned int			 ps_instances[PROC_MAX];
	unsigned int			 ps_instance;

	/* Event and signal handlers */
	struct event			 ps_evsigint;
	struct event			 ps_evsigterm;
	struct event			 ps_evsigchld;
	struct event			 ps_evsighup;
	struct event			 ps_evsigpipe;
	struct event			 ps_evsigusr1;

	int				 ps_noaction;
	struct passwd			*ps_pw;
	struct httpd			*ps_env;
};

struct privsep_proc {
	const char		*p_title;
	enum privsep_procid	 p_id;
	int			 (*p_cb)(int, struct privsep_proc *,
	    struct imsg *);
	void			 (*p_init)(struct privsep *,
	    struct privsep_proc *);
	const char		*p_chroot;
	struct privsep		*p_ps;
	void			 (*p_shutdown)(void);
	struct passwd		*p_pw;
};

struct privsep_fd {
	enum privsep_procid		 pf_procid;
	unsigned int			 pf_instance;
};

enum fcgistate {
	FCGI_READ_HEADER,
	FCGI_READ_CONTENT,
	FCGI_READ_PADDING
};

struct fcgi_data {
	enum fcgistate		 state;
	int			 toread;
	int			 padding_len;
	int			 type;
	int			 status;
	int			 headersdone;
	int			 headerssent;
};

struct range {
	off_t	start;
	off_t	end;
};

struct range_data {
	struct range		 range[SERVER_MAX_RANGES];
	int			 range_count;
	int			 range_index;
	off_t			 range_toread;

	/* For the Content headers in each part */
	struct media_type	*range_media;
	off_t			 range_total;
};

/* One HTTP request and its response */
struct server_request {
	struct client		*req_clt;
	struct server_config	*req_srv_conf;
	struct str_match	 req_srv_match;
	struct str_match	 req_loc_match;
	struct http_descriptor	*req_desc;
	struct http_descriptor	*req_resp;
	char			*req_remote_user;
	/* Allow header of a 405 */
	const char		*req_allow;

	/* file or FastCGI backend */
	int			 req_fd;
	struct bufferevent	*req_srvbev;
	int			 req_srvbev_throttled;
	struct evbuffer		*req_srvevb;
	struct range_data	 req_ranges;
	uint64_t		 req_boundary;
	struct fcgi_data	 req_fcgi;
	int			 req_chunk;
	int			 req_fcgi_count;
	const char		*req_fcgi_error;

	/* response writer */
	int			 req_resp_flags;
};

struct client {
	uint32_t		 clt_id;
	pid_t			 clt_pid;
	struct server		*clt_srv;
	uint32_t		 clt_srv_id;
	struct sockaddr_storage	 clt_srv_ss;

	int			 clt_s;
	in_port_t		 clt_port;
	struct sockaddr_storage	 clt_ss;
	struct bufferevent	*clt_bev;
	struct event		 clt_ev;
	int			 clt_sndbufsiz;
	struct tls		*clt_tls_ctx;

	off_t			 clt_toread;
	size_t			 clt_headerlen;
	int			 clt_headersdone;
	unsigned int		 clt_persist;
	unsigned int		 clt_pipelining;
	int			 clt_line;
	int			 clt_done;
	int			 clt_close_after_write;
	char			*clt_close_msg;
	int			 clt_inflight;

	struct evbuffer		*clt_log;
	struct timeval		 clt_tv_start;
	struct timeval		 clt_tv_last;
	struct server_request	*clt_req;

	SPLAY_ENTRY(client)	 clt_nodes;
};
SPLAY_HEAD(client_tree, client);

/* response writer flags */
#define SERVER_RESP_F_CLOSE		0x01	/* close after the response */
#define SERVER_RESP_F_HTTP10		0x02	/* HTTP/1.0 status line */
#define SERVER_RESP_F_NO_FRAMING	0x04	/* framing set by the caller */
/* response writer state */
#define SERVER_RESP_S_STARTED		0x10	/* status line and headers sent */
#define SERVER_RESP_S_NO_BODY		0x20	/* the body is dropped */
#define SERVER_RESP_S_CHUNKED		0x40	/* chunked encoding */

#define SRVFLAG_INDEX			0x0000000000000001ULL
#define SRVFLAG_NO_INDEX		0x0000000000000002ULL
#define SRVFLAG_AUTO_INDEX		0x0000000000000004ULL
#define SRVFLAG_NO_AUTO_INDEX		0x0000000000000008ULL
#define SRVFLAG_ROOT			0x0000000000000010ULL
#define SRVFLAG_LOCATION		0x0000000000000020ULL
#define SRVFLAG_FCGI			0x0000000000000040ULL
#define SRVFLAG_NO_FCGI			0x0000000000000080ULL
#define SRVFLAG_LOG			0x0000000000000100ULL
#define SRVFLAG_NO_LOG			0x0000000000000200ULL
#define SRVFLAG_ERRDOCS			0x0000000000000400ULL
#define SRVFLAG_SYSLOG			0x0000000000000800ULL
#define SRVFLAG_NO_SYSLOG		0x0000000000001000ULL
#define SRVFLAG_TLS			0x0000000000002000ULL
#define SRVFLAG_ACCESS_LOG		0x0000000000004000ULL
#define SRVFLAG_ERROR_LOG		0x0000000000008000ULL
#define SRVFLAG_AUTH			0x0000000000010000ULL
#define SRVFLAG_NO_AUTH			0x0000000000020000ULL
#define SRVFLAG_BLOCK			0x0000000000040000ULL
#define SRVFLAG_NO_BLOCK		0x0000000000080000ULL
#define SRVFLAG_LOCATION_MATCH		0x0000000000100000ULL
#define SRVFLAG_SERVER_MATCH		0x0000000000200000ULL
#define SRVFLAG_SERVER_HSTS		0x0000000000400000ULL
#define SRVFLAG_DEFAULT_TYPE		0x0000000000800000ULL
#define SRVFLAG_PATH_REWRITE		0x0000000001000000ULL
#define SRVFLAG_NO_PATH_REWRITE		0x0000000002000000ULL
#define SRVFLAG_GZIP_STATIC		0x0000000004000000ULL
#define SRVFLAG_NO_BANNER		0x0000000008000000ULL
#define SRVFLAG_NO_GZIP_STATIC		0x0000000010000000ULL
#define SRVFLAG_LOCATION_FOUND		0x0000000040000000ULL
#define SRVFLAG_LOCATION_NOT_FOUND	0x0000000080000000ULL
#define SRVFLAG_STATIC_CACHE_CONTROL	0x0000000100000000ULL
#define SRVFLAG_NO_STATIC_CACHE_CONTROL	0x0000000200000000ULL

#define SRVFLAG_BITS							\
	"\10\01INDEX\02NO_INDEX\03AUTO_INDEX\04NO_AUTO_INDEX"		\
	"\05ROOT\06LOCATION\07FCGI\10NO_FCGI\11LOG\12NO_LOG\13ERRDOCS"	\
	"\14SYSLOG\15NO_SYSLOG\16TLS\17ACCESS_LOG\20ERROR_LOG"		\
	"\21AUTH\22NO_AUTH\23BLOCK\24NO_BLOCK\25LOCATION_MATCH"		\
	"\26SERVER_MATCH\27SERVER_HSTS\30DEFAULT_TYPE\31PATH_REWRITE"	\
	"\32NO_PATH_REWRITE\34NO_BANNER\33GZIP_STATIC"			\
	"\35NO_GZIP_STATIC\37LOCATION_FOUND\40LOCATION_NOT_FOUND"	\
	"\41STATIC_CACHE_CONTROL\42NO_STATIC_CACHE_CONTROL"

#define TCPFLAG_NODELAY		0x01
#define TCPFLAG_NNODELAY	0x02
#define TCPFLAG_SACK		0x04
#define TCPFLAG_NSACK		0x08
#define TCPFLAG_BUFSIZ		0x10
#define TCPFLAG_IPTTL		0x20
#define TCPFLAG_IPMINTTL	0x40
#define TCPFLAG_NSPLICE		0x80
#define TCPFLAG_DEFAULT		0x00

#define TCPFLAG_BITS						\
	"\10\01NODELAY\02NO_NODELAY\03SACK\04NO_SACK"		\
	"\05SOCKET_BUFFER_SIZE\06IP_TTL\07IP_MINTTL\10NO_SPLICE"

#define HSTSFLAG_SUBDOMAINS	0x01
#define HSTSFLAG_PRELOAD	0x02
#define HSTSFLAG_BITS		"\10\01SUBDOMAINS\02PRELOAD"

#define TLSFLAG_CA		0x01
#define TLSFLAG_CRL		0x02
#define TLSFLAG_OPTIONAL	0x04
#define TLSFLAG_BITS		"\10\01CA\02CRL\03OPTIONAL"

enum log_format {
	LOG_FORMAT_COMMON,
	LOG_FORMAT_COMBINED,
	LOG_FORMAT_CONNECTION,
	LOG_FORMAT_FORWARDED
};

enum header_action {
	HEADER_ACTION_DROP,
	HEADER_ACTION_RETURN,
	HEADER_ACTION_RDR
};

#define HEADER_REMOVE		0x01
#define HEADER_ADD		0x02
#define HEADER_SET		0x04
#define HEADER_ALWAYS		0x08

struct header_imsg {
	uint32_t	id;		/* server conf id */
	uint32_t	flags;
	uint16_t	namelen;
	uint16_t	vallen;
};

struct header_rule_imsg {
	uint32_t		id;		/* server conf id */
	uint32_t		namelen;
	uint32_t		vallen;
	uint32_t		action;
	uint32_t		return_code;
	uint32_t		urilen;
};

struct log_file {
	char			log_name[PATH_MAX];
	int			log_fd;
	uint32_t		log_id;
	TAILQ_ENTRY(log_file)	log_entry;
};
extern TAILQ_HEAD(log_files, log_file) log_files;

struct media_type {
	char			 media_name[MEDIATYPE_NAMEMAX];
	char			 media_type[MEDIATYPE_TYPEMAX];
	char			 media_subtype[MEDIATYPE_TYPEMAX];
	char			*media_encoding;
	RB_ENTRY(media_type)	 media_entry;
};
RB_HEAD(mediatypes, media_type);

struct auth {
	char			 auth_htpasswd[PATH_MAX];
	uint32_t		 auth_id;
	TAILQ_ENTRY(auth)	 auth_entry;
};
TAILQ_HEAD(serverauth, auth);

struct server_tls_ticket {
	uint32_t	tt_id;
	uint32_t	tt_keyrev;
	unsigned char	tt_key[TLS_TICKET_KEY_SIZE];
};

struct fastcgi_param_imsg {
	uint32_t	id;	/* server conf id */
	uint16_t	namelen;
	uint16_t	vallen;
};

struct fastcgi_param {
	char				*name;
	char				*value;

	TAILQ_ENTRY(fastcgi_param)	 entry;
};
TAILQ_HEAD(server_fcgiparams, fastcgi_param);

struct custom_header {
	char				*name;
	char				*value;
	uint32_t			 flags;

	TAILQ_ENTRY(custom_header)	 entry;
};
TAILQ_HEAD(server_headers, custom_header);

struct header_rule {
	char				*name;
	char				*value;
	enum header_action		 action;
	u_int32_t			 return_code;
	char				*return_uri;

	TAILQ_ENTRY(header_rule)	 entry;
};
TAILQ_HEAD(server_header_rules, header_rule);

struct server_config {
	uint32_t			 id;
	uint32_t			 parent_id;
	char				 name[HOST_NAME_MAX + 1];
	char				 location[HTTPD_LOCATION_MAX];
	char				 root[PATH_MAX];
	char				 path[PATH_MAX];
	char				 index[PATH_MAX];
	char				 accesslog[PATH_MAX];
	char				 errorlog[PATH_MAX];
	struct media_type		 default_type;

	struct sockaddr_storage		 fastcgi_ss;

	in_port_t			 port;
	struct sockaddr_storage		 ss;
	int				 prefixlen;
	struct timeval			 timeout;
	struct timeval			 requesttimeout;
	uint32_t			 maxrequests;
	size_t				 maxrequestbody;

	uint8_t				*tls_ca;
	char				*tls_ca_file;
	size_t				 tls_ca_len;
	uint8_t				*tls_cert;
	size_t				 tls_cert_len;
	char				*tls_cert_file;
	char				 tls_ciphers[HTTPD_TLS_CONFIG_MAX];
	uint8_t				*tls_crl;
	char				*tls_crl_file;
	size_t				 tls_crl_len;
	char				 tls_dhe_params[HTTPD_TLS_CONFIG_MAX];
	char				 tls_ecdhe_curves[HTTPD_TLS_CONFIG_MAX];
	uint8_t				 tls_flags;
	uint8_t				*tls_key;
	size_t				 tls_key_len;
	char				*tls_key_file;
	uint32_t			 tls_protocols;
	uint8_t				*tls_ocsp_staple;
	size_t				 tls_ocsp_staple_len;
	char				*tls_ocsp_staple_file;
	struct server_tls_ticket	 tls_ticket_key;
	int				 tls_ticket_lifetime;

	uint64_t			 flags;
	int				 strip;
	uint8_t				 tcpflags;
	int				 tcpbufsiz;
	int				 tcpbacklog;
	uint8_t				 tcpipttl;
	uint8_t				 tcpipminttl;

	enum log_format			 logformat;
	struct log_file			*logaccess;
	struct log_file			*logerror;

	char				 auth_realm[HTTPD_REALM_MAX];
	uint32_t			 auth_id;
	const struct auth		*auth;

	int				 return_code;
	char				*return_uri;
	off_t				 return_uri_len;

	int				 hsts_max_age;
	uint8_t				 hsts_flags;

	struct server_fcgiparams	 fcgiparams;
	int				 fcgistrip;
	int				 fcgiallowchunked;
	struct server_header_rules	 header_rules;
	struct server_headers		 headers;
	char				 errdocroot[HTTPD_ERRDOCROOT_MAX];

	TAILQ_ENTRY(server_config)	 entry;
};
TAILQ_HEAD(serverhosts, server_config);

enum tls_config_type {
	TLS_CFG_CA,
	TLS_CFG_CERT,
	TLS_CFG_CRL,
	TLS_CFG_KEY,
	TLS_CFG_OCSP_STAPLE,
};

struct tls_config {
	uint32_t		 id;

	enum tls_config_type	 tls_type;
	size_t			 tls_len;
	size_t			 tls_chunk_len;
	size_t			 tls_chunk_offset;
};

struct server {
	TAILQ_ENTRY(server)	 srv_entry;
	struct server_config	 srv_conf;
	struct serverhosts	 srv_hosts;

	int			 srv_s;
	struct event		 srv_ev;
	struct event		 srv_evt;

	struct tls		*srv_tls_ctx;
	struct tls_config	*srv_tls_config;

	struct client_tree	 srv_clients;
};
TAILQ_HEAD(serverlist, server);

struct httpd {
	uint8_t			 sc_opts;
	uint64_t		 sc_flags;
	const char		*sc_conffile;
	struct event		 sc_ev;
	uint16_t		 sc_prefork_server;
	uint16_t		 sc_id;
	int			 sc_paused;
	char			*sc_chroot;
	char			*sc_logdir;

	uint8_t			 sc_tls_sid[TLS_MAX_SESSION_ID_LENGTH];

	struct serverlist	*sc_servers;
	struct mediatypes	*sc_mediatypes;
	struct media_type	 sc_default_type;
	struct serverauth	*sc_auth;

	struct privsep		*sc_ps;
	int			 sc_reload;

	int			 sc_custom_errdocs;
	char			 sc_errdocroot[HTTPD_ERRDOCROOT_MAX];
};

#define HTTPD_OPT_VERBOSE		0x01
#define HTTPD_OPT_NOACTION		0x04

/* parse.y */
int	 parse_config(const char *, struct httpd *);
int	 load_config(const char *, struct httpd *);
int	 cmdline_symset(char *);

/* server.c */
void			 server(struct privsep *, struct privsep_proc *);
int			 server_tls_cmp(struct server *, struct server *);
int			 server_tls_load_ca(struct server *);
int			 server_tls_load_crl(struct server *);
int			 server_tls_load_keypair(struct server *);
int			 server_tls_load_ocsp(struct server *);
void			 server_generate_ticket_key(struct server_config *);
int			 server_privinit(struct server *);
void			 server_purge(struct server *);
void			 serverconfig_free(struct server_config *);
void			 server_headers_free(struct server_headers *);
void			 server_header_rules_free(struct server_header_rules *);
void			 serverconfig_reset(struct server_config *);
int			 server_socket_af(struct sockaddr_storage *, in_port_t);
in_port_t		 server_socket_getport(struct sockaddr_storage *);
int			 server_socket_connect(struct sockaddr_storage *,
    in_port_t, struct server_config *);
void			 server_write(struct bufferevent *, void *);
void			 server_error(struct bufferevent *, short, void *);
void			 server_log(struct client *, const char *);
void			 server_sendlog(struct server_config *, int,
    const char *, ...)
	__attribute__((__format__(printf, 3, 4)));
void			 server_close(struct client *, const char *);
int			 server_client_cmp(struct client *, struct client *);
int			 server_bufferevent_printf(struct client *,
    const char *, ...)
	__attribute__((__format__(printf, 2, 3)));
int			 server_bufferevent_print(struct client *,
    const char *);
int			 server_bufferevent_write_buffer(struct client *,
    struct evbuffer *);
int			 server_bufferevent_add(struct event *, int);
struct server		*server_byaddr(struct sockaddr *, in_port_t);
struct server_config	*serverconfig_byid(uint32_t);
int			 server_foreach(int (*)(struct server *,
	struct server_config *, void *), void *);
struct server		*server_byname(struct server *);
struct server		*server_bysocket(struct server *);
int			 server_current_time(char *, size_t);

SPLAY_PROTOTYPE(client_tree, client, clt_nodes, server_client_cmp);

/* server_http.c */
void			 server_http(void);
int			 server_httpdesc_init(struct client *);
void			 server_read_http(struct bufferevent *, void *);
void			 server_abort_http(struct server_request *,
    unsigned int, const char *);
int			 server_http_access(struct server_request *,
    struct server_config *);
void			 server_http_wipe_auth(struct http_descriptor *);
int			 server_hsts_header(struct server_config *,
    struct kvtree *);
int			 server_custom_headers(struct server_config *,
    struct kvtree *, unsigned int);
struct header_rule	*server_match_header_rule(struct server_config *,
    struct http_descriptor *);
enum httpmethod		 server_httpmethod_byname(const char *);
const char		*server_httpmethod_byid(unsigned int);
const char		*server_httperror_byid(unsigned int);
void			 server_read_httpcontent(struct bufferevent *, void *);
void			 server_read_httpchunks(struct bufferevent *, void *);
void			 server_read_httprange(struct bufferevent *, void *);
int			 server_writeheader_http(struct server_request *req,
    struct kv *, void *);
int			 server_headers(struct server_request *, void *,
    int (*)(struct server_request *, struct kv *, void *), void *);
int			 server_response_http(struct server_request *,
    unsigned int, struct media_type *, off_t, time_t);
void			 server_reset_http(struct client *);
void			 server_close_http(struct client *);
int			 server_response(struct httpd *,
    struct server_request *);
const char		*server_root_strip(const char *, int);
struct server_config	*server_getlocation(struct server_request *,
    const char *);
int			 server_locationaccesstest(struct server_config *,
    const char *);
const char		*server_http_host(struct sockaddr_storage *, char *,
    size_t);
char			*server_http_parsehost(char *, char *, size_t, int *);
ssize_t			 server_http_time(time_t, char *, size_t);
int			 server_log_http(struct server_request *, unsigned int,
    size_t);
int			 server_resp_start(struct server_request *,
    unsigned int, struct kvtree *, off_t, int);
int			 server_resp_body(struct server_request *, const void *,
    size_t);
int			 server_resp_body_buffer(struct server_request *,
    struct evbuffer *);
int			 server_resp_end(struct server_request *);
void			 server_resp_abort(struct server_request *,
    const char *);
int			 server_resp_writable(struct server_request *);

/* server_file.c */
int	 server_file(struct httpd *, struct server_request *);
void	 server_file_error(struct bufferevent *, short, void *);

/* server_fcgi.c */
int	 server_fcgi(struct httpd *, struct server_request *);
int	 fcgi_add_stdin(struct server_request *, const char *, size_t);

/* httpd.c */
void			 event_again(struct event *, int, short,
    void (*)(int, short, void *), struct timeval *, struct timeval *, void *);
int			 expand_string(char *, size_t, const char *,
    const char *);
const char		*url_decode(char *);
char			*url_encode(const char *);
const char		*canonicalize_path(const char *, char *, size_t);
size_t			 path_info(char *);
char			*escape_html(const char *);
void			 socket_rlimit(int);
char			*evbuffer_getline(struct evbuffer *);
char			*get_string(uint8_t *, size_t);
void			*get_data(uint8_t *, size_t);
int			 sockaddr_cmp(struct sockaddr *, struct sockaddr *,
    int);
struct in6_addr		*prefixlen2mask6(uint8_t, uint32_t *);
uint32_t		 prefixlen2mask(uint8_t);
int			 accept_reserve(int, struct sockaddr *, socklen_t *,
    int, volatile int *);
struct kv		*kv_add(struct kvtree *, const char *, const char *);
int			 kv_set(struct kv *, char *, ...)
	__attribute__((__format__(printf, 2, 3)));
int			 kv_setkey(struct kv *, char *, ...)
	__attribute__((__format__(printf, 2, 3)));
void			 kv_delete(struct kvtree *, struct kv *);
void			 kv_purge(struct kvtree *);
void			 kv_free(struct kv *);
struct kv		*kv_find(struct kvtree *, struct kv *);
int			 kv_cmp(struct kv *, struct kv *);
struct media_type	*media_add(struct mediatypes *, struct media_type *);
void			 media_delete(struct mediatypes *, struct media_type *);
void			 media_purge(struct mediatypes *);
struct media_type	*media_find(struct mediatypes *, const char *);
struct media_type	*media_find_config(struct httpd *,
    struct server_config *, const char *);
int			 media_cmp(struct media_type *, struct media_type *);
RB_PROTOTYPE(kvtree, kv, kv_node, kv_cmp);
RB_PROTOTYPE(mediatypes, media_type, media_entry, media_cmp);
struct auth		*auth_add(struct serverauth *, struct auth *);
struct auth		*auth_byid(struct serverauth *, uint32_t);
void			 auth_free(struct serverauth *, struct auth *);
const char		*print_host(struct sockaddr_storage *, char *, size_t);
const char		*printb_flags(const uint64_t, const char *);
void			 getmonotime(struct timeval *);

void			 print_custom_header(const char *,
    const struct custom_header *);
int			 header_exists(struct server_config *, const char *);
struct custom_header	*header_dup(const struct custom_header *);
struct header_rule	*header_rule_dup(const struct header_rule *);
int			 parse_url(const char *, char **, char **, char **);

extern struct httpd *httpd_env;

/* proc.c */
enum privsep_procid	 proc_getid(struct privsep_proc *, unsigned int,
    const char *);
void			 proc_init(struct privsep *, struct privsep_proc *,
    unsigned int, int,
    char *, int, char **, enum privsep_procid);
void			 proc_kill(struct privsep *);
void			 proc_connect(struct privsep *);
void			 proc_dispatch(int, short event, void *);
void			 proc_run(struct privsep *, struct privsep_proc *,
    struct privsep_proc *, unsigned int,
    void (*)(struct privsep *, struct privsep_proc *, void *), void *);
void			 proc_range(struct privsep *, enum privsep_procid,
    int *, int *);
int			 proc_compose_imsg(struct privsep *,
    enum privsep_procid, int, u_int16_t, u_int32_t, int, void *, u_int16_t);
int			 proc_compose(struct privsep *, enum privsep_procid,
    uint16_t, void *, uint16_t);
int			 proc_composev_imsg(struct privsep *,
    enum privsep_procid, int, u_int16_t, u_int32_t, int, const struct iovec *,
    int);
int			 proc_composev(struct privsep *, enum privsep_procid,
    uint16_t, const struct iovec *, int);
void			 proc_forward_imsg(struct privsep *, struct imsg *,
    enum privsep_procid);
struct imsgbuf		*proc_ibuf(struct privsep *, enum privsep_procid, int);
struct imsgev		*proc_iev(struct privsep *, enum privsep_procid, int);
int			 proc_flush_imsg(struct privsep *, enum privsep_procid,
    int);
void			 imsg_event_add(struct imsgev *);
int			 imsg_compose_event(struct imsgev *, uint16_t, uint32_t,
    pid_t, int, void *, uint16_t);
int			 imsg_composev_event(struct imsgev *, uint16_t,
    uint32_t, pid_t, int, const struct iovec *, int);

/* config.c */
int	 config_init(struct httpd *);
void	 config_purge(struct httpd *, unsigned int);
int	 config_setreset(struct httpd *, unsigned int);
int	 config_getreset(struct httpd *, struct imsg *);
int	 config_getcfg(struct httpd *, struct imsg *);
int	 config_setserver(struct httpd *, struct server *);
int	 config_setserver_tls(struct httpd *, struct server *);
int	 config_setserver_fcgiparams(struct httpd *, struct server *);
int	 config_setserver_headers(struct httpd *, struct server *);
int	 config_setserver_header_rules(struct httpd *, struct server *);
void	 config_inherit_headers(struct httpd *, struct server *);
void	 config_inherit_header_rules(struct httpd *, struct server *);
int	 config_getserver(struct httpd *, struct imsg *);
int	 config_getserver_tls(struct httpd *, struct imsg *);
int	 config_getserver_fcgiparams(struct httpd *, struct imsg *);
int	 config_getserver_header_rules(struct httpd *, struct imsg *);
int	 config_getserver_headers(struct httpd *, struct imsg *);
int	 config_setmedia(struct httpd *, struct media_type *);
int	 config_getmedia(struct httpd *, struct imsg *);
int	 config_setauth(struct httpd *, struct auth *);
int	 config_getauth(struct httpd *, struct imsg *);

/* logger.c */
void	 logger(struct privsep *, struct privsep_proc *);
int	 logger_open_priv(struct imsg *);

#endif /* _HTTPD_H */
