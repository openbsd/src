/*	$OpenBSD: constant_time.h,v 1.1 2026/12/06 14:55:02 stsp Exp $ */

/*
 * Returns the given value with the MSB copied to all the other
 * bits. Uses the fact that arithmetic shift shifts-in the sign bit.
 * However, this is not ensured by the C standard so you may need to
 * replace this with something else on odd CPUs.
 */
unsigned int constant_time_msb(unsigned int a);

/*
 * Returns 0xff..f if a == 0 and 0 otherwise.
 */
unsigned int constant_time_is_zero(unsigned int a);

/*
 * Returns 0xff..f if a == b and 0 otherwise.
 */
unsigned int constant_time_eq(unsigned int a, unsigned int b);

/*-
 * Returns (mask & a) | (~mask & b).
 *
 * When |mask| is all 1s or all 0s (as returned by the methods above),
 * the select methods return either |a| (if |mask| is nonzero) or |b|
 * (if |mask| is zero).
 */
unsigned int constant_time_select(unsigned int mask, unsigned int a,
    unsigned int b);

/* Convenience method for unsigned chars. */
unsigned char constant_time_select_8(unsigned char mask, unsigned char a,
    unsigned char b);

/*
 * Convenience method for arrays of unsigned chars.
 * Copy either |a| (if |mask| is nonzero) or |b| (if |mask| is zero) to |c|.
 */
void constant_time_select_bin(unsigned int mask, unsigned char *a,
    unsigned char *b, size_t len, unsigned char *c);
