#	$OpenBSD: Makefile,v 1.5 2026/12/29 16:55:40 op Exp $

.PATH:		${.CURDIR}/..

PROG=		smtpd-queue
RELINK=		"./${PROG} -V > /dev/null"
BINDIR=		/usr/libexec
BINMODE?=	511
NOMAN=

SRCS=	queue.c bounce.c compress_backend.c compress_gzip.c \
	config.c crypto.c dict.c envelope.c esc.c expand.c iobuf.c \
	ioev.c limit.c log.c mailaddr.c mproc.c parse.y \
	queue_backend.c queue_fs.c queue_null.c queue_proc.c \
	queue_ram.c smtpd.c ssl.c stat_backend.c stat_ramstat.c \
	table.c table_db.c table_getpwnam.c table_proc.c \
	table_static.c to.c tree.c util.c

LDADD+=	-lz
DPADD+=	${LIBZ}

.include "../smtpd/Makefile.inc"
.include <bsd.prog.mk>
