/*	$OpenBSD: sae.c,v 1.1 2026/12/06 14:55:02 stsp Exp $	*/

/*
 * Copyright (c) 2026 Stefan Sperling <stsp@openbsd.org>
 *
 * Permission to use, copy, modify, and distribute this software for any
 * purpose with or without fee is hereby granted, provided that the above
 * copyright notice and this permission notice appear in all copies.
 *
 * THE SOFTWARE IS PROVIDED "AS IS" AND THE AUTHOR DISCLAIMS ALL WARRANTIES
 * WITH REGARD TO THIS SOFTWARE INCLUDING ALL IMPLIED WARRANTIES OF
 * MERCHANTABILITY AND FITNESS. IN NO EVENT SHALL THE AUTHOR BE LIABLE FOR
 * ANY SPECIAL, DIRECT, INDIRECT, OR CONSEQUENTIAL DAMAGES OR ANY DAMAGES
 * WHATSOEVER RESULTING FROM LOSS OF USE, DATA OR PROFITS, WHETHER IN AN
 * ACTION OF CONTRACT, NEGLIGENCE OR OTHER TORTIOUS ACTION, ARISING OUT OF
 * OR IN CONNECTION WITH THE USE OR PERFORMANCE OF THIS SOFTWARE.
 */

/*
 * An implementation of 802.11-2024 "12.4.4.2.3 Hash-to-element generation
 * of the password element with ECC groups" for OpenBSD's ifconfig.
 *
 * The secret "PT" generated here can be used to compute the password
 * element (PWE) needed for the WPA3 SAE handshake. PWE computation and
 * the SAE handshake are implemented in the OpenBSD kernel.
 *
 * The only supported curve is the mandatory curve IANA 19 (NIST p256).
 */

/*
 * Simultaneous authentication of equals
 * Copyright (c) 2012-2016, Jouni Malinen <j@w1.fi>
 *
 * Wrapper functions for OpenSSL libcrypto
 * Copyright (c) 2004-2024, Jouni Malinen <j@w1.fi>
 *
 * HMAC-SHA256 KDF (RFC 5295) and HKDF-Expand(SHA256) (RFC 5869)
 * Copyright (c) 2014-2017, Jouni Malinen <j@w1.fi>
 *
 * This software may be distributed, used, and modified under the terms of
 * BSD license:
 * 
 * Redistribution and use in source and binary forms, with or without
 * modification, are permitted provided that the following conditions are
 * met:
 * 
 * 1. Redistributions of source code must retain the above copyright
 *    notice, this list of conditions and the following disclaimer.
 * 
 * 2. Redistributions in binary form must reproduce the above copyright
 *    notice, this list of conditions and the following disclaimer in the
 *    documentation and/or other materials provided with the distribution.
 * 
 * 3. Neither the name(s) of the above-listed copyright holder(s) nor the
 *    names of its contributors may be used to endorse or promote products
 *    derived from this software without specific prior written permission.
 * 
 * THIS SOFTWARE IS PROVIDED BY THE COPYRIGHT HOLDERS AND CONTRIBUTORS
 * "AS IS" AND ANY EXPRESS OR IMPLIED WARRANTIES, INCLUDING, BUT NOT
 * LIMITED TO, THE IMPLIED WARRANTIES OF MERCHANTABILITY AND FITNESS FOR
 * A PARTICULAR PURPOSE ARE DISCLAIMED. IN NO EVENT SHALL THE COPYRIGHT
 * OWNER OR CONTRIBUTORS BE LIABLE FOR ANY DIRECT, INDIRECT, INCIDENTAL,
 * SPECIAL, EXEMPLARY, OR CONSEQUENTIAL DAMAGES (INCLUDING, BUT NOT
 * LIMITED TO, PROCUREMENT OF SUBSTITUTE GOODS OR SERVICES; LOSS OF USE,
 * DATA, OR PROFITS; OR BUSINESS INTERRUPTION) HOWEVER CAUSED AND ON ANY
 * THEORY OF LIABILITY, WHETHER IN CONTRACT, STRICT LIABILITY, OR TORT
 * (INCLUDING NEGLIGENCE OR OTHERWISE) ARISING IN ANY WAY OUT OF THE USE
 * OF THIS SOFTWARE, EVEN IF ADVISED OF THE POSSIBILITY OF SUCH DAMAGE.
 */

#include <limits.h>
#include <stdlib.h>
#include <string.h>

#include <openssl/hmac.h>
#include <openssl/sha.h>
#include <openssl/ec.h>
#include <openssl/bn.h>

#include <net80211/ieee80211.h>

#include "constant_time.h"

#ifndef SMALL

#define SAE_MAX_ECC_PRIME_LEN	IEEE80211_SAE_MAX_ECC_PRIME_LEN

static void
hexdump(const char *label, const uint8_t *s, size_t len)
{
#if 0
	size_t i;

	printf("%s: len=%zd:", label, len);
	for (i = 0; i < len; i++)
		printf(" %.2x", s[i]);
	putchar('\n');
#endif
}

static int
hkdf_extract(const uint8_t *salt, size_t salt_len, size_t num_elem,
    const uint8_t *addr[], const size_t *len, uint8_t *prk)
{
	HMAC_CTX *ctx;
	size_t i;
	int res;
	unsigned int mdlen;

	ctx = HMAC_CTX_new();
	if (!ctx)
		return -1;
	res = HMAC_Init_ex(ctx, salt, salt_len, EVP_sha256(), NULL);
	if (res != 1)
		goto done;

	for (i = 0; i < num_elem; i++)
		HMAC_Update(ctx, addr[i], len[i]);

	res = HMAC_Final(ctx, prk, &mdlen);
done:
	HMAC_CTX_free(ctx);

	return res == 1 ? 0 : -1;
}

/**
 * hmac_sha256_kdf - HMAC-SHA256 based KDF (RFC 5295)
 * @secret: Key for KDF
 * @secret_len: Length of the key in bytes
 * @label: A unique label for each purpose of the KDF or %NULL to select
 *	RFC 5869 HKDF-Expand() with arbitrary seed (= info)
 * @seed: Seed value to bind into the key
 * @seed_len: Length of the seed
 * @out: Buffer for the generated pseudo-random key
 * @outlen: Number of bytes of key to generate
 * Returns: 0 on success, -1 on failure.
 *
 * This function is used to derive new, cryptographically separate keys from a
 * given key in ERP. This KDF is defined in RFC 5295, Chapter 3.1.2. When used
 * with label = NULL and seed = info, this matches HKDF-Expand() defined in
 * RFC 5869, Chapter 2.3.
 */
static int
hmac_sha256_kdf(const uint8_t *secret, size_t secret_len,
    const char *label, const uint8_t *seed, size_t seed_len,
    uint8_t *out, size_t outlen)
{
	uint8_t digest[SHA256_DIGEST_LENGTH];
	uint8_t iter = 1;
	const unsigned char *addr[4];
	size_t len[4];
	size_t pos, clen;

	addr[0] = digest;
	len[0] = SHA256_DIGEST_LENGTH;
	if (label) {
		addr[1] = (const unsigned char *) label;
		len[1] = strlen(label) + 1;
	} else {
		addr[1] = (const uint8_t *) "";
		len[1] = 0;
	}
	addr[2] = seed;
	len[2] = seed_len;
	addr[3] = &iter;
	len[3] = 1;

	if (hkdf_extract(secret, secret_len, 3, &addr[1], &len[1], digest) < 0)
		return -1;

	pos = 0;
	for (;;) {
		clen = outlen - pos;
		if (clen > SHA256_DIGEST_LENGTH)
			clen = SHA256_DIGEST_LENGTH;
		memcpy(out + pos, digest, clen);
		pos += clen;

		if (pos == outlen)
			break;

		if (iter == 255) {
			memset(out, 0, outlen);
			explicit_bzero(digest, SHA256_DIGEST_LENGTH);
			return -1;
		}
		iter++;

		if (hkdf_extract(secret, secret_len, 4, addr,
		    len, digest) < 0) {
			memset(out, 0, outlen);
			explicit_bzero(digest, SHA256_DIGEST_LENGTH);
			return -1;
		}
	}

	explicit_bzero(digest, SHA256_DIGEST_LENGTH);
	return 0;
}

static int
hkdf_expand(const uint8_t *prk, size_t prk_len, const char *info,
    uint8_t *okm, size_t okm_len)
{
	return hmac_sha256_kdf(prk, prk_len, NULL,
	   (const uint8_t *) info, strlen(info), okm, okm_len);
}

/*
 * pwd-seed = HKDF-Extract(ssid, password [ || identifier ])
 */
static int
get_pwd_seed(uint8_t *pwd_seed, size_t pwd_seed_size,
    const char *ssid, size_t ssid_len,
    const char *password, size_t password_len)
{
	const uint8_t *key = password;
	const size_t key_len = password_len;

	if (pwd_seed_size < SHA256_DIGEST_LENGTH)
		return -1;

	/* TODO: password identifier? */
	if (hkdf_extract(ssid, ssid_len, 1, &key, &key_len, pwd_seed) < 0)
		return -1;

	return 0;
}

/* 
 * pwd-value = HKDF-Expand(pwd-seed, "SAE Hash to Element u[1,2] P[1,2]", len)
 */
static int
get_pwd_value(uint8_t *pwd_seed, size_t pwd_seed_size,
    const char *info, uint8_t *pwd_value, size_t pwd_value_size)
{
	return hkdf_expand(pwd_seed, pwd_seed_size, info, pwd_value,
	    pwd_value_size);
}

/* u = pwd-value modulo p */
static int
get_u(uint8_t *u1, size_t u1_len, uint8_t *pwd_value, size_t pwd_value_len,
    BIGNUM *prime, int prime_len, BN_CTX *bnctx)
{
	BIGNUM *bn;
	int ret = -1;

	if (prime_len > u1_len)
		return -1;

	bn = BN_bin2bn(pwd_value, pwd_value_len, NULL);
	if (bn == NULL)
		goto done;
	if (!BN_mod(bn, bn, prime, bnctx))
		goto done;
	if (BN_bn2binpad(bn, u1, prime_len) < 0)
		goto done;

	ret = 0;
done:
	return ret;
}

static int
sswu(uint8_t *x_y, size_t x_y_len, uint8_t *u1, size_t u1_len,
    BIGNUM *prime, BIGNUM *a, BIGNUM *b, BN_CTX *bnctx)
{
	const int p256_z = -10;
	BIGNUM *u, *u2, *t1, *t2, *z, *t, *v, *y;
	BIGNUM *zero, *one, *two, *three;
	BIGNUM *x1, *x1a, *x1b, *x2, *gx1, *gx2;
	int ret = -1;
	uint8_t bin[SAE_MAX_ECC_PRIME_LEN * 2];
	uint8_t bin1[SAE_MAX_ECC_PRIME_LEN * 2];
	uint8_t bin2[SAE_MAX_ECC_PRIME_LEN * 2];
	int prime_len = BN_num_bytes(prime);
	unsigned int m_is_zero, is_qr, is_eq;

	u = u2 = t1 = t2 = z = t = v = y = NULL;
	zero = one = two = three = NULL;
	x1 = x1a = x1b = x2 = gx1 = gx2 = NULL;

	if (x_y_len < SAE_MAX_ECC_PRIME_LEN * 2)
		return -1;

	u = BN_bin2bn(u1, u1_len, NULL);
	if (u == NULL)
		goto done;

	u2 = BN_new();
	if (u2 == NULL)
		goto done;

	t1 = BN_new();
	if (t1 == NULL)
		goto done;

	t2 = BN_new();
	if (t2 == NULL)
		goto done;

	z = BN_new();
	if (z == NULL)
		goto done;
	if (BN_set_word(z, abs(p256_z)) != 1)
		goto done;

	t = BN_new();
	if (t == NULL)
		goto done;

	zero = BN_new();
	if (zero == NULL)
		goto done;
	if (BN_set_word(zero, 0) != 1)
		goto done;

	one = BN_new();
	if (one == NULL)
		goto done;

	if (BN_set_word(one, 1) != 1)
		goto done;

	two = BN_new();
	if (two == NULL)
		goto done;

	if (BN_set_word(two, 2) != 1)
		goto done;

	three = BN_new();
	if (three == NULL)
		goto done;
	if (BN_set_word(three, 3) != 1)
		goto done;

	x1a = BN_new();
	if (x1a == NULL)
		goto done;

	x1b = BN_new();
	if (x1b == NULL)
		goto done;

	x2 = BN_new();
	if (x2 == NULL)
		goto done;

	gx1 = BN_new();
	if (gx1 == NULL)
		goto done;

	gx2 = BN_new();
	if (gx2 == NULL)
		goto done;

	if (!BN_sub(z, prime, z))
		goto done;

	/*
	 * m = z^2 * u^4 + z * u^2 --> tmp = z * u^2, m = tmp^2 + tmp
	 */
	 /* u2 = u^2 */
	if (!BN_mod_sqr(u2, u, prime, bnctx))
		goto done;
	/* t1 = z * u2*/
	if (!BN_mod_mul(t1, z, u2, prime, bnctx))
		goto done;
	/* t2 = t1^2 */
	if (!BN_mod_sqr(t2, t1, prime, bnctx))
		goto done;
	/* m = t1 = t1 + t2 */
	if (!BN_mod_add(t1, t1, t2, prime, bnctx))
		goto done;

	if (BN_bn2binpad(t1, bin, prime_len) < 0)
		goto done;
	hexdump("m", bin, prime_len);

	/* l = CEQ(m, 0) */
	/* TODO: Make sure BN_is_zero() is constant time */
	m_is_zero = constant_time_eq(BN_is_zero(t1), 1);

	/* t = CSEL(l, 0, inverse(m); where inverse(x) is calculated as
	 * x^(p-2) modulo p which will handle m == 0 case correctly */
	/* t = m^(p-2) modulo p */
	if (!BN_sub(t2, prime, two))
		goto done;
	if (!BN_mod_exp_mont_consttime(t, t1, t2, prime, bnctx, NULL))
		goto done;

	if (BN_bn2binpad(t, bin, prime_len) < 0)
		goto done;
	hexdump("t", bin, prime_len);

	/* x1a = b / (z * a) --> x1a = (1 / (z * a)) * b */
	if (!BN_mod_mul(t1, z, a, prime, bnctx))
		goto done;
	if (!BN_mod_inverse(t1, t1, prime, bnctx))
		goto done;
	if (!BN_mod_mul(x1a, b, t1, prime, bnctx))
		goto done;

	if (BN_bn2binpad(x1a, bin, prime_len) < 0)
		goto done;
	hexdump("x1a", bin, prime_len);

	/* x1b = (-b/a) * (1 + t) */
	if (!BN_sub(t1, prime, b))
		goto done;
	if (!BN_mod_inverse(t2, a, prime, bnctx))
		goto done;
	if (!BN_mod_mul(t1, t1, t2, prime, bnctx))
		goto done;
	if (!BN_mod_add(t2, one, t, prime, bnctx))
		goto done;
	if (!BN_mod_mul(x1b, t1, t2, prime, bnctx))
		goto done;

	if (BN_bn2binpad(x1b, bin, prime_len) < 0)
		goto done;
	hexdump("x1b", bin, prime_len);

	/* x1 = CSEL(CEQ(m, 0), x1a, x1b) */
	if (BN_bn2binpad(x1a, bin1, prime_len) < 0)
		goto done;
	if (BN_bn2binpad(x1b, bin2, prime_len) < 0)
		goto done;
	constant_time_select_bin(m_is_zero, bin1, bin2, prime_len, bin);
	hexdump("selected x1", bin, prime_len);

	x1 = BN_bin2bn(bin, prime_len, NULL);
	if (x1 == NULL)
		goto done;

	/* gx1 = x1^3 + a * x1 + b */
	if (!BN_mod_exp_mont_consttime(t1, x1, three, prime, bnctx, NULL))
		goto done;
	if (!BN_mod_mul(t2, a, x1, prime, bnctx))
		goto done;
	if (!BN_mod_add(t1, t1, t2, prime, bnctx))
		goto done;
	if (!BN_mod_add(gx1, t1, b, prime, bnctx))
		goto done;

	if (BN_bn2binpad(gx1, bin, prime_len) < 0)
		goto done;
	hexdump("gx1", bin, prime_len);

	/* x2 = z * u^2 * x1 */
	if (!BN_mod_mul(t1, z, u2, prime, bnctx))
		goto done;
	if (!BN_mod_mul(x2, t1, x1, prime, bnctx))
		goto done;

	if (BN_bn2binpad(x2, bin, prime_len) < 0)
		goto done;
	hexdump("x2", bin, prime_len);

	/* gx2 = x2^3 + a * x2 + b */
	if (!BN_mod_exp_mont_consttime(t1, x2, three, prime, bnctx, NULL))
		goto done;
	if (!BN_mod_mul(t2, a, x2, prime, bnctx))
		goto done;
	if (!BN_mod_add(t1, t1, t2, prime, bnctx))
		goto done;
	if (!BN_mod_add(gx2, t1, b, prime, bnctx))
		goto done;

	if (BN_bn2binpad(gx2, bin, prime_len) < 0)
		goto done;
	hexdump("gx2", bin, prime_len);

	/*
	 * l = gx1 is a quadratic residue modulo p
	 * --> gx1^((p-1)/2) modulo p is zero or one
	 */
	if (!BN_sub(t1, prime, one))
		goto done;
	if (!BN_rshift(t1, t1, 1))
		goto done;
	if (!BN_mod_exp_mont_consttime(t1, gx1, t1, prime, bnctx, NULL))
		goto done;
	is_qr = constant_time_eq(BN_is_zero(t1) | BN_is_one(t1), 1);

	if (BN_bn2binpad(t1, bin, prime_len) < 0)
		goto done;
	hexdump("t1", bin, prime_len);

	/* v = CSEL(l, gx1, gx2) */
	if (BN_bn2binpad(gx1, bin1, prime_len) < 0)
		goto done;
	if (BN_bn2binpad(gx2, bin2, prime_len) < 0)
		goto done;
	constant_time_select_bin(is_qr, bin1, bin2, prime_len, bin);
	v = BN_bin2bn(bin, prime_len, NULL);
	if (v == NULL)
		goto done;

	hexdump("v", bin, prime_len);

	/* x = CSEL(l, x1, x2) */
	if (BN_bn2binpad(x1, bin1, prime_len) < 0)
		goto done;
	if (BN_bn2binpad(x2, bin2, prime_len) < 0)
		goto done;
	constant_time_select_bin(is_qr, bin1, bin2, prime_len, x_y);

	hexdump("x_y", x_y, prime_len);

	/*
	 * y = sqrt(v)
	 * For prime p such that p = 3 mod 4, sqrt(w) = w^((p+1)/4) mod p
	 */
	y = BN_new();
	if (y == NULL)
		goto done;
	if (!BN_add(t1, prime, one))
		goto done;
	if (!BN_rshift(t1, t1, 2))
		goto done;
	if (!BN_mod_exp_mont_consttime(y, v, t1, prime, bnctx, NULL))
		goto done;

	if (BN_bn2binpad(y, bin, prime_len) < 0)
		goto done;
	hexdump("y", bin, prime_len);

	/* l = CEQ(LSB(u), LSB(y)) */
	if (BN_bn2binpad(u, bin1, prime_len) < 0)
		goto done;
	if (BN_bn2binpad(y, bin2, prime_len) < 0)
		goto done;
	is_eq = constant_time_eq(bin1[prime_len - 1] & 0x01,
	    bin2[prime_len - 1] & 0x01);

	/* P = CSEL(l, (x,y), (x, p-y)) */
	if (!BN_sub(t1, prime, y))
		goto done;
	if (BN_bn2binpad(y, bin1, prime_len) < 0)
		goto done;
	if (BN_bn2binpad(t1, bin2, prime_len) < 0)
		goto done;
	constant_time_select_bin(is_eq, bin1, bin2, prime_len, &x_y[prime_len]);

	/* output P */
	hexdump("P.x", x_y, prime_len);
	hexdump("P.y", &x_y[prime_len], prime_len);

	ret = 0;
done:
	BN_free(u); BN_free(u2); BN_free(t1); BN_free(t2);
	BN_free(z); BN_free(t); BN_free(v); BN_free(y);
	BN_free(zero); BN_free(one); BN_free(two); BN_free(three);
	BN_free(x1); BN_free(x1a); BN_free(x1b); BN_free(x2);
	BN_free(gx1); BN_free(gx2);
	return ret;
}

int
sae_get_pt(const char *password, size_t password_len, const uint8_t *ssid,
   size_t ssid_len, uint8_t *pt_x_y, size_t pt_size)
{
	uint8_t pwd_seed[SHA256_DIGEST_LENGTH];
	uint8_t pwd_value[SAE_MAX_ECC_PRIME_LEN * 2];
	uint8_t u1[SAE_MAX_ECC_PRIME_LEN * 2];
	uint8_t u2[SAE_MAX_ECC_PRIME_LEN * 2];
	uint8_t x_y1[2 * SAE_MAX_ECC_PRIME_LEN];
	uint8_t x_y2[2 * SAE_MAX_ECC_PRIME_LEN];
	size_t pwd_value_len;
	const char *info1 = "SAE Hash to Element u1 P1";
	const char *info2 = "SAE Hash to Element u2 P2";
	const int nid = NID_X9_62_prime256v1; /* Group 19, ECC P-256 */
	BN_CTX *bnctx = NULL;
	BIGNUM *prime = NULL, *a = NULL, *b = NULL, *x = NULL, *y = NULL;
	int prime_len;
	EC_GROUP *group = NULL;
	EC_POINT *p1 = NULL, *p2 = NULL, *pt = NULL;
	int ret = -1;

	if (pt_size < 2 * SAE_MAX_ECC_PRIME_LEN)
		return -1;

	memset(pwd_seed, 0, sizeof(pwd_seed));
	memset(pwd_value, 0, sizeof(pwd_value));
	memset(u1, 0, sizeof(u1));
	memset(u2, 0, sizeof(u2));

	hexdump("SSID", ssid, ssid_len);
	hexdump("Password", password, password_len);
	if (get_pwd_seed(pwd_seed, sizeof(pwd_seed), ssid, ssid_len,
	    password, password_len) == -1)
		goto done;

	hexdump("password seed", pwd_seed, sizeof(pwd_seed));

	/* len = olen(p) + ceil(olen(p)/2) */
	pwd_value_len = SHA256_DIGEST_LENGTH + (SHA256_DIGEST_LENGTH + 1) / 2;

	if (get_pwd_value(pwd_seed, sizeof(pwd_seed), info1, pwd_value,
	    pwd_value_len) < 0)
		goto done;

	hexdump("password value 1", pwd_value, pwd_value_len);

	bnctx = BN_CTX_new();
	if (bnctx == NULL)
		goto done;

	prime = BN_new();
	if (prime == NULL)
		goto done;

	a = BN_new();
	if (a == NULL)
		goto done;

	b = BN_new();
	if (b == NULL)
		goto done;

	group = EC_GROUP_new_by_curve_name(nid);
	if (group == NULL)
		goto done;

	if (!EC_GROUP_get_curve(group, prime, a, b, bnctx))
		goto done;

	prime_len = BN_num_bytes(prime);

	if (get_u(u1, pwd_value_len, pwd_value, pwd_value_len,
	    prime, prime_len, bnctx) < 0)
		goto done;

	hexdump("u1", u1, prime_len);

	if (sswu(x_y1, sizeof(x_y1), u1, prime_len, prime, a, b, bnctx) < 0)
		goto done;

	if (get_pwd_value(pwd_seed, sizeof(pwd_seed), info2, pwd_value,
	    pwd_value_len) < 0)
		goto done;

	hexdump("password value 2", pwd_value, pwd_value_len);

	if (get_u(u2, pwd_value_len, pwd_value, pwd_value_len,
	    prime, prime_len, bnctx) < 0)
		goto done;

	hexdump("u2", u2, prime_len);

	if (sswu(x_y2, sizeof(x_y2), u2, prime_len, prime, a, b, bnctx) < 0)
		goto done;

	x = BN_new();
	if (x == NULL)
		goto done;

	y = BN_new();
	if (y == NULL)
		goto done;

	p1 = EC_POINT_new(group);
	if (p1 == NULL)
		goto done;

	p2 = EC_POINT_new(group);
	if (p2 == NULL)
		goto done;

	if (BN_bin2bn(x_y1, prime_len, x) == NULL)
		goto done;

	if (BN_bin2bn(&x_y1[prime_len], prime_len, y) == NULL)
		goto done;
	if (!EC_POINT_set_affine_coordinates(group, p1, x, y, bnctx))
		goto done;

	if (BN_bin2bn(x_y2, prime_len, x) == NULL)
		goto done;

	if (BN_bin2bn(&x_y2[prime_len], prime_len, y) == NULL)
		goto done;

	p2 = EC_POINT_new(group);
	if (p2 == NULL)
		goto done;
	if (!EC_POINT_set_affine_coordinates(group, p2, x, y, bnctx))
		goto done;

	/* PT = elem-op(P1, P2) */
	pt = EC_POINT_new(group);
	if (pt == NULL)
		goto done;
	if (!EC_POINT_add(group, pt, p1, p2, bnctx))
		goto done;

	if (!EC_POINT_get_affine_coordinates(group, pt, x, y, bnctx))
		goto done;

	if (BN_bn2binpad(x, pt_x_y, prime_len) < 0)
		goto done;

	hexdump("PT.x", pt_x_y, prime_len);

	if (BN_bn2binpad(y, &pt_x_y[prime_len], prime_len) < 0)
		goto done;

	hexdump("PT.y", &pt_x_y[prime_len], prime_len);

	ret = 0;
done:
	BN_free(prime);
	BN_free(a);
	BN_free(b);
	EC_GROUP_free(group);
	EC_POINT_free(p1);
	EC_POINT_free(p2);
	EC_POINT_free(pt);
	BN_CTX_free(bnctx);
	return ret;
}

#endif /* SMALL */
