#	$OpenBSD: Makefile,v 1.1.1.1 2026/12/13 16:34:32 tb Exp $

PROGS+=		db_test
LDADD=		-lcrypto
DPADD=		${LIBCRYPTO}
WARNINGS=	Yes

CFLAGS+=	-DLIBRESSL_INTERNAL
CFLAGS+=	-Wall -Wundef -Werror
CFLAGS+=	-I${.CURDIR}/../test

SRCS_db_test +=	db_test.c test.c test_util.c

.PATH: ${.CURDIR}/../test

.include <bsd.regress.mk>
