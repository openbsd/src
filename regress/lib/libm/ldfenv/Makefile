#	$OpenBSD: Makefile,v 1.1 2026/12/18 20:58:32 kurt Exp $

# Results and exception flags of long double operations in all rounding
# modes.  On arm64, octeon, riscv64 and sparc64 long double is soft
# float, so this tests compiler-rt (__addtf3, __multf3, ...) or, on
# sparc64, libc's _Qp_* routines.  On amd64 and i386 it tests the x87.

PROG=	ldfenv
LDADD=	-lm
DPADD=	${LIBM}

GROUPS=	add sub mul div sqrt cvtfp cvtint cmp

REGRESS_TARGETS=	${GROUPS:S/^/run-/}

# Everywhere else long double is the same as double.
LDBL_MACHINES=	amd64 arm64 i386 octeon riscv64 sparc64
.for m in ${MACHINE}
.  if empty(LDBL_MACHINES:M${m})
REGRESS_SKIP_TARGETS=	${REGRESS_TARGETS}
.  endif
.endfor

.for g in ${GROUPS}
run-$g: ${PROG}
	./${PROG} $g
.endfor

# failing tests
# arm64, octeon, riscv64: compiler-rt's soft float long double routines
#	ignore the rounding mode in places and raise few or no exceptions.
# sparc64: libc's _Qp_* routines raise no exceptions.
FAILING =
. if ${MACHINE} == arm64
FAILING+=	run-add
FAILING+=	run-cmp
FAILING+=	run-cvtfp
FAILING+=	run-cvtint
FAILING+=	run-div
FAILING+=	run-mul
FAILING+=	run-sqrt
FAILING+=	run-sub
. elif ${MACHINE} == octeon
FAILING+=	run-add
FAILING+=	run-cmp
FAILING+=	run-cvtfp
FAILING+=	run-cvtint
FAILING+=	run-div
FAILING+=	run-mul
FAILING+=	run-sqrt
FAILING+=	run-sub
. elif ${MACHINE} == riscv64
FAILING+=	run-add
FAILING+=	run-cmp
FAILING+=	run-cvtfp
FAILING+=	run-cvtint
FAILING+=	run-div
FAILING+=	run-mul
FAILING+=	run-sqrt
FAILING+=	run-sub
. elif ${MACHINE} == sparc64
FAILING+=	run-add
FAILING+=	run-cmp
FAILING+=	run-cvtfp
FAILING+=	run-cvtint
FAILING+=	run-div
FAILING+=	run-mul
FAILING+=	run-sqrt
FAILING+=	run-sub
. endif

REGRESS_EXPECTED_FAILURES!= echo ${FAILING}

.include <bsd.regress.mk>
