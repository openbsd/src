/*	$OpenBSD: as.c,v 1.20 2026/12/07 09:47:26 tb Exp $ */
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

#include <assert.h>
#include <err.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

#include "bytestring.h"
#include "extern.h"
#include "rpki-der.h"

/* Parse a uint32_t AS identifier from an ASN1_INTEGER. */
int
as_id_parse(const ASN1_INTEGER *v, uint32_t *out)
{
	uint64_t res = 0;

	if (!ASN1_INTEGER_get_uint64(&res, v))
		return 0;
	if (res > UINT32_MAX)
		return 0;
	*out = res;
	return 1;
}

/*
 * Given a newly-parsed AS number or range "as", make sure that "as" does
 * not overlap with any other numbers or ranges in the "ases" array.
 * This is defined by RFC 3779 section 3.2.3.4.
 * Returns zero on failure, non-zero on success.
 */
int
as_check_overlap(const struct cert_as *as, const char *fn,
    const struct cert_as *ases, size_t num_ases, int quiet)
{
	size_t	 i;

	/* We can have only one inheritance statement. */

	if (num_ases &&
	    (as->type == CERT_AS_INHERIT || ases[0].type == CERT_AS_INHERIT)) {
		if (!quiet) {
			warnx("%s: RFC 3779 section 3.2.3.3: "
			    "cannot have inheritance and multiple ASnum or "
			    "multiple inheritance", fn);
		}
		return 0;
	}

	/* Now check for overlaps between singletons/ranges. */

	for (i = 0; i < num_ases; i++) {
		switch (ases[i].type) {
		case CERT_AS_ID:
			switch (as->type) {
			case CERT_AS_ID:
				if (as->id != ases[i].id)
					continue;
				break;
			case CERT_AS_RANGE:
				if (as->range.min > ases[i].id ||
				    as->range.max < ases[i].id)
					continue;
				break;
			default:
				abort();
			}
			break;
		case CERT_AS_RANGE:
			switch (as->type) {
			case CERT_AS_ID:
				if (ases[i].range.min > as->id ||
				    ases[i].range.max < as->id)
					continue;
				break;
			case CERT_AS_RANGE:
				if (as->range.max < ases[i].range.min ||
				    as->range.min > ases[i].range.max)
					continue;
				break;
			default:
				abort();
			}
			break;
		default:
			abort();
		}
		if (!quiet) {
			warnx("%s: RFC 3779 section 3.2.3.4: "
			    "cannot have overlapping ASnum", fn);
		}
		return 0;
	}

	return 1;
}

/*
 * See if a given AS range (which may be the same number, in the case of
 * singleton AS identifiers) is covered by the AS numbers or ranges
 * specified in the "ases" array.
 * Return <0 if there is no cover, 0 if we're inheriting, >0 if there is.
 */
int
as_check_covered(uint32_t min, uint32_t max,
    const struct cert_as *ases, size_t num_ases)
{
	size_t	 i;
	uint32_t amin, amax;

	for (i = 0; i < num_ases; i++) {
		if (ases[i].type == CERT_AS_INHERIT)
			return 0;
		amin = ases[i].type == CERT_AS_RANGE ?
		    ases[i].range.min : ases[i].id;
		amax = ases[i].type == CERT_AS_RANGE ?
		    ases[i].range.max : ases[i].id;
		if (min >= amin && max <= amax)
			return 1;
	}

	return -1;
}

void
as_warn(const char *fn, const char *msg, const struct cert_as *as)
{
	switch (as->type) {
	case CERT_AS_ID:
		warnx("%s: %s: AS %u", fn, msg, as->id);
		break;
	case CERT_AS_RANGE:
		warnx("%s: %s: AS range %u--%u", fn, msg, as->range.min,
		    as->range.max);
		break;
	case CERT_AS_INHERIT:
		warnx("%s: %s: AS (inherit)", fn, msg);
		break;
	default:
		warnx("%s: corrupt cert", fn);
		break;
	}
}

/*
 * Append an AS identifier structure to our list of results.
 * Makes sure that the identifiers do not overlap or improperly inherit
 * as defined by RFC 3779 section 3.3.
 */
static int
append_as(const char *fn, struct cert_as *ases, size_t *num_ases,
    const struct cert_as *as)
{
	if (!as_check_overlap(as, fn, ases, *num_ases, 0))
		return 0;
	ases[(*num_ases)++] = *as;
	return 1;
}

/*
 * Parse a range of AS identifiers as in 3.2.3.8.
 * Returns zero on failure, non-zero on success.
 */
int
sbgp_as_range(const char *fn, struct cert_as *ases, size_t *num_ases,
    const ASRange *range)
{
	struct cert_as as;

	memset(&as, 0, sizeof(struct cert_as));
	as.type = CERT_AS_RANGE;

	if (!as_id_parse(range->min, &as.range.min)) {
		warnx("%s: RFC 3779 section 3.2.3.8 (via RFC 1930): "
		    "malformed AS identifier", fn);
		return 0;
	}

	if (!as_id_parse(range->max, &as.range.max)) {
		warnx("%s: RFC 3779 section 3.2.3.8 (via RFC 1930): "
		    "malformed AS identifier", fn);
		return 0;
	}

	if (as.range.max == as.range.min) {
		warnx("%s: RFC 3379 section 3.2.3.8: ASRange: "
		    "range is singular", fn);
		return 0;
	} else if (as.range.max < as.range.min) {
		warnx("%s: RFC 3379 section 3.2.3.8: ASRange: "
		    "range is out of order", fn);
		return 0;
	}

	return append_as(fn, ases, num_ases, &as);
}

/*
 * Parse an entire 3.2.3.10 integer type.
 */
int
sbgp_as_id(const char *fn, struct cert_as *ases, size_t *num_ases,
    const ASN1_INTEGER *i)
{
	struct cert_as as;

	memset(&as, 0, sizeof(struct cert_as));
	as.type = CERT_AS_ID;

	if (!as_id_parse(i, &as.id)) {
		warnx("%s: RFC 3779 section 3.2.3.10 (via RFC 1930): "
		    "malformed AS identifier", fn);
		return 0;
	}
	if (as.id == 0) {
		warnx("%s: RFC 3779 section 3.2.3.10 (via RFC 1930): "
		    "AS identifier zero is reserved", fn);
		return 0;
	}

	return append_as(fn, ases, num_ases, &as);
}

static int
as_parse_inherit(const char *fn, CBS *asnum, struct cert_as **out_ases,
    size_t *num)
{
	CBS value;
	struct cert_as *as;

	if (!CBS_get_asn1(asnum, &value, CBS_ASN1_NULL) ||
	    CBS_len(&value) > 0) {
		warnx("%s: RFC 3779, 3.2.3.3: malformed inherit element", fn);
		return 0;
	}
	if (CBS_len(asnum) > 0) {
		warnx("%s: RFC 3779, 3.2.3.3: trailing garbage in inherit "
		    "element", fn);
		return 0;
	}

	if ((as = calloc(1, sizeof(*as))) == NULL)
		err(1, NULL);

	as->type = CERT_AS_INHERIT;
	*out_ases = as;
	*num = 1;

	return 1;
}

/*
 * RFC 3779, 3.2.3.4:
 * The ASIdOrRange elements must be sorted by increasing numeric values and
 * must not be adjacent. Check that asid is larger than the previous max + 1.
 * For ASIds, pass the asid, for ASRanges pass the min (and check min < max).
 */
static int
as_id_allowed(struct cert_as *ases, size_t num, uint32_t asid)
{
	const struct cert_as *last;
	uint32_t max;

	if (num == 0)
		return 1;

	last = &ases[num - 1];
	if (last->type == CERT_AS_ID)
		max = last->id;
	else
		max = last->range.max;

	if (max == UINT32_MAX)
		return 0;

	return asid > max + 1;
}

static int
as_parse_asid(const char *fn, CBS *cbs, struct cert_as *ases, size_t num)
{
	struct cert_as *as;
	uint32_t asid;

	if (!cbs_get_asid(cbs, &asid)) {
		warnx("%s: RFC 3779, 3.2.3.10: malformed ASId", fn);
		return 0;
	}
	if (!as_id_allowed(ases, num, asid)) {
		warnx("%s: RFC 3779, 3.2.3.4: unsorted ASIdentifiers", fn);
		return 0;
	}

	as = &ases[num];
	as->type = CERT_AS_ID;
	as->id = asid;

	return 1;
}

static int
as_parse_asrange(const char *fn, CBS *cbs, struct cert_as *ases, size_t num)
{
	CBS range;
	struct cert_as *as;
	uint32_t min, max;

	/* Per RFC 3779, 3.2.3 an ASRange is a SEQUENCE of two INTEGERs. */
	if (!CBS_get_asn1(cbs, &range, CBS_ASN1_SEQUENCE)) {
		warnx("%s: RFC 3779, 3.2.3.10: malformed ASRange", fn);
		return 0;
	}
	if (!cbs_get_asid(&range, &min)) {
		warnx("%s: RFC 3779, 3.2.3.9, malformed ASRange min", fn);
		return 0;
	}
	if (!cbs_get_asid(&range, &max)) {
		warnx("%s: RFC 3779, 3.2.3.9, malformed ASRange max", fn);
		return 0;
	}
	if (CBS_len(&range) > 0) {
		warnx("%s: RFC 3779, 3.2.3.9, trailing garbage in ASRange", fn);
		return 0;
	}

	/* Disallow inverted or singular ranges per RFC 3779, eid7653 (hfdu). */
	if (min >= max) {
		warnx("%s: RFC 3779, 3.2.3.9, ASRange min %u >= max %u",
		    fn, min, max);
		return 0;
	}

	if (!as_id_allowed(ases, num, min)) {
		warnx("%s: RFC 3779, 3.2.3.4: unsorted ASIdentifiers", fn);
		return 0;
	}

	as = &ases[num];
	as->type = CERT_AS_RANGE;
	as->range.min = min;
	as->range.max = max;

	return 1;
}

static int
as_parse_asIdsOrRanges(const char *fn, CBS *asnum, struct cert_as **out_ases,
    size_t *out_num)
{
	CBS cbs, child;
	struct cert_as *ases = NULL;
	size_t count = 0, num = 0;
	unsigned int tag;
	int rc = 0;

	/* asIdsOrRanges        SEQUENCE OF ASIdOrRange */
	if (!CBS_get_asn1(asnum, &child, CBS_ASN1_SEQUENCE)) {
		warnx("%s: malformed as_parse_asIdsOrRanges", fn);
		goto out;
	}

	CBS_dup(&child, &cbs);

	while (CBS_len(&cbs) > 0) {
		if (++count >= MAX_AS_SIZE) {
			warnx("%s: too many AS number entries: limit %d",
			    fn, MAX_AS_SIZE);
			goto out;
		}

		/* ASIDOrRange is a CHOICE of INTEGER or a SEQUENCE */
		if (!CBS_get_any_asn1_element(&cbs, NULL, &tag, NULL)) {
			warnx("%s: RFC 3779, 3.2.3 failed to parse ASIdOrRange",
			    fn);
			goto out;
		}
		if (tag != CBS_ASN1_INTEGER && tag != CBS_ASN1_SEQUENCE) {
			warnx("%s: RFC 3779, 3.2.3 malformed ASIdOrRange", fn);
			goto out;
		}
	}

	if (count == 0) {
		warnx("%s: RFC 6487, 4.8.11: empty set of AS identifiers", fn);
		goto out;
	}

	if ((ases = calloc(count, sizeof(ases[0]))) == NULL)
		err(1, NULL);

	CBS_dup(&child, &cbs);

	num = 0;
	while (CBS_len(&cbs) > 0) {
		CBS asidorrange;

		if (!CBS_get_any_asn1_element(&cbs, &asidorrange, &tag, NULL)) {
			warnx("%s: RFC 3779, 3.2.3 failed to parse ASIdOrRange",
			    fn);
			goto out;
		}

		assert(num < count);
		assert(tag == CBS_ASN1_INTEGER || tag == CBS_ASN1_SEQUENCE);

		if (tag == CBS_ASN1_INTEGER) {
			if (!as_parse_asid(fn, &asidorrange, ases, num))
				goto out;
		} else if (tag == CBS_ASN1_SEQUENCE) {
			if (!as_parse_asrange(fn, &asidorrange, ases, num))
				goto out;
		}

		if (CBS_len(&asidorrange) > 0) {
			warnx("%s: trailing garbage in ASIdOrRange", fn);
			goto out;
		}

		num++;
	}

	assert(num == count);

	*out_ases = ases;
	ases = NULL;
	*out_num = count;

	rc = 1;

 out:
	free(ases);

	return rc;
}

int
as_identifiers_parse(const char *fn, const uint8_t *der, size_t len,
    struct cert_as **out_ases, size_t *out_num)
{
	CBS cbs, child, asnum;

	assert(*out_ases == NULL && *out_num == 0);

	CBS_init(&cbs, der, len);

	/*
	 * RFC 3779, section 3.2.3:
	 *
	 * ASIdentifiers       ::= SEQUENCE {
	 *     asnum               [0] EXPLICIT ASIdentifierChoice OPTIONAL,
	 *     rdi                 [1] EXPLICIT ASIdentifierChoice OPTIONAL}
	 */
	if (!CBS_get_asn1(&cbs, &child, CBS_ASN1_SEQUENCE)) {
		warnx("%s: RFC 3779, section 3.2.3: malformed ASIdentifiers",
		    fn);
		return 0;
	}

	/* Per RFC 6487, 4.8.11, asnum MUST be present and rdi MUST NOT. */
	if (!CBS_get_asn1(&child, &asnum,
	    CBS_ASN1_CONTEXT_SPECIFIC | CBS_ASN1_CONSTRUCTED | 0x00)) {
		warnx("%s: RFC 6487, section 4.8.11: no AS number resources in "
		    "ASIdentifiers extension", fn);
		return 0;
	}
	if (CBS_len(&child) > 0) {
		warnx("%s: RFC 6487, section 4.8.11: ASIdentifiers must not "
		    "contain anything but AS resources", fn);
		return 0;
	}

	/*
	 * ASIdentifierChoice  ::= CHOICE {
	 *    inherit              NULL, -- inherit from issuer --
	 *    asIdsOrRanges        SEQUENCE OF ASIdOrRange }
	 */
	if (CBS_peek_asn1_tag(&asnum, CBS_ASN1_NULL))
		return as_parse_inherit(fn, &asnum, out_ases, out_num);
	else if (CBS_peek_asn1_tag(&asnum, CBS_ASN1_SEQUENCE))
		return as_parse_asIdsOrRanges(fn, &asnum, out_ases, out_num);

	warnx("%s: malformed ASIdentifierChoice", fn);
	return 0;
}
