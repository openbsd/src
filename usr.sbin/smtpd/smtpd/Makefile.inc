#	$OpenBSD: Makefile.inc,v 1.2 2026/12/29 16:55:36 op Exp $

# libcrypto is still pulled in everywhere due to ssl.c for the
# configuration parsing.  if it gets replaced by smtpd sending
# the relevant bits via imsg, it could be dropped.
LDADD+=		-levent -lutil -lcrypto
DPADD+=		${LIBEVENT} ${LIBUTIL} ${LIBCRYPTO}

CFLAGS+=	-fstack-protector-all
CFLAGS+=	-I${.CURDIR}/..
CFLAGS+=	-Wall -Wstrict-prototypes -Wmissing-prototypes
CFLAGS+=	-Wmissing-declarations
CFLAGS+=	-Wshadow -Wpointer-arith -Wcast-qual
CFLAGS+=	-Wsign-compare
CFLAGS+=	-Werror-implicit-function-declaration
#CFLAGS+=	-Werror # during development phase (breaks some archs)
CFLAGS+=	-DQUEUE_PROFILING
YFLAGS=
