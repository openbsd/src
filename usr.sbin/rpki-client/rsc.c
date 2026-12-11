/*	$OpenBSD: rsc.c,v 1.53 2026/12/11 13:06:17 tb Exp $ */
/*
 * Copyright (c) 2022 Theo Buehler <tb@openbsd.org>
 * Copyright (c) 2022 Job Snijders <job@fastly.com>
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
#include <time.h>
#include <unistd.h>

#include <openssl/sha.h>

#include "bytestring.h"
#include "extern.h"
#include "rpki-der.h"

/*
 * RSC eContent definition in RFC 9323, section 4.
 */

static int
rsc_parse_version(const char *fn, CBS *cbs, struct rsc *rsc)
{
	uint64_t version;

	if (!cbs_get_econtent_version(cbs, &version)) {
		warnx("%s: RSC failed to parse eContent version", fn);
		return 0;
	}
	if (version != 0) {
		warnx("%s: unexpected version (expected 0, got %llu)",
		    fn, (unsigned long long)version);
		return 0;
	}
	return 1;
}

static int
rsc_parse_resources(const char *fn, CBS *cbs, struct rsc *rsc)
{
	CBS child, asID, ipAddrBlocks;
	int asID_present, ipAddrBlocks_present;

	/*
	 * ResourceBlock ::= SEQUENCE {
	 *   asID         [0]      ConstrainedASIdentifiers OPTIONAL,
	 *   ipAddrBlocks [1]      ConstrainedIPAddrBlocks OPTIONAL }
	 */
	if (!CBS_get_asn1(cbs, &child, CBS_ASN1_SEQUENCE)) {
		warnx("%s: failed to parse ResourceBlock", fn);
		return 0;
	}
	if (!CBS_get_optional_asn1(&child, &asID, &asID_present,
	    CBS_ASN1_CONTEXT_SPECIFIC | CBS_ASN1_CONSTRUCTED | 0x00)) {
		warnx("%s: failed to parse ConstrainedASIdentifiers", fn);
		return 0;
	}
	if (!CBS_get_optional_asn1(&child, &ipAddrBlocks, &ipAddrBlocks_present,
	    CBS_ASN1_CONTEXT_SPECIFIC | CBS_ASN1_CONSTRUCTED | 0x01)) {
		warnx("%s: failed to parse ConstrainedASIdentifiers", fn);
		return 0;
	}
	if (CBS_len(&child) > 0) {
		warnx("%s: trailing garbage in ResourceBlock", fn);
		return 0;
	}

	if (!asID_present && !ipAddrBlocks_present) {
		warnx("%s: must have one of asID or ipAddrBlocks", fn);
		return 0;
	}

	if (asID_present) {
		if (!as_identifiers_parse(fn, CBS_data(&asID), CBS_len(&asID),
		    &rsc->ases, &rsc->num_ases))
			return 0;
		assert(rsc->num_ases > 0);
		if (rsc->num_ases == 1 &&
		    rsc->ases[0].type == CERT_AS_INHERIT) {
			warnx("%s: RSC: inherit not allowed in AS resources",
			    fn);
			return 0;
		}
	}

	if (ipAddrBlocks_present) {
		if (!ip_addrblocks_parse(fn, CBS_data(&ipAddrBlocks),
		    CBS_len(&ipAddrBlocks), &rsc->ips, &rsc->num_ips))
			return 0;
		assert(rsc->num_ips > 0);
		if (rsc->ips[0].type == CERT_IP_INHERIT ||
		    rsc->ips[rsc->num_ips - 1].type == CERT_IP_INHERIT) {
			warnx("%s: RSC: inherit not allowed in AS resources",
			    fn);
			return 0;
		}
	}

	return 1;
}

static int
rsc_parse_digestAlgorithm(const char *fn, CBS *cbs, struct rsc *rsc)
{
	CBS oid;

	if (!CBS_get_asn1(cbs, &oid, CBS_ASN1_SEQUENCE)) {
		warnx("%s: RSC: malformed digestAlgorithm", fn);
		return 0;
	}

	if (!cbs_is_sha256_algorithmIdentifier_value(&oid)) {
		warnx("%s: RSC: digestAlgorithm not SHA-256", fn);
		return 0;
	}

	return 1;
}

static int
rsc_parse_checkList(const char *fn, CBS *cbs, struct rsc *rsc)
{
	CBS child, checkList;
	size_t len, num;

	assert(rsc->files == NULL && rsc->num_files == 0);

	/* checkList	SEQUENCE (SIZE(1..MAX)) OF FileNameAndHash */
	if (!CBS_get_asn1(cbs, &child, CBS_ASN1_SEQUENCE)) {
		warnx("%s: RSC: failed to parse checkList", fn);
		return 0;
	}

	CBS_dup(&child, &checkList);

	num = 0;
	while (CBS_len(&checkList) > 0) {
		if (!CBS_get_asn1(&checkList, NULL, CBS_ASN1_SEQUENCE)) {
			warnx("%s: RSC malformed checkList entry", fn);
			return 0;
		}

		if (++num >= MAX_CHECKLIST_ENTRIES) {
			warnx("%s: RSC checkList entry limit %d exceeded",
			    fn, MAX_CHECKLIST_ENTRIES);
			return 0;
		}
	}

	if (num == 0) {
		warnx("%s: RSC checkList needs at least one entry", fn);
		return 0;
	}

	if ((rsc->files = calloc(num, sizeof(rsc->files[0]))) == NULL)
		err(1, NULL);
	rsc->num_files = num;

	CBS_dup(&child, &checkList);

	num = 0;
	while (CBS_len(&checkList) > 0) {
		struct rscfile *file;
		CBS fh, fileName, hash;
		int fileName_present;

		/*
		 * FileNameAndHash ::= SEQUENCE {
		 *   fileName              PortableFilename OPTIONAL,
		 *   hash                  Digest }
		 */
		if (!CBS_get_asn1(&checkList, &fh, CBS_ASN1_SEQUENCE)) {
			warnx("%s: RSC malformed checkList entry", fn);
			return 0;
		}

		assert(num < rsc->num_files);
		file = &rsc->files[num++];

		if (!CBS_get_optional_asn1(&fh, &fileName, &fileName_present,
		    CBS_ASN1_IA5STRING)) {
			warnx("%s: RSC malformed checkList fileName", fn);
			return 0;
		}
		if (!CBS_get_asn1(&fh, &hash, CBS_ASN1_OCTETSTRING)) {
			warnx("%s: RSC malformed checkList hash", fn);
			return 0;
		}
		if (CBS_len(&fh) > 0) {
			warnx("%s: trailing garbage in checkList entry", fn);
			return 0;
		}

		if (!CBS_write_bytes(&hash, file->hash, sizeof(file->hash),
		    &len) || len != SHA256_DIGEST_LENGTH) {
			warnx("%s: RSC invalid Digest length", fn);
			return 0;
		}

		if (!fileName_present)
			continue;

		if (!valid_filename(CBS_data(&fileName), CBS_len(&fileName))) {
			warnx("%s: RSC invalid fileName", fn);
			return 0;
		}
		if (!CBS_strdup(&fileName, &file->filename)) {
			warnx("%s: RSC invalid fileName", fn);
			return 0;
		}
	}

	/* XXX - check uniqueness of hashes and fileNames, as specified */

	assert(num == rsc->num_files);
	return 1;
}

/*
 * Parses the eContent of an RSC file
 * Returns zero on failure, non-zero on success.
 */
static int
rsc_parse_econtent(const char *fn, void *obj, const uint8_t *d, size_t dsz)
{
	CBS cbs, econtent;
	struct rsc *rsc = obj;

	CBS_init(&econtent, d, dsz);

	/*
	 * RpkiSignedChecklist ::= SEQUENCE {
	 *   version [0]           INTEGER DEFAULT 0,
	 *   resources             ResourceBlock,
	 *   digestAlgorithm       DigestAlgorithmIdentifier,
	 *   checkList             SEQUENCE (SIZE(1..MAX)) OF FileNameAndHash }
	 */
	if (!CBS_get_asn1(&econtent, &cbs, CBS_ASN1_SEQUENCE)) {
		warnx("%s: RSC: failed to parse RpkiSignedChecklist", fn);
		return 0;
	}
	if (CBS_len(&econtent) > 0) {
		warnx("%s: %zu bytes trailing garbage in eContent",
		    fn, CBS_len(&econtent));
		return 0;
	}

	if (!rsc_parse_version(fn, &cbs, rsc))
		return 0;
	if (!rsc_parse_resources(fn, &cbs, rsc))
		return 0;
	if (!rsc_parse_digestAlgorithm(fn, &cbs, rsc))
		return 0;
	if (!rsc_parse_checkList(fn, &cbs, rsc))
		return 0;

	if (CBS_len(&cbs) > 0) {
		warnx("%s: trailing garbage in RpkiSignedChecklist", fn);
		return 0;
	}

	return 1;
}

static int
rsc_cert_info(const char *fn, void *obj, const struct cert *cert)
{
	if (cert_any_inherits(cert)) {
		warnx("%s: inherit elements not allowed in EE cert", fn);
		return 0;
	}

	if (cert->signedobj != NULL) {
		warnx("%s: RSC: EE cert must not have an SIA extension", fn);
		return 0;
	}

	return 1;
}

static int
rsc_validate(const char *fn, void *obj, struct cert *cert)
{
	struct rsc *rsc = obj;

	rsc->valid = valid_rsc(fn, cert, rsc);

	/* return success for more useful filemode */
	return 1;
}

static const ASN1_OBJECT *
rsc_obj_oid(void)
{
	return rsc_oid;
}

static void *
rsc_obj_new(size_t der_len, time_t signtime)
{
	struct rsc *rsc;

	if ((rsc = calloc(1, sizeof(*rsc))) == NULL)
		err(1, NULL);
	rsc->signtime = signtime;

	return rsc;
}

static void
rsc_obj_free(void *obj)
{
	rsc_free(obj);
}

static const struct signed_obj rsc_signed_obj = {
	.rtype = RTYPE_RSC,

	.new = rsc_obj_new,
	.free = rsc_obj_free,
	.cert_info = rsc_cert_info,
	.parse_econtent = rsc_parse_econtent,
	.validate = rsc_validate,

	.oid = rsc_obj_oid,
};

const struct signed_obj *
rsc_obj(void)
{
	return &rsc_signed_obj;
}

/*
 * Free an RSC pointer.
 * Safe to call with NULL.
 */
void
rsc_free(struct rsc *rsc)
{
	size_t	i;

	if (rsc == NULL)
		return;

	for (i = 0; i < rsc->num_files; i++)
		free(rsc->files[i].filename);

	free(rsc->ips);
	free(rsc->ases);
	free(rsc->files);
	free(rsc);
}
