/*	$OpenBSD: server_http.c,v 1.192 2026/12/29 17:35:37 rsadowski Exp $	*/

/*
 * Copyright (c) 2020 Matthias Pressfreund <mpfr@fn.de>
 * Copyright (c) 2006 - 2018 Reyk Floeter <reyk@openbsd.org>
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
#include <sys/queue.h>
#include <sys/socket.h>
#include <sys/tree.h>
#include <sys/stat.h>

#include <netinet/in.h>
#include <arpa/inet.h>

#include <errno.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include <limits.h>
#include <fnmatch.h>
#include <stdio.h>
#include <time.h>
#include <resolv.h>
#include <event.h>
#include <ctype.h>
#include <vis.h>
#include <fcntl.h>

#include "httpd.h"
#include "http.h"
#include "log.h"
#include "patterns.h"

static int			 server_httpmethod_cmp(const void *,
    const void *);
static int			 server_httperror_cmp(const void *,
    const void *);
void				 server_httpdesc_free(struct http_descriptor *);
int				 server_http_authenticate(
    struct server_config *,
    struct server_request *);
static int			 http_version_num(char *);
static int			 http_is_success(unsigned int code);
static int			 match_header_rule(struct header_rule *,
    const char *,
    const char *);
char				*server_expand_http(struct server_request *,
    const char *,
    char *, size_t);
char				*replace_var(char *, const char *,
    const char *);
char				*read_errdoc(const char *, const char *);
ssize_t				 server_create_builtin(struct server_config *,
    char **,
    unsigned int, const char *);
char				*server_create_errdoc(struct server_config *,
    unsigned int,
    const char *);
static struct server_config	*server_by_host_header(struct server_request *,
    char *);
static int			 server_http_header_rules(
    struct server_request *,
    struct server_config *);
static int			 http_is_tchar(unsigned char);
static int			 http_is_token(const char *);
static int			 http_is_field_value(const char *, int);
static char			*http_trim_ows(char *);
static int			 http_is_content_length(const char *);
static int			 server_http_validate(struct server_request *,
    const char **);
static int			 server_read_httpchunk(struct bufferevent *,
    struct client *);

static struct http_method	 http_methods[] = HTTP_METHODS;
static struct http_error	 http_errors[] = HTTP_ERRORS;

void
server_http(void)
{
	DPRINTF("%s: sorting lookup tables, pid %d", __func__, getpid());

	/* Sort the HTTP lookup arrays */
	qsort(http_methods, sizeof(http_methods) /
	    sizeof(http_methods[0]) - 1,
	    sizeof(http_methods[0]), server_httpmethod_cmp);
	qsort(http_errors, sizeof(http_errors) /
	    sizeof(http_errors[0]) - 1,
	    sizeof(http_errors[0]), server_httperror_cmp);
}

int
server_httpdesc_init(struct client *clt)
{
	struct server_request	*req = clt->clt_req;
	struct http_descriptor	*desc;

	if ((desc = calloc(1, sizeof(*desc))) == NULL)
		return (-1);
	RB_INIT(&desc->http_headers);
	req->req_desc = desc;

	if ((desc = calloc(1, sizeof(*desc))) == NULL) {
		/* req will be cleaned up later */
		return (-1);
	}
	RB_INIT(&desc->http_headers);
	req->req_resp = desc;

	return (0);
}

void
server_httpdesc_free(struct http_descriptor *desc)
{
	if (desc == NULL)
		return;

	free(desc->http_path);
	desc->http_path = NULL;
	free(desc->http_path_orig);
	desc->http_path_orig = NULL;
	free(desc->http_path_alias);
	desc->http_path_alias = NULL;
	free(desc->http_query);
	desc->http_query = NULL;
	free(desc->http_query_alias);
	desc->http_query_alias = NULL;
	free(desc->http_version);
	desc->http_version = NULL;
	free(desc->http_host);
	desc->http_host = NULL;
	server_http_wipe_auth(desc);

	kv_purge(&desc->http_headers);
	desc->http_lastheader = NULL;
	desc->http_method = 0;
	desc->http_chunked = 0;
	desc->http_cl = 0;
	desc->http_bodylen = 0;
}

int
server_http_authenticate(struct server_config *srv_conf,
    struct server_request *req)
{
	char			 decoded[1024];
	FILE			*fp = NULL;
	struct http_descriptor	*desc = req->req_desc;
	const struct auth	*auth = srv_conf->auth;
	struct kv		*ba, key;
	size_t			 linesize = 0;
	ssize_t			 linelen;
	int			 ret = -1;
	char			*line = NULL, *user = NULL, *pass = NULL;
	char			*clt_user = NULL, *clt_pass = NULL;

	memset(decoded, 0, sizeof(decoded));
	key.kv_key = "Authorization";

	if ((ba = kv_find(&desc->http_headers, &key)) == NULL ||
	    ba->kv_value == NULL)
		goto done;

	if (strncmp(ba->kv_value, "Basic ", strlen("Basic ")) != 0)
		goto done;

	if (b64_pton(strchr(ba->kv_value, ' ') + 1, (uint8_t *)decoded,
	    sizeof(decoded)) <= 0)
		goto done;

	if ((clt_pass = strchr(decoded, ':')) == NULL)
		goto done;

	clt_user = decoded;
	*clt_pass++ = '\0';
	/* May be called more than once per request */
	free(req->req_remote_user);
	if ((req->req_remote_user = strdup(clt_user)) == NULL)
		goto done;

	if ((fp = fopen(auth->auth_htpasswd, "r")) == NULL)
		goto done;

	while ((linelen = getline(&line, &linesize, fp)) != -1) {
		if (line[linelen - 1] == '\n')
			line[linelen - 1] = '\0';
		user = line;
		pass = strchr(line, ':');

		if (pass == NULL) {
			explicit_bzero(line, linelen);
			continue;
		}

		*pass++ = '\0';

		if (strcmp(clt_user, user) != 0) {
			explicit_bzero(line, linelen);
			continue;
		}

		if (crypt_checkpass(clt_pass, pass) == 0) {
			explicit_bzero(line, linelen);
			ret = 0;
			break;
		}
	}
done:
	free(line);
	if (fp != NULL)
		fclose(fp);

	explicit_bzero(decoded, sizeof(decoded));
	return (ret);
}

/* Wipe the credentials of a request */
void
server_http_wipe_auth(struct http_descriptor *desc)
{
	struct kv	*ba, key;

	key.kv_key = "Authorization";
	if ((ba = kv_find(&desc->http_headers, &key)) != NULL &&
	    ba->kv_value != NULL)
		explicit_bzero(ba->kv_value, strlen(ba->kv_value));
}

static int
http_version_num(char *version)
{
	if (strlen(version) != 8 || strncmp(version, "HTTP/", 5) != 0 ||
	    !isdigit((unsigned char)version[5]) || version[6] != '.' ||
	    !isdigit((unsigned char)version[7]))
		return (-1);
	if (version[5] == '0' && version[7] == '9')
		return (9);
	if (version[5] == '1') {
		if (version[7] == '0')
			return (10);
		else
			/* any other version 1.x gets downgraded to 1.1 */
			return (11);
	}
	return (0);
}

static int
http_is_success(unsigned int code)
{
	return (code >= 200 && code < 400);
}

static int
match_header_rule(struct header_rule *rule, const char *key, const char *value)
{
	return (fnmatch(rule->name, key, FNM_CASEFOLD) == 0 &&
	    fnmatch(rule->value, value, FNM_CASEFOLD) == 0);
}

struct header_rule *
server_match_header_rule(struct server_config *srv_conf,
    struct http_descriptor *desc)
{
	struct header_rule	*rule;
	struct kv		*hdr = NULL;
	struct kv		*kv = NULL;

	RB_FOREACH(hdr, kvtree, &desc->http_headers) {
		TAILQ_FOREACH(rule, &srv_conf->header_rules, entry) {
			if (match_header_rule(rule, hdr->kv_key, hdr->kv_value))
				return (rule);
		}
		TAILQ_FOREACH(kv, &hdr->kv_children, kv_entry) {
			TAILQ_FOREACH(rule, &srv_conf->header_rules, entry) {
				if (match_header_rule(rule, kv->kv_key,
				    kv->kv_value))
					return (rule);
			}
		}
	}
	return (NULL);
}

/* RFC 9110 5.6.2: tchar */
static int
http_is_tchar(unsigned char c)
{
	return (c != '\0' &&
	    (isalnum(c) || strchr("!#$%&'*+-.^_`|~", c) != NULL));
}

/* RFC 9110 5.6.2: token, as in a field name (5.1), no UTF-8 */
static int
http_is_token(const char *s)
{
	const unsigned char	*p = (const unsigned char *)s;

	if (*p == '\0')
		return (0);
	for (; *p != '\0'; p++)
		if (!http_is_tchar(*p))
			return (0);
	return (1);
}

/*
 * RFC 9110 5.5: a field value has no CTL, HTAB is allowed if htab is set.
 * Bytes from 0x80 (obs-text) are opaque data.
 */
static int
http_is_field_value(const char *value, int htab)
{
	const unsigned char	*p = (const unsigned char *)value;

	for (; *p != '\0'; p++)
		/* C0 (RFC 5234 B.1) and DEL */
		if ((*p < 0x20 && !(*p == '\t' && htab)) || *p == 0x7f)
			return (0);
	return (1);
}

/* Strip leading and trailing optional whitespace (RFC 9110 5.6.3) */
static char *
http_trim_ows(char *value)
{
	size_t	 len;

	value += strspn(value, " \t");
	len = strlen(value);
	while (len > 0 && (value[len - 1] == ' ' || value[len - 1] == '\t'))
		value[--len] = '\0';
	return (value);
}

/* RFC 9110 8.6: 1*DIGIT */
static int
http_is_content_length(const char *value)
{
	/* strtonum(3) would also take whitespace and a sign */
	return (*value != '\0' && value[strspn(value, "0123456789")] == '\0');
}

/*
 * Checks of the whole request header, after the empty line. The single lines
 * were checked while parsing. Returns 0 or the status code to reject the
 * request with.
 */
static int
server_http_validate(struct server_request *req, const char **msg)
{
	struct http_descriptor	*desc = req->req_desc;
	struct kv		 key, *host;
	int			 http11;

	*msg = "malformed";

	if (desc->http_method == HTTP_METHOD_NONE) {
		*msg = "no method";
		return (406);
	}

	http11 = desc->http_version != NULL &&
	    strcmp(desc->http_version, "HTTP/1.1") == 0;

	/*
	 * RFC 9112 sections 6.1 and 6.3 forbid sending Content-Length with
	 * Transfer-Encoding and identify this framing ambiguity as request
	 * smuggling input. httpd is an origin server, so reject it.
	 */
	if (desc->http_chunked && desc->http_cl)
		return (400);

	/* RFC 9112 6.1: Transfer-Encoding in HTTP/1.0 is faulty framing */
	if (desc->http_chunked && !http11)
		return (400);

	/* Multiple Host headers are not allowed (RFC 9112 3.2) */
	key.kv_key = "Host";
	host = kv_find(&desc->http_headers, &key);
	if (host != NULL && !TAILQ_EMPTY(&host->kv_children))
		return (400);

	/* A client MUST send a Host header field in all HTTP/1.1 */
	if (host == NULL && http11)
		return (400);

	return (0);
}

void
server_read_http(struct bufferevent *bev, void *arg)
{
	struct client		*clt = arg;
	struct server_request	*req = clt->clt_req;
	struct http_descriptor	*desc = req->req_desc;
	struct evbuffer		*src = EVBUFFER_INPUT(bev);
	char			*line = NULL, *key, *value;
	const char		*errstr;
	char			*http_version, *query;
	size_t			 size, linelen;
	int			 version, code;
	struct kv		*hdr = NULL;

	getmonotime(&clt->clt_tv_last);

	size = EVBUFFER_LENGTH(src);
	DPRINTF("%s: session %d: size %lu, to read %lld",
	    __func__, clt->clt_id, size, clt->clt_toread);
	if (!size) {
		clt->clt_toread = TOREAD_HTTP_HEADER;
		goto done;
	}

	while (!clt->clt_headersdone) {
		if (!clt->clt_line) {
			/* Peek into the buffer to see if it looks like HTTP */
			key = EVBUFFER_DATA(src);
			if (!isalpha((unsigned char)*key)) {
				server_abort_http(req, 400,
				    "invalid request line");
				goto abort;
			}
		}

		if ((line = evbuffer_readln(src,
		    &linelen, EVBUFFER_EOL_CRLF_STRICT)) == NULL) {
			/* No newline found after too many bytes */
			if (size > SERVER_MAXHEADERLENGTH) {
				server_abort_http(req, 413,
				    "request line too long");
				goto abort;
			}
			break;
		}

		/* A NUL byte would cut the line short (RFC 9110 5.5) */
		if (strlen(line) != linelen) {
			server_abort_http(req, 400, "malformed");
			goto abort;
		}

		/*
		 * An empty line indicates the end of the request.
		 * libevent already stripped the \r\n for us.
		 */
		if (!linelen) {
			clt->clt_headersdone = 1;
			free(line);
			break;
		}
		key = line;

		/* Limit the total header length minus \r\n */
		clt->clt_headerlen += linelen;
		if (clt->clt_headerlen > SERVER_MAXHEADERLENGTH) {
			server_abort_http(req, 413, "request too large");
			goto abort;
		}

		/*
		 * The first line is the GET/POST/PUT/... request,
		 * subsequent lines are HTTP headers.
		 */
		if (++clt->clt_line == 1) {
			/* No CTL, also no lone CR or LF (RFC 9112 2.2, 3) */
			if (!http_is_field_value(key, 0)) {
				server_abort_http(req, 400, "malformed");
				goto abort;
			}
			value = strchr(key, ' ');
		} else if (*key == ' ' || *key == '\t') {
			/*
			 * RFC 9112 section 5.2 permits unconditional rejection
			 */
			server_abort_http(req, 400, "malformed");
			goto abort;
		} else if (clt->clt_line > SERVER_MAXHEADERS + 1) {
			server_abort_http(req, 431, "too many header fields");
			goto abort;
		} else {
			value = strchr(key, ':');
		}

		if (value == NULL) {
			server_abort_http(req, 400, "malformed");
			goto abort;
		}

		if (*value == ':') {
			*value++ = '\0';
			/*
			 * The name is a token without whitespace before the
			 * colon (RFC 9112 5.1), the value has no CTL but HTAB.
			 */
			if (!http_is_token(key) ||
			    !http_is_field_value(value, 1)) {
				server_abort_http(req, 400, "malformed");
				goto abort;
			}
			value = http_trim_ows(value);
		} else {
			*value++ = '\0';
		}

		DPRINTF("%s: session %d: header '%s: %s'", __func__,
		    clt->clt_id, key, value);

		/*
		 * Identify and handle specific HTTP request methods
		 */
		if (clt->clt_line == 1) {
			if ((desc->http_method = server_httpmethod_byname(
			    key)) == HTTP_METHOD_NONE) {
				server_abort_http(req, 400, "malformed");
				goto abort;
			}

			/*
			 * Decode request path and query
			 */
			desc->http_path = strdup(value);
			if (desc->http_path == NULL)
				goto fail;

			http_version = strchr(desc->http_path, ' ');
			if (http_version == NULL) {
				server_abort_http(req, 400, "malformed");
				goto abort;
			}

			*http_version++ = '\0';

			/*
			 * We have to allocate the strings because they could
			 * be changed independently by the filters later.
			 * Allow HTTP version 0.9 to 1.1.
			 * Downgrade http version > 1.1 <= 1.9 to version 1.1.
			 * Return HTTP Version Not Supported for anything else.
			 */

			version = http_version_num(http_version);

			if (version == -1) {
				server_abort_http(req, 400, "malformed");
				goto abort;
			} else if (version == 0) {
				server_abort_http(req, 505, "bad http version");
				goto abort;
			} else if (version == 11) {
				if ((desc->http_version =
				    strdup("HTTP/1.1")) == NULL)
					goto fail;
			} else {
				if ((desc->http_version =
				    strdup(http_version)) == NULL)
					goto fail;
			}

			query = strchr(desc->http_path, '?');
			if (query != NULL) {
				*query++ = '\0';

				if ((desc->http_query = strdup(query)) == NULL)
					goto fail;
			}
		} else if (desc->http_method != HTTP_METHOD_NONE &&
		    strcasecmp("Content-Length", key) == 0) {
			/*
			 * Need to read data from the client after the
			 * HTTP header. Reject a repeated Content-Length,
			 * as RFC 9112 6.3 permits, its body length is
			 * ambiguous.
			 */
			if (desc->http_cl || !http_is_content_length(value)) {
				server_abort_http(req, 400, "malformed");
				goto abort;
			}
			clt->clt_toread = strtonum(value, 0, LLONG_MAX,
			    &errstr);
			if (errstr) {
				server_abort_http(req, 400, errstr);
				goto abort;
			}
			desc->http_cl = 1;
		} else if (strcasecmp("Transfer-Encoding", key) == 0) {
			/*
			 * Only a single chunked coding is supported. A
			 * server should answer 501 to any other coding
			 * (RFC 9112 6.1).
			 */
			if (desc->http_chunked) {
				server_abort_http(req, 400, "malformed");
				goto abort;
			}
			if (strcasecmp("chunked", value) != 0) {
				server_abort_http(req, 501,
				    "transfer coding not implemented");
				goto abort;
			}
			desc->http_chunked = 1;
		}

		if (clt->clt_line != 1) {
			if ((hdr = kv_add(&desc->http_headers, key,
			    value)) == NULL)
				goto fail;

			desc->http_lastheader = hdr;
		}

		free(line);
	}
	if (clt->clt_headersdone) {
		if ((code = server_http_validate(req, &errstr)) != 0) {
			server_abort_http(req, code, errstr);
			return;
		}

		switch (desc->http_method) {
		case HTTP_METHOD_GET:
		case HTTP_METHOD_HEAD:
		/* WebDAV methods */
		case HTTP_METHOD_COPY:
		case HTTP_METHOD_MOVE:
			/*
			 * These method should not have a body and thus no
			 * Content-Length or Transfer-Encoding: chunked header.
			 */
			if (clt->clt_toread > 0 || desc->http_chunked) {
				server_abort_http(req, 400, "malformed");
				return;
			}
			clt->clt_toread = 0;
			break;
		case HTTP_METHOD_DELETE:
		case HTTP_METHOD_OPTIONS:
		case HTTP_METHOD_POST:
		case HTTP_METHOD_PUT:
		case HTTP_METHOD_RESPONSE:
		/* WebDAV methods */
		case HTTP_METHOD_PROPFIND:
		case HTTP_METHOD_PROPPATCH:
		case HTTP_METHOD_MKCOL:
		case HTTP_METHOD_LOCK:
		case HTTP_METHOD_UNLOCK:
		case HTTP_METHOD_VERSION_CONTROL:
		case HTTP_METHOD_REPORT:
		case HTTP_METHOD_CHECKOUT:
		case HTTP_METHOD_CHECKIN:
		case HTTP_METHOD_UNCHECKOUT:
		case HTTP_METHOD_MKWORKSPACE:
		case HTTP_METHOD_UPDATE:
		case HTTP_METHOD_LABEL:
		case HTTP_METHOD_MERGE:
		case HTTP_METHOD_BASELINE_CONTROL:
		case HTTP_METHOD_MKACTIVITY:
		case HTTP_METHOD_ORDERPATCH:
		case HTTP_METHOD_ACL:
		case HTTP_METHOD_MKREDIRECTREF:
		case HTTP_METHOD_UPDATEREDIRECTREF:
		case HTTP_METHOD_SEARCH:
		case HTTP_METHOD_PATCH:
			/* HTTP request payload */
			if (clt->clt_toread > 0)
				bev->readcb = server_read_httpcontent;
			if (clt->clt_toread < 0 && !desc->http_chunked)
				/* 7. of RFC 9112 Section 6.3 */
				clt->clt_toread = 0;
			break;
		/* httpd is not a forward proxy */
		case HTTP_METHOD_CONNECT:
		case HTTP_METHOD_TRACE:
		default:
			server_abort_http(req, 501, "not implemented");
			return;
		}
		if (desc->http_chunked) {
			/* Chunked transfer encoding */
			clt->clt_toread = TOREAD_HTTP_CHUNK_LENGTH;
			bev->readcb = server_read_httpchunks;
		}

 done:
		if (clt->clt_toread != 0)
			bufferevent_disable(bev, EV_READ);
		server_response(httpd_env, req);
		return;
	}
	if (clt->clt_done) {
		server_close(clt, "done");
		return;
	}
	if (EVBUFFER_LENGTH(src) && bev->readcb != server_read_http)
		bev->readcb(bev, arg);
	bufferevent_enable(bev, EV_READ);
	return;
 fail:
	server_abort_http(req, 500, strerror(errno));
 abort:
	free(line);
}

void
server_read_httpcontent(struct bufferevent *bev, void *arg)
{
	struct client		*clt = arg;
	struct evbuffer		*src = EVBUFFER_INPUT(bev);
	const char		*buf = EVBUFFER_DATA(src);
	size_t			 size = EVBUFFER_LENGTH(src);

	getmonotime(&clt->clt_tv_last);

	DPRINTF("%s: session %d: size %lu, to read %lld", __func__,
	    clt->clt_id, size, clt->clt_toread);
	if (!size)
		return;

	if (clt->clt_toread > 0) {
		/* Read content data */
		if ((off_t)size > clt->clt_toread)
			size = clt->clt_toread;

		if (fcgi_add_stdin(clt->clt_req, buf, size) == -1) {
			server_close(clt, strerror(errno));
			return;
		}
		evbuffer_drain(src, size);
		clt->clt_toread -= size;
		DPRINTF("%s: done, size %lu, to read %lld", __func__,
		    size, clt->clt_toread);
	}
	if (clt->clt_toread == 0) {
		fcgi_add_stdin(clt->clt_req, NULL, 0);
		clt->clt_toread = TOREAD_HTTP_HEADER;
		bufferevent_disable(bev, EV_READ);
		bev->readcb = server_read_http;
		return;
	}
	if (clt->clt_done)
		return;
	if (bev->readcb != server_read_httpcontent)
		bev->readcb(bev, arg);
}

/*
 * Read the next chunk size, chunk data or trailer line of a chunked body.
 * Returns 0 at the end of the body, on an incomplete line or on error,
 * otherwise 1.
 */
static int
server_read_httpchunk(struct bufferevent *bev, struct client *clt)
{
	struct server_request	*req = clt->clt_req;
	struct server_config	*srv_conf = req->req_srv_conf;
	struct http_descriptor	*desc = req->req_desc;
	struct evbuffer		*src = EVBUFFER_INPUT(bev);
	const char		*buf = EVBUFFER_DATA(src);
	size_t			 size = EVBUFFER_LENGTH(src);
	char			*line;
	long long		 llval;

	DPRINTF("%s: session %d: size %lu, to read %lld", __func__,
	    clt->clt_id, size, clt->clt_toread);

	if (clt->clt_toread > 0) {
		/* Read chunk data */
		if ((off_t)size > clt->clt_toread)
			size = clt->clt_toread;
		if (fcgi_add_stdin(req, buf, size) == -1) {
			server_close(clt, strerror(errno));
			return (0);
		}
		clt->clt_toread -= size;
		evbuffer_drain(src, size);

		if (clt->clt_toread == 0)
			clt->clt_toread = TOREAD_HTTP_CHUNK_TRAILER;
		DPRINTF("%s: done, size %lu, to read %lld", __func__,
		    size, clt->clt_toread);
	}

	switch (clt->clt_toread) {
	case TOREAD_HTTP_CHUNK_LENGTH:
		line = evbuffer_readln(src, NULL, EVBUFFER_EOL_CRLF_STRICT);
		if (line == NULL) {
			/* Ignore empty line, continue */
			bufferevent_enable(bev, EV_READ);
			return (0);
		}
		if (strlen(line) == 0) {
			free(line);
			break;
		}

		/*
		 * Read prepended chunk size in hex, ignore the trailer.
		 * The returned signed value must not be negative.
		 */
		if (sscanf(line, "%llx", &llval) != 1 || llval < 0) {
			free(line);
			server_close(clt, "invalid chunk size");
			return (0);
		}
		if ((uint64_t)llval > (uint64_t)(srv_conf->maxrequestbody -
		    desc->http_bodylen)) {
			free(line);
			server_abort_http(req, 413, "request body too large");
			return (0);
		}
		desc->http_bodylen += (size_t)llval;

		free(line);

		if ((clt->clt_toread = llval) == 0) {
			DPRINTF("%s: last chunk", __func__);
			fcgi_add_stdin(req, NULL, 0);
			clt->clt_toread = TOREAD_HTTP_FINAL_CHUNK_TRAILER;
		}
		break;
	case TOREAD_HTTP_FINAL_CHUNK_TRAILER:
	case TOREAD_HTTP_CHUNK_TRAILER:
		/* Last chunk is 0 bytes followed by trailer and empty line */
		line = evbuffer_readln(src, NULL, EVBUFFER_EOL_CRLF_STRICT);
		if (line == NULL) {
			/* Ignore empty line, continue */
			bufferevent_enable(bev, EV_READ);
			return (0);
		}
		if (strlen(line) == 0) {
			/* Switch to HTTP header mode */
			if (clt->clt_toread == TOREAD_HTTP_CHUNK_TRAILER) {
				clt->clt_toread = TOREAD_HTTP_CHUNK_LENGTH;
			} else {
				/* Next request waits for the answer */
				clt->clt_toread = TOREAD_HTTP_HEADER;
				bufferevent_disable(bev, EV_READ);
				bev->readcb = server_read_http;
				free(line);
				return (0);
			}
		}
		free(line);
		break;
	case 0:
		/* Chunk is terminated by an empty newline */
		line = evbuffer_readln(src, NULL, EVBUFFER_EOL_CRLF_STRICT);
		free(line);
		clt->clt_toread = TOREAD_HTTP_CHUNK_LENGTH;
		break;
	}

	return (1);
}

void
server_read_httpchunks(struct bufferevent *bev, void *arg)
{
	struct client		*clt = arg;
	struct evbuffer		*src = EVBUFFER_INPUT(bev);

	getmonotime(&clt->clt_tv_last);

	if (EVBUFFER_LENGTH(src) == 0)
		return;

	do {
		/* server_close may have freed clt and its bev */
		if (!server_read_httpchunk(bev, clt))
			return;
		if (clt->clt_done) {
			server_close(clt, "last http chunk read (done)");
			return;
		}
	} while (EVBUFFER_LENGTH(src) > 0);

	bufferevent_enable(bev, EV_READ);
}

void
server_read_httprange(struct bufferevent *bev, void *arg)
{
	struct server_request	*req = arg;
	struct client		*clt = req->req_clt;
	struct evbuffer		*src = EVBUFFER_INPUT(bev);
	size_t			 size;
	struct media_type	*media;
	struct range_data	*r = &req->req_ranges;
	struct range		*range;
	char			*part;
	int			 ret;

	getmonotime(&clt->clt_tv_last);

	if (r->range_toread > 0) {
		size = EVBUFFER_LENGTH(src);
		if (!size)
			return;

		/* Read chunk data */
		if ((off_t)size > r->range_toread) {
			size = r->range_toread;
			if (server_resp_body(req, EVBUFFER_DATA(src),
			    size) == -1)
				goto fail;
			evbuffer_drain(src, size);
			r->range_toread = 0;
		} else {
			if (server_resp_body_buffer(req, src) == -1)
				goto fail;
			r->range_toread -= size;
		}
		if (r->range_toread < 1)
			r->range_toread = TOREAD_HTTP_RANGE;
		DPRINTF("%s: done, size %lu, to read %lld", __func__,
		    size, r->range_toread);
	}

	switch (r->range_toread) {
	case TOREAD_HTTP_RANGE:
		if (r->range_index >= r->range_count) {
			if (r->range_count > 1) {
				/* Add end marker */
				if ((ret = asprintf(&part, "\r\n--%llu--\r\n",
				    req->req_boundary)) == -1)
					goto fail;
				ret = server_resp_body(req, part, ret);
				free(part);
				if (ret == -1)
					goto fail;
			}
			r->range_toread = TOREAD_HTTP_NONE;
			break;
		}

		range = &r->range[r->range_index];

		if (r->range_count > 1) {
			media = r->range_media;
			if ((ret = asprintf(&part,
			    "\r\n--%llu\r\n"
			    "Content-Type: %s/%s\r\n"
			    "Content-Range: bytes %lld-%lld/%lld\r\n\r\n",
			    req->req_boundary,
			    media->media_type, media->media_subtype,
			    range->start, range->end, r->range_total)) == -1)
				goto fail;
			ret = server_resp_body(req, part, ret);
			free(part);
			if (ret == -1)
				goto fail;
		}
		r->range_toread = range->end - range->start + 1;

		if (lseek(req->req_fd, range->start, SEEK_SET) == -1)
			goto fail;

		/* Throw away bytes that are already in the input buffer */
		evbuffer_drain(src, EVBUFFER_LENGTH(src));

		/* Increment for the next part */
		r->range_index++;
		break;
	case TOREAD_HTTP_NONE:
		goto done;
	case 0:
		break;
	}

	if (clt->clt_done)
		goto done;

	if (!server_resp_writable(req)) {
		bufferevent_disable(req->req_srvbev, EV_READ);
		req->req_srvbev_throttled = 1;
	}

	return;
 done:
	(*bev->errorcb)(bev, EVBUFFER_READ, bev->cbarg);
	return;
 fail:
	server_close(clt, strerror(errno));
}

void
server_reset_http(struct client *clt)
{
	struct server_request	*req = clt->clt_req;
	struct server		*srv = clt->clt_srv;

	server_log(clt, NULL);

	server_httpdesc_free(req->req_desc);
	server_httpdesc_free(req->req_resp);
	clt->clt_headerlen = 0;
	clt->clt_headersdone = 0;
	clt->clt_done = 0;
	clt->clt_line = 0;
	req->req_chunk = 0;
	free(req->req_remote_user);
	req->req_remote_user = NULL;
	req->req_allow = NULL;
	clt->clt_bev->readcb = server_read_http;
	req->req_srv_conf = &srv->srv_conf;
	str_match_free(&req->req_srv_match);
	str_match_free(&req->req_loc_match);
}

ssize_t
server_http_time(time_t t, char *tmbuf, size_t len)
{
	struct tm		 tm;

	/* New HTTP/1.1 RFC 7231 prefers IMF-fixdate from RFC 5322 */
	if (t == -1 || gmtime_r(&t, &tm) == NULL)
		return (-1);
	else
		return (strftime(tmbuf, len, "%a, %d %h %Y %T GMT", &tm));
}

const char *
server_http_host(struct sockaddr_storage *ss, char *buf, size_t len)
{
	char		hbuf[HOST_NAME_MAX + 1];
	in_port_t	port;

	if (print_host(ss, buf, len) == NULL)
		return (NULL);

	port = ntohs(server_socket_getport(ss));
	if (port == HTTP_PORT)
		return (buf);

	switch (ss->ss_family) {
	case AF_INET:
		if ((size_t)snprintf(hbuf, sizeof(hbuf),
		    "%s:%u", buf, port) >= sizeof(hbuf))
			return (NULL);
		break;
	case AF_INET6:
		if ((size_t)snprintf(hbuf, sizeof(hbuf),
		    "[%s]:%u", buf, port) >= sizeof(hbuf))
			return (NULL);
		break;
	}

	if (strlcpy(buf, hbuf, len) >= len)
		return (NULL);

	return (buf);
}

char *
server_http_parsehost(char *host, char *buf, size_t len, int *portval)
{
	char		*start, *end, *port, *h;
	const char	*errstr = NULL;

	if (strlcpy(buf, host, len) >= len) {
		log_debug("%s: host name too long", __func__);
		return (NULL);
	}

	/* Host names are case-insensitive */
	for (h = buf; *h != '\0'; h++)
		*h = tolower((unsigned char)*h);

	start = buf;
	end = port = NULL;

	if (*start == '[' && (end = strchr(start, ']')) != NULL) {
		/* Address enclosed in [] with port, eg. [2001:db8::1]:80 */
		start++;
		*end++ = '\0';
		if ((port = strchr(end, ':')) == NULL || *port == '\0')
			port = NULL;
		else
			port++;
		memmove(buf, start, strlen(start) + 1);
	} else if ((end = strchr(start, ':')) != NULL) {
		/* Name or address with port, eg. www.example.com:80 */
		*end++ = '\0';
		port = end;
	} else {
		/* Name or address with default port, eg. www.example.com */
		port = NULL;
	}

	if (port != NULL) {
		/* Save the requested port */
		*portval = strtonum(port, 0, 0xffff, &errstr);
		if (errstr != NULL) {
			log_debug("%s: invalid port: %s", __func__,
			    strerror(errno));
			return (NULL);
		}
		*portval = htons(*portval);
	} else {
		/* Port not given, indicate the default port */
		*portval = -1;
	}

	return (start);
}

void
server_abort_http(struct server_request *req, unsigned int code,
    const char *msg)
{
	struct client		*clt = req->req_clt;
	struct server_config	*srv_conf = req->req_srv_conf;
	struct bufferevent	*bev = clt->clt_bev;
	const char		*httperr = NULL;
	char			*httpmsg, *body = NULL;
	char			 tmbuf[32], hbuf[128];
	char			 buf[IBUF_READ_SIZE];
	char			*escapedmsg = NULL;
	char			*basicrealm = NULL;
	ssize_t			 bodylen;
	struct kvtree		 http_headers;
	int			 flags;

	RB_INIT(&http_headers);

	if (code == 0) {
		server_close(clt, "dropped");
		return;
	}

	/* A started response can only be cut short */
	if (req->req_resp_flags & SERVER_RESP_S_STARTED) {
		server_resp_abort(req, msg == NULL ? "aborted" : msg);
		return;
	}

	if ((httperr = server_httperror_byid(code)) == NULL)
		httperr = "Unknown Error";

	if (bev == NULL)
		goto done;

	if (server_log_http(req, code, 0) == -1)
		goto done;

	/* Some system information */
	if (print_host(&srv_conf->ss, hbuf, sizeof(hbuf)) == NULL)
		goto done;

	/* Do not send details of the Internal Server Error */
	switch (code) {
	case 301:
	case 302:
	case 303:
	case 307:
	case 308:
		if (msg == NULL)
			break;
		memset(buf, 0, sizeof(buf));
		if (server_expand_http(req, msg, buf, sizeof(buf)) == NULL)
			goto done;
		if (kv_add(&http_headers, "Location", buf) == NULL) {
			code = 500;
		}
		msg = buf;
		break;
	case 401:
		if (msg == NULL)
			break;
		if (stravis(&escapedmsg, msg, VIS_DQ) == -1) {
			code = 500;
		} else if (asprintf(&basicrealm, "Basic realm=\"%s\"",
		    escapedmsg) == -1) {
			basicrealm = NULL;
			code = 500;
		} else if (kv_add(&http_headers, "WWW-Authenticate",
		    basicrealm) == NULL) {
			code = 500;
		}
		free(escapedmsg);
		escapedmsg = NULL;
		free(basicrealm);
		basicrealm = NULL;
		break;
	case 416:
		if (msg == NULL)
			break;
		if (kv_add(&http_headers, "Content-Range", msg) == NULL)
			code = 500;
		break;
	case 405:
		/* The methods of the resource, or of the parser */
		if (kv_add(&http_headers, "Allow", req->req_allow != NULL ?
		    req->req_allow : "") == NULL)
			code = 500;
		break;
	default:
		/*
		 * Do not send details of the error.  Traditionally,
		 * web servers responsed with the request path on 40x
		 * errors which could be abused to inject JavaScript etc.
		 * Instead of sanitizing the path here, we just don't
		 * reprint it.
		 */
		break;
	}

	if ((body = server_create_errdoc(srv_conf, code, httperr)) != NULL) {
		bodylen = strlen(body);
	} else if ((bodylen = server_create_builtin(srv_conf, &body, code,
	    httperr)) == -1)
		goto done;

	if (server_hsts_header(srv_conf, &http_headers) == -1)
		goto done;

	/* If banner is suppressed, don't write a Server header */
	if ((srv_conf->flags & SRVFLAG_NO_BANNER) == 0)
		if (kv_add(&http_headers, "Server", HTTPD_SERVERNAME) == NULL)
			goto done;

	if (kv_add(&http_headers, "Content-Type", "text/html") == NULL)
		goto done;

	/* Date header is mandatory and should be added as late as possible */
	if (server_http_time(time(NULL), tmbuf, sizeof(tmbuf)) <= 0 ||
	    kv_add(&http_headers, "Date", tmbuf) == NULL)
		goto done;

	if (server_custom_headers(srv_conf, &http_headers, code) == -1)
		goto done;

	free(clt->clt_close_msg);
	if (asprintf(&clt->clt_close_msg, "%s (%03d %s)",
	    msg == NULL ? "\"\"" : msg, code, httperr) == -1)
		clt->clt_close_msg = NULL;

	/* Error pages use an HTTP/1.0 status line and close the connection */
	flags = SERVER_RESP_F_CLOSE|SERVER_RESP_F_HTTP10;
	if (server_resp_start(req, code, &http_headers, bodylen, flags) == -1 ||
	    server_resp_body(req, body, bodylen) == -1 ||
	    server_resp_end(req) == -1) {
		/* fall back to synchronous close */
		goto done;
	}
	kv_purge(&http_headers);
	free(body);
	return;

 done:
	kv_purge(&http_headers);
	free(body);
	if (msg == NULL)
		msg = "\"\"";
	if (asprintf(&httpmsg, "%s (%03d %s)", msg, code, httperr) == -1) {
		server_close(clt, msg);
	} else {
		server_close(clt, httpmsg);
		free(httpmsg);
	}
}

char *
server_create_errdoc(struct server_config *srv_conf, unsigned int code,
    const char *httperr)
{
	char	 cstr[5];
	char	*body;

	if (!(srv_conf->flags & SRVFLAG_ERRDOCS))
		return (NULL);

	if ((size_t)snprintf(cstr, sizeof(cstr), "%03u", code) >= sizeof(cstr))
		return (NULL);

	if ((body = read_errdoc(srv_conf->errdocroot, cstr)) == NULL &&
	    (body = read_errdoc(srv_conf->errdocroot, HTTPD_ERRDOCTEMPLATE)) ==
	    NULL)
		return (NULL);

	body = replace_var(body, "$HTTP_ERROR", httperr);
	body = replace_var(body, "$RESPONSE_CODE", cstr);
	body = replace_var(body, "$SERVER_SOFTWARE",
	    (srv_conf->flags & SRVFLAG_NO_BANNER) ? "" : HTTPD_SERVERNAME);

	return (body);
}

ssize_t
server_create_builtin(struct server_config *srv_conf, char **body,
    unsigned int code, const char *httperr)
{
	const char	*style;
	char		*bannertoken = NULL;
	ssize_t		 bodylen;

	/* A CSS stylesheet allows minimal customization by the user */
	style = "body { background-color: white; color: black; font-family: "
	    "'Comic Sans MS', 'Chalkboard SE', 'Comic Neue', sans-serif; }\n"
	    "hr { border: 0; border-bottom: 1px dashed; }\n"
	    "@media (prefers-color-scheme: dark) {\n"
	    "body { background-color: #1E1F21; color: #EEEFF1; }\n"
	    "a { color: #BAD7FF; }\n}";

	/* If banner is suppressed, don't write it to the error document */
	if ((srv_conf->flags & SRVFLAG_NO_BANNER) == 0) {
		if (asprintf(&bannertoken, "<hr>\n<address>%s</address>\n",
		    HTTPD_SERVERNAME) == -1)
			return (-1);
	}

	/* Generate simple HTML error document */
	bodylen = asprintf(body,
	    "<!DOCTYPE html>\n"
	    "<html>\n"
	    "<head>\n"
	    "<meta charset=\"utf-8\">\n"
	    "<title>%03d %s</title>\n"
	    "<style type=\"text/css\"><!--\n%s\n--></style>\n"
	    "</head>\n"
	    "<body>\n"
	    "<h1>%03d %s</h1>\n"
	    "%s"
	    "</body>\n"
	    "</html>\n",
	    code, httperr, style, code, httperr,
	    bannertoken == NULL ? "" : bannertoken);

	free(bannertoken);
	if (bodylen == -1) {
		*body = NULL;
		return (-1);
	}
	return (bodylen);
}

void
server_close_http(struct client *clt)
{
	struct server_request  *req = clt->clt_req;
	struct http_descriptor *desc;

	desc = req->req_desc;
	server_httpdesc_free(desc);
	free(desc);
	req->req_desc = NULL;

	desc = req->req_resp;
	server_httpdesc_free(desc);
	free(desc);
	req->req_resp = NULL;
	free(req->req_remote_user);
	req->req_remote_user = NULL;

	str_match_free(&req->req_srv_match);
	str_match_free(&req->req_loc_match);
}

char *
server_expand_http(struct server_request *req, const char *val, char *buf,
    size_t len)
{
	struct client		*clt = req->req_clt;
	struct http_descriptor	*desc = req->req_desc;
	struct server_config	*srv_conf = req->req_srv_conf;
	char			 ibuf[128], *str, *path, *query;
	const char		*errstr = NULL, *p;
	size_t			 size;
	int			 n, ret;
	struct str_match	*m;

	if (strlcpy(buf, val, len) >= len)
		return (NULL);

	m = (srv_conf->flags & SRVFLAG_LOCATION_MATCH) ?
	    &req->req_loc_match : &req->req_srv_match;

	/* Find previously matched substrings by index */
	for (p = val; m->sm_nmatch && (p = strstr(p, "%")) != NULL; p++) {
		if (!isdigit((unsigned char)*(p + 1)))
			continue;

		/* Copy number, leading '%' char and add trailing \0 */
		size = strspn(p + 1, "0123456789") + 2;
		if (size >= sizeof(ibuf))
			return (NULL);
		(void)strlcpy(ibuf, p, size);
		n = strtonum(ibuf + 1, 0, m->sm_nmatch - 1, &errstr);
		/*
		 * XXX Not a valid capture index, keep it as is.
		 * "%" is ambiguous with percent-encoding: "%2F" is expanded
		 * if there are two captures.
		 */
		if (errstr != NULL)
			continue;

		/* Expand variable with matched value */
		if ((str = url_encode(m->sm_match[n])) == NULL)
			return (NULL);
		ret = expand_string(buf, len, ibuf, str);
		free(str);
		if (ret != 0)
			return (NULL);
	}
	if (strstr(val, "$DOCUMENT_URI") != NULL) {
		if ((path = url_encode(desc->http_path)) == NULL)
			return (NULL);
		ret = expand_string(buf, len, "$DOCUMENT_URI", path);
		free(path);
		if (ret != 0)
			return (NULL);
	}
	if (strstr(val, "$QUERY_STRING_ENC") != NULL) {
		if (desc->http_query == NULL) {
			ret = expand_string(buf, len, "$QUERY_STRING_ENC", "");
		} else {
			if ((query = url_encode(desc->http_query)) == NULL)
				return (NULL);
			ret = expand_string(buf, len, "$QUERY_STRING_ENC",
			    query);
			free(query);
		}
		if (ret != 0)
			return (NULL);
	}
	if (strstr(val, "$QUERY_STRING") != NULL) {
		if (desc->http_query == NULL) {
			ret = expand_string(buf, len, "$QUERY_STRING", "");
		} else {
			ret = expand_string(buf, len, "$QUERY_STRING",
			    desc->http_query);
		}
		if (ret != 0)
			return (NULL);
	}
	if (strstr(val, "$HTTP_HOST") != NULL) {
		if (desc->http_host == NULL)
			return (NULL);
		if ((str = url_encode(desc->http_host)) == NULL)
			return (NULL);
		expand_string(buf, len, "$HTTP_HOST", str);
		free(str);
	}
	if (strstr(val, "$REMOTE_") != NULL) {
		if (strstr(val, "$REMOTE_ADDR") != NULL) {
			if (print_host(&clt->clt_ss,
			    ibuf, sizeof(ibuf)) == NULL)
				return (NULL);
			if (expand_string(buf, len,
			    "$REMOTE_ADDR", ibuf) != 0)
				return (NULL);
		}
		if (strstr(val, "$REMOTE_PORT") != NULL) {
			snprintf(ibuf, sizeof(ibuf),
			    "%u", ntohs(clt->clt_port));
			if (expand_string(buf, len,
			    "$REMOTE_PORT", ibuf) != 0)
				return (NULL);
		}
		if (strstr(val, "$REMOTE_USER") != NULL) {
			if ((srv_conf->flags & SRVFLAG_AUTH) &&
			    req->req_remote_user != NULL) {
				if ((str = url_encode(req->req_remote_user)) ==
				    NULL)
					return (NULL);
			} else
				str = strdup("");
			ret = expand_string(buf, len, "$REMOTE_USER", str);
			free(str);
			if (ret != 0)
				return (NULL);
		}
	}
	if (strstr(val, "$REQUEST_URI") != NULL) {
		if ((path = url_encode(desc->http_path)) == NULL)
			return (NULL);
		if (desc->http_query == NULL) {
			str = path;
		} else {
			ret = asprintf(&str, "%s?%s", path, desc->http_query);
			free(path);
			if (ret == -1)
				return (NULL);
		}

		ret = expand_string(buf, len, "$REQUEST_URI", str);
		free(str);
		if (ret != 0)
			return (NULL);
	}
	if (strstr(val, "$REQUEST_SCHEME") != NULL) {
		if (srv_conf->flags & SRVFLAG_TLS) {
			ret = expand_string(buf, len, "$REQUEST_SCHEME",
			    "https");
		} else {
			ret = expand_string(buf, len, "$REQUEST_SCHEME",
			    "http");
		}
		if (ret != 0)
			return (NULL);
	}
	if (strstr(val, "$SERVER_") != NULL) {
		if (strstr(val, "$SERVER_ADDR") != NULL) {
			if (print_host(&srv_conf->ss,
			    ibuf, sizeof(ibuf)) == NULL)
				return (NULL);
			if (expand_string(buf, len,
			    "$SERVER_ADDR", ibuf) != 0)
				return (NULL);
		}
		if (strstr(val, "$SERVER_PORT") != NULL) {
			snprintf(ibuf, sizeof(ibuf), "%u",
			    ntohs(srv_conf->port));
			if (expand_string(buf, len,
			    "$SERVER_PORT", ibuf) != 0)
				return (NULL);
		}
		if (strstr(val, "$SERVER_NAME") != NULL) {
			if ((str = url_encode(srv_conf->name)) ==
			    NULL)
				return (NULL);
			ret = expand_string(buf, len, "$SERVER_NAME", str);
			free(str);
			if (ret != 0)
				return (NULL);
		}
	}

	return (buf);
}

/*
 * Find the virtual host on the listener that matches the Host header
 * Returns the default server if none matches, NULL on an invalid header.
 */
static struct server_config *
server_by_host_header(struct server_request *req, char *hostval)
{
	struct client		*clt = req->req_clt;
	char			 hostname[HOST_NAME_MAX + 1];
	struct server		*srv = clt->clt_srv;
	struct server_config	*srv_conf;
	const char		*errstr = NULL;
	int			 portval = -1, ret;

	if (server_http_parsehost(hostval, hostname,
	    sizeof(hostname), &portval) == NULL)
		return (NULL);

	TAILQ_FOREACH(srv_conf, &srv->srv_hosts, entry) {
#ifdef DEBUG
		if ((srv_conf->flags & SRVFLAG_LOCATION) == 0) {
			DPRINTF("%s: virtual host \"%s:%u\""
			    " host \"%s\" (\"%s\")",
			    __func__, srv_conf->name,
			    ntohs(srv_conf->port), hostval, hostname);
		}
#endif
		errstr = NULL;
		if (srv_conf->flags & SRVFLAG_LOCATION)
			continue;
		else if (srv_conf->flags & SRVFLAG_SERVER_MATCH) {
			ret = str_match(hostname, srv_conf->name,
			    &req->req_srv_match, &errstr);
		} else {
			ret = fnmatch(srv_conf->name, hostname, FNM_CASEFOLD);
		}
		if (ret == 0 && errstr == NULL &&
		    (portval == -1 || portval == srv_conf->port)) {
			/* Found */
			return srv_conf;
		}
		/* Not selected, drop its captures */
		str_match_free(&req->req_srv_match);
	}
	/* No match, keep the default server */
	return (req->req_srv_conf);
}

int
server_response(struct httpd *httpd, struct server_request *req)
{
	struct client		*clt = req->req_clt;
	char			 path[PATH_MAX];
	char			 hostname[HOST_NAME_MAX + 1];
	char			*urlproto = NULL, *urlhost = NULL;
	char			*urlpath = NULL;
	struct http_descriptor	*desc = req->req_desc;
	struct http_descriptor	*resp = req->req_resp;
	struct server		*srv = clt->clt_srv;
	struct server_config	*srv_conf = &srv->srv_conf;
	struct kv		*kv, key, *host;
	char			*query;
	int			 http11;

	if (desc->http_path == NULL)
		goto fail;

	/* A single Host, if HTTP/1.1, see server_http_validate() */
	key.kv_key = "Host";
	host = kv_find(&desc->http_headers, &key);

	http11 = (strcmp(desc->http_version, "HTTP/1.1") == 0);

	/*
	 * Clients may send the full URL (GET http://host/path),
	 * Use the path as request path. The host from the URL wins
	 * over the Host header, which origin servers must ignore in
	 * this case (RFC 9112 3.2.2).
	 */
	if (*desc->http_path != '/') {
		if (parse_url(desc->http_path, &urlproto, &urlhost,
		    &urlpath) == -1)
			goto fail;
		if ((strcasecmp(urlproto, "http://") != 0 &&
		    strcasecmp(urlproto, "https://") != 0) ||
		    strchr(urlhost, '@') != NULL)
			goto fail;

		free(desc->http_path);
		desc->http_path = urlpath;
		urlpath = NULL;

		if (host != NULL) {
			if (kv_set(host, "%s", urlhost) == -1)
				goto fail;
		} else if ((host = kv_add(&desc->http_headers, "Host",
		    urlhost)) == NULL)
			goto fail;

		free(urlproto);
		free(urlhost);
		urlproto = urlhost = NULL;
	}

	/* Preserve original path */
	if ((desc->http_path_orig = strdup(desc->http_path)) == NULL)
		goto fail;

	/* Decode the URL */
	if (url_decode(desc->http_path) == NULL)
		goto fail;

	/* Canonicalize the request path */
	if (canonicalize_path(desc->http_path, path, sizeof(path)) == NULL)
		goto fail;
	free(desc->http_path);
	if ((desc->http_path = strdup(path)) == NULL)
		goto fail;

	if (host != NULL && host->kv_value != NULL) {
		if (strlcpy(hostname, host->kv_value, sizeof(hostname)) >=
		    sizeof(hostname))
			goto fail;
	} else {
		/* Fallback: use the actual server IP address */
		host = NULL;
		if (server_http_host(&clt->clt_srv_ss, hostname,
		    sizeof(hostname)) == NULL)
			goto fail;
	}

	if (http11) {
		/* Is the connection persistent? */
		key.kv_key = "Connection";
		if ((kv = kv_find(&desc->http_headers, &key)) != NULL &&
		    strcasecmp("close", kv->kv_value) == 0)
			clt->clt_persist = 0;
		else
			clt->clt_persist++;
	} else {
		/* Is the connection persistent? */
		key.kv_key = "Connection";
		if ((kv = kv_find(&desc->http_headers, &key)) != NULL &&
		    strcasecmp("keep-alive", kv->kv_value) == 0)
			clt->clt_persist++;
		else
			clt->clt_persist = 0;
	}

	/* Do we have a Host header and matching configuration? */
	if (host != NULL) {
		if ((srv_conf = server_by_host_header(req, hostname)) == NULL)
			goto fail;
		/* Replace host configuration */
		req->req_srv_conf = srv_conf;
	}

	/* Set request timeout from matching host configuration. */
	bufferevent_settimeout(clt->clt_bev,
	    srv_conf->requesttimeout.tv_sec, srv_conf->requesttimeout.tv_sec);

	if (clt->clt_persist >= srv_conf->maxrequests)
		clt->clt_persist = 0;

	/* pipelining should end after the first "idempotent" method */
	if (clt->clt_pipelining && clt->clt_toread > 0)
		clt->clt_persist = 0;

	if ((desc->http_host = strdup(hostname)) == NULL)
		goto fail;

	/* Now fill in the mandatory parts of the response descriptor */
	resp->http_method = desc->http_method;
	if ((resp->http_version = strdup(desc->http_version)) == NULL)
		goto fail;

	/* Now search for the location */
	if ((srv_conf = server_getlocation(req, desc->http_path)) == NULL) {
		server_abort_http(req, 500, desc->http_path);
		return (-1);
	}

	/* Optional rewrite */
	if (srv_conf->flags & SRVFLAG_PATH_REWRITE) {
		/* Header rules of the rewriting location apply as well */
		if (server_http_header_rules(req, srv_conf) == -1)
			return (-1);

		/* Expand macros */
		if (server_expand_http(req, srv_conf->path,
		    path, sizeof(path)) == NULL)
			goto fail;

		/*
		 * Reset and update the query.  The updated query must already
		 * be URL encoded - either specified by the user or by using the
		 * original $QUERY_STRING.
		 */
		free(desc->http_query_alias);
		desc->http_query_alias = NULL;
		if ((query = strchr(path, '?')) != NULL) {
			*query++ = '\0';
			if ((desc->http_query_alias = strdup(query)) == NULL)
				goto fail;
		}

		/* Canonicalize the updated request path */
		if (canonicalize_path(path,
		    path, sizeof(path)) == NULL)
			goto fail;

		log_debug("%s: rewrote %s?%s -> %s?%s", __func__,
		    desc->http_path, desc->http_query ? desc->http_query : "",
		    path, query ? query : "");

		free(desc->http_path_alias);
		if ((desc->http_path_alias = strdup(path)) == NULL)
			goto fail;

		/* Now search for the updated location */
		if ((srv_conf = server_getlocation(req,
		    desc->http_path_alias)) == NULL) {
			server_abort_http(req, 500, desc->http_path_alias);
			return (-1);
		}
	}

	return (server_file(httpd, req));
 fail:
	free(urlproto);
	free(urlhost);
	free(urlpath);
	server_abort_http(req, 400, "bad request");
	return (-1);
}

static int
server_http_header_rules(struct server_request *req,
    struct server_config *srv_conf)
{
	struct client		*clt = req->req_clt;
	struct header_rule	*mrule;

	if ((mrule = server_match_header_rule(srv_conf,
	    req->req_desc)) == NULL)
		return (0);

	switch (mrule->action) {
	case HEADER_ACTION_DROP:
		(void)server_log_http(req, 0, 0);
		server_close(clt, mrule->return_uri);
		return (-1);
	case HEADER_ACTION_RDR:
	case HEADER_ACTION_RETURN:
		server_abort_http(req, mrule->return_code,
		    mrule->return_uri);
		return (-1);
	default:
		break;
	}
	return (0);
}

/*
 * Enforce the access settings of the location that is about to
 * serve the request.
 */
int
server_http_access(struct server_request *req,
    struct server_config *srv_conf)
{
	struct client		*clt = req->req_clt;
	struct http_descriptor	*desc = req->req_desc;

	if (server_http_header_rules(req, srv_conf) == -1)
		return (-1);

	if (clt->clt_toread > 0 && (size_t)clt->clt_toread >
	    srv_conf->maxrequestbody) {
		server_abort_http(req, 413, "request body too large");
		return (-1);
	}
	if (desc->http_chunked && !srv_conf->fcgiallowchunked) {
		server_abort_http(req, 400,
		    "Transfer-Encoding: chunked not allowed");
		return (-1);
	}

	/* Location is blocked */
	if (srv_conf->flags & SRVFLAG_BLOCK) {
		server_abort_http(req, srv_conf->return_code,
		    srv_conf->return_uri);
		return (-1);
	}

	/* Location requires authentication */
	if (srv_conf->flags & SRVFLAG_AUTH &&
	    server_http_authenticate(srv_conf, req) == -1) {
		server_abort_http(req, 401, srv_conf->auth_realm);
		return (-1);
	}

	return (0);
}

const char *
server_root_strip(const char *path, int n)
{
	const char *p;

	/* Strip strip leading directories. Leading '/' is ignored. */
	for (; n > 0 && *path != '\0'; n--)
		if ((p = strchr(++path, '/')) == NULL)
			path = strchr(path, '\0');
		else
			path = p;

	return (path);
}

struct server_config *
server_getlocation(struct server_request *req, const char *path)
{
	struct client		*clt = req->req_clt;
	struct server		*srv = clt->clt_srv;
	struct server_config	*srv_conf = req->req_srv_conf, *location;
	const char		*errstr = NULL;
	int			 ret;

	/* Drop captures of the previously selected location */
	str_match_free(&req->req_loc_match);

	/* Now search for the location */
	TAILQ_FOREACH(location, &srv->srv_hosts, entry) {
#ifdef DEBUG
		if (location->flags & SRVFLAG_LOCATION) {
			DPRINTF("%s: location \"%s\" path \"%s\"",
			    __func__, location->location, path);
		}
#endif
		if ((location->flags & SRVFLAG_LOCATION) &&
		    location->parent_id == srv_conf->parent_id) {
			errstr = NULL;
			if (location->flags & SRVFLAG_LOCATION_MATCH) {
				str_match_free(&req->req_loc_match);
				ret = str_match(path, location->location,
				    &req->req_loc_match, &errstr);
			} else {
				ret = fnmatch(location->location,
				    path, FNM_CASEFOLD);
			}
			if (ret == 0 && errstr == NULL) {
				if ((ret = server_locationaccesstest(location,
				    path)) == -1)
					return (NULL);
				if (ret) {
					str_match_free(&req->req_loc_match);
					continue;
				}
				/* Replace host configuration */
				req->req_srv_conf = srv_conf = location;
				break;
			}
		}
	}

	return (srv_conf);
}

int
server_locationaccesstest(struct server_config *srv_conf, const char *path)
{
	int		 rootfd, ret;
	struct stat	 sb;

	if (((SRVFLAG_LOCATION_FOUND | SRVFLAG_LOCATION_NOT_FOUND) &
	    srv_conf->flags) == 0)
		return (0);

	if ((rootfd = open(srv_conf->root, O_RDONLY)) == -1)
		return (-1);

	path = server_root_strip(path, srv_conf->strip) + 1;
	if ((ret = faccessat(rootfd, path, R_OK, 0)) != -1)
		ret = fstatat(rootfd, path, &sb, 0);
	close(rootfd);
	return ((ret == -1 && SRVFLAG_LOCATION_FOUND & srv_conf->flags) ||
	    (ret == 0 && SRVFLAG_LOCATION_NOT_FOUND & srv_conf->flags));
}

int
server_hsts_header(struct server_config *srv_conf, struct kvtree *headers)
{
	const char	*subdomains = "", *preload = "";
	struct kv	*kv;

	if ((srv_conf->flags & SRVFLAG_SERVER_HSTS) == 0 ||
	    (srv_conf->flags & SRVFLAG_TLS) == 0)
		return (0);

	if ((kv = kv_add(headers, "Strict-Transport-Security", NULL)) == NULL)
		return (-1);

	if (srv_conf->hsts_flags & HSTSFLAG_SUBDOMAINS)
		subdomains = "; includeSubDomains";
	if (srv_conf->hsts_flags & HSTSFLAG_PRELOAD)
		preload = "; preload";

	if (kv_set(kv, "max-age=%d%s%s", srv_conf->hsts_max_age,
	    subdomains, preload) == -1)
		return (-1);

	return (0);
}

int
server_custom_headers(struct server_config *srv_conf, struct kvtree *headers,
    unsigned int code)
{
	struct custom_header	*hdr;
	struct kv		*kv, search;

	TAILQ_FOREACH(hdr, &srv_conf->headers, entry) {
		/* Skip headers not marked ALWAYS on error responses. */
		if (!(hdr->flags & HEADER_ALWAYS) && !http_is_success(code)) {
			print_custom_header("skip", hdr);
			continue;
		}

		search.kv_key = hdr->name;

		/* deletes all existing headers of the same key */
		if (hdr->flags & HEADER_REMOVE) {
			print_custom_header("remove", hdr);
			while ((kv = kv_find(headers, &search)) != NULL)
				kv_delete(headers, kv);
		/* replaces all existing headers of the same name */
		} else if (hdr->flags & HEADER_SET) {
			print_custom_header("set", hdr);
			while ((kv = kv_find(headers, &search)) != NULL)
				kv_delete(headers, kv);

			if (kv_add(headers, hdr->name, hdr->value) == NULL)
				return (-1);
		/* appends a new header without checking for duplicates */
		} else if (hdr->flags & HEADER_ADD) {
			print_custom_header("add", hdr);
			if (kv_add(headers, hdr->name, hdr->value) == NULL)
				return (-1);
		}
	}
	return (0);
}

/*
 * Response writer. A response starts with a status code, the headers
 * and the body length, -1 if it is unknown. The writer adds the status
 * line, the Connection header and the framing: Content-Length, chunked
 * encoding or a close-delimited body. No body is sent for HEAD and for
 * the status codes that do not allow one.
 */
int
server_resp_start(struct server_request *req, unsigned int code,
    struct kvtree *headers, off_t len, int flags)
{
	struct client		*clt = req->req_clt;
	struct http_descriptor	*desc = req->req_desc;
	struct http_descriptor	*resp = req->req_resp;
	const char		*error, *version;
	struct kv		*hdr, *kv;
	char			 buf[32];

	if (clt->clt_bev == NULL || clt->clt_close_after_write)
		return (-1);

	if ((error = server_httperror_byid(code)) == NULL)
		error = "Unknown Error";
	if ((flags & SERVER_RESP_F_HTTP10) || resp == NULL ||
	    resp->http_version == NULL)
		version = "HTTP/1.0";
	else
		version = resp->http_version;

	if (flags & SERVER_RESP_F_CLOSE)
		clt->clt_persist = 0;
	if (kv_add(headers, "Connection",
	    clt->clt_persist ? "keep-alive" : "close") == NULL)
		return (-1);

	/*
	 * No body for 1xx and 204, else the length, none for 304,
	 * chunked for HTTP/1.1 or close.
	 */
	if (flags & SERVER_RESP_F_NO_FRAMING)
		;
	else if ((code >= 100 && code < 200) || code == 204)
		flags |= SERVER_RESP_S_NO_BODY;
	else if (len >= 0) {
		(void)snprintf(buf, sizeof(buf), "%lld", (long long)len);
		if (kv_add(headers, "Content-Length", buf) == NULL)
			return (-1);
	} else if (code == 304)
		flags |= SERVER_RESP_S_NO_BODY;
	else if (strcmp(version, "HTTP/1.1") == 0) {
		if (kv_add(headers, "Transfer-Encoding", "chunked") == NULL)
			return (-1);
		flags |= SERVER_RESP_S_CHUNKED;
	}
	if (desc != NULL && desc->http_method == HTTP_METHOD_HEAD)
		flags |= SERVER_RESP_S_NO_BODY;

	if (server_bufferevent_printf(clt, "%s %03u %s\r\n",
	    version, code, error) == -1)
		return (-1);
	RB_FOREACH(hdr, kvtree, headers) {
		if (server_writeheader_http(req, hdr, NULL) == -1)
			return (-1);
		TAILQ_FOREACH(kv, &hdr->kv_children, kv_entry) {
			if (server_writeheader_http(req, kv, NULL) == -1)
				return (-1);
		}
	}
	if (server_bufferevent_print(clt, "\r\n") == -1)
		return (-1);

	if (flags & SERVER_RESP_F_CLOSE)
		clt->clt_close_after_write = 1;
	req->req_resp_flags = flags | SERVER_RESP_S_STARTED;

	return (0);
}

/* Send body data */
int
server_resp_body(struct server_request *req, const void *data, size_t len)
{
	struct client		*clt = req->req_clt;

	if ((req->req_resp_flags & SERVER_RESP_S_STARTED) == 0)
		return (-1);
	if ((req->req_resp_flags & SERVER_RESP_S_NO_BODY) || len == 0)
		return (0);
	if (req->req_resp_flags & SERVER_RESP_S_CHUNKED) {
		if (server_bufferevent_printf(clt, "%zx\r\n", len) == -1 ||
		    bufferevent_write(clt->clt_bev, data, len) == -1 ||
		    server_bufferevent_print(clt, "\r\n") == -1)
			return (-1);
		return (0);
	}
	return (bufferevent_write(clt->clt_bev, data, len));
}

/* Send a buffer as body data and drain it */
int
server_resp_body_buffer(struct server_request *req, struct evbuffer *buf)
{
	struct client		*clt = req->req_clt;
	size_t			 len = EVBUFFER_LENGTH(buf);

	if ((req->req_resp_flags & SERVER_RESP_S_STARTED) == 0)
		return (-1);
	if ((req->req_resp_flags & SERVER_RESP_S_NO_BODY) || len == 0) {
		evbuffer_drain(buf, len);
		return (0);
	}
	if (req->req_resp_flags & SERVER_RESP_S_CHUNKED) {
		if (server_bufferevent_printf(clt, "%zx\r\n", len) == -1 ||
		    bufferevent_write_buffer(clt->clt_bev, buf) == -1 ||
		    server_bufferevent_print(clt, "\r\n") == -1)
			return (-1);
		return (0);
	}
	return (bufferevent_write_buffer(clt->clt_bev, buf));
}

/* Finish the response, if one was started */
int
server_resp_end(struct server_request *req)
{
	struct client		*clt = req->req_clt;
	int			 ret = 0;

	if ((req->req_resp_flags & SERVER_RESP_S_STARTED) == 0)
		return (0);
	if ((req->req_resp_flags & SERVER_RESP_S_CHUNKED) &&
	    (req->req_resp_flags & SERVER_RESP_S_NO_BODY) == 0)
		ret = server_bufferevent_print(clt, "0\r\n\r\n");
	req->req_resp_flags = 0;
	return (ret);
}

/*
 * Cut short a started response: send nothing more and close once the
 * queued output is written. The connection may be closed on return.
 */
void
server_resp_abort(struct server_request *req, const char *msg)
{
	struct client		*clt = req->req_clt;

	req->req_resp_flags = 0;
	if (req->req_srvbev != NULL)
		bufferevent_disable(req->req_srvbev, EV_READ|EV_WRITE);

	clt->clt_persist = 0;
	if (clt->clt_bev == NULL ||
	    EVBUFFER_LENGTH(EVBUFFER_OUTPUT(clt->clt_bev)) == 0) {
		server_close(clt, msg);
		return;
	}
	free(clt->clt_close_msg);
	clt->clt_close_msg = strdup(msg);
	clt->clt_close_after_write = 1;
	bufferevent_disable(clt->clt_bev, EV_READ);
	bufferevent_enable(clt->clt_bev, EV_WRITE);
}

/* Returns 0 while the client is too slow to take more data */
int
server_resp_writable(struct server_request *req)
{
	struct client		*clt = req->req_clt;

	return (EVBUFFER_LENGTH(EVBUFFER_OUTPUT(clt->clt_bev)) <=
	    (size_t)SERVER_MAX_PREFETCH * clt->clt_sndbufsiz);
}

int
server_response_http(struct server_request *req, unsigned int code,
    struct media_type *media, off_t size, time_t mtime)
{
	struct client		*clt = req->req_clt;
	struct server_config	*srv_conf = req->req_srv_conf;
	struct http_descriptor	*desc = req->req_desc;
	struct http_descriptor	*resp = req->req_resp;
	const char		*error;
	struct kv		*ct;
	char			 tmbuf[32];

	if (desc == NULL || media == NULL ||
	    (error = server_httperror_byid(code)) == NULL)
		return (-1);

	if (server_log_http(req, code, size >= 0 ? size : 0) == -1)
		return (-1);

	/* Add server banner header to response unless suppressed */
	if ((srv_conf->flags & SRVFLAG_NO_BANNER) == 0) {
		if (kv_add(&resp->http_headers, "Server",
		    HTTPD_SERVERNAME) == NULL)
			return (-1);
	}

	/* Set media type */
	if ((ct = kv_add(&resp->http_headers, "Content-Type", NULL)) == NULL ||
	    kv_set(ct, "%s/%s", media->media_type, media->media_subtype) == -1)
		return (-1);

	if (srv_conf->flags & SRVFLAG_STATIC_CACHE_CONTROL) {
		if (kv_add(&resp->http_headers, "Cache-Control",
		    "no-cache") == NULL)
			return (-1);
		if (srv_conf->flags & SRVFLAG_GZIP_STATIC &&
		    kv_add(&resp->http_headers, "Vary",
		    "Accept-Encoding") == NULL)
			return (-1);
	}

	/* Set last modification time */
	if (server_http_time(mtime, tmbuf, sizeof(tmbuf)) <= 0 ||
	    kv_add(&resp->http_headers, "Last-Modified", tmbuf) == NULL)
		return (-1);

	if (server_hsts_header(srv_conf, &resp->http_headers) == -1)
		return (-1);

	if (server_custom_headers(srv_conf, &resp->http_headers, code) == -1)
		return (-1);

	/* Date header is mandatory and should be added as late as possible */
	if (server_http_time(time(NULL), tmbuf, sizeof(tmbuf)) <= 0 ||
	    kv_add(&resp->http_headers, "Date", tmbuf) == NULL)
		return (-1);

	/* Write completed header */
	if (server_resp_start(req, code, &resp->http_headers, size, 0) == -1)
		return (-1);

	if (size <= 0 || resp->http_method == HTTP_METHOD_HEAD) {
		if (server_resp_end(req) == -1)
			return (-1);
		bufferevent_enable(clt->clt_bev, EV_READ|EV_WRITE);
		if (clt->clt_persist)
			clt->clt_toread = TOREAD_HTTP_HEADER;
		else
			clt->clt_toread = TOREAD_HTTP_NONE;
		clt->clt_done = 0;
		return (0);
	}

	return (1);
}

int
server_writeheader_http(struct server_request *req, struct kv *hdr, void *arg)
{
	struct client		*clt = req->req_clt;
	char			*ptr;
	const char		*key;

	/* The key might have been updated in the parent */
	if (hdr->kv_parent != NULL && hdr->kv_parent->kv_key != NULL)
		key = hdr->kv_parent->kv_key;
	else
		key = hdr->kv_key;

	ptr = hdr->kv_value;
	if (server_bufferevent_print(clt, key) == -1 ||
	    (ptr != NULL &&
	     (server_bufferevent_print(clt, ": ") == -1 ||
	      server_bufferevent_print(clt, ptr) == -1 ||
	      server_bufferevent_print(clt, "\r\n") == -1)))
		return (-1);
	DPRINTF("%s: %s: %s", __func__, key,
	    hdr->kv_value == NULL ? "" : hdr->kv_value);

	return (0);
}

int
server_headers(struct server_request *req, void *descp,
    int (*hdr_cb)(struct server_request *, struct kv *, void *), void *arg)
{
	struct kv		*hdr, *kv;
	struct http_descriptor	*desc = descp;

	RB_FOREACH(hdr, kvtree, &desc->http_headers) {
		if ((hdr_cb)(req, hdr, arg) == -1)
			return (-1);
		TAILQ_FOREACH(kv, &hdr->kv_children, kv_entry) {
			if ((hdr_cb)(req, kv, arg) == -1)
				return (-1);
		}
	}

	return (0);
}

enum httpmethod
server_httpmethod_byname(const char *name)
{
	enum httpmethod		 id = HTTP_METHOD_NONE;
	struct http_method	 method, *res = NULL;

	/* Set up key */
	method.method_name = name;

	if ((res = bsearch(&method, http_methods,
	    sizeof(http_methods) / sizeof(http_methods[0]) - 1,
	    sizeof(http_methods[0]), server_httpmethod_cmp)) != NULL)
		id = res->method_id;

	return (id);
}

const char *
server_httpmethod_byid(unsigned int id)
{
	const char	*name = "<UNKNOWN>";
	int		 i;

	for (i = 0; http_methods[i].method_name != NULL; i++) {
		if (http_methods[i].method_id == id) {
			name = http_methods[i].method_name;
			break;
		}
	}

	return (name);
}

static int
server_httpmethod_cmp(const void *a, const void *b)
{
	const struct http_method *ma = a;
	const struct http_method *mb = b;

	/*
	 * RFC 2616 section 5.1.1 says that the method is case
	 * sensitive so we don't do a strcasecmp here.
	 */
	return (strcmp(ma->method_name, mb->method_name));
}

const char *
server_httperror_byid(unsigned int id)
{
	struct http_error	 error, *res;

	/* Set up key */
	error.error_code = (int)id;

	if ((res = bsearch(&error, http_errors,
	    sizeof(http_errors) / sizeof(http_errors[0]) - 1,
	    sizeof(http_errors[0]), server_httperror_cmp)) != NULL)
		return (res->error_name);

	return (NULL);
}

static int
server_httperror_cmp(const void *a, const void *b)
{
	const struct http_error *ea = a;
	const struct http_error *eb = b;
	return (ea->error_code - eb->error_code);
}

/*
 * return -1 on failure, strlen() of read file otherwise.
 * body is NULL on failure, contents of file with trailing \0 otherwise.
 */
char *
read_errdoc(const char *root, const char *file)
{
	struct stat	 sb;
	char		*path;
	int		 fd;
	char		*ret;

	if (asprintf(&path, "%s/%s.html", root, file) == -1)
		fatal("asprintf");
	if ((fd = open(path, O_RDONLY)) == -1) {
		free(path);
		if (errno != ENOENT)
			log_warn("%s: open", __func__);
		return (NULL);
	}
	free(path);
	if (fstat(fd, &sb) < 0) {
		log_warn("%s: stat", __func__);
		close(fd);
		return (NULL);
	}

	if ((ret = calloc(1, sb.st_size + 1)) == NULL)
		fatal("calloc");
	if (sb.st_size == 0) {
		close(fd);
		return (ret);
	}
	if (read(fd, ret, sb.st_size) != sb.st_size) {
		log_warn("%s: read", __func__);
		close(fd);
		free(ret);
		return (NULL);
	}
	close(fd);

	return (ret);
}

char *
replace_var(char *str, const char *var, const char *repl)
{
	char	*iv, *r;
	size_t	 vlen;

	vlen = strlen(var);
	while ((iv = strstr(str, var)) != NULL) {
		*iv = '\0';
		if (asprintf(&r, "%s%s%s", str, repl, &iv[vlen]) == -1)
			fatal("asprintf");
		free(str);
		str = r;
	}
	return (str);
}

int
server_log_http(struct server_request *req, unsigned int code, size_t len)
{
	struct client		*clt = req->req_clt;
	static char		 tstamp[64];
	static char		 ip[INET6_ADDRSTRLEN];
	time_t			 t;
	struct kv		 key, *agent, *referrer, *xff, *xfp;
	struct tm		*tm;
	struct server_config	*srv_conf;
	struct http_descriptor	*desc;
	int			 ret = -1;
	char			*user = NULL;
	char			*path = NULL;
	char			*version = NULL;
	char			*referrer_v = NULL;
	char			*agent_v = NULL;
	char			*xff_v = NULL;
	char			*xfp_v = NULL;

	if ((srv_conf = req->req_srv_conf) == NULL)
		return (-1);
	if ((srv_conf->flags & SRVFLAG_LOG) == 0)
		return (0);
	if ((desc = req->req_desc) == NULL)
		return (-1);

	if ((t = time(NULL)) == -1)
		return (-1);
	if ((tm = localtime(&t)) == NULL)
		return (-1);
	if (strftime(tstamp, sizeof(tstamp), "%d/%b/%Y:%H:%M:%S %z", tm) == 0)
		return (-1);

	if (print_host(&clt->clt_ss, ip, sizeof(ip)) == NULL)
		return (-1);

	/*
	 * For details on common log format, see:
	 * https://httpd.apache.org/docs/current/mod/mod_log_config.html
	 *
	 * httpd's format is similar to these Apache LogFormats:
	 * "%v %h %l %u %t \"%r\" %>s %B"
	 * "%v %h %l %u %t \"%r\" %>s %B \"%{Referer}i\" \"%{User-agent}i\""
	 */
	switch (srv_conf->logformat) {
	case LOG_FORMAT_COMMON:
		/* Use vis to encode input values from the header */
		if (req->req_remote_user &&
		    stravis(&user, req->req_remote_user, HTTPD_LOGVIS) == -1)
			goto done;
		if (desc->http_version &&
		    stravis(&version, desc->http_version, HTTPD_LOGVIS) == -1)
			goto done;

		/* The following should be URL-encoded */
		if (desc->http_path &&
		    (path = url_encode(desc->http_path)) == NULL)
			goto done;

		ret = evbuffer_add_printf(clt->clt_log,
		    "%s %s - %s [%s] \"%s %s%s%s%s%s\" %03d %zu\n",
		    srv_conf->name, ip, req->req_remote_user == NULL ? "-" :
		    user, tstamp,
		    server_httpmethod_byid(desc->http_method),
		    desc->http_path == NULL ? "" : path,
		    desc->http_query == NULL ? "" : "?",
		    desc->http_query == NULL ? "" : desc->http_query,
		    desc->http_version == NULL ? "" : " ",
		    desc->http_version == NULL ? "" : version,
		    code, len);

		break;

	case LOG_FORMAT_COMBINED:
	case LOG_FORMAT_FORWARDED:
		key.kv_key = "Referer"; /* sic */
		if ((referrer = kv_find(&desc->http_headers, &key)) != NULL &&
		    referrer->kv_value == NULL)
			referrer = NULL;

		key.kv_key = "User-Agent";
		if ((agent = kv_find(&desc->http_headers, &key)) != NULL &&
		    agent->kv_value == NULL)
			agent = NULL;

		/* Use vis to encode input values from the header */
		if (req->req_remote_user &&
		    stravis(&user, req->req_remote_user, HTTPD_LOGVIS) == -1)
			goto done;
		if (req->req_remote_user == NULL &&
		    clt->clt_tls_ctx != NULL &&
		    (srv_conf->tls_flags & TLSFLAG_CA) &&
		    tls_peer_cert_subject(clt->clt_tls_ctx) != NULL &&
		    stravis(&user, tls_peer_cert_subject(clt->clt_tls_ctx),
		    HTTPD_LOGVIS) == -1)
			goto done;
		if (desc->http_version &&
		    stravis(&version, desc->http_version, HTTPD_LOGVIS) == -1)
			goto done;
		if (agent &&
		    stravis(&agent_v, agent->kv_value, HTTPD_LOGVIS) == -1)
			goto done;

		/* The following should be URL-encoded */
		if (desc->http_path &&
		    (path = url_encode(desc->http_path)) == NULL)
			goto done;
		if (referrer &&
		    (referrer_v = url_encode(referrer->kv_value)) == NULL)
			goto done;

		if ((ret = evbuffer_add_printf(clt->clt_log,
		    "%s %s - %s [%s] \"%s %s%s%s%s%s\""
		    " %03d %zu \"%s\" \"%s\"",
		    srv_conf->name, ip, user == NULL ? "-" :
		    user, tstamp,
		    server_httpmethod_byid(desc->http_method),
		    desc->http_path == NULL ? "" : path,
		    desc->http_query == NULL ? "" : "?",
		    desc->http_query == NULL ? "" : desc->http_query,
		    desc->http_version == NULL ? "" : " ",
		    desc->http_version == NULL ? "" : version,
		    code, len,
		    referrer == NULL ? "" : referrer_v,
		    agent == NULL ? "" : agent_v)) == -1)
			break;

		if (srv_conf->logformat == LOG_FORMAT_COMBINED)
			goto finish;

		xff = xfp = NULL;

		key.kv_key = "X-Forwarded-For";
		if ((xff = kv_find(&desc->http_headers, &key)) != NULL &&
		    xff->kv_value == NULL)
			xff = NULL;

		if (xff &&
		    stravis(&xff_v, xff->kv_value, HTTPD_LOGVIS) == -1)
			goto finish;

		key.kv_key = "X-Forwarded-Port";
		if ((xfp = kv_find(&desc->http_headers, &key)) != NULL &&
		    (xfp->kv_value == NULL))
			xfp = NULL;

		if (xfp &&
		    stravis(&xfp_v, xfp->kv_value, HTTPD_LOGVIS) == -1)
			goto finish;

		if ((ret = evbuffer_add_printf(clt->clt_log, " %s %s",
		    xff == NULL ? "-" : xff_v,
		    xfp == NULL ? "-" : xfp_v)) == -1)
			break;
finish:
		ret = evbuffer_add_printf(clt->clt_log, "\n");

		break;

	case LOG_FORMAT_CONNECTION:
		/* URL-encode the path */
		if (desc->http_path &&
		    (path = url_encode(desc->http_path)) == NULL)
			goto done;

		ret = evbuffer_add_printf(clt->clt_log, " [%s]",
		    desc->http_path == NULL ? "" : path);

		break;
	}

done:
	free(user);
	free(path);
	free(version);
	free(referrer_v);
	free(agent_v);
	free(xff_v);
	free(xfp_v);

	return (ret);
}
