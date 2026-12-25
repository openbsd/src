#	$OpenBSD: Makefile,v 1.4 2026/12/25 15:16:26 op Exp $

.PATH:		${.CURDIR}/..

PROG=		smtpd-lka
RELINK=		"./${PROG} -V > /dev/null"
BINDIR=		/usr/libexec
BINMODE?=	511
NOMAN=

SRCS=	lka.c aliases.c config.c dict.c dns.c envelope.c expand.c \
	forward.c iobuf.c ioev.c limit.c lka_filter.c lka_session.c \
	log.c mailaddr.c mproc.c parse.y resolver.c ruleset.c smtpd.c \
	srs.c ssl.c stat_backend.c stat_ramstat.c table.c table_db.c \
	table_getpwnam.c table_proc.c table_static.c to.c tree.c \
	unpack_dns.c util.c

.include "../smtpd/Makefile.inc"
.include <bsd.prog.mk>
