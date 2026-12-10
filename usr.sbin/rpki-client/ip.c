/*	$OpenBSD: ip.c,v 1.43 2026/12/10 20:06:24 tb Exp $ */
/*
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

#include <sys/socket.h>
#include <arpa/inet.h>

#include <assert.h>
#include <err.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

#include "bytestring.h"
#include "extern.h"
#include "rpki-der.h"

#define	PREFIX_SIZE(x)	(((x) + 7) / 8)

/*
 * Parse an IP address family.
 * This is defined in different places in the ROA/X509 standards, but
 * it's the same thing.
 * We prohibit all but IPv4 and IPv6, without SAFI.
 * Return zero on failure, non-zero on success.
 */
int
ip_addr_afi_parse(const char *fn, const ASN1_OCTET_STRING *astr, enum afi *afi)
{
	const unsigned char *buf;
	int len;
	uint16_t v;

	buf = ASN1_STRING_get0_data(astr);
	len = ASN1_STRING_length(astr);

	if (len == 3) {
		warnx("%s: SAFI not allowed", fn);
		return 0;
	}
	if (len != sizeof(v)) {
		warnx("%s: invalid AFI length, want 2, have %d", fn, len);
		return 0;
	}

	memcpy(&v, buf, sizeof(v));
	v = ntohs(v);

	/* Only accept IPv4 and IPv6 AFIs. */

	if (v != AFI_IPV4 && v != AFI_IPV6) {
		warnx("%s: only AFI for IPV4 (1) and IPV6 (2) allowed: "
		    "have %hd", fn, v);
		return 0;
	}

	*afi = v;
	return 1;
}

/*
 * See if a given IP prefix is covered by the IP prefixes or ranges
 * specified in the "ips" array.
 * This means that the IP prefix must be strictly within the ranges or
 * singletons given in the array.
 * Return 0 if we're inheriting from the issuer, >0 if we're covered,
 * or <0 if we're not covered.
 */
int
ip_addr_check_covered(enum afi afi,
    const unsigned char *min, const unsigned char *max,
    const struct cert_ip *ips, size_t num_ips)
{
	size_t	 i, sz = AFI_IPV4 == afi ? 4 : 16;

	for (i = 0; i < num_ips; i++) {
		if (ips[i].afi != afi)
			continue;
		if (ips[i].type == CERT_IP_INHERIT)
			return 0;
		if (memcmp(ips[i].min, min, sz) <= 0 &&
		    memcmp(ips[i].max, max, sz) >= 0)
			return 1;
	}

	return -1;
}

/*
 * Given a newly-parsed IP address or range "ip", make sure that "ip"
 * does not overlap with any addresses or ranges in the "ips" array.
 * This is defined by RFC 3779 section 2.2.3.6.
 * Returns zero on failure, non-zero on success.
 */
int
ip_addr_check_overlap(const struct cert_ip *ip, const char *fn,
    const struct cert_ip *ips, size_t num_ips, int quiet)
{
	size_t	 i, sz = ip->afi == AFI_IPV4 ? 4 : 16;
	int	 inherit_v4 = 0, inherit_v6 = 0;
	int	 has_v4 = 0, has_v6 = 0;

	/*
	 * FIXME: cache this by having a flag on the cert_ip, else we're
	 * going to need to do a lot of scanning for big allocations.
	 */

	for (i = 0; i < num_ips; i++)
		if (ips[i].type == CERT_IP_INHERIT) {
			if (ips[i].afi == AFI_IPV4)
				inherit_v4 = 1;
			else
				inherit_v6 = 1;
		} else {
			if (ips[i].afi == AFI_IPV4)
				has_v4 = 1;
			else
				has_v6 = 1;
		}

	/* Disallow multiple inheritance per type. */

	if ((inherit_v4 && ip->afi == AFI_IPV4) ||
	    (inherit_v6 && ip->afi == AFI_IPV6) ||
	    (has_v4 && ip->afi == AFI_IPV4 &&
	     ip->type == CERT_IP_INHERIT) ||
	    (has_v6 && ip->afi == AFI_IPV6 &&
	     ip->type == CERT_IP_INHERIT)) {
		if (!quiet) {
			warnx("%s: RFC 3779 section 2.2.3.5: "
			    "cannot have multiple inheritance or inheritance "
			    "and addresses of the same class", fn);
		}
		return 0;
	}

	/* Check our ranges. */

	for (i = 0; i < num_ips; i++) {
		if (ips[i].afi != ip->afi)
			continue;
		if (memcmp(ips[i].max, ip->min, sz) < 0 ||
		    memcmp(ips[i].min, ip->max, sz) > 0)
			continue;
		if (!quiet) {
			warnx("%s: RFC 3779 section 2.2.3.5: "
			    "cannot have overlapping IP addresses", fn);
			ip_warn(fn, "certificate IP", ip);
			ip_warn(fn, "offending IP", &ips[i]);
		}
		return 0;
	}

	return 1;
}

/*
 * Parse an IP address, RFC 3779, 2.2.3.8.
 * Return zero on failure, non-zero on success.
 */
int
ip_addr_parse(const ASN1_BIT_STRING *abs,
    enum afi afi, const char *fn, struct ip_addr *addr)
{
	const unsigned char *data;
	size_t length;
	int unused = 0;

	data = ASN1_STRING_get0_data(abs);

	if (!ASN1_BIT_STRING_get_length(abs, &length, &unused)) {
		warnx("%s: invalid bit string in IP address", fn);
		return 0;
	}

	if (length == 0 && unused != 0) {
		warnx("%s: RFC 3779 section 2.2.3.8: "
		    "unused bit count must be zero if length is zero", fn);
		return 0;
	}

	/*
	 * Check that the unused bits are set to zero.
	 * If we don't do this, stray bits will corrupt our composition
	 * of the [minimum] address ranges.
	 */

	if (length != 0 && (data[length - 1] & ((1 << unused) - 1))) {
		warnx("%s: RFC 3779 section 2.2.3.8: "
		    "unused bits must be set to zero", fn);
		return 0;
	}

	/* Limit possible sizes of addresses. */

	if ((afi == AFI_IPV4 && length > 4) ||
	    (afi == AFI_IPV6 && length > 16)) {
		warnx("%s: RFC 3779 section 2.2.3.8: "
		    "IP address too long", fn);
		return 0;
	}

	memset(addr, 0, sizeof(struct ip_addr));
	addr->prefixlen = length * 8 - unused;
	memcpy(addr->addr, data, length);
	return 1;
}

/*
 * Convert a ip_addr into a NUL-terminated CIDR notation string
 * conforming to RFC 4632 or 4291.
 * The size of the buffer must be at least 64 (inclusive).
 */
void
ip_addr_print(const struct ip_addr *addr,
    enum afi afi, char *buf, size_t bufsz)
{
	char ipbuf[INET6_ADDRSTRLEN];
	int ret, af;

	switch (afi) {
	case AFI_IPV4:
		af = AF_INET;
		break;
	case AFI_IPV6:
		af = AF_INET6;
		break;
	default:
		errx(1, "unsupported address family identifier");
	}

	if (inet_ntop(af, addr->addr, ipbuf, sizeof(ipbuf)) == NULL)
		err(1, "inet_ntop");
	ret = snprintf(buf, bufsz, "%s/%hhu", ipbuf, addr->prefixlen);
	if (ret < 0 || (size_t)ret >= bufsz)
		err(1, "malformed IP address");
}

/*
 * Convert a ip_addr into a NUL-terminated range notation string.
 * The size of the buffer must be at least 95 (inclusive).
 */
static void
ip_addr_range_print(const struct ip_addr_range *range,
    enum afi afi, char *buf, size_t bufsz)
{
	struct cert_ip ip;
	char min[INET6_ADDRSTRLEN], max[INET6_ADDRSTRLEN];
	int ret, af;

	switch (afi) {
	case AFI_IPV4:
		af = AF_INET;
		break;
	case AFI_IPV6:
		af = AF_INET6;
		break;
	default:
		errx(1, "unsupported address family identifier");
	}

	memset(&ip, 0, sizeof(ip));

	ip.afi = afi;
	ip.type = CERT_IP_RANGE;
	ip.range = *range;
	if (!ip_cert_compose_ranges(&ip))
		errx(1, "failed to compose ranges");

	if (inet_ntop(af, ip.min, min, sizeof(min)) == NULL)
		err(1, "inet_ntop");
	if (inet_ntop(af, ip.max, max, sizeof(max)) == NULL)
		err(1, "inet_ntop");

	ret = snprintf(buf, bufsz, "%s--%s", min, max);
	if (ret < 0 || (size_t)ret >= bufsz)
		err(1, "malformed IP address");
}

/*
 * Given the addresses (range or IP) in cert_ip, fill in the "min" and
 * "max" fields with the minimum and maximum possible IP addresses given
 * those ranges (or singleton prefixed range).
 * This does nothing if CERT_IP_INHERIT.
 * Returns zero on failure (misordered ranges), non-zero on success.
 */
int
ip_cert_compose_ranges(struct cert_ip *p)
{
	size_t sz;

	switch (p->type) {
	case CERT_IP_ADDR:
		sz = PREFIX_SIZE(p->ip.prefixlen);
		memset(p->min, 0x0, sizeof(p->min));
		memcpy(p->min, p->ip.addr, sz);
		memset(p->max, 0xff, sizeof(p->max));
		memcpy(p->max, p->ip.addr, sz);
		if (sz > 0 && p->ip.prefixlen % 8 != 0)
			p->max[sz - 1] |= (1 << (8 - p->ip.prefixlen % 8)) - 1;
		break;
	case CERT_IP_RANGE:
		memset(p->min, 0x0, sizeof(p->min));
		sz = PREFIX_SIZE(p->range.min.prefixlen);
		memcpy(p->min, p->range.min.addr, sz);
		memset(p->max, 0xff, sizeof(p->max));
		sz = PREFIX_SIZE(p->range.max.prefixlen);
		memcpy(p->max, p->range.max.addr, sz);
		if (sz > 0 && p->range.max.prefixlen % 8 != 0)
			p->max[sz - 1] |=
			    (1 << (8 - p->range.max.prefixlen % 8)) - 1;
		break;
	default:
		return 1;
	}

	sz = p->afi == AFI_IPV4 ? 4 : 16;
	return memcmp(p->min, p->max, sz) <= 0;
}

void
ip_warn(const char *fn, const char *msg, const struct cert_ip *ip)
{
	char buf[128];

	switch (ip->type) {
	case CERT_IP_ADDR:
		ip_addr_print(&ip->ip, ip->afi, buf, sizeof(buf));
		warnx("%s: %s: %s", fn, msg, buf);
		break;
	case CERT_IP_RANGE:
		ip_addr_range_print(&ip->range, ip->afi, buf, sizeof(buf));
		warnx("%s: %s: %s", fn, msg, buf);
		break;
	case CERT_IP_INHERIT:
		warnx("%s: %s: IP (inherit)", fn, msg);
		break;
	default:
		warnx("%s: corrupt cert", fn);
		break;
	}
}

/*
 * Append an IP address structure to our list of results, ensuring there is
 * at most one inheritance marker per AFI and no overlapping ranges.
 */
static int
append_ip(const char *fn, struct cert_ip *ips, size_t *num_ips,
    const struct cert_ip *ip)
{
	if (!ip_addr_check_overlap(ip, fn, ips, *num_ips, 0))
		return 0;
	ips[(*num_ips)++] = *ip;
	return 1;
}

/*
 * Construct a RFC 3779 2.2.3.8 range from its bit string.
 * Returns zero on failure, non-zero on success.
 */
int
sbgp_addr(const char *fn, struct cert_ip *ips, size_t *num_ips, enum afi afi,
    const ASN1_BIT_STRING *bs)
{
	struct cert_ip ip;

	memset(&ip, 0, sizeof(struct cert_ip));

	ip.afi = afi;
	ip.type = CERT_IP_ADDR;

	if (!ip_addr_parse(bs, afi, fn, &ip.ip)) {
		warnx("%s: RFC 3779 section 2.2.3.8: IPAddress: "
		    "invalid IP address", fn);
		return 0;
	}

	if (!ip_cert_compose_ranges(&ip)) {
		warnx("%s: RFC 3779 section 2.2.3.8: IPAddress: "
		    "IP address range reversed", fn);
		return 0;
	}

	return append_ip(fn, ips, num_ips, &ip);
}

/*
 * Parse RFC 3779 2.2.3.9 range of addresses.
 * Returns zero on failure, non-zero on success.
 */
int
sbgp_addr_range(const char *fn, struct cert_ip *ips, size_t *num_ips,
    enum afi afi, const IPAddressRange *range)
{
	struct cert_ip ip;

	memset(&ip, 0, sizeof(struct cert_ip));

	ip.afi = afi;
	ip.type = CERT_IP_RANGE;

	if (!ip_addr_parse(range->min, afi, fn, &ip.range.min)) {
		warnx("%s: RFC 3779 section 2.2.3.9: IPAddressRange: "
		    "invalid IP address", fn);
		return 0;
	}

	if (!ip_addr_parse(range->max, afi, fn, &ip.range.max)) {
		warnx("%s: RFC 3779 section 2.2.3.9: IPAddressRange: "
		    "invalid IP address", fn);
		return 0;
	}

	if (!ip_cert_compose_ranges(&ip)) {
		warnx("%s: RFC 3779 section 2.2.3.9: IPAddressRange: "
		    "IP address range reversed", fn);
		return 0;
	}

	return append_ip(fn, ips, num_ips, &ip);
}

static int
sbgp_addr_inherit(const char *fn, struct cert_ip *ips, size_t *num_ips,
    enum afi afi)
{
	struct cert_ip ip;

	memset(&ip, 0, sizeof(struct cert_ip));

	ip.afi = afi;
	ip.type = CERT_IP_INHERIT;

	return append_ip(fn, ips, num_ips, &ip);
}

int
sbgp_parse_ipaddrblocks(const char *fn, const IPAddrBlocks *addrs,
    struct cert_ip **out_ips, size_t *out_num_ips)
{
	const IPAddressFamily *af;
	const IPAddressOrRanges *aors;
	const IPAddressOrRange *aor;
	enum afi afi;
	struct cert_ip *ips = NULL;
	size_t num_ips = 0, num;
	int ipv4_seen = 0, ipv6_seen = 0;
	int i, j, addrsz;

	assert(*out_ips == NULL && *out_num_ips == 0);

	addrsz = sk_IPAddressFamily_num(addrs);
	if (addrsz != 1 && addrsz != 2) {
		warnx("%s: RFC 6487 section 4.8.10: unexpected number of "
		    "ipAddrBlocks (got %d, expected 1 or 2)", fn, addrsz);
		goto out;
	}

	for (i = 0; i < addrsz; i++) {
		af = sk_IPAddressFamily_value(addrs, i);

		switch (af->ipAddressChoice->type) {
		case IPAddressChoice_inherit:
			aors = NULL;
			num = num_ips + 1;
			break;
		case IPAddressChoice_addressesOrRanges:
			aors = af->ipAddressChoice->u.addressesOrRanges;
			num = num_ips + sk_IPAddressOrRange_num(aors);
			break;
		default:
			warnx("%s: RFC 3779: IPAddressChoice: unknown type %d",
			    fn, af->ipAddressChoice->type);
			goto out;
		}
		if (num == num_ips) {
			warnx("%s: RFC 6487 section 4.8.10: "
			    "empty ipAddressesOrRanges", fn);
			goto out;
		}

		if (num >= MAX_IP_SIZE)
			goto out;
		ips = recallocarray(ips, num_ips, num, sizeof(struct cert_ip));
		if (ips == NULL)
			err(1, NULL);

		if (!ip_addr_afi_parse(fn, af->addressFamily, &afi)) {
			warnx("%s: RFC 3779: invalid AFI", fn);
			goto out;
		}

		switch (afi) {
		case AFI_IPV4:
			if (ipv6_seen) {
				warnx("%s: RFC 3779 section 2.2.3.3: "
				    "IPv6 must not precede IPv4", fn);
				goto out;
			}
			if (ipv4_seen++ > 0) {
				warnx("%s: RFC 6487 section 4.8.10: "
				    "IPv4 appears twice", fn);
				goto out;
			}
			break;
		case AFI_IPV6:
			if (ipv6_seen++ > 0) {
				warnx("%s: RFC 6487 section 4.8.10: "
				    "IPv6 appears twice", fn);
				goto out;
			}
			break;
		}

		if (aors == NULL) {
			if (!sbgp_addr_inherit(fn, ips, &num_ips, afi))
				goto out;
			continue;
		}

		for (j = 0; j < sk_IPAddressOrRange_num(aors); j++) {
			aor = sk_IPAddressOrRange_value(aors, j);
			switch (aor->type) {
			case IPAddressOrRange_addressPrefix:
				if (!sbgp_addr(fn, ips, &num_ips, afi,
				    aor->u.addressPrefix))
					goto out;
				break;
			case IPAddressOrRange_addressRange:
				if (!sbgp_addr_range(fn, ips, &num_ips, afi,
				    aor->u.addressRange))
					goto out;
				break;
			default:
				warnx("%s: RFC 3779: IPAddressOrRange: "
				    "unknown type %d", fn, aor->type);
				goto out;
			}
		}
	}

	*out_ips = ips;
	*out_num_ips = num_ips;

	return 1;

 out:
	free(ips);

	return 0;
}

static const uint8_t iana_afi_ipv4[] = {
	0x00, 0x01,
};

static const uint8_t iana_afi_ipv6[] = {
	0x00, 0x02,
};

static int
ip_parse_afi(CBS *cbs, enum afi *out_afi)
{
	if (CBS_mem_equal(cbs, iana_afi_ipv4, sizeof(iana_afi_ipv4))) {
		*out_afi = AFI_IPV4;
		return 1;
	}
	if (CBS_mem_equal(cbs, iana_afi_ipv6, sizeof(iana_afi_ipv6))) {
		*out_afi = AFI_IPV6;
		return 1;
	}
	return 0;
}

static int
ip_parse_inherit(const char *fn, CBS *addr, enum afi afi, struct cert_ip *ips,
    size_t count)
{
	CBS value;
	struct cert_ip *ip;

	if (!CBS_get_asn1(addr, &value, CBS_ASN1_NULL) ||
	    CBS_len(&value) > 0) {
		warnx("%s: RFC 3779, 2.3.3.5: malformed inherit element", fn);
		return 0;
	}
	if (CBS_len(addr) > 0) {
		warnx("%s: RFC 3779, 2.3.3.5: trailing garbage in inherit "
		    "element ", fn);
		return 0;
	}

	assert(count == 1);

	ip = &ips[0];
	ip->afi = afi;
	ip->type = CERT_IP_INHERIT;

	return 1;
}

static const uint8_t max_ip_addr[] = {
	0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff,
	0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff,
};

/*
 * If count > 0, compare last = &ips[count - 1] with ip = &ips[count]. Ensure
 * there is a gap between them by checking that ip->min > last->max + 1.
 */
static int
ip_addr_allowed(struct cert_ip *ips, size_t count)
{
	const struct cert_ip *last, *ip;
	uint8_t gap[16];
	int i, length;

	if (count == 0)
		return 1;

	last = &ips[count - 1];
	ip = &ips[count];

	length = ip->afi == AFI_IPV4 ? 4 : 16;

	/* There is no gap after the maximum possible address. */
	if (memcmp(last->max, max_ip_addr, length) == 0)
		return 0;

	memcpy(gap, last->max, length);
	for (i = length - 1; i >= 0; i--) {
		if (++gap[i] != 0)
			break;
	}

	return memcmp(ip->min, gap, length) > 0;
}

static int
ip_parse_addr(const char *fn, CBS *addr, enum afi afi, struct cert_ip *ips,
    size_t count)
{
	CBS val;
	struct cert_ip *ip;
	struct ip_addr *prefix;
	size_t length, sz;
	uint8_t unused, last;

	if (!CBS_get_asn1(addr, &val, CBS_ASN1_BITSTRING)) {
		warnx("%s: RFC 3779, section 2.3.3: malformed IP Prefix", fn);
		return 0;
	}

	/*
	 * In the RFC 3779 encoding, the prefix length is the same as the bit
	 * length of the BIT STRING (see section 2.1.2). cbs_get_unused_bits()
	 * ensures the DER encoding is correct. On success the bit length is
	 * CBS_len(&val) * 8 - unused, where unused is between 0 and 7.
	 */
	if (!cbs_get_unused_bits(&val, &unused)) {
		warnx("%s: RFC 3779, section 2.3.3: incorrect unused bits", fn);
		return 0;
	}

	length = afi == AFI_IPV4 ? 4 : 16;
	if (CBS_len(&val) > length) {
		warnx("%s: RFC 3779, section 2.2.3.8: IP prefix too long", fn);
		return 0;
	}

	ip = &ips[count];

	ip->afi = afi;
	ip->type = CERT_IP_ADDR;

	/* XXX - remove */
	prefix = &ip->ip;
	if (!CBS_write_bytes(&val, prefix->addr, sizeof(prefix->addr), NULL)) {
		warnx("%s: RFC 3779, section 2.2.3.8: failed to write prefix",
		    fn);
		return 0;
	}
	prefix->prefixlen = CBS_len(&val) * 8 - unused;

	/*
	 * Expand the prefix in val into ip->min and ip->max.
	 * ip->min is simply a copy of the prefix, zero padded to full length.
	 * ip->max has all bits that aren't covered by the BIT STRING set to 1.
	 */

	if (!CBS_write_bytes(&val, ip->min, sizeof(ip->min), NULL)) {
		warnx("%s: RFC 3779, section 2.2.3.8: failed to write min", fn);
		return 0;
	}

	/*
	 * If val is empty, cbs_get_unused_bits() has ensured that unused == 0
	 * and we thus have 0/0 or ::/0.
	 */
	if (CBS_len(&val) == 0) {
		memset(ip->max, 0xff, length);
		goto check;
	}

	/*
	 * The last octet in val may have unused bits which we need to set to 1
	 * in max. Remove that octet from val so we can combine it with as many
	 * ones as needed.
	 */
	if (!CBS_get_last_u8(&val, &last)) {
		warnx("%s: RFC 3779, section 2.3.3.8: failed to decode prefix",
		    fn);
		return 0;
	}

	/* Write out the full octets remaining in val (if any). */
	if (!CBS_write_bytes(&val, ip->max, sizeof(ip->max), &sz)) {
		warnx("%s: RFC 3779, section 2.2.3.8: failed to write max", fn);
		return 0;
	}

	assert(sz < length);
	ip->max[sz++] = last | ((1 << unused) - 1);

	for (; sz < length; sz++)
		ip->max[sz] = 0xff;

 check:

	if (!ip_addr_allowed(ips, count)) {
		warnx("%s: RFC 3779, section 2.2.3.6: IP addresses not ordered",
		    fn);
		return 0;
	}

	return 1;
}

static int
ip_parse_range(const char *fn, CBS *cbs, enum afi afi, struct cert_ip *ips,
    size_t count)
{
	CBS range, min, max;
	struct cert_ip *ip;
	struct ip_addr *rmin, *rmax;
	size_t length, sz;
	uint8_t unused_min, unused_max, last;

	/* RFC 3779, 2.2.3: an addressRange is a SEQUENCE of two BIT STRINGs. */
	if (!CBS_get_asn1(cbs, &range, CBS_ASN1_SEQUENCE)) {
		warnx("%s: RFC 3779, 2.2.3.9: malformed addressRange", fn);
		return 0;
	}
	if (!CBS_get_asn1(&range, &min, CBS_ASN1_BITSTRING)) {
		warnx("%s: RFC 3779, 2.2.3.9: malformed addressRange min", fn);
		return 0;
	}
	if (!CBS_get_asn1(&range, &max, CBS_ASN1_BITSTRING)) {
		warnx("%s: RFC 3779, 2.2.3.9: malformed addressRange max", fn);
		return 0;
	}
	if (CBS_len(&range) > 0) {
		warnx("%s: RFC 3779, 2.2.3.9: trailing garbage in "
		    "addressRange", fn);
		return 0;
	}

	if (!cbs_get_unused_bits(&min, &unused_min)) {
		warnx("%s: RFC 3779, section 2.3.3.9: incorrect unused bits"
		    "in min", fn);
		return 0;
	}
	if (!cbs_get_unused_bits(&max, &unused_max)) {
		warnx("%s: RFC 3779, section 2.3.3.9: incorrect unused bits"
		    "in max", fn);
		return 0;
	}

	length = afi == AFI_IPV4 ? 4 : 16;
	if (CBS_len(&min) > length || CBS_len(&max) > length) {
		warnx("%s: RFC 3779, section 2.3.3.9: IP min/max too long", fn);
		return 0;
	}

	if (CBS_peek_last_u8(&min, &last)) {
		if ((last & (1 << unused_min)) == 0) {
			warnx("%s: RFC 3779, 2.3.3.9: not all zero bits "
			    "removed from min", fn);
			return 0;
		}
	}
	if (CBS_peek_last_u8(&max, &last)) {
		if ((last & (1 << unused_max)) != 0) {
			warnx("%s: RFC 3779, 2.3.3.9: not all one bits "
			    "removed from max", fn);
			return 0;
		}
	}

	ip = &ips[count];
	ip->afi = afi;
	ip->type = CERT_IP_RANGE;

	/* XXX - remove */
	rmin = &ip->range.min;
	rmin->prefixlen = CBS_len(&min) * 8 - unused_min;
	if (!CBS_write_bytes(&min, rmin->addr, sizeof(rmin->addr), NULL)) {
		warnx("%s: RFC 3779, section 2.3.3.9: failed to write min", fn);
		return 0;
	}

	/* XXX - remove */
	rmax = &ip->range.max;
	rmax->prefixlen = CBS_len(&min) * 8 - unused_max;
	if (!CBS_write_bytes(&max, rmax->addr, sizeof(rmax->addr), NULL)) {
		warnx("%s: RFC 3779, section 2.3.3.9: failed to write max", fn);
		return 0;
	}

	/*
	 * The min bit string needs to be padded with 0 to full length, so just
	 * write it out. The max bit string needs padding with ones like in the
	 * prefix case.  XXX - deduplicate with ip_parse_addr().
	 */

	if (!CBS_write_bytes(&min, ip->min, sizeof(ip->min), NULL)) {
		warnx("%s: RFC 3779, section 2.3.3.9: failed to write min", fn);
		return 0;
	}

	/* If max is empty, the upper bound is all ones. */
	if (CBS_len(&max) == 0) {
		memset(ip->max, 0xff, length);
		goto check;
	}

	if (!CBS_get_last_u8(&max, &last)) {
		warnx("%s: RFC 3779, section 2.3.3.8: failed to decode max",
		    fn);
		return 0;
	}

	if (!CBS_write_bytes(&max, ip->max, sizeof(ip->max), &sz)) {
		warnx("%s: RFC 3779, section 2.2.3.8: failed to write max", fn);
		return 0;
	}

	assert(sz < length);
	ip->max[sz++] = last | ((1 << unused_max) - 1);

	for (; sz < length; sz++)
		ip->max[sz] = 0xff;

 check:
	/* XXX - check that range is not a prefix. */

	if (memcmp(ip->min, ip->max, length) >= 0) {
		warnx("%s: RFC 3779, section 2.2.3.9: inverted range", fn);
		return 0;
	}

	if (!ip_addr_allowed(ips, count)) {
		warnx("%s: RFC 3779, section 2.2.3.6: IP addresses not ordered",
		    fn);
		return 0;
	}

	return 1;
}

/*
 * IPAddressFamily     ::= SEQUENCE {    -- AFI & optional SAFI --
 *    addressFamily        OCTET STRING (SIZE (2..3)),
 *    ipAddressChoice      IPAddressChoice }
 */
static int
ip_get_addresses(const char *fn, CBS *af, enum afi *out_afi, CBS *out_addrs,
    size_t *out_num_addrs)
{
	CBS afi, addrs, aors;
	size_t num;
	unsigned int tag;

	if (!CBS_get_asn1(af, &afi, CBS_ASN1_OCTETSTRING)) {
		warnx("%s: RFC 3779, section 2.2.3: addressFamily not OCTET "
		    "STRING", fn);
		return 0;
	}
	if (!ip_parse_afi(&afi, out_afi)) {
		warnx("%s: RFC 6487, section 4.8.10: unsupported AFI", fn);
		return 0;
	}

	/*
	 * IPAddressChoice     ::= CHOICE {
	 *    inherit              NULL, -- inherit from issuer --
	 *    addressesOrRanges    SEQUENCE OF IPAddressOrRange }
	 */
	if (!CBS_get_any_asn1_element(af, &addrs, &tag, NULL)) {
		warnx("%s: RFC 3779, section 2.2.3: malformed IPAddressChoice",
		    fn);
		return 0;
	}
	if (CBS_len(af) > 0) {
		warnx("%s: RFC 3779, section 2.2.3: trailing garbage in "
		    "IPAddressChoice", fn);
		return 0;
	}

	if (tag == CBS_ASN1_NULL) {
		CBS_dup(&addrs, out_addrs);
		*out_num_addrs = 1;
		return 1;
	}
	if (tag != CBS_ASN1_SEQUENCE) {
		warnx("%s: RFC 3779, section 2.2.3: malformed IPAddressChoice",
		    fn);
		return 0;
	}

	CBS_dup(&addrs, out_addrs);

	if (!CBS_get_asn1(&addrs, &aors, CBS_ASN1_SEQUENCE)) {
		warnx("%s: RFC 3779, section 2.2.3.6: "
		    "malformed addressesOrRanges", fn);
		return 0;
	}

	num = 0;
	while (CBS_len(&aors) > 0) {
		if (++num >= MAX_IP_SIZE) {
			warnx("%s: too many IP address entries: limit %d",
			    fn, MAX_IP_SIZE);
			return 0;
		}

		/* IPAddressOrRange is a CHOICE of a BIT STRING or a SEQUENCE */
		if (!CBS_get_any_asn1_element(&aors, NULL, &tag, NULL)) {
			warnx("%s: RFC 3779, section 2.2.3.6: "
			    "malformed IPAddressOrRange", fn);
			return 0;
		}
		if (tag != CBS_ASN1_BITSTRING && tag != CBS_ASN1_SEQUENCE) {
			warnx("%s: RFC 3779, section 2.2.3.6: "
			    "malformed IPAddressOrRange", fn);
			return 0;
		}
	}

	if (num == 0) {
		warnx("%s: RFC 6487, section 4.8.10: empty addressesOrRanges",
		    fn);
		return 0;
	}

	*out_num_addrs = num;

	return 1;
}

static int
ip_parse_addresses(const char *fn, CBS *cbs, enum afi afi, struct cert_ip *ips,
    size_t num)
{
	CBS aors;
	size_t count;
	unsigned int tag;

	if (num == 0)
		return 1;

	if (CBS_peek_asn1_tag(cbs, CBS_ASN1_NULL))
		return ip_parse_inherit(fn, cbs, afi, ips, num);

	if (!CBS_get_asn1(cbs, &aors, CBS_ASN1_SEQUENCE)) {
		warnx("%s: RFC 3779, section 2.2.3.6: "
		    "malformed addressesOrRanges", fn);
		return 0;
	}

	count = 0;
	while (CBS_len(&aors) > 0) {
		CBS aor;

		if (!CBS_get_any_asn1_element(&aors, &aor, &tag, NULL)) {
			warnx("%s: RFC 3779, 2.2.3: malformed IPAddressOrRange",
			    fn);
			return 0;
		}

		assert(count < num);
		assert(tag == CBS_ASN1_BITSTRING || tag == CBS_ASN1_SEQUENCE);

		if (tag == CBS_ASN1_BITSTRING) {
			if (!ip_parse_addr(fn, &aor, afi, ips, count))
				return 0;
		} else if (CBS_ASN1_SEQUENCE) {
			if (!ip_parse_range(fn, &aor, afi, ips, count))
				return 0;
		}

		count++;
	}

	assert(count == num);

	return 1;
}

int
ip_addrblocks_parse(const char *fn, const uint8_t *der, size_t len,
    struct cert_ip **out_ips, size_t *out_num_ips)
{
	CBS cbs, child, ipv4, ipv6;
	struct cert_ip *ips = NULL;
	size_t num_ipv4 = 0, num_ipv6 = 0;
	int rc = 0;

	assert(*out_ips == NULL && *out_num_ips == 0);

	CBS_init(&cbs, der, len);

	/*
	 * RFC 3779, section 2.2.3:
	 *
	 * IPAddrBlocks        ::= SEQUENCE OF IPAddressFamily
	 */
	if (!CBS_get_asn1(&cbs, &child, CBS_ASN1_SEQUENCE)) {
		warnx("%s: RFC 3779, section 2.2.3: malformed IPAddrBlocks",
		    fn);
		goto out;
	}

	/*
	 * Per RFC 6487, 4.8.10, we MUST have IPv4 and/or IPv6, nothing else.
	 * RFC 3779 2.2.3.3 requires that IPv4 precedes IPv6.
	 */
	while (CBS_len(&child) > 0) {
		CBS af, addrs;
		size_t num_addrs;
		enum afi afi;

		if (!CBS_get_asn1(&child, &af, CBS_ASN1_SEQUENCE)) {
			warnx("%s: RFC 3779, section 2.2.3, malformed "
			    "IPAddressFamily", fn);
			goto out;
		}
		if (!ip_get_addresses(fn, &af, &afi, &addrs, &num_addrs))
			goto out;

		assert(afi == AFI_IPV4 || afi == AFI_IPV6);
		assert(num_addrs > 0);

		if (afi == AFI_IPV4) {
			if (num_ipv6 > 0) {
				warnx("%s: RFC 3779 section 2.2.3.3: "
				    "IPv6 must not precede IPv4", fn);
				goto out;
			}
			if (num_ipv4 > 0) {
				warnx("%s: RFC 3779 section 2.2.3.3: "
				    "IPv4 appears twice", fn);
				goto out;
			}

			CBS_dup(&addrs, &ipv4);
			num_ipv4 = num_addrs;
		} else {
			if (num_ipv6 > 0) {
				warnx("%s: RFC 6487 section 2.2.3.3: "
				    "IPv6 appears twice", fn);
				goto out;
			}

			CBS_dup(&addrs, &ipv6);
			num_ipv6 = num_addrs;
		}
	}

	if (num_ipv4 + num_ipv6 == 0) {
		warnx("%s: empty IPAddrBlocks", fn);
		goto out;
	}

	if (num_ipv4 + num_ipv6 >= MAX_IP_SIZE) {
		warnx("%s: too many IP address entries: limit %d",
		    fn, MAX_IP_SIZE);
		goto out;
	}

	if ((ips = calloc(num_ipv4 + num_ipv6, sizeof(ips[0]))) == NULL)
		err(1, NULL);

	if (!ip_parse_addresses(fn, &ipv4, AFI_IPV4, &ips[0], num_ipv4))
		goto out;
	if (!ip_parse_addresses(fn, &ipv6, AFI_IPV6, &ips[num_ipv4], num_ipv6))
		goto out;

	*out_ips = ips;
	ips = NULL;
	*out_num_ips = num_ipv4 + num_ipv6;

	rc = 1;

 out:
	free(ips);

	return rc;
}
