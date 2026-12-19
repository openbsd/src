#	$OpenBSD: Makefile,v 1.1 2026/12/19 02:05:16 kurt Exp $

# Results of sqrtl() in round-to-nearest mode.

PROG=	sqrtl
LDADD=	-lm
DPADD=	${LIBM}
CFLAGS+=	-fno-builtin

.if ${MACHINE} == arm64 || ${MACHINE} == riscv64
# inc() and dec() in libm's src/e_sqrtl.c are wrong.
REGRESS_EXPECTED_FAILURES=	run-regress-sqrtl
.endif

.if ${MACHINE} == octeon
# compiler-rt's long double routines ignore the rounding mode.
REGRESS_EXPECTED_FAILURES=	run-regress-sqrtl
.endif

.if ${MACHINE} == sparc64
# libc's _Qp_sqrt gets the low bits wrong.
REGRESS_EXPECTED_FAILURES=	run-regress-sqrtl
.endif

.include <bsd.regress.mk>
