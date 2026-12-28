.PATH:${.CURDIR}/../lib ${.CURDIR}/../gotwebd

PROG=		gotwebctl
SRCS=		gotwebctl.c error.c hash.c

MAN =		${PROG}.8

CPPFLAGS = -I${.CURDIR}/../include -I${.CURDIR}/../lib -I${.CURDIR}/../gotwebd

.if defined(PROFILE)
LDADD = -lutil_p -levent_p
.else
LDADD = -lutil -levent
.endif
DPADD = ${LIBUTIL} ${LIBEVENT}

PREFIX ?= /usr
BINDIR = ${PREFIX}/sbin

.include <bsd.prog.mk>

realinstall:
	${INSTALL} ${INSTALL_COPY} -o ${BINOWN} -g ${BINGRP} \
	-m ${BINMODE} ${PROG} ${DESTDIR}${BINDIR}/${PROG}

