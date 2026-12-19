#	$OpenBSD: Makefile,v 1.18 2026/12/19 01:08:30 kurt Exp $

SUBDIR+= exp fenv floor fpaccuracy ldfenv lgamma modf msun nextafter rint \
	 round sqrtl tgamma toint trivial1

.if defined(REGRESS_FULL) || make(clean) || make(cleandir) || make(obj)
SUBDIR+= cephes
.endif

install:

.include <bsd.subdir.mk>
