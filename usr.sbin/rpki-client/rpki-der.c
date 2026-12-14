/*	$OpenBSD: rpki-der.c,v 1.8 2026/12/14 10:10:42 tb Exp $ */

/*
 * Copyright (c) 2026 Theo Buehler <tb@openbsd.org>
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

#include <err.h>

#include <openssl/asn1.h>
#include <openssl/objects.h>

#include "bytestring.h"
#include "extern.h"
#include "rpki-der.h"

int
cbs_oid_value_matches_obj(CBS *oid, const ASN1_OBJECT *obj)
{
	return CBS_mem_equal(oid, OBJ_get0_data(obj), OBJ_length(obj));
}

int
cbs_oid_value_matches_nid(CBS *oid, int nid)
{
	const ASN1_OBJECT *obj;

	if ((obj = OBJ_nid2obj(nid)) == NULL)
		errx(1, "OBJ_nid2obj failed for %s", nid2str(nid));

	return cbs_oid_value_matches_obj(oid, obj);
}

/*
 * RFC 5280, 4.1.1.2.
 *
 * AlgorithmIdentifier  ::=  SEQUENCE  {
 *      algorithm               OBJECT IDENTIFIER,
 *      parameters              ANY DEFINED BY algorithm OPTIONAL  }
 */

int
cbs_is_sha256_algorithmIdentifier_value(CBS *cbs)
{
	CBS alg, oid, param;
	int param_present;

	CBS_dup(cbs, &alg);

	if (!CBS_get_asn1(&alg, &oid, CBS_ASN1_OBJECT))
		return 0;
	/* Allow for faulty encoding coming from the last Millennium. */
	if (!CBS_get_optional_asn1(&alg, &param, &param_present, CBS_ASN1_NULL))
		return 0;

	if (CBS_len(&alg) != 0)
		return 0;

	if (!cbs_oid_value_matches_nid(&oid, NID_sha256))
		return 0;

	/* Long live Postel's Law - cf., e.g., RFC 5754, section 2. */
	return !param_present || CBS_len(&param) == 0;
}

int
cbs_is_rfc7935_signatureAlgorithm_value(CBS *cbs)
{
	CBS alg, oid, param;
	int param_present;

	CBS_dup(cbs, &alg);

	if (!CBS_get_asn1(&alg, &oid, CBS_ASN1_OBJECT))
		return 0;
	if (!CBS_get_optional_asn1(&alg, &param, &param_present, CBS_ASN1_NULL))
		return 0;

	if (CBS_len(&alg) != 0)
		return 0;

	/* RFC 4055, 1.2: parameters field MUST contain NULL. */
	if (cbs_oid_value_matches_nid(&oid, NID_rsaEncryption))
		return param_present && CBS_len(&param) == 0;

	/*
	 * Need to accept sha256WithRSAEncryption for compat with RFC 6485.
	 * RFC 4055, 5: parameters MUST be NULL. Implementations MUST accept
	 * the parameters being absent as well as present.
	 */
	if (cbs_oid_value_matches_nid(&oid, NID_sha256WithRSAEncryption))
		return !param_present || CBS_len(&param) == 0;

	return 0;
}

/*
 * Assuming the version is explicitly tagged with default 0, as in
 *   version [0] INTEGER DEFAULT 0,
 * check whether the version is correctly encoded and return its value.
 */
int
cbs_get_econtent_version(CBS *cbs, uint64_t *out_version)
{
	CBS version;
	uint64_t u64;
	int present;

	if (!CBS_get_optional_asn1(cbs, &version, &present,
	    CBS_ASN1_CONTEXT_SPECIFIC | CBS_ASN1_CONSTRUCTED | 0x00))
		return 0;
	if (!present) {
		*out_version = 0;
		return 1;
	}

	if (!CBS_get_asn1_uint64(&version, &u64))
		return 0;
	if (u64 == 0)
		return 0;
	if (CBS_len(&version) != 0)
		return 0;

	*out_version = u64;

	return 1;
}

int
cbs_get_asid(CBS *cbs, uint32_t *out)
{
	uint64_t asid;

	if (!CBS_get_asn1_uint64(cbs, &asid))
		return 0;
	if (asid > UINT32_MAX)
		return 0;

	*out = asid;
	return 1;
}

static const uint8_t iana_afi_ipv4[] = { 0x00, 0x01, };
static const uint8_t iana_afi_ipv6[] = { 0x00, 0x02, };

int
cbs_get_afi(CBS *cbs, enum afi *out_afi)
{
	if (CBS_mem_equal(cbs, iana_afi_ipv4, sizeof(iana_afi_ipv4))) {
		*out_afi = AFI_IPV4;
		return CBS_skip(cbs, CBS_len(cbs));
	}
	if (CBS_mem_equal(cbs, iana_afi_ipv6, sizeof(iana_afi_ipv6))) {
		*out_afi = AFI_IPV6;
		return CBS_skip(cbs, CBS_len(cbs));
	}

	return 0;
}

int
cbs_get_unused_bits(CBS *cbs, uint8_t *out_unused)
{
	uint8_t unused, last;
	int ret = 0;

	/* X.690, 8.6.2.2: unused bit count must be in [0,7]. */
	if (!CBS_get_u8(cbs, &unused))
		goto err;
	if (unused > 7)
		goto err;

	/* X.690, 8.6.2.3: empty bit string must have unused bit count of 0. */
	if (CBS_len(cbs) == 0) {
		if (unused == 0)
			goto done;
		goto err;
	}

	/* X.690, 11.2.1: all unused bits must be set to 0. */
	if (!CBS_peek_last_u8(cbs, &last))
		goto err;
	if ((last & ((1 << unused) - 1)) != 0)
		goto err;

 done:
	*out_unused = unused;

	ret = 1;
 err:
	return ret;
}
