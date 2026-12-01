/*	$OpenBSD: roa.c,v 1.102 2026/12/01 14:34:15 tb Exp $ */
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

#include <assert.h>
#include <err.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

#include <openssl/asn1.h>
#include <openssl/asn1t.h>
#include <openssl/stack.h>
#include <openssl/safestack.h>
#include <openssl/x509.h>

#include "extern.h"
#include "rpki-asn1.h"

/*
 * ROA eContent definition in RFC 9582, section 4.
 */

ASN1_ITEM_EXP RouteOriginAttestation_it;
ASN1_ITEM_EXP ROAIPAddressFamily_it;
ASN1_ITEM_EXP ROAIPAddress_it;

ASN1_SEQUENCE(RouteOriginAttestation) = {
	ASN1_EXP_OPT(RouteOriginAttestation, version, ASN1_INTEGER, 0),
	ASN1_SIMPLE(RouteOriginAttestation, asid, ASN1_INTEGER),
	ASN1_SEQUENCE_OF(RouteOriginAttestation, ipAddrBlocks,
	    ROAIPAddressFamily),
} ASN1_SEQUENCE_END(RouteOriginAttestation);

IMPLEMENT_ASN1_FUNCTIONS(RouteOriginAttestation);

ASN1_SEQUENCE(ROAIPAddressFamily) = {
	ASN1_SIMPLE(ROAIPAddressFamily, addressFamily, ASN1_OCTET_STRING),
	ASN1_SEQUENCE_OF(ROAIPAddressFamily, addresses, ROAIPAddress),
} ASN1_SEQUENCE_END(ROAIPAddressFamily);

ASN1_SEQUENCE(ROAIPAddress) = {
	ASN1_SIMPLE(ROAIPAddress, address, ASN1_BIT_STRING),
	ASN1_OPT(ROAIPAddress, maxLength, ASN1_INTEGER),
} ASN1_SEQUENCE_END(ROAIPAddress);

/* XXX - very similar to vrpcmp() below apart from prefixlen. Can we dedup? */
static int
roa_ip_cmp(const struct roa_ip *a, const struct roa_ip *b)
{
	int cmp, length;

	if (a->afi < b->afi)
		return -1;
	if (a->afi > b->afi)
		return 1;

	length = a->afi == AFI_IPV4 ? 4 : 16;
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

/*
 * Parses the eContent section of an ROA file, RFC 9582, section 4.
 * Returns zero on failure, non-zero on success.
 */
static int
roa_parse_econtent(const char *fn, void *obj, const unsigned char *d,
    size_t dsz)
{
	struct roa			*roa = obj;
	const unsigned char		*oder;
	RouteOriginAttestation		*roa_asn1;
	const ROAIPAddressFamily	*addrfam;
	const STACK_OF(ROAIPAddress)	*addrs;
	int				 addrsz, ipv4_seen = 0, ipv6_seen = 0;
	enum afi			 afi;
	const ROAIPAddress		*addr;
	uint64_t			 maxlen;
	struct ip_addr			 ipaddr;
	struct roa_ip			*res, *last = NULL;
	int				 ipaddrblocksz, superfluous, warned = 0;
	int				 i, j, rc = 0;

	oder = d;
	if ((roa_asn1 = d2i_RouteOriginAttestation(NULL, &d, dsz)) == NULL) {
		warnx("%s: RFC 9582 section 4: failed to parse "
		    "RouteOriginAttestation", fn);
		goto out;
	}
	if (d != oder + dsz) {
		warnx("%s: %td bytes trailing garbage in eContent", fn,
		    oder + dsz - d);
		goto out;
	}

	if (!valid_econtent_version(fn, roa_asn1->version, 0))
		goto out;

	/*
	 * XXX: from here until the function end should be refactored
	 * to deduplicate similar code in ccr.c.
	 */

	if (!as_id_parse(roa_asn1->asid, &roa->asid)) {
		warnx("%s: RFC 9582 section 4.2: asID: "
		    "malformed AS identifier", fn);
		goto out;
	}

	ipaddrblocksz = sk_ROAIPAddressFamily_num(roa_asn1->ipAddrBlocks);
	if (ipaddrblocksz != 1 && ipaddrblocksz != 2) {
		warnx("%s: RFC 9582: unexpected number of ipAddrBlocks "
		    "(got %d, expected 1 or 2)", fn, ipaddrblocksz);
		goto out;
	}

	for (i = 0; i < ipaddrblocksz; i++) {
		addrfam = sk_ROAIPAddressFamily_value(roa_asn1->ipAddrBlocks,
		    i);
		addrs = addrfam->addresses;
		addrsz = sk_ROAIPAddress_num(addrs);

		if (!ip_addr_afi_parse(fn, addrfam->addressFamily, &afi)) {
			warnx("%s: RFC 9582 section 4.3: addressFamily: "
			    "invalid", fn);
			goto out;
		}

		switch (afi) {
		case AFI_IPV4:
			if (ipv4_seen++ > 0) {
				warnx("%s: RFC 9582 section 4.3.1: "
				    "IPv4 appears twice", fn);
				goto out;
			}
			if (ipv6_seen) {
				warnx("%s: RFC 9582 section 4.3.3.1: "
				    "IPv4 should precede IPv6", fn);
				roa->noncanonical = 1;
			}
			break;
		case AFI_IPV6:
			if (ipv6_seen++ > 0) {
				warnx("%s: RFC 9582 section 4.3.1: "
				    "IPv6 appears twice", fn);
				goto out;
			}
			break;
		}

		if (addrsz == 0) {
			warnx("%s: RFC 9582, section 4.3.1: "
			    "empty ROAIPAddressFamily", fn);
			goto out;
		}

		if (roa->num_ips + addrsz >= MAX_IP_SIZE) {
			warnx("%s: too many ROAIPAddress entries: limit %d",
			    fn, MAX_IP_SIZE);
			goto out;
		}
		roa->ips = recallocarray(roa->ips, roa->num_ips,
		    roa->num_ips + addrsz, sizeof(struct roa_ip));
		if (roa->ips == NULL)
			err(1, NULL);

		last = NULL;
		for (j = 0; j < addrsz; j++) {
			addr = sk_ROAIPAddress_value(addrs, j);

			if (!ip_addr_parse(addr->address, afi, fn, &ipaddr)) {
				warnx("%s: RFC 9582 section 4.3.2.1: address: "
				    "invalid IP address", fn);
				goto out;
			}
			maxlen = ipaddr.prefixlen;
			superfluous = 0;

			if (addr->maxLength != NULL) {
				if (!ASN1_INTEGER_get_uint64(&maxlen,
				    addr->maxLength)) {
					warnx("%s: RFC 9582 section 4.3.2.2: "
					    "ASN1_INTEGER_get_uint64 failed",
					    fn);
					goto out;
				}
				if (ipaddr.prefixlen > maxlen) {
					warnx("%s: prefixlen (%d) larger than "
					    "maxLength (%llu)", fn,
					    ipaddr.prefixlen,
					    (unsigned long long)maxlen);
					goto out;
				}
				if (maxlen > ((afi == AFI_IPV4) ? 32 : 128)) {
					warnx("%s: maxLength (%llu) too large",
					    fn, (unsigned long long)maxlen);
					goto out;
				}
				if (ipaddr.prefixlen == maxlen) {
					superfluous = 1;
					if (!warned && verbose > 1) {
						warnx("%s: superfluous "
						    "maxLength encoding", fn);
						warned = 1;
					}
				}
			}

			res = &roa->ips[roa->num_ips++];
			res->addr = ipaddr;
			res->afi = afi;
			res->maxlength = maxlen;
			res->superfluous = superfluous;

			if (last != NULL) {
				if (roa_ip_cmp(last, res) >= 0)
					roa->noncanonical = 1;
			}
			last = res;
		}
	}

	if (verbose && roa->noncanonical)
		warnx("%s: RFC 9582, 4.3.3: non-canonical address order", fn);

	rc = 1;
 out:
	RouteOriginAttestation_free(roa_asn1);
	return rc;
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
	size_t i;

	for (i = 0; i < roa->num_ips; i++) {
		char buf[64];
		uint8_t max[16];
		struct ip_addr *addr = &roa->ips[i].addr;
		size_t sz = (addr->prefixlen + 7) / 8;

		memset(max, 0xff, sizeof(max));
		memcpy(max, addr->addr, sz);
		if (sz > 0 && addr->prefixlen % 8 != 0)
			max[sz - 1] |= (1 << (8 - addr->prefixlen % 8)) - 1;

		if (ip_addr_check_covered(roa->ips[i].afi, addr->addr, max,
		    cert->ips, cert->num_ips) > 0)
			continue;

		ip_addr_print(addr, roa->ips[i].afi, buf, sizeof(buf));
		warnx("%s: RFC 9582: uncovered IP: %s", fn, buf);
		goto out;
	}

	roa->valid = 1;

 out:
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

	switch (a->afi) {
	case AFI_IPV4:
		rv = memcmp(&a->addr.addr, &b->addr.addr, 4);
		if (rv)
			return rv;
		break;
	case AFI_IPV6:
		rv = memcmp(&a->addr.addr, &b->addr.addr, 16);
		if (rv)
			return rv;
		break;
	default:
		break;
	}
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
