#	$OpenBSD: Makefile,v 1.4 2026/12/25 15:16:25 op Exp $

.PATH:		${.CURDIR}/..

PROG=		smtpd-ca
RELINK=		"./${PROG} -V > /dev/null"
BINDIR=		/usr/libexec
BINMODE?=	511
NOMAN=

SRCS=	ca.c config.c dict.c envelope.c expand.c iobuf.c ioev.c \
	limit.c log.c mailaddr.c mproc.c parse.y smtpd.c ssl.c \
	stat_backend.c stat_ramstat.c table.c table_db.c \
	table_getpwnam.c table_proc.c table_static.c to.c util.c

.include "../smtpd/Makefile.inc"
.include <bsd.prog.mk>
