.PATH:${.CURDIR}/../../lib

.include "../../got-version.mk"

PROG=		got-send-pack
SRCS=		got-send-pack.c error.c inflate.c object_parse.c \
		path.c privsep.c hash.c pkt.c gitproto.c ratelimit.c \
		pollfd.c reference_parse.c object_qid.c murmurhash2.c

CPPFLAGS = -I${.CURDIR}/../../include -I${.CURDIR}/../../lib

.if defined(PROFILE)
LDADD = -lutil_p -lz_p
.else
LDADD = -lutil -lz
.endif

DPADD = ${LIBZ} ${LIBUTIL}

.include <bsd.prog.mk>
