/*	$OpenBSD: ldfenv.c,v 1.1 2026/12/18 20:58:32 kurt Exp $	*/

/*	Written by Kurt Miller, 2026.  Public domain.	*/

/*
 * Check the results and floating-point exception flags of long double
 * arithmetic, square root, conversions and comparisons in all four
 * rounding modes.
 *
 * Where long double has no hardware support (128-bit quad on aarch64,
 * mips64, riscv64 and sparc64) every one of these operations is a call
 * into a soft float routine: compiler-rt's __addtf3, __multf3,
 * __fixtfsi, ... or libc's _Qp_add, _Qp_mul, _Qp_qtoi, ... on sparc64.
 * sqrtl() is libc's _Qp_sqrt on sparc64 and is built on those
 * routines in libm elsewhere.
 * Those routines have to read the rounding mode and raise the
 * exceptions themselves.  On amd64 and i386 the same checks run on the
 * x87 and show what the hardware does.  Where long double is the same
 * as double the test is skipped; see the Makefile.
 */

#include <err.h>
#include <fenv.h>
#include <float.h>
#include <limits.h>
#include <math.h>
#include <stdio.h>
#include <string.h>

#pragma STDC FENV_ACCESS ON

#define	NX	FE_INEXACT
#define	UF	FE_UNDERFLOW
#define	OF	FE_OVERFLOW
#define	DZ	FE_DIVBYZERO
#define	NV	FE_INVALID
/* The five IEEE exceptions; FE_ALL_EXCEPT may add x87 FE_DENORMAL. */
#define	ALL	(NX | UF | OF | DZ | NV)

/* Value checks. */
#define	EXACT	0	/* equal, with the same sign of zero; NaN == NaN */
#define	ANY	1	/* value not checked */

static const struct {
	int		 mode;
	const char	*name;
} modes[] = {
	{ FE_TONEAREST,		"tonearest" },
	{ FE_UPWARD,		"upward" },
	{ FE_DOWNWARD,		"downward" },
	{ FE_TOWARDZERO,	"towardzero" },
};
#define	NMODES	(sizeof(modes) / sizeof(modes[0]))

/*
 * Operands are volatile so that every operation happens at run time,
 * in the rounding mode under test, between feclearexcept() and
 * fetestexcept().  Negative operands get their own variables: without
 * FENV_ACCESS (clang ignores it on some targets) the compiler may turn
 * (double)-x into -(double)x, which rounds the wrong way.
 */
static volatile long double zero = 0.0L, nzero = -0.0L;
static volatile long double quarter = 0.25L, half = 0.5L, one = 1.0L;
static volatile long double two = 2.0L, three = 3.0L, four = 4.0L;
static volatile long double five = 5.0L, six = 6.0L;
static volatile long double eps = LDBL_EPSILON;
static volatile long double qeps = LDBL_EPSILON / 4;
static volatile long double ldmax = LDBL_MAX, ldmin = LDBL_MIN;
static volatile long double tmin = __LDBL_DENORM_MIN__;
static volatile long double inf = __builtin_infl();
static volatile long double qnan = __builtin_nanl("");
static volatile long double snan = __builtin_nansl("");
static volatile long double big = 1e10L, huge = 1e30L;
static volatile long double twohalf = 2.5L;
static volatile long double intmin = (long double)INT_MIN;
static volatile long double none = -1.0L, nqeps = -LDBL_EPSILON / 4;
static volatile long double nldmax = -LDBL_MAX, nldmin = -LDBL_MIN;
static volatile long double ntmin = -__LDBL_DENORM_MIN__;
static volatile long double ninf = -__builtin_infl();
static volatile long double nbig = -1e10L, ntwohalf = -2.5L;
static volatile double donehalf = 1.5;
static volatile double dsnan = __builtin_nans("");
static volatile int imax = INT_MAX;
static volatile long long llmax = LLONG_MAX;
static volatile unsigned long long ullmax = ULLONG_MAX;

static const char *group;
static int failures;

static const char	*flagstr(int);
static int		 same(long double, long double);
static void		 check(const char *, const char *, long double,
			    long double, int, int, int, int);
static long double	 nextld(long double);
static long double	 nextd(long double);
static long double	 nextf(long double);
static void		 relation(const char *, const long double *,
			    long double (*)(long double));
static void		 test_add(void);
static void		 test_sub(void);
static void		 test_mul(void);
static void		 test_div(void);
static void		 test_sqrt(void);
static void		 test_cvtfp(void);
static void		 test_cvtint(void);
static void		 test_cmp(void);
static void		 run(size_t);

static const char *
flagstr(int f)
{
	static char buf[4][32];
	static int n;
	char *s;

	if (f == 0)
		return "none";
	s = buf[n++ % 4];
	s[0] = '\0';
	if (f & NV)
		strlcat(s, "|NV", sizeof(buf[0]));
	if (f & DZ)
		strlcat(s, "|DZ", sizeof(buf[0]));
	if (f & OF)
		strlcat(s, "|OF", sizeof(buf[0]));
	if (f & UF)
		strlcat(s, "|UF", sizeof(buf[0]));
	if (f & NX)
		strlcat(s, "|NX", sizeof(buf[0]));
	return s + 1;
}

static int
same(long double a, long double b)
{
	if (isnan(a) || isnan(b))
		return isnan(a) && isnan(b);
	return a == b && signbit(a) == signbit(b);
}

static void
check(const char *desc, const char *mode, long double got, long double want,
    int valcheck, int gotf, int wantf, int mask)
{
	gotf &= mask;
	if ((valcheck == ANY || same(got, want)) && gotf == wantf)
		return;
	failures++;
	printf("FAIL %s: %s [%s]\n", group, desc, mode);
	if (valcheck == EXACT)
		printf("    result %La, expected %La\n", got, want);
	printf("    flags  %s, expected %s%s\n", flagstr(gotf),
	    flagstr(wantf), mask == ALL ? "" : " (inexact ignored)");
}

/*
 * Evaluate expr in each rounding mode, with flags cleared first, and
 * compare with the expected result for that mode and with wantf.  The
 * result is kept in its own type until the flags have been read, so
 * that converting it to long double cannot add to them, and so that
 * the compiler cannot fold a conversion and its inverse together.
 */
#define	TM(desc, expr, wn, wu, wd, wz, valcheck, wantf, mask) do {	\
	long double __w[NMODES] = { (wn), (wu), (wd), (wz) };		\
	size_t __i;							\
									\
	for (__i = 0; __i < NMODES; __i++) {				\
		volatile __typeof__(expr) __v;				\
		long double __r;					\
		int __f;						\
									\
		fesetround(modes[__i].mode);				\
		feclearexcept(FE_ALL_EXCEPT);				\
		__v = (expr);						\
		__f = fetestexcept(FE_ALL_EXCEPT);			\
		fesetround(FE_TONEAREST);				\
		__r = __v;						\
		check((desc), modes[__i].name, __r, __w[__i],		\
		    (valcheck), __f, (wantf), (mask));			\
	}								\
} while (0)

/* One expected result per rounding mode. */
#define	T4(desc, expr, wn, wu, wd, wz, wantf)				\
	TM(desc, expr, wn, wu, wd, wz, EXACT, wantf, ALL)
/* The same expected result in every rounding mode. */
#define	T(desc, expr, w, wantf)						\
	TM(desc, expr, w, w, w, w, EXACT, wantf, ALL)
/* Only the flags are checked. */
#define	TF(desc, expr, wantf)						\
	TM(desc, expr, 0, 0, 0, 0, ANY, wantf, ALL)

/*
 * For an inexact positive result that is not known in advance: in
 * every mode only wantf is raised and the result is in (lo, hi); the
 * upward result is the next value of the result type (next) after the
 * downward one, toward zero equals downward, and to nearest is one of
 * the two.
 */
#define	TREL(desc, expr, lo, hi, wantf, next) do {			\
	long double __r[NMODES];					\
	size_t __i;							\
									\
	for (__i = 0; __i < NMODES; __i++) {				\
		volatile __typeof__(expr) __v;				\
		int __f;						\
									\
		fesetround(modes[__i].mode);				\
		feclearexcept(FE_ALL_EXCEPT);				\
		__v = (expr);						\
		__f = fetestexcept(FE_ALL_EXCEPT);			\
		fesetround(FE_TONEAREST);				\
		__r[__i] = __v;						\
		check((desc), modes[__i].name, __r[__i], 0, ANY, __f,	\
		    (wantf), ALL);					\
		if (!(__r[__i] > (lo) && __r[__i] < (hi))) {		\
			failures++;					\
			printf("FAIL %s: %s [%s]\n"			\
			    "    result %La out of range\n",		\
			    group, (desc), modes[__i].name, __r[__i]);	\
		}							\
	}								\
	relation((desc), __r, (next));					\
} while (0)

static long double
nextld(long double x)
{
	return nextafterl(x, __builtin_infl());
}

static long double
nextd(long double x)
{
	return nextafter((double)x, __builtin_inf());
}

static long double
nextf(long double x)
{
	return nextafterf((float)x, __builtin_inff());
}

static void
relation(const char *desc, const long double r[NMODES],
    long double (*next)(long double))
{
	long double rn, ru, rd, rz;

	rn = r[0];
	ru = r[1];
	rd = r[2];
	rz = r[3];
	if (ru == next(rd) && rz == rd && (rn == rd || rn == ru))
		return;
	failures++;
	printf("FAIL %s: %s: results do not fit the rounding modes\n",
	    group, desc);
	printf("    tonearest %La upward %La downward %La towardzero %La\n",
	    rn, ru, rd, rz);
}

static void
test_add(void)
{
	T("1 + 1", one + one, 2.0L, 0);
	T4("1 + eps/4", one + qeps,
	    1.0L, 1.0L + LDBL_EPSILON, 1.0L, 1.0L, NX);
	T4("-1 + -eps/4", none + nqeps,
	    -1.0L, -1.0L, -1.0L - LDBL_EPSILON, -1.0L, NX);
	T4("1 + -1", one + none, 0.0L, 0.0L, -0.0L, 0.0L, 0);
	T("-0 + -0", nzero + nzero, -0.0L, 0);
	T4("max + max", ldmax + ldmax,
	    INFINITY, INFINITY, LDBL_MAX, LDBL_MAX, OF | NX);
	T4("-max + -max", nldmax + nldmax,
	    -INFINITY, -LDBL_MAX, -INFINITY, -LDBL_MAX, OF | NX);
	T("tmin + tmin (exact subnormal)", tmin + tmin,
	    2 * __LDBL_DENORM_MIN__, 0);
	T("min + -tmin (exact subnormal)", ldmin + ntmin,
	    LDBL_MIN - __LDBL_DENORM_MIN__, 0);
	T("inf + 1", inf + one, INFINITY, 0);
	T("inf + -inf", inf + ninf, NAN, NV);
	T("qnan + 1", qnan + one, NAN, 0);
	T("snan + 1", snan + one, NAN, NV);
}

static void
test_sub(void)
{
	T("3 - 1", three - one, 2.0L, 0);
	T4("1 - 1", one - one, 0.0L, 0.0L, -0.0L, 0.0L, 0);
	T4("-1 - -1", none - none, 0.0L, 0.0L, -0.0L, 0.0L, 0);
	T4("1 - eps/4 (tie)", one - qeps, 1.0L, 1.0L,
	    1.0L - LDBL_EPSILON / 2, 1.0L - LDBL_EPSILON / 2, NX);
	T4("-max - max", nldmax - ldmax,
	    -INFINITY, -LDBL_MAX, -INFINITY, -LDBL_MAX, OF | NX);
	T("min - tmin (exact subnormal)", ldmin - tmin,
	    LDBL_MIN - __LDBL_DENORM_MIN__, 0);
	T("inf - inf", inf - inf, NAN, NV);
	T("qnan - 1", qnan - one, NAN, 0);
	T("snan - 1", snan - one, NAN, NV);
}

static void
test_mul(void)
{
	T("2 * 3", two * three, 6.0L, 0);
	T("-0 * 5", nzero * five, -0.0L, 0);
	T4("(1+eps) * (1+eps)", (one + eps) * (one + eps),
	    1.0L + 2 * LDBL_EPSILON, 1.0L + 3 * LDBL_EPSILON,
	    1.0L + 2 * LDBL_EPSILON, 1.0L + 2 * LDBL_EPSILON, NX);
	T4("-(1+eps) * (1+eps)", (none - eps) * (one + eps),
	    -1.0L - 2 * LDBL_EPSILON, -1.0L - 2 * LDBL_EPSILON,
	    -1.0L - 3 * LDBL_EPSILON, -1.0L - 2 * LDBL_EPSILON, NX);
	T4("max * 2", ldmax * two,
	    INFINITY, INFINITY, LDBL_MAX, LDBL_MAX, OF | NX);
	T4("-max * 2", nldmax * two,
	    -INFINITY, -LDBL_MAX, -INFINITY, -LDBL_MAX, OF | NX);
	T("min * 0.25 (exact subnormal)", ldmin * quarter,
	    LDBL_MIN / 4, 0);
	T4("min * min", ldmin * ldmin,
	    0.0L, __LDBL_DENORM_MIN__, 0.0L, 0.0L, UF | NX);
	T4("-min * min", nldmin * ldmin,
	    -0.0L, -0.0L, -__LDBL_DENORM_MIN__, -0.0L, UF | NX);
	T("0 * inf", zero * inf, NAN, NV);
	T("qnan * 1", qnan * one, NAN, 0);
	T("snan * 1", snan * one, NAN, NV);
}

static void
test_div(void)
{
	T("6 / 3", six / three, 2.0L, 0);
	TREL("1 / 3", one / three, 0.0L, 1.0L, NX, nextld);
	T("1 / 0", one / zero, INFINITY, DZ);
	T("-1 / 0", none / zero, -INFINITY, DZ);
	T("1 / -0", one / nzero, -INFINITY, DZ);
	T("0 / 0", zero / zero, NAN, NV);
	T("inf / inf", inf / inf, NAN, NV);
	T("qnan / 1", qnan / one, NAN, 0);
	T("snan / 1", snan / one, NAN, NV);
	T("1 / inf", one / inf, 0.0L, 0);
	T4("max / 0.5", ldmax / half,
	    INFINITY, INFINITY, LDBL_MAX, LDBL_MAX, OF | NX);
	T("min / 4 (exact subnormal)", ldmin / four, LDBL_MIN / 4, 0);
	TREL("min / 3", ldmin / three, 0.0L, LDBL_MIN, UF | NX, nextld);
	T4("min / max", ldmin / ldmax,
	    0.0L, __LDBL_DENORM_MIN__, 0.0L, 0.0L, UF | NX);
}

static void
test_sqrt(void)
{
	T("sqrt(4)", sqrtl(four), 2.0L, 0);
	TREL("sqrt(2)", sqrtl(two), 1.0L, 2.0L, NX, nextld);
	T("sqrt(-0)", sqrtl(nzero), -0.0L, 0);
	T("sqrt(inf)", sqrtl(inf), INFINITY, 0);
	T("sqrt(-1)", sqrtl(none), NAN, NV);
	T("sqrt(qnan)", sqrtl(qnan), NAN, 0);
	T("sqrt(snan)", sqrtl(snan), NAN, NV);
}

static void
test_cvtfp(void)
{
	T("(double)1.5", (double)(one + half), 1.5L, 0);
	T("(float)1.5", (float)(one + half), 1.5L, 0);
	T("(long double)(double)1.5", (long double)donehalf, 1.5L, 0);
	T("(double)qnan", (double)qnan, NAN, 0);
	T("(float)snan", (float)snan, NAN, NV);
	T("(double)snan", (double)snan, NAN, NV);
	T("(long double)(double)snan", (long double)dsnan, NAN, NV);

	T4("(double)(1+eps)", (double)(one + eps),
	    1.0L, 1.0L + DBL_EPSILON, 1.0L, 1.0L, NX);
	T4("(double)-(1+eps)", (double)(none - eps),
	    -1.0L, -1.0L, -1.0L - DBL_EPSILON, -1.0L, NX);
	T4("(double)max", (double)ldmax,
	    INFINITY, INFINITY, DBL_MAX, DBL_MAX, OF | NX);
	T4("(double)-max", (double)nldmax,
	    -INFINITY, -DBL_MAX, -INFINITY, -DBL_MAX, OF | NX);
	{
		volatile long double x = (long double)DBL_MIN / 3;

		TREL("(double)(DBL_MIN/3)", (double)x, 0.0L, DBL_MIN,
		    UF | NX, nextd);
		T4("(double)min", (double)ldmin,
		    0.0L, __DBL_DENORM_MIN__, 0.0L, 0.0L, UF | NX);
	}

	T4("(float)(1+eps)", (float)(one + eps),
	    1.0L, 1.0L + FLT_EPSILON, 1.0L, 1.0L, NX);
	T4("(float)max", (float)ldmax,
	    INFINITY, INFINITY, FLT_MAX, FLT_MAX, OF | NX);
	{
		volatile long double x = (long double)FLT_MIN / 3;

		TREL("(float)(FLT_MIN/3)", (float)x, 0.0L, FLT_MIN, UF | NX,
		    nextf);
	}
}

static void
test_cvtint(void)
{
	/* Whether a non-integral value raises inexact is unspecified. */
	TM("(int)2.5", (int)twohalf, 2.0L, 2.0L, 2.0L, 2.0L, EXACT, 0, NV);
	TM("(int)-2.5", (int)ntwohalf, -2.0L, -2.0L, -2.0L, -2.0L, EXACT, 0,
	    NV);
	T("(int)INT_MIN", (int)intmin, (long double)INT_MIN, 0);
	TF("(int)1e10", (int)big, NV);
	TF("(int)-1e10", (int)nbig, NV);
	TF("(int)inf", (int)inf, NV);
	TF("(int)qnan", (int)qnan, NV);
	TF("(long long)1e30", (long long)huge, NV);
	TF("(long long)-inf", (long long)ninf, NV);
	TF("(long long)qnan", (long long)qnan, NV);

	T("(long double)INT_MAX", (long double)imax, (long double)INT_MAX, 0);
	T("(long double)LLONG_MAX", (long double)llmax,
	    (long double)LLONG_MAX, 0);
	T("(long double)ULLONG_MAX", (long double)ullmax,
	    (long double)ULLONG_MAX, 0);
}

static void
test_cmp(void)
{
	T("1 < 2", one < two, 1.0L, 0);
	T("1 == 1", one == one, 1.0L, 0);

	/* The relational operators are signaling: invalid for any NaN. */
	T("qnan < 1", qnan < one, 0.0L, NV);
	T("qnan <= 1", qnan <= one, 0.0L, NV);
	T("qnan > 1", qnan > one, 0.0L, NV);
	T("qnan >= 1", qnan >= one, 0.0L, NV);
	T("1 < qnan", one < qnan, 0.0L, NV);

	/* Equality and the comparison macros are quiet. */
	T("qnan == 1", qnan == one, 0.0L, 0);
	T("qnan != 1", qnan != one, 1.0L, 0);
	T("isless(qnan, 1)", isless(qnan, one), 0.0L, 0);
	T("islessequal(qnan, 1)", islessequal(qnan, one), 0.0L, 0);
	T("isgreater(qnan, 1)", isgreater(qnan, one), 0.0L, 0);
	T("isgreaterequal(qnan, 1)", isgreaterequal(qnan, one), 0.0L, 0);
	T("islessgreater(qnan, 1)", islessgreater(qnan, one), 0.0L, 0);
	T("isunordered(qnan, 1)", isunordered(qnan, one), 1.0L, 0);

	/* Every comparison is invalid for a signaling NaN. */
	T("snan == 1", snan == one, 0.0L, NV);
	T("snan != 1", snan != one, 1.0L, NV);
	T("snan < 1", snan < one, 0.0L, NV);
}

static const struct {
	const char	*name;
	void		(*fn)(void);
} groups[] = {
	{ "add",	test_add },
	{ "sub",	test_sub },
	{ "mul",	test_mul },
	{ "div",	test_div },
	{ "sqrt",	test_sqrt },
	{ "cvtfp",	test_cvtfp },
	{ "cvtint",	test_cvtint },
	{ "cmp",	test_cmp },
};
#define	NGROUPS	(sizeof(groups) / sizeof(groups[0]))

static void
run(size_t i)
{
	int before;

	before = failures;
	group = groups[i].name;
	groups[i].fn();
	printf("%s: %s\n", group, failures == before ? "ok" : "FAILED");
}

int
main(int argc, char *argv[])
{
	size_t i;
	int a;

	printf("long double: %d-bit significand, exponent %d to %d\n",
	    LDBL_MANT_DIG, LDBL_MIN_EXP, LDBL_MAX_EXP);

	if (argc < 2) {
		for (i = 0; i < NGROUPS; i++)
			run(i);
	} else {
		for (a = 1; a < argc; a++) {
			for (i = 0; i < NGROUPS; i++)
				if (strcmp(argv[a], groups[i].name) == 0)
					break;
			if (i == NGROUPS)
				errx(2, "unknown group: %s", argv[a]);
			run(i);
		}
	}
	return failures > 255 ? 255 : failures;
}
