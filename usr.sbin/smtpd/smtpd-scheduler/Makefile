#	$OpenBSD: Makefile,v 1.4 2026/12/25 15:16:26 op Exp $

.PATH:		${.CURDIR}/..

PROG=		smtpd-scheduler
RELINK=		"./${PROG} -V > /dev/null"
BINDIR=		/usr/libexec
BINMODE?=	511
NOMAN=

SRCS=	scheduler.c config.c dict.c envelope.c expand.c iobuf.c \
	ioev.c limit.c log.c mailaddr.c mproc.c parse.y \
	scheduler_backend.c scheduler_null.c scheduler_proc.c \
	scheduler_ramqueue.c smtpd.c ssl.c stat_backend.c \
	stat_ramstat.c table.c table_db.c table_getpwnam.c \
	table_proc.c table_static.c to.c tree.c util.c

.include "../smtpd/Makefile.inc"
.include <bsd.prog.mk>
