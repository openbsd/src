.PATH:${.CURDIR}/../lib
.PATH:${.CURDIR}/../gotd

.if defined(PROFILE)
LDADD = -lutil_p -lc_p
.else
LDADD = -lutil
.endif
DPADD = ${LIBUTIL}

BINDIR ?=	${PREFIX}/bin

PROG=		gitwrapper

SRCS=		gitwrapper.c parse.y log.c dial.c path.c error.c \
		reference_parse.c hash.c object_qid.c

CLEANFILES = parse.h

MAN =		${PROG}.1

CPPFLAGS = -I${.CURDIR}/../include -I${.CURDIR}/../lib -I${.CURDIR}/../gotd

.include <bsd.prog.mk>

realinstall:
	${INSTALL} ${INSTALL_COPY} -o ${BINOWN} -g ${BINGRP} \
	-m ${BINMODE} ${PROG} ${DESTDIR}${BINDIR}/${PROG}
