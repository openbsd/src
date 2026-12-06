#	$OpenBSD: Makefile,v 1.18 2026/12/06 14:55:02 stsp Exp $

PROG=	ifconfig
SRCS=	ifconfig.c brconfig.c sff.c \
	sae.c constant_time_eq.c constant_time_is_zero.c constant_time_msb.c \
	constant_time_select.c constant_time_select_bin.c
MAN=	ifconfig.8

LDADD=	-lutil -lm -lcrypto
DPADD=	${LIBUTIL} ${LIBCRYPTO}

.include <bsd.prog.mk>
