/*	$OpenBSD: sqrtl.c,v 1.1 2026/12/19 02:05:16 kurt Exp $	*/

/*	Written by Kurt Miller, 2026.  Public domain.	*/

/*
 * Check the results of sqrtl() in round-to-nearest mode.  sqrtl() must
 * be correctly rounded.
 *
 * The binary128 cases were picked to show the inc() and dec() in
 * libm's src/e_sqrtl.c, used on arm64, mips64 and riscv64, stepping
 * by 2^63 ulps instead of one.  On sparc64, sqrtl() is libm's
 * arch/sparc64/e_sqrtl.c, which calls _Qp_sqrt in libc.  amd64 and
 * i386 use the x87 fsqrt instruction and run the same kind of cases.
 */

#include <fenv.h>
#include <float.h>
#include <math.h>
#include <stdio.h>

#pragma STDC FENV_ACCESS ON

static const struct {
	int		 mode;
	const char	*name;
} modes[] = {
	{ FE_TONEAREST,		"tonearest" },
};
#define	NMODES	(sizeof(modes) / sizeof(modes[0]))

/* sqrtl(x) in each of the modes above. */
static const struct {
	const char	*desc;
	long double	 x;
	long double	 want[NMODES];
} tests[] = {
	{ "sqrt(+0)", 0.0L, { 0.0L } },
	{ "sqrt(-0)", -0.0L, { -0.0L } },
	{ "sqrt(inf)", INFINITY, { INFINITY } },
	{ "sqrt(qnan)", NAN, { NAN } },
	{ "sqrt(1)", 1.0L, { 1.0L } },
	{ "sqrt(4)", 4.0L, { 2.0L } },
	{ "sqrt(0.25)", 0.25L, { 0.5L } },
	/* (1 - 2^-25)^2 is exact in every long double format. */
	{ "sqrt((1 - 2^-25)^2)", 0x1.fffffe0000008p-1L, { 0x1.ffffffp-1L } },
#if LDBL_MANT_DIG == 64
	{ "sqrt(2)", 2.0L, { 0x1.6a09e667f3bcc908p+0L } },
	{ "sqrt(3)", 3.0L, { 0x1.bb67ae8584caa73cp+0L } },
	{ "sqrt(2 - ulp)", 0x1.fffffffffffffffep+0L,
	    { 0x1.6a09e667f3bcc908p+0L } },
	/* (3 + 2^-30)^2 */
	{ "sqrt(0x1.2000000300000002p+3)", 0x1.2000000300000002p+3L,
	    { 0x1.80000002p+1L } },
	{ "sqrt(1 + ulp)", 0x1.0000000000000002p+0L, { 1.0L } },
	{ "sqrt(1 + 3 ulp)", 0x1.0000000000000006p+0L,
	    { 0x1.0000000000000002p+0L } },
	{ "sqrt(4 - 2 ulp)", 0x1.fffffffffffffffcp+1L,
	    { 0x1.fffffffffffffffep+0L } },
	{ "sqrt(LDBL_MAX)", LDBL_MAX, { 0x1.fffffffffffffffep+8191L } },
	{ "sqrt(LDBL_MIN)", LDBL_MIN, { 0x1p-8191L } },
	{ "sqrt(LDBL_TRUE_MIN)", 0x1p-16445L,
	    { 0x1.6a09e667f3bcc908p-8223L } },
#elif LDBL_MANT_DIG == 113
	{ "sqrt(2)", 2.0L, { 0x1.6a09e667f3bcc908b2fb1366ea95p+0L } },
	{ "sqrt(3)", 3.0L, { 0x1.bb67ae8584caa73b25742d7078b8p+0L } },
	{ "sqrt(2 - ulp)", 0x1.ffffffffffffffffffffffffffffp+0L,
	    { 0x1.6a09e667f3bcc908b2fb1366ea95p+0L } },
	/* (3 + 2^-54)^2 */
	{ "sqrt(0x1.2000000000000300000000000002p+3)",
	    0x1.2000000000000300000000000002p+3L,
	    { 0x1.80000000000002p+1L } },
	{ "sqrt(1 + ulp)", 0x1.0000000000000000000000000001p+0L, { 1.0L } },
	{ "sqrt(1 + 3 ulp)", 0x1.0000000000000000000000000003p+0L,
	    { 0x1.0000000000000000000000000001p+0L } },
	{ "sqrt(4 - 2 ulp)", 0x1.fffffffffffffffffffffffffffep+1L,
	    { 0x1.ffffffffffffffffffffffffffffp+0L } },
	{ "sqrt(LDBL_MAX)", LDBL_MAX,
	    { 0x1.ffffffffffffffffffffffffffffp+8191L } },
	{ "sqrt(LDBL_MIN)", LDBL_MIN, { 0x1p-8191L } },
	{ "sqrt(LDBL_TRUE_MIN)", 0x1p-16494L, { 0x1p-8247L } },
#endif
};
#define	NTESTS	(sizeof(tests) / sizeof(tests[0]))

static int	same(long double, long double);

static int
same(long double a, long double b)
{
	if (isnan(a) || isnan(b))
		return isnan(a) && isnan(b);
	return a == b && signbit(a) == signbit(b);
}

int
main(void)
{
	volatile long double r, x;
	size_t i, m;
	int failures = 0;

	for (i = 0; i < NTESTS; i++) {
		for (m = 0; m < NMODES; m++) {
			x = tests[i].x;
			fesetround(modes[m].mode);
			r = sqrtl(x);
			fesetround(FE_TONEAREST);
			if (same(r, tests[i].want[m]))
				continue;
			failures++;
			printf("FAIL %s [%s]\n", tests[i].desc, modes[m].name);
			printf("    result %La, expected %La\n", r,
			    tests[i].want[m]);
		}
	}
	return failures != 0;
}
