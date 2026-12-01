/*	$OpenBSD: i31_decode_cmp.c,v 1.1 2026/12/01 12:16:22 stsp Exp $	*/

/*
 * Copyright (c) 2016 Thomas Pornin <pornin@bolet.org>
 *
 * Permission is hereby granted, free of charge, to any person obtaining 
 * a copy of this software and associated documentation files (the
 * "Software"), to deal in the Software without restriction, including
 * without limitation the rights to use, copy, modify, merge, publish,
 * distribute, sublicense, and/or sell copies of the Software, and to
 * permit persons to whom the Software is furnished to do so, subject to
 * the following conditions:
 *
 * The above copyright notice and this permission notice shall be 
 * included in all copies or substantial portions of the Software.
 *
 * THE SOFTWARE IS PROVIDED "AS IS", WITHOUT WARRANTY OF ANY KIND, 
 * EXPRESS OR IMPLIED, INCLUDING BUT NOT LIMITED TO THE WARRANTIES OF
 * MERCHANTABILITY, FITNESS FOR A PARTICULAR PURPOSE AND 
 * NONINFRINGEMENT. IN NO EVENT SHALL THE AUTHORS OR COPYRIGHT HOLDERS
 * BE LIABLE FOR ANY CLAIM, DAMAGES OR OTHER LIABILITY, WHETHER IN AN
 * ACTION OF CONTRACT, TORT OR OTHERWISE, ARISING FROM, OUT OF OR IN
 * CONNECTION WITH THE SOFTWARE OR THE USE OR OTHER DEALINGS IN THE
 * SOFTWARE.
 */

#include <sys/types.h>

#include <crypto/i31.h>

int
br_i31_decode_cmp(const void *src, size_t len, const uint32_t *m)
{
	const unsigned char *buf;
	size_t mlen, tlen, u, v;
	uint32_t r, acc;
	int acc_len;

	buf = src;
	mlen = (m[0] + 31) >> 5;
	tlen = (mlen << 2);
	if (tlen < len) {
		tlen = len;
	}
	tlen += 4;
	r = 0;

	v = 1;
	acc = 0;
	acc_len = 0;

	for (u = 0; u < tlen; u ++) {
		uint32_t b;

		if (u < len) {
			b = buf[len - 1 - u];
		} else {
			b = 0;
		}
		acc |= (b << acc_len);
		acc_len += 8;
		if (acc_len >= 31) {
			uint32_t xw;

			xw = acc & (uint32_t)0x7FFFFFFF;
			acc_len -= 31;
			acc = b >> (8 - acc_len);
			if (v <= mlen) {
				uint32_t cc;

				cc = (uint32_t)CMP(xw, m[v]);
				r = MUX(EQ(cc, 0), r, cc);
			} else {
				r = MUX(EQ(xw, 0), r, 1);
			}
			v ++;
		}
	}

	/*
	 * 'r' contains the comparison result:
	 *  0x00000000   value is equal to m
	 *  0x00000001   value is greater than m
	 *  0xFFFFFFFF   value is lower than m
	 */
	if (r == 0xFFFFFFFF)
		return -1;
	else
		return r;
}
