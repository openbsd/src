#	$OpenBSD: Makefile,v 1.13 2026/12/23 06:48:13 dgl Exp $
#	$NetBSD: Makefile,v 1.10 1995/03/06 04:24:41 cgd Exp $

MAN=	ldconfig.8

.include <bsd.own.mk>

PROG=	ldconfig
SRCS=	ldconfig.c shlib.c etc.c
CFLAGS+=-Wall
LDSTATIC=${STATIC}
BINDIR=	/sbin

.include <bsd.prog.mk>
