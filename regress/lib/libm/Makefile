#	$OpenBSD: Makefile,v 1.17 2026/12/18 20:58:32 kurt Exp $

SUBDIR+= exp fenv floor fpaccuracy ldfenv lgamma modf msun nextafter rint \
	 round tgamma toint trivial1

.if defined(REGRESS_FULL) || make(clean) || make(cleandir) || make(obj)
SUBDIR+= cephes
.endif

install:

.include <bsd.subdir.mk>
