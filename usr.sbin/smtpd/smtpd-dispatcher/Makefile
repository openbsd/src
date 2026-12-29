#	$OpenBSD: Makefile,v 1.5 2026/12/29 16:55:40 op Exp $

.PATH:		${.CURDIR}/..

PROG=		smtpd-dispatcher
RELINK=		"./${PROG} -V > /dev/null"
BINDIR=		/usr/libexec
BINMODE?=	511
NOMAN=

SRCS=	dispatcher.c ca_engine.c config.c dict.c envelope.c esc.c \
	expand.c iobuf.c ioev.c limit.c log.c mailaddr.c mda.c mproc.c \
	mta.c mta_session.c parse.y proxy.c report_smtp.c resolver.c \
	rfc5322.c runq.c smtp.c smtp_session.c smtpd.c srs.c ssl.c \
	stat_backend.c stat_ramstat.c table.c table_db.c \
	table_getpwnam.c table_proc.c table_static.c to.c tree.c \
	util.c waitq.c

CFLAGS+=	-DIO_TLS

# libcrypto is pulled in every binary
LDADD+=		-ltls -lssl
DPADD+=		${LIBTLS} ${LIBSSL}

.include "../smtpd/Makefile.inc"
.include <bsd.prog.mk>
