/*	$OpenBSD: server_fcgi.c,v 1.118 2026/12/31 12:49:11 bluhm Exp $	*/

/*
 * Copyright (c) 2014 Florian Obser <florian@openbsd.org>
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

#include <sys/types.h>
#include <sys/time.h>
#include <sys/socket.h>
#include <sys/un.h>

#include <netinet/in.h>
#include <arpa/inet.h>

#include <limits.h>
#include <errno.h>
#include <stdlib.h>
#include <string.h>
#include <stdio.h>
#include <time.h>
#include <ctype.h>
#include <event.h>
#include <unistd.h>

#include "httpd.h"
#include "http.h"
#include "log.h"

#define FCGI_PADDING_SIZE	 255
#define FCGI_RECORD_SIZE	 \
    (sizeof(struct fcgi_record_header) + FCGI_CONTENT_SIZE + FCGI_PADDING_SIZE)

#define FCGI_BEGIN_REQUEST	 1
#define FCGI_ABORT_REQUEST	 2
#define FCGI_END_REQUEST	 3
#define FCGI_PARAMS		 4
#define FCGI_STDIN		 5
#define FCGI_STDOUT		 6
#define FCGI_STDERR		 7
#define FCGI_DATA		 8
#define FCGI_GET_VALUES		 9
#define FCGI_GET_VALUES_RESULT	10
#define FCGI_UNKNOWN_TYPE	11
#define FCGI_MAXTYPE		(FCGI_UNKNOWN_TYPE)

#define FCGI_RESPONDER		 1

struct fcgi_record_header {
	uint8_t		version;
	uint8_t		type;
	uint16_t	id;
	uint16_t	content_len;
	uint8_t		padding_len;
	uint8_t		reserved;
} __packed;

struct fcgi_begin_request_body {
	uint16_t	role;
	uint8_t		flags;
	uint8_t		reserved[5];
} __packed;

struct server_fcgi_param {
	int		total_len;
	uint8_t		buf[FCGI_RECORD_SIZE];
};

int	server_fcgi_header(struct server_request *, unsigned int);
void	server_fcgi_error(struct bufferevent *, short, void *);
void	server_fcgi_read(struct bufferevent *, void *);
int	server_fcgi_writeheader(struct server_request *, struct kv *, void *);
int	server_fcgi_writechunk(struct server_request *);
int	server_fcgi_getheaders(struct server_request *);
int	fcgi_add_param(struct server_fcgi_param *, const char *, const char *,
    struct server_request *);
void	server_fcgi_err_log(struct server_request *);
static void	server_fcgi_close(struct server_request *);
static int	fcgi_is_header_name(const char *);
static int	server_fcgi_read_header(struct server_request *);
static int	server_fcgi_read_content(struct server_request *);
static void	server_fcgi_read_padding(struct server_request *);
static void	server_fcgi_end_request(struct server_request *);

int
server_fcgi(struct httpd *env, struct server_request *req)
{
	struct client			*clt = req->req_clt;
	struct server_fcgi_param	 param;
	struct server_config		*srv_conf = req->req_srv_conf;
	struct http_descriptor		*desc = req->req_desc;
	struct fcgi_record_header	*h;
	struct fcgi_begin_request_body	*begin;
	struct fastcgi_param		*fcgiparam;
	char				 hbuf[HOST_NAME_MAX + 1];
	size_t				 scriptlen;
	int				 pathlen;
	int				 fd = -1, ret;
	const char			*stripped, *alias, *errstr = NULL;
	char				*query_alias, *str, *script = NULL;

	if ((fd = socket(srv_conf->fastcgi_ss.ss_family,
	    SOCK_STREAM | SOCK_NONBLOCK, 0)) == -1)
		goto fail;
	if ((connect(fd, (struct sockaddr *)&srv_conf->fastcgi_ss,
	    srv_conf->fastcgi_ss.ss_len)) == -1) {
		if (errno != EINPROGRESS)
			goto fail;
	}

	memset(hbuf, 0, sizeof(hbuf));
	req->req_fcgi.state = FCGI_READ_HEADER;
	req->req_fcgi.toread = sizeof(struct fcgi_record_header);
	req->req_fcgi.status = 200;
	req->req_fcgi.headersdone = 0;
	req->req_fcgi.headerssent = 0;

	if (req->req_srvevb != NULL)
		evbuffer_free(req->req_srvevb);

	req->req_srvevb = evbuffer_new();
	if (req->req_srvevb == NULL) {
		errstr = "failed to allocate evbuffer";
		goto fail;
	}

	if (req->req_fd != -1)
		close(req->req_fd);
	req->req_fd = fd;

	if (req->req_srvbev != NULL)
		bufferevent_free(req->req_srvbev);

	req->req_srvbev_throttled = 0;
	req->req_srvbev = bufferevent_new(fd, server_fcgi_read,
	    NULL, server_fcgi_error, req);
	if (req->req_srvbev == NULL) {
		errstr = "failed to allocate fcgi buffer event";
		goto fail;
	}

	memset(&param, 0, sizeof(param));

	h = (struct fcgi_record_header *)&param.buf;
	h->version = 1;
	h->type = FCGI_BEGIN_REQUEST;
	h->id = htons(1);
	h->content_len = htons(sizeof(struct fcgi_begin_request_body));
	h->padding_len = 0;

	begin = (struct fcgi_begin_request_body *)&param.buf[sizeof(struct fcgi_record_header)];
	begin->role = htons(FCGI_RESPONDER);

	if (bufferevent_write(req->req_srvbev, &param.buf,
	    sizeof(struct fcgi_record_header) +
	    sizeof(struct fcgi_begin_request_body)) == -1) {
		errstr = "failed to write to evbuffer";
		goto fail;
	}

	h->type = FCGI_PARAMS;
	h->content_len = param.total_len = 0;

	alias = desc->http_path_alias != NULL ?
	    desc->http_path_alias :
	    desc->http_path;

	query_alias = desc->http_query_alias != NULL ?
	    desc->http_query_alias :
	    desc->http_query;

	stripped = server_root_strip(alias, srv_conf->strip);
	if ((pathlen = asprintf(&script, "%s%s", srv_conf->root, stripped)) ==
	    -1) {
		errstr = "failed to get script name";
		goto fail;
	}

	scriptlen = path_info(script);
	/*
	 * no part of root should show up in PATH_INFO.
	 * therefore scriptlen should be >= strlen(root)
	 */
	if (scriptlen < strlen(srv_conf->root))
		scriptlen = strlen(srv_conf->root);
	if ((int)scriptlen < pathlen) {
		if (fcgi_add_param(&param, "PATH_INFO",
		    script + scriptlen, req) == -1) {
			errstr = "failed to encode param";
			goto fail;
		}
		script[scriptlen] = '\0';
	} else {
		/* RFC 3875 mandates that PATH_INFO is empty if not set */
		if (fcgi_add_param(&param, "PATH_INFO", "", req) == -1) {
			errstr = "failed to encode param";
			goto fail;
		}
	}

	/*
	 * calculate length of http SCRIPT_NAME:
	 * add length of stripped prefix,
	 * subtract length of prepended local root
	 */
	scriptlen += (stripped - alias) - strlen(srv_conf->root);
	if ((str = strndup(alias, scriptlen)) == NULL)
		goto fail;
	ret = fcgi_add_param(&param, "SCRIPT_NAME", str, req);
	free(str);
	if (ret == -1) {
		errstr = "failed to encode param";
		goto fail;
	}
	if (fcgi_add_param(&param, "SCRIPT_FILENAME", server_root_strip(script,
	    srv_conf->fcgistrip), req) == -1) {
		errstr = "failed to encode param";
		goto fail;
	}

	if (query_alias) {
		if (fcgi_add_param(&param, "QUERY_STRING", query_alias,
		    req) == -1) {
			errstr = "failed to encode param";
			goto fail;
		}
	} else if (fcgi_add_param(&param, "QUERY_STRING", "", req) == -1) {
		errstr = "failed to encode param";
		goto fail;
	}

	if (fcgi_add_param(&param, "DOCUMENT_ROOT", server_root_strip(
	    srv_conf->root, srv_conf->fcgistrip), req) == -1) {
		errstr = "failed to encode param";
		goto fail;
	}
	if (fcgi_add_param(&param, "DOCUMENT_URI", alias,
	    req) == -1) {
		errstr = "failed to encode param";
		goto fail;
	}
	if (fcgi_add_param(&param, "GATEWAY_INTERFACE", "CGI/1.1",
	    req) == -1) {
		errstr = "failed to encode param";
		goto fail;
	}

	if (srv_conf->flags & SRVFLAG_AUTH) {
		if (req->req_remote_user == NULL) {
			errstr = "location not authenticated";
			goto fail;
		}
		if (fcgi_add_param(&param, "REMOTE_USER",
		    req->req_remote_user, req) == -1) {
			errstr = "failed to encode param";
			goto fail;
		}
	}

	/* Do not pass the credentials of an authenticated request */
	if (req->req_remote_user != NULL)
		server_http_wipe_auth(desc);

	/* Add HTTP_* headers */
	if (server_headers(req, desc, server_fcgi_writeheader, &param) == -1) {
		errstr = "failed to encode param";
		goto fail;
	}

	if (srv_conf->flags & SRVFLAG_TLS) {
		if (fcgi_add_param(&param, "HTTPS", "on", req) == -1) {
			errstr = "failed to encode param";
			goto fail;
		}
		if (srv_conf->tls_flags != 0 && fcgi_add_param(&param,
		    "TLS_PEER_VERIFY", printb_flags(srv_conf->tls_flags,
		    TLSFLAG_BITS), req) == -1) {
			errstr = "failed to encode param";
			goto fail;
		}
	}

	TAILQ_FOREACH(fcgiparam, &srv_conf->fcgiparams, entry) {
		if (fcgi_add_param(&param, fcgiparam->name, fcgiparam->value,
		    req) == -1) {
			errstr = "failed to encode param";
			goto fail;
		}
	}

	(void)print_host(&clt->clt_ss, hbuf, sizeof(hbuf));
	if (fcgi_add_param(&param, "REMOTE_ADDR", hbuf, req) == -1) {
		errstr = "failed to encode param";
		goto fail;
	}

	(void)snprintf(hbuf, sizeof(hbuf), "%d", ntohs(clt->clt_port));
	if (fcgi_add_param(&param, "REMOTE_PORT", hbuf, req) == -1) {
		errstr = "failed to encode param";
		goto fail;
	}

	if (fcgi_add_param(&param, "REQUEST_METHOD",
	    server_httpmethod_byid(desc->http_method), req) == -1) {
		errstr = "failed to encode param";
		goto fail;
	}

	if (!desc->http_query) {
		if (fcgi_add_param(&param, "REQUEST_URI", desc->http_path_orig,
		    req) == -1) {
			errstr = "failed to encode param";
			goto fail;
		}
	} else {
		if (asprintf(&str, "%s?%s", desc->http_path_orig,
		    desc->http_query) == -1) {
			errstr = "failed to encode param";
			goto fail;
		}
		ret = fcgi_add_param(&param, "REQUEST_URI", str, req);
		free(str);
		if (ret == -1) {
			errstr = "failed to encode param";
			goto fail;
		}
	}

	(void)print_host(&clt->clt_srv_ss, hbuf, sizeof(hbuf));
	if (fcgi_add_param(&param, "SERVER_ADDR", hbuf, req) == -1) {
		errstr = "failed to encode param";
		goto fail;
	}

	(void)snprintf(hbuf, sizeof(hbuf), "%d",
	    ntohs(server_socket_getport(&clt->clt_srv_ss)));
	if (fcgi_add_param(&param, "SERVER_PORT", hbuf, req) == -1) {
		errstr = "failed to encode param";
		goto fail;
	}

	if (fcgi_add_param(&param, "SERVER_NAME", srv_conf->name,
	    req) == -1) {
		errstr = "failed to encode param";
		goto fail;
	}

	if (fcgi_add_param(&param, "SERVER_PROTOCOL", desc->http_version,
	    req) == -1) {
		errstr = "failed to encode param";
		goto fail;
	}

	/* RFC 3875 requires this variable always be present */
	if (fcgi_add_param(&param, "SERVER_SOFTWARE", HTTPD_SERVERNAME,
	    req) == -1) {
		errstr = "failed to encode param";
		goto fail;
	}

	if (param.total_len != 0) {	/* send last params record */
		if (bufferevent_write(req->req_srvbev, &param.buf,
		    sizeof(struct fcgi_record_header) +
		    ntohs(h->content_len)) == -1) {
			errstr = "failed to write to client evbuffer";
			goto fail;
		}
	}

	/* send "no more params" message */
	h->content_len = 0;
	if (bufferevent_write(req->req_srvbev, &param.buf,
	    sizeof(struct fcgi_record_header)) == -1) {
		errstr = "failed to write to client evbuffer";
		goto fail;
	}

	bufferevent_settimeout(req->req_srvbev,
	    srv_conf->timeout.tv_sec, srv_conf->timeout.tv_sec);
	bufferevent_enable(req->req_srvbev, EV_READ|EV_WRITE);
	if (clt->clt_toread != 0) {
		/*
		 * XXX - Work around UAF: server_read_httpcontent() can call
		 * server_close(), normally freeing clt. If req->req_fcgi_count
		 * reaches 0, call server_close() via server_abort_http().
		 */
		req->req_fcgi_count++;
		server_read_httpcontent(clt->clt_bev, clt);
		if (req->req_fcgi_count-- <= 0) {
			errstr = req->req_fcgi_error;
			goto fail;
		}
		/* Read the next request after this one has been answered */
		if (clt->clt_bev->readcb != server_read_http)
			bufferevent_enable(clt->clt_bev, EV_READ);
	} else {
		bufferevent_disable(clt->clt_bev, EV_READ);
		fcgi_add_stdin(req, NULL, 0);
	}

	/* HTTP/1.0 does not support chunked encoding */
	if (strcmp(desc->http_version, "HTTP/1.1") != 0)
		clt->clt_persist = 0;
	clt->clt_done = 0;

	free(script);
	return (0);
 fail:
	free(script);
	if (errstr == NULL)
		errstr = strerror(errno);
	if (fd != -1 && req->req_fd != fd)
		close(fd);
	server_abort_http(req, 500, errstr);
	return (-1);
}

int
fcgi_add_stdin(struct server_request *req, const char *buf, size_t len)
{
	struct fcgi_record_header	h;

	memset(&h, 0, sizeof(h));
	h.version = 1;
	h.type = FCGI_STDIN;
	h.id = htons(1);
	h.padding_len = 0;

	if (len == 0) {
		h.content_len = 0;
		return bufferevent_write(req->req_srvbev, &h,
		    sizeof(struct fcgi_record_header));
	} else {
		h.content_len = htons(len);
		if (bufferevent_write(req->req_srvbev, &h,
		    sizeof(struct fcgi_record_header)) == -1)
			return -1;
		return bufferevent_write(req->req_srvbev, buf, len);
	}
	return (0);
}

int
fcgi_add_param(struct server_fcgi_param *p, const char *key,
    const char *val, struct server_request *req)
{
	struct fcgi_record_header	*h;
	int				 len = 0;
	int				 key_len = strlen(key);
	int				 val_len = strlen(val);
	uint8_t				*param;

	len += key_len + val_len;
	len += key_len > 127 ? 4 : 1;
	len += val_len > 127 ? 4 : 1;

	DPRINTF("%s: %s[%d] => %s[%d], total_len: %d", __func__, key, key_len,
	    val, val_len, p->total_len);

	if (len > FCGI_CONTENT_SIZE)
		return (-1);

	if (p->total_len + len > FCGI_CONTENT_SIZE) {
		if (bufferevent_write(req->req_srvbev, p->buf,
		    sizeof(struct fcgi_record_header) + p->total_len) == -1)
			return (-1);
		p->total_len = 0;
	}

	h = (struct fcgi_record_header *)p->buf;
	param = p->buf + sizeof(*h) + p->total_len;

	if (key_len > 127) {
		*param++ = ((key_len >> 24) & 0xff) | 0x80;
		*param++ = ((key_len >> 16) & 0xff);
		*param++ = ((key_len >> 8) & 0xff);
		*param++ = (key_len & 0xff);
	} else
		*param++ = key_len;

	if (val_len > 127) {
		*param++ = ((val_len >> 24) & 0xff) | 0x80;
		*param++ = ((val_len >> 16) & 0xff);
		*param++ = ((val_len >> 8) & 0xff);
		*param++ = (val_len & 0xff);
	} else
		*param++ = val_len;

	memcpy(param, key, key_len);
	param += key_len;
	memcpy(param, val, val_len);

	p->total_len += len;

	h->content_len = htons(p->total_len);
	return (0);
}

void
server_fcgi_error(struct bufferevent *bev, short error, void *arg)
{
	struct server_request	*req = arg;

	/* FastCGI closed before the response was complete */
	if ((error & EVBUFFER_EOF) && (!req->req_fcgi.headerssent ||
	    (req->req_resp_flags & SERVER_RESP_S_STARTED))) {
		server_abort_http(req, 500, "incomplete fcgi response");
		return;
	}

	/* Finish the response, unless the read is retried */
	if ((error & EVBUFFER_ERROR) == 0 || errno != EFBIG)
		(void)server_resp_end(req);

	server_file_error(bev, error, arg);
}

static void
server_fcgi_close(struct server_request *req)
{
	bufferevent_free(req->req_srvbev);
	req->req_srvbev = NULL;
	req->req_srvbev_throttled = 0;
	close(req->req_fd);
	req->req_fd = -1;
}

void
server_fcgi_err_log(struct server_request *req)
{
	char				 tstamp[33];
	struct server_config		*srv_conf;
	size_t				 len;
	char				*msg;

	if ((srv_conf = req->req_srv_conf) == NULL)
		return;

	if ((len = EVBUFFER_LENGTH(req->req_srvevb)) == 0)
		return;

	if ((msg = get_string(EVBUFFER_DATA(req->req_srvevb), len)) == NULL)
		return;

	if ((srv_conf->flags & SRVFLAG_SYSLOG) == 0 &&
	    server_current_time(tstamp, sizeof(tstamp)) == 0) {
		server_sendlog(srv_conf, IMSG_LOG_ERROR, "%s: %s", tstamp, msg);
	} else {
		server_sendlog(srv_conf, IMSG_LOG_ERROR, "%s", msg);
	}
	free(msg);
}

void
server_fcgi_read(struct bufferevent *bev, void *arg)
{
	uint8_t				 buf[FCGI_RECORD_SIZE];
	struct server_request		*req = arg;
	size_t				 len;
	int				 ret;

	do {
		len = bufferevent_read(bev, buf, req->req_fcgi.toread);
		if (evbuffer_add(req->req_srvevb, buf, len) == -1) {
			server_abort_http(req, 500, "short write");
			return;
		}
		req->req_fcgi.toread -= len;
		DPRINTF("%s: len: %lu toread: %d state: %d type: %d",
		    __func__, len, req->req_fcgi.toread,
		    req->req_fcgi.state, req->req_fcgi.type);

		if (req->req_fcgi.toread != 0)
			return;

		if (!server_resp_writable(req)) {
			bufferevent_disable(bev, EV_READ);
			req->req_srvbev_throttled = 1;
		}

		switch (req->req_fcgi.state) {
		case FCGI_READ_HEADER:
			if ((ret = server_fcgi_read_header(req)) == -1)
				return;
			if (ret == 0)
				break;
			/* FALLTHROUGH if content_len == 0 */
		case FCGI_READ_CONTENT:
			if (server_fcgi_read_content(req) == -1)
				return;
			break;
		case FCGI_READ_PADDING:
			server_fcgi_read_padding(req);
			break;
		}
	} while (len > 0);
}

/*
 * Parse a FastCGI record header.
 * Returns -1 if the request was aborted, 0 if record content follows
 * and 1 if the record has no content and must be processed right away.
 */
static int
server_fcgi_read_header(struct server_request *req)
{
	struct fcgi_record_header	*h;

	req->req_fcgi.state = FCGI_READ_CONTENT;
	h = (struct fcgi_record_header *)EVBUFFER_DATA(req->req_srvevb);

	DPRINTF("%s: record header: version %d type %d id %d "
	    "content len %d padding %d", __func__, h->version, h->type,
	    ntohs(h->id), ntohs(h->content_len), h->padding_len);

	req->req_fcgi.type = h->type;
	req->req_fcgi.toread = ntohs(h->content_len);
	req->req_fcgi.padding_len = h->padding_len;
	evbuffer_drain(req->req_srvevb, EVBUFFER_LENGTH(req->req_srvevb));

	if (req->req_fcgi.toread != 0)
		return (0);
	else if (req->req_fcgi.type == FCGI_STDOUT && !req->req_chunk) {
		server_abort_http(req, 500, "empty stdout");
		return (-1);
	}

	return (1);
}

/*
 * Process the content of a FastCGI record.
 * Returns -1 if the request was aborted or has ended, 0 otherwise.
 */
static int
server_fcgi_read_content(struct server_request *req)
{
	switch (req->req_fcgi.type) {
	case FCGI_STDERR:
		server_fcgi_err_log(req);
		break;
	case FCGI_STDOUT:
		++req->req_chunk;
		if (!req->req_fcgi.headersdone) {
			req->req_fcgi.headersdone = server_fcgi_getheaders(req);
			if (!EVBUFFER_LENGTH(req->req_srvevb))
				break;
		}
		/* FALLTHROUGH */
	case FCGI_END_REQUEST:
		if (req->req_fcgi.type == FCGI_END_REQUEST &&
		    !req->req_fcgi.headersdone) {
			/* Stop reading the body, the fcgi connection is gone */
			bufferevent_disable(req->req_clt->clt_bev, EV_READ);
			server_fcgi_close(req);
			server_abort_http(req, 500, "incomplete fcgi headers");
			return (-1);
		}
		if (req->req_fcgi.headersdone && !req->req_fcgi.headerssent) {
			if (server_fcgi_header(req,
			    req->req_fcgi.status) == -1) {
				server_abort_http(req, 500,
				    "malformed fcgi headers");
				return (-1);
			}
		}
		if (server_fcgi_writechunk(req) == -1) {
			server_abort_http(req, 500, "encoding error");
			return (-1);
		}
		if (req->req_fcgi.type == FCGI_END_REQUEST) {
			server_fcgi_end_request(req);
			return (-1);
		}
		break;
	}
	evbuffer_drain(req->req_srvevb, EVBUFFER_LENGTH(req->req_srvevb));
	if (!req->req_fcgi.padding_len) {
		req->req_fcgi.state = FCGI_READ_HEADER;
		req->req_fcgi.toread = sizeof(struct fcgi_record_header);
	} else {
		req->req_fcgi.state = FCGI_READ_PADDING;
		req->req_fcgi.toread = req->req_fcgi.padding_len;
	}

	return (0);
}

static void
server_fcgi_read_padding(struct server_request *req)
{
	evbuffer_drain(req->req_srvevb, EVBUFFER_LENGTH(req->req_srvevb));
	req->req_fcgi.state = FCGI_READ_HEADER;
	req->req_fcgi.toread = sizeof(struct fcgi_record_header);
}

static void
server_fcgi_end_request(struct server_request *req)
{
	struct client	*clt = req->req_clt;

	/* Close if the body was not read */
	if (clt->clt_bev->readcb != server_read_http) {
		clt->clt_persist = 0;
		bufferevent_disable(clt->clt_bev, EV_READ);
	}
	bufferevent_enable(clt->clt_bev,
	    clt->clt_persist ? EV_READ|EV_WRITE : EV_WRITE);

	if (clt->clt_persist)
		clt->clt_toread = TOREAD_HTTP_HEADER;
	else
		clt->clt_toread = TOREAD_HTTP_NONE;
	clt->clt_done = 0;
	server_reset_http(clt);
	/* Next request must not wait for EOF */
	server_fcgi_close(req);
}

int
server_fcgi_header(struct server_request *req, unsigned int code)
{
	struct server_config	*srv_conf = req->req_srv_conf;
	struct http_descriptor	*desc = req->req_desc;
	struct http_descriptor	*resp = req->req_resp;
	char			 tmbuf[32];
	struct kv		 key;
	int			 flags = 0;

	req->req_fcgi.headerssent = 1;

	if (desc == NULL || server_httperror_byid(code) == NULL)
		return (-1);

	if (server_log_http(req, code, 0) == -1)
		return (-1);

	/* Add server banner header to response unless suppressed */
	if ((srv_conf->flags & SRVFLAG_NO_BANNER) == 0) {
		if (kv_add(&resp->http_headers, "Server",
		    HTTPD_SERVERNAME) == NULL)
			return (-1);
	}

	/*
	 * The framing of an empty body and a Content-Length from the
	 * FastCGI server are kept as they are.
	 * XXX What if the FastCGI added some kind of Transfer-Encoding,
	 * like gzip, deflate or even "chunked"?
	 */
	key.kv_key = "Content-Length";
	if (req->req_fcgi.type == FCGI_END_REQUEST ||
	    EVBUFFER_LENGTH(req->req_srvevb) == 0) {
		/* Can't chunk encode an empty body. */
		flags |= SERVER_RESP_F_NO_FRAMING;

		/* But then we need a Content-Length unless method is HEAD... */
		if (desc->http_method != HTTP_METHOD_HEAD &&
		    kv_find(&resp->http_headers, &key) == NULL &&
		    kv_add(&resp->http_headers, "Content-Length", "0") == NULL)
			return (-1);
	} else if (kv_find(&resp->http_headers, &key) != NULL)
		flags |= SERVER_RESP_F_NO_FRAMING;

	if (server_hsts_header(srv_conf, &resp->http_headers) == -1)
		return (-1);

	if (server_custom_headers(srv_conf, &resp->http_headers, code) == -1)
		return (-1);

	/* Date header is mandatory and should be added as late as possible */
	key.kv_key = "Date";
	if (kv_find(&resp->http_headers, &key) == NULL &&
	    (server_http_time(time(NULL), tmbuf, sizeof(tmbuf)) <= 0 ||
	     kv_add(&resp->http_headers, "Date", tmbuf) == NULL))
		return (-1);

	return (server_resp_start(req, code, &resp->http_headers, -1, flags));
}

/*
 * Only letters, digits and "-" are allowed
 */
static int
fcgi_is_header_name(const char *name)
{
	const unsigned char	*p = (const unsigned char *)name;

	if (*p == '\0')
		return (-1);
	for (; *p != '\0'; p++)
		if (!isalnum(*p) && *p != '-')
			return (-1);
	return (0);
}

int
server_fcgi_writeheader(struct server_request *req, struct kv *hdr, void *arg)
{
	struct server_fcgi_param	*param = arg;
	char				*val, *name, *p;
	const char			*key;
	int				 ret;

	/* The key might have been updated in the parent */
	if (hdr->kv_parent != NULL && hdr->kv_parent->kv_key != NULL)
		key = hdr->kv_parent->kv_key;
	else
		key = hdr->kv_key;

	val = hdr->kv_value;

	/* HTTP_PROXY would set the proxy of the cgi app */
	if (strcasecmp(key, "Proxy") == 0 ||
	    fcgi_is_header_name(key) == -1) {
		if (stravis(&name, key, HTTPD_LOGVIS) != -1) {
			log_debug("%s: dropped header %s", __func__, name);
			free(name);
		}
		return (0);
	}

	if (strcasecmp(key, "Content-Length") == 0 ||
	    strcasecmp(key, "Content-Type") == 0) {
		if ((name = strdup(key)) == NULL)
			return (-1);
	} else {
		if (asprintf(&name, "HTTP_%s", key) == -1)
			return (-1);
	}

	/*
	 * RFC 7230 defines a header field-name as a "token" and a "token"
	 * is defined as one or more characters for which isalpha or
	 * isdigit is true plus a list of additional characters.
	 * According to RFC 3875 a CGI environment variable is created
	 * by converting all letters to upper case and replacing '-'
	 * with '_'.
	 */
	for (p = name; *p != '\0'; p++) {
		if (isalpha((unsigned char)*p))
			*p = toupper((unsigned char)*p);
		else if (!(*p == '!' || *p == '#' || *p == '$' || *p == '%' ||
		    *p == '&' || *p == '\'' || *p == '*' || *p == '+' ||
		    *p == '.' || *p == '^' || *p == '_' || *p == '`' ||
		    *p == '|' || *p == '~' || isdigit((unsigned char)*p)))
			*p = '_';
	}

	ret = fcgi_add_param(param, name, val, req);
	free(name);

	return (ret);
}

int
server_fcgi_writechunk(struct server_request *req)
{
	struct evbuffer		*evb = req->req_srvevb;

	/* No body before the header or after the end of the response */
	if (!req->req_fcgi.headerssent ||
	    (req->req_resp_flags & SERVER_RESP_S_STARTED) == 0) {
		evbuffer_drain(evb, EVBUFFER_LENGTH(evb));
		return (0);
	}

	/* An empty record ends the body */
	if (req->req_fcgi.type == FCGI_END_REQUEST ||
	    EVBUFFER_LENGTH(evb) == 0)
		return (server_resp_end(req));

	return (server_resp_body_buffer(req, evb));
}

int
server_fcgi_getheaders(struct server_request *req)
{
	struct http_descriptor	*resp = req->req_resp;
	struct evbuffer		*evb = req->req_srvevb;
	int			 code, ret;
	char			*line, *key, *value;
	const char		*errstr;

	while ((line = evbuffer_getline(evb)) != NULL && *line != '\0') {
		key = line;

		if ((value = strchr(key, ':')) == NULL)
			break;

		*value++ = '\0';
		value += strspn(value, " \t");

		DPRINTF("%s: %s: %s", __func__, key, value);

		if (strcasecmp("Status", key) == 0) {
			value[strcspn(value, " \t")] = '\0';
			code = (int)strtonum(value, 100, 600, &errstr);
			if (errstr != NULL || server_httperror_byid(
			    code) == NULL)
				code = 200;
			req->req_fcgi.status = code;
		} else {
			(void)kv_add(&resp->http_headers, key, value);
		}
		free(line);
	}

	ret = (line != NULL && *line == '\0');

	free(line);
	return ret;
}
