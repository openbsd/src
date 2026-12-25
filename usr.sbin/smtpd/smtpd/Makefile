#	$OpenBSD: Makefile,v 1.119 2026/12/25 15:16:25 op Exp $

.PATH:		${.CURDIR}/..

PROG=		smtpd
RELINK=		"./${PROG} -V > /dev/null"
BINDIR=		/usr/sbin
BINMODE?=	511

SRCS=	parent.c config.c crypto.c dict.c envelope.c expand.c \
	iobuf.c ioev.c limit.c log.c mailaddr.c mda_mbox.c \
	mda_unpriv.c mda_variables.c mproc.c parse.y smtpd.c ssl.c \
	stat_backend.c stat_ramstat.c table.c table_db.c \
	table_getpwnam.c table_proc.c table_static.c to.c tree.c \
	util.c

MAN=		sendmail.8 smtpd.8 smtpd-filters.7 smtpd-tables.7
MAN+=		smtpd.conf.5 table.5

.include "../smtpd/Makefile.inc"
.include <bsd.prog.mk>
