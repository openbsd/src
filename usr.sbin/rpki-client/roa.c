/*	$OpenBSD: roa.c,v 1.108 2026/12/30 12:33:07 tb Exp $ */
/*
 * Copyright (c) 2022 Theo Buehler <tb@openbsd.org>
 * Copyright (c) 2019 Kristaps Dzonsons <kristaps@bsd.lv>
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

#include <sys/tree.h>

#include <assert.h>
#include <err.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <unistd.h>

#include <openssl/objects.h>

#include "bytestring.h"
#include "extern.h"
#include "rpki-der.h"

/*
 * ROA eContent definition in RFC 9582, section 4.
 */

static int
roa_parse_version(const char *fn, CBS *cbs, struct roa *roa)
{
	uint64_t version;

	if (!cbs_get_econtent_version(cbs, &version)) {
		warnx("%s: RFC 9582, section 4.1: failed to parse version", fn);
		return 0;
	}
	if (version != 0) {
		warnx("%s: RFC 9582, section 4.1: unexpected version "
		    "(expected 0, got %llu)", fn, (unsigned long long)version);
		return 0;
	}
	return 1;
}

static int
roa_parse_asid(const char *fn, CBS *cbs, struct roa *roa)
{
	if (!cbs_get_asid(cbs, &roa->asid)) {
		warnx("%s: RFC 9582, section 4.2: malformed AS identifier", fn);
		return 0;
	}
	return 1;
}

/* XXX - very similar to vrpcmp() below apart from prefixlen. Can we dedup? */
static int
roa_ip_cmp(const struct roa_ip *a, const struct roa_ip *b)
{
	int cmp, length;

	if (a->afi < b->afi)
		return -1;
	if (a->afi > b->afi)
		return 1;

	length = afi_bytes(a->afi);
	if ((cmp = memcmp(a->addr.addr, b->addr.addr, length)) != 0) {
		if (cmp < 0)
			return -1;
		else
			return 1;
	}

	if (a->addr.prefixlen < b->addr.prefixlen)
		return -1;
	if (a->addr.prefixlen > b->addr.prefixlen)
		return 1;

	if (a->maxlength < b->maxlength)
		return -1;
	if (a->maxlength > b->maxlength)
		return 1;

	return 0;
}

static int
roa_ip_allowed(const struct roa_ip *ips, size_t count)
{
	if (count == 0)
		return 1;

	return roa_ip_cmp(&ips[count - 1], &ips[count]) < 0;
}

static int
roa_parse_address(const char *fn, CBS *cbs, enum afi afi, struct roa_ip *roaip)
{
	struct ip_addr *ipaddr = &roaip->addr;
	uint8_t unused;

	/* This is an easy version of ip_parse_addr(). */
	if (!cbs_get_unused_bits(cbs, &unused)) {
		warnx("%s: invalid bit string in IP address", fn);
		return 0;
	}

	if (CBS_len(cbs) > afi_bytes(afi)) {
		warnx("%s: RFC 3779, section 2.2.3.8: overlong IP address", fn);
		return 0;
	}

	ipaddr->prefixlen = CBS_len(cbs) * 8 - unused;
	if (!CBS_write_bytes(cbs, ipaddr->addr, sizeof(ipaddr->addr), NULL)) {
		warnx("%s: RFC 3779, section 2.2.3.8: failed to write address",
		    fn);
		return 0;
	}
	roaip->afi = afi;

	return 1;
}

static int
roa_parse_maxlength(const char *fn, CBS *cbs, struct roa_ip *roaip)
{
	uint64_t maxlength;

	roaip->maxlength = roaip->addr.prefixlen;

	if (CBS_len(cbs) == 0)
		return 1;

	if (!CBS_get_asn1_uint64(cbs, &maxlength)) {
		warnx("%s: RFC 9582, section 4.3.2, malformed maxLength", fn);
		return 0;
	}
	if (CBS_len(cbs) > 0) {
		warnx("%s: RFC 9582, section 4.3.2, trailing garbage", fn);
		return 0;
	}

	if (maxlength > 8 * afi_bytes(roaip->afi)) {
		warnx("%s: maxLength (%llu) too large", fn,
		    (unsigned long long)maxlength);
		return 0;
	}

	if (roaip->addr.prefixlen > maxlength) {
		warnx("%s: prefixlen (%u) larger than maxLength (%llu)",
		    fn, roaip->addr.prefixlen, (unsigned long long)maxlength);
		return 0;
	}
	if (roaip->addr.prefixlen == maxlength)
		roaip->superfluous = 1;

	roaip->maxlength = maxlength;

	return 1;
}

static int
roa_parse_roaipaddress(const char *fn, CBS *cbs, enum afi afi,
    struct roa_ip *ips, size_t count)
{
	CBS address;

	/*
	 * ROAIPAddress {INTEGER: ub} ::= SEQUENCE {
	 *   address       BIT STRING (SIZE(0..ub)),
	 *   maxLength     INTEGER (0..ub) OPTIONAL }
	 * ub is 32 for IPv4 and 128 for IPv6.
	 */
	if (!CBS_get_asn1(cbs, &address, CBS_ASN1_BITSTRING)) {
		warnx("%s: RFC 9582, section 4.3.2, malformed ROAIPAddress",
		    fn);
		return 0;
	}

	if (!roa_parse_address(fn, &address, afi, &ips[count]))
		return 0;

	/*
	 * XXX - CBS_get_optional_*_element() is missing from the API and
	 * the uint64 parser wants the tag to be present, so pass cbs itself.
	 * CBS_get_optional_asn1_uint64() doesn't indicate presence or absence.
	 */
	if (!roa_parse_maxlength(fn, cbs, &ips[count]))
		return 0;

	if (!roa_ip_allowed(ips, count)) {
		warnx("%s: RFC 9582, section 4.3.3: non-canonical order", fn);
		return 0;
	}

	return 1;
}

static int
roa_ip_get_addresses(const char *fn, CBS *af, enum afi *out_afi, CBS *out_addrs,
    size_t *out_num_addrs)
{
	CBS afi, addrs;
	size_t num = 0;

	if (!CBS_get_asn1(af, &afi, CBS_ASN1_OCTETSTRING)) {
		warnx("%s: RFC 9582, section 4.3.1, addressFamily not OCTET "
		    "STRING", fn);
		return 0;
	}
	if (!cbs_get_afi(&afi, out_afi)) {
		warnx("%s: RFC 9582, section 4.3.1, unsupported AFI", fn);
		return 0;
	}

	/* SEQUENCE (SIZE(1..MAX)) OF ROAIPAddress(...) */
	if (!CBS_get_asn1(af, &addrs, CBS_ASN1_SEQUENCE)) {
		warnx("%s: RFC 9582, section 4.3.1, malformed addresses", fn);
		return 0;
	}
	if (CBS_len(af) > 0) {
		warnx("%s: RFC 9582, section 4.3.1, trailing garbage "
		    "in addresses", fn);
		return 0;
	}

	CBS_dup(&addrs, out_addrs);

	while (CBS_len(&addrs) > 0) {
		if (++num >= MAX_IP_SIZE) {
			warnx("%s: too many ROAIPAddress entries: limit %d",
			    fn, MAX_IP_SIZE);
			return 0;
		}

		if (!CBS_get_asn1(&addrs, NULL, CBS_ASN1_SEQUENCE)) {
			warnx("%s: RFC 9582, section 4.3.2, "
			    "malformed ROAIPAddress", fn);
			return 0;
		}
	}

	if (num == 0) {
		warnx("%s: RFC 9582, section 4.3.1: empty addresses", fn);
		return 0;
	}

	*out_num_addrs = num;

	return 1;
}

static int
roa_parse_addresses(const char *fn, CBS *cbs, enum afi afi, struct roa_ip *ips,
    size_t num)
{
	size_t count;
	int superfluous = 0;

	if (num == 0)
		return 1;

	count = 0;
	while (CBS_len(cbs) > 0) {
		CBS child;

		if (!CBS_get_asn1(cbs, &child, CBS_ASN1_SEQUENCE)) {
			warnx("%s: RFC 9582, section 4.3.2, "
			    "malformed ROAIPAddress", fn);
			return 0;
		}

		assert(count < num);

		if (!roa_parse_roaipaddress(fn, &child, afi, ips, count))
			return 0;
		if (CBS_len(&child) > 0) {
			warnx("%s: trailing garbage in ROAIPAddress", fn);
			return 0;
		}

		superfluous |= ips[count].superfluous;
		count++;
	}

	assert(count == num);

	/* XXX - this might warn twice per ROA. Worth fixing? */
	if (verbose > 1 && superfluous)
		warnx("%s: superfluous maxLength encoding", fn);

	return 1;
}

static int
roa_ip_addrblocks_parse(const char *fn, CBS *cbs, struct roa_ip **out_ips,
    size_t *out_num_ips)
{
	CBS child, ipv4, ipv6;
	struct roa_ip *ips = NULL;
	size_t num_ipv4 = 0, num_ipv6 = 0;
	int rc = 0;

	assert(*out_ips == NULL && *out_num_ips == 0);

	if (!CBS_get_asn1(cbs, &child, CBS_ASN1_SEQUENCE)) {
		warnx("%s: RFC 9582, section 4.3: malformed ipAddrBlocks", fn);
		goto out;
	}

	/* ipaddrblocks contains one or two ROAIPAddressFamily SEQUENCEs */
	while (CBS_len(&child) > 0) {
		CBS af, addrs;
		size_t num_addrs;
		enum afi afi;

		if (!CBS_get_asn1(&child, &af, CBS_ASN1_SEQUENCE)) {
			warnx("%s: RFC 9582, section 4.3: malformed "
			    "ROAIPAddressFamily", fn);
			goto out;
		}
		if (!roa_ip_get_addresses(fn, &af, &afi, &addrs, &num_addrs))
			goto out;

		assert(afi == AFI_IPV4 || afi == AFI_IPV6);
		assert(num_addrs > 0);

		if (afi == AFI_IPV4) {
			if (num_ipv6 > 0) {
				warnx("%s: RFC 9582 section 4.3.3.1: "
				    "IPv4 should precede IPv6", fn);
				goto out;
			}
			if (num_ipv4 > 0) {
				warnx("%s: RFC 9582 section 4.3.1: "
				    "IPv4 appears twice", fn);
				goto out;
			}

			CBS_dup(&addrs, &ipv4);
			num_ipv4 = num_addrs;
		} else if (afi == AFI_IPV6) {
			if (num_ipv6 > 0) {
				warnx("%s: RFC 9582 section 4.3.1: "
				    "IPv6 appears twice", fn);
				goto out;;
			}

			CBS_dup(&addrs, &ipv6);
			num_ipv6 = num_addrs;
		}
	}

	if (num_ipv4 + num_ipv6 == 0) {
		warnx("%s: empty ROAIPAddrBlocks", fn);
		goto out;
	}

	if (num_ipv4 + num_ipv6 >= MAX_IP_SIZE) {
		warnx("%s: too many ROAIPAddress entries: limit %d",
		    fn, MAX_IP_SIZE);
		goto out;
	}

	if ((ips = calloc(num_ipv4 + num_ipv6, sizeof(ips[0]))) == NULL)
		err(1, NULL);

	if (!roa_parse_addresses(fn, &ipv4, AFI_IPV4, &ips[0], num_ipv4))
		goto out;
	if (!roa_parse_addresses(fn, &ipv6, AFI_IPV6, &ips[num_ipv4], num_ipv6))
		goto out;

	*out_ips = ips;
	ips = NULL;
	*out_num_ips = num_ipv4 + num_ipv6;

	rc = 1;

 out:
	free(ips);

	return rc;
}

static int
roa_parse_ipaddrblocks(const char *fn, CBS *cbs, struct roa *roa)
{
	return roa_ip_addrblocks_parse(fn, cbs, &roa->ips, &roa->num_ips);
}

/*
 * Parses the eContent section of an ROA file, RFC 9582, section 4.
 * Returns zero on failure, non-zero on success.
 */
static int
roa_parse_econtent(const char *fn, void *obj, const unsigned char *d,
    size_t dsz)
{
	CBS cbs, econtent;
	struct roa *roa = obj;

	CBS_init(&econtent, d, dsz);

	/*
	 * RouteOriginAttestation ::= SEQUENCE {
	 *   version [0]   INTEGER DEFAULT 0,
	 *   asID          ASID,
	 *   ipAddrBlocks  SEQUENCE (SIZE(1..2)) OF ROAIPAddressFamily }
	 */
	if (!CBS_get_asn1(&econtent, &cbs, CBS_ASN1_SEQUENCE)) {
		warnx("%s: RC 9582, section 4: failed to parse "
		    "RouteOriginAttestation", fn);
		return 0;
	}
	if (CBS_len(&econtent) > 0) {
		warnx("%s: %zu bytes trailing garbage in eContent",
		    fn, CBS_len(&econtent));
		return 0;
	}

	if (!roa_parse_version(fn, &cbs, roa))
		return 0;
	if (!roa_parse_asid(fn, &cbs, roa))
		return 0;
	if (!roa_parse_ipaddrblocks(fn, &cbs, roa))
		return 0;

	if (CBS_len(&cbs) > 0) {
		warnx("%s: trailing garbage in RouteOriginAttestation", fn);
		return 0;
	}

	return 1;
}

static int
roa_cert_info(const char *fn, void *obj, const struct cert *cert)
{
	if (cert_any_inherits(cert)) {
		warnx("%s: inherit elements not allowed in EE cert", fn);
		return 0;
	}

	if (cert->num_ases > 0) {
		warnx("%s: superfluous AS Resources extension present", fn);
		return 0;
	}

	if (cert->num_ips == 0) {
		warnx("%s: no IP address present", fn);
		return 0;
	}

	return 1;
}

static int
roa_validate(const char *fn, void *obj, struct cert *cert)
{
	struct roa *roa = obj;
	const struct ip_addr *addr;
	char buf[64];
	size_t i, j, len;

	for (i = 0, j = 0; i < roa->num_ips && j < cert->num_ips; i++) {
		const uint8_t *min;
		uint8_t max[16];
		size_t sz;

		addr = &roa->ips[i].addr;
		sz = (addr->prefixlen + 7) / 8;

		min = addr->addr;
		memset(max, 0xff, sizeof(max));
		memcpy(max, min, sz);
		if (sz > 0 && addr->prefixlen % 8 != 0)
			max[sz - 1] |= (1 << (8 - addr->prefixlen % 8)) - 1;

		len = afi_bytes(roa->ips[i].afi);

		do {
			const struct cert_ip *certip = &cert->ips[j];

			if (roa->ips[i].afi != certip->afi) {
				if (roa->ips[i].afi == AFI_IPV6)
					continue;
				/* Give up: remaining certips are IPv6. */
				goto warn;
			}

			/*
			 * If certip covers the roa prefix, break out of the
			 * while loop to reuse certip: the next prefix might
			 * be the same (larger maxLength) or overlap.
			 */
			if (memcmp(certip->min, min, len) <= 0 &&
			    memcmp(certip->max, max, len) >= 0)
				break;
		} while (++j < cert->num_ips);

		if (j == cert->num_ips)
			goto warn;
	}

	/* cert_info() ensures cert->num_ips > 0, so the check is redundant. */
	if (i < roa->num_ips) {
		addr = &roa->ips[i].addr;
		goto warn;
	}

	roa->valid = 1;

	return 1;

 warn:
	ip_addr_print(addr, roa->ips[i].afi, buf, sizeof(buf));
	warnx("%s: RFC 9582: uncovered IP: %s", fn, buf);

	/* return success for filemode and accounting in the main process */
	return 1;
}

static const ASN1_OBJECT *
roa_obj_oid(void)
{
	return roa_oid;
}

static void *
roa_obj_new(size_t der_len, time_t signtime)
{
	struct roa *roa;

	if ((roa = calloc(1, sizeof(*roa))) == NULL)
		err(1, NULL);
	roa->signtime = signtime;

	return roa;
}

static void
roa_obj_free(void *obj)
{
	roa_free(obj);
}

static const struct signed_obj roa_signed_obj = {
	.rtype = RTYPE_ROA,

	.new = roa_obj_new,
	.free = roa_obj_free,
	.cert_info = roa_cert_info,
	.parse_econtent = roa_parse_econtent,
	.validate = roa_validate,

	.oid = roa_obj_oid,
};

const struct signed_obj *
roa_obj(void)
{
	return &roa_signed_obj;
}

/*
 * Free an ROA pointer.
 * Safe to call with NULL.
 */
void
roa_free(struct roa *roa)
{

	if (roa == NULL)
		return;
	free(roa->ips);
	free(roa);
}

/*
 * Serialise parsed ROA content.
 * See roa_read() for reader.
 */
void
roa_buffer(struct ibuf *b, const struct roa *roa)
{
	io_simple_buffer(b, &roa->valid, sizeof(roa->valid));
	io_simple_buffer(b, &roa->asid, sizeof(roa->asid));
	io_simple_buffer(b, &roa->talid, sizeof(roa->talid));
	io_simple_buffer(b, &roa->issuerid, sizeof(roa->issuerid));
	io_simple_buffer(b, &roa->num_ips, sizeof(roa->num_ips));
	io_simple_buffer(b, &roa->expires, sizeof(roa->expires));

	io_simple_buffer(b, roa->ips, roa->num_ips * sizeof(roa->ips[0]));
}

/*
 * Read parsed ROA content from descriptor.
 * See roa_buffer() for writer.
 * Result must be passed to roa_free().
 */
struct roa *
roa_read(struct ibuf *b)
{
	struct roa	*roa;

	if ((roa = calloc(1, sizeof(struct roa))) == NULL)
		err(1, NULL);

	io_read_buf(b, &roa->valid, sizeof(roa->valid));
	io_read_buf(b, &roa->asid, sizeof(roa->asid));
	io_read_buf(b, &roa->talid, sizeof(roa->talid));
	io_read_buf(b, &roa->issuerid, sizeof(roa->issuerid));
	io_read_buf(b, &roa->num_ips, sizeof(roa->num_ips));
	io_read_buf(b, &roa->expires, sizeof(roa->expires));

	if (roa->num_ips > 0) {
		if ((roa->ips = calloc(roa->num_ips,
		    sizeof(roa->ips[0]))) == NULL)
			err(1, NULL);
		io_read_buf(b, roa->ips, roa->num_ips * sizeof(roa->ips[0]));
	}

	return roa;
}

/*
 * Add each IP address in the ROA into the VRP tree.
 * Updates "vrps" to be the number of VRPs and "uniqs" to be the unique
 * number of addresses.
 */
void
roa_insert_vrps(struct vrp_tree *tree, struct roa *roa, struct repo *rp)
{
	struct vrp	*v, *found;
	size_t		 i;

	for (i = 0; i < roa->num_ips; i++) {
		if ((v = malloc(sizeof(*v))) == NULL)
			err(1, NULL);
		v->afi = roa->ips[i].afi;
		v->addr = roa->ips[i].addr;
		v->maxlength = roa->ips[i].maxlength;
		v->asid = roa->asid;
		v->talid = roa->talid;
		v->repoid = repo_id(rp);
		v->expires = roa->expires;

		/*
		 * Check if a similar VRP already exists in the tree.
		 * If the found VRP expires sooner, update it to this
		 * ROAs later expiry moment.
		 */
		if ((found = RB_INSERT(vrp_tree, tree, v)) != NULL) {
			/* already exists */
			if (found->expires < v->expires) {
				/* update found with preferred data */
				/* adjust unique count */
				repo_stat_inc(repo_byid(found->repoid),
				    found->talid, RTYPE_ROA, STYPE_DEC_UNIQUE);
				found->expires = v->expires;
				found->talid = v->talid;
				found->repoid = v->repoid;
				repo_stat_inc(rp, v->talid, RTYPE_ROA,
				    STYPE_UNIQUE);
			}
			free(v);
		} else
			repo_stat_inc(rp, v->talid, RTYPE_ROA, STYPE_UNIQUE);

		repo_stat_inc(rp, roa->talid, RTYPE_ROA, STYPE_TOTAL);
	}
}

/* XXX - can we dedup with ccr_vrp_cmp()? asid priority and prefixlen differ. */
static inline int
vrpcmp(struct vrp *a, struct vrp *b)
{
	int rv;

	if (a->afi > b->afi)
		return 1;
	if (a->afi < b->afi)
		return -1;

	if ((rv = memcmp(&a->addr.addr, b->addr.addr, afi_bytes(a->afi))) != 0)
		return rv;
	/* a smaller prefixlen is considered bigger, e.g. /8 vs /10 */
	if (a->addr.prefixlen < b->addr.prefixlen)
		return 1;
	if (a->addr.prefixlen > b->addr.prefixlen)
		return -1;

	if (a->maxlength < b->maxlength)
		return 1;
	if (a->maxlength > b->maxlength)
		return -1;

	if (a->asid > b->asid)
		return 1;
	if (a->asid < b->asid)
		return -1;

	return 0;
}

RB_GENERATE(vrp_tree, vrp, entry, vrpcmp);
