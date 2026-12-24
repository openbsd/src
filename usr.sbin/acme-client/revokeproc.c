/*	$Id: revokeproc.c,v 1.32 2026/12/24 02:11:08 jmatthew Exp $ */
/*
 * Copyright (c) 2016 Kristaps Dzonsons <kristaps@bsd.lv>
 *
 * Permission to use, copy, modify, and distribute this software for any
 * purpose with or without fee is hereby granted, provided that the above
 * copyright notice and this permission notice appear in all copies.
 *
 * THE SOFTWARE IS PROVIDED "AS IS" AND THE AUTHORS DISCLAIM ALL WARRANTIES
 * WITH REGARD TO THIS SOFTWARE INCLUDING ALL IMPLIED WARRANTIES OF
 * MERCHANTABILITY AND FITNESS. IN NO EVENT SHALL THE AUTHORS BE LIABLE FOR
 * ANY SPECIAL, DIRECT, INDIRECT, OR CONSEQUENTIAL DAMAGES OR ANY DAMAGES
 * WHATSOEVER RESULTING FROM LOSS OF USE, DATA OR PROFITS, WHETHER IN AN
 * ACTION OF CONTRACT, NEGLIGENCE OR OTHER TORTIOUS ACTION, ARISING OUT OF
 * OR IN CONNECTION WITH THE USE OR PERFORMANCE OF THIS SOFTWARE.
 */

#include <sys/socket.h>
#include <arpa/inet.h>
#include <assert.h>
#include <ctype.h>
#include <err.h>
#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include <vis.h>

#include <openssl/pem.h>
#include <openssl/x509.h>
#include <openssl/x509v3.h>
#include <openssl/err.h>

#include "extern.h"

/*
 * Convert the X509's notAfter time into a time_t value.
 */
static int
X509notafter(const X509 *x, time_t *notafter)
{
	const ASN1_TIME	*atim;
	struct tm	 t;

	if ((atim = X509_get0_notAfter(x)) == NULL)
		return -1;

	memset(&t, 0, sizeof(t));

	if (!ASN1_TIME_to_tm(atim, &t))
		return -1;

	t.tm_wday = -1;		/* sentinel for error */
	if ((*notafter = timegm(&t)) == -1 && t.tm_wday == -1)
		return -1;

	return 0;
}

/*
 * Convert the X509's notBefore time into a time_t value.
 */
static int
X509notbefore(const X509 *x, time_t *notbefore)
{
	const ASN1_TIME	*atim;
	struct tm	 t;

	if ((atim = X509_get0_notBefore(x)) == NULL)
		return -1;

	memset(&t, 0, sizeof(t));

	if (!ASN1_TIME_to_tm(atim, &t))
		return -1;

	t.tm_wday = -1;		/* sentinel for error */
	if ((*notbefore = timegm(&t)) == -1 && t.tm_wday == -1)
		return -1;

	return 0;
}

/*
 * Construct the certificate identifier used for ACME Renewal Information.
 * This is base64url(AKI keyIdentifier) and base64url(serialNumber) separated
 * by a period.
 */
static char *
ari_cert_id(X509 *x)
{
	AUTHORITY_KEYID *aki = NULL;
	const ASN1_INTEGER *sn;
	BIGNUM *bn = NULL;
	char *b64keyid = NULL, *snbuf = NULL, *b64sn = NULL;
	char *certid = NULL;
	const unsigned char *kdata;
	int klen, snlen;

	sn = X509_get0_serialNumber(x);
	if (sn == NULL) {
		warnx("X509_get0_serialNumber");
		goto out;
	}
	bn = ASN1_INTEGER_to_BN(sn, NULL);
	if (bn == NULL) {
		warnx("ASN1_INTEGER_to_BN");
		goto out;
	}

	aki = X509_get_ext_d2i(x, NID_authority_key_identifier,
	    NULL, NULL);
	if (aki == NULL || aki->keyid == NULL) {
		warnx("X509_get_ext_d2i");
		goto out;
	}

	klen = ASN1_STRING_length(aki->keyid);
	kdata = ASN1_STRING_get0_data(aki->keyid);
	b64keyid = base64buf_url(kdata, klen);
	if (b64keyid == NULL) {
		warnx("malloc");
		goto out;
	}

	snlen = BN_num_bytes(bn);

	/* Add space for leading 00 if necessary, see RFC 9773, 4.1 */
	if (BN_num_bits(bn) % 8 == 0)
		snlen++;

	snbuf = malloc(snlen + 1);
	if (snbuf == NULL) {
		warnx("malloc");
		goto out;
	}

	if (BN_bn2binpad(bn, snbuf, snlen) != snlen) {
		warnx("BN_bn2binpad");
		goto out;
	}

	b64sn = base64buf_url(snbuf, snlen);
	if (b64sn == NULL) {
		warnx("malloc");
		goto out;
	}

	if (asprintf(&certid, "%s.%s", b64keyid, b64sn) == -1) {
		certid = NULL;
		goto out;
	}

 out:
	BN_free(bn);
	AUTHORITY_KEYID_free(aki);
	free(b64keyid);
	free(snbuf);
	free(b64sn);

	return certid;
}

int
revokeproc(int fd, const char *certfile, int force,
    int revocate, struct domain_c *domain)
{
	GENERAL_NAMES			*sans = NULL;
	char				*der = NULL, *dercp, *der64 = NULL;
	char				*ari = NULL;
	int				 rc = 0, cc, sanidx, len, j, k;
	int				*found_altnames = NULL;
	FILE				*f = NULL;
	X509				*x = NULL;
	long				 lval;
	enum revokeop			 op, rop;
	time_t				 notafter, notbefore, cert_validity;
	time_t				 remaining_validity, renew_allow;

	/*
	 * First try to open the certificate before we drop privileges
	 * and jail ourselves.
	 * We allow "f" to be NULL IFF the cert doesn't exist yet.
	 */

	if ((f = fopen(certfile, "r")) == NULL && errno != ENOENT) {
		warn("%s", certfile);
		goto out;
	}

	/* File-system and sandbox jailing. */

	ERR_load_crypto_strings();

	if (pledge("stdio", NULL) == -1) {
		warn("pledge");
		goto out;
	}

	/*
	 * If we couldn't open the certificate, it doesn't exist so we
	 * haven't submitted it yet, so obviously we can mark that it
	 * has expired and we should renew it.
	 * If we're revoking, however, then that's an error!
	 * Ignore if the reader isn't reading in either case.
	 */
	if (f == NULL) {
		if (revocate) {
			warnx("%s: no certificate found", certfile);
			(void)writeop(fd, COMM_REVOKE_RESP, REVOKE_OK);
		} else {
			if (writeop(fd, COMM_REVOKE_RESP, REVOKE_EXP) >= 0)
				rc = 1;
		}

		/* no cert identifier to send to netproc */
		writestr(fd, COMM_REVOKE_ARI, "");
		goto out;
	}

	if ((x = PEM_read_X509(f, NULL, NULL, NULL)) == NULL) {
		warnx("PEM_read_X509");
		goto out;
	}

	/* Cache and sanity check X509v3 extensions. */

	if (X509_check_purpose(x, -1, -1) <= 0) {
		warnx("%s: invalid X509v3 extensions", certfile);
		goto out;
	}

	/* Read out the expiration date. */

	if (X509notafter(x, &notafter) == -1) {
		warnx("X509notafter");
		goto out;
	}

	if (X509notbefore(x, &notbefore) == -1) {
		warnx("X509notbefore");
		goto out;
	}

	/* Extract list of SAN entries from the certificate. */

	sans = X509_get_ext_d2i(x, NID_subject_alt_name, NULL, NULL);
	if (sans == NULL) {
		warnx("%s: does not have a SAN entry", certfile);
		if (revocate)
			goto out;
		force = 2;
	}

	/* An array of buckets: the number of entries found. */

	if ((found_altnames = (int *)calloc(domain->altname_count,
	    sizeof(int))) == NULL) {
		warn("calloc");
		goto out;
	}

	/*
	 * Ensure the certificate's SAN entries fully cover those from the
	 * configuration file and that all domains are represented only once.
	 */

	for (sanidx = 0; sanidx < sk_GENERAL_NAME_num(sans); sanidx++) {
		GENERAL_NAME		*gen_name;
		char			*name_buf = NULL;
		int			 name_len;
		struct altname_c	*ac;

		gen_name = sk_GENERAL_NAME_value(sans, sanidx);
		assert(gen_name != NULL);

		if (gen_name->type == GEN_IPADD) {
			char		 ip_buf[INET6_ADDRSTRLEN];
			const char	*ip;

			name_len = ASN1_STRING_length(gen_name->d.iPAddress);
			switch (name_len) {
			case 4:
				ip = inet_ntop(AF_INET,
				    ASN1_STRING_get0_data(gen_name->d.iPAddress),
				    ip_buf, INET6_ADDRSTRLEN);
				break;
			case 16:
				ip = inet_ntop(AF_INET6,
				    ASN1_STRING_get0_data(gen_name->d.iPAddress),
				    ip_buf, INET6_ADDRSTRLEN);
				break;
			default:
				ip = NULL;
				break;
			}
			if (ip == NULL) {
				warnx("invalid IP address");
				continue;
			}
			name_len = asprintf(&name_buf, "%s", ip);
		} else if (gen_name->type == GEN_DNS) {
			name_len = ASN1_STRING_length(gen_name->d.dNSName);
			name_len = asprintf(&name_buf, "%.*s",
			    name_len,
			    ASN1_STRING_get0_data(gen_name->d.dNSName));
		} else
			continue;

		if (name_len == -1) {
			warn("asprintf");
			continue;
		}

		j = 0;
		TAILQ_FOREACH(ac, &domain->altname_list, entry) {
			if (strcmp(name_buf, ac->domain) == 0) {
				found_altnames[j]++;
				break;
			}
			/* increment if didn't match */
			j++;
		}
		if (j >= domain->altname_count) {
			/* we haven't matched any */
			if (revocate) {
				char *visbuf;

				visbuf = calloc(4, name_len + 1);
				if (visbuf == NULL) {
					warn("%s: unexpected SAN in "
					    "certificate", certfile);
					free(name_buf);
					goto out;
				}
				strvisx(visbuf, name_buf, name_len, VIS_SAFE);
				warnx("%s: unexpected SAN entry in "
				    "certificate: %s", certfile, visbuf);
				free(visbuf);
				free(name_buf);
				goto out;
			}
			force = 2;
			continue;
		}
		/* should not reach here if j is out of bounds */
		if (found_altnames[j] > 1) {
			if (revocate) {
				char *visbuf;
				visbuf = calloc(4, name_len + 1);
				if (visbuf == NULL) {
					warn("%s: duplicate SAN in "
					    "certificate", certfile);
					free(name_buf);
					goto out;
				}
				warnx("%s: duplicate SAN entry in "
				    "certificate: %s", certfile, visbuf);
				free(name_buf);
				free(visbuf);
				goto out;
			}
			force = 2;
		}

		free(name_buf);
	}

	for (j = 0; j < domain->altname_count; j++) {
		struct altname_c	*ac;

		if (found_altnames[j])
			continue;
		if (revocate) {
			k = 0;
			TAILQ_FOREACH(ac, &domain->altname_list, entry) {
				if (j == k)
					break;
				k++;
			}
			warnx("%s: domain not listed: %s", certfile,
			    ac->domain);
			goto out;
		}
		force = 2;
	}

	/*
	 * If we're going to revoke, write the certificate to the
	 * netproc in DER and base64-encoded format.
	 * Then exit: we have nothing left to do.
	 */

	if (revocate) {
		dodbg("%s: revocation", certfile);

		/*
		 * First, tell netproc we're online.
		 * If they're down, then just exit without warning.
		 */

		cc = writeop(fd, COMM_REVOKE_RESP, REVOKE_EXP);
		if (cc == 0)
			rc = 1;
		if (cc <= 0)
			goto out;

		/* netproc expects a string for ARI too */
		cc = writestr(fd, COMM_REVOKE_ARI, "");
		if (cc == 0)
			rc = 1;
		if (cc <= 0)
			goto out;

		if ((len = i2d_X509(x, NULL)) < 0) {
			warnx("i2d_X509");
			goto out;
		} else if ((der = dercp = malloc(len)) == NULL) {
			warn("malloc");
			goto out;
		} else if (len != i2d_X509(x, (u_char **)&dercp)) {
			warnx("i2d_X509");
			goto out;
		} else if ((der64 = base64buf_url(der, len)) == NULL) {
			warnx("base64buf_url");
			goto out;
		} else if (writestr(fd, COMM_CSR, der64) >= 0)
			rc = 1;

		goto out;
	}

	cert_validity = notafter - notbefore;

	if (cert_validity < 0) {
		warnx("Invalid cert, expire time before inception time");
		rc = -1;
		goto out;
	}
	if (cert_validity > 10 * 24 * 60 * 60)
		renew_allow = cert_validity / 3;
	else
		renew_allow = cert_validity / 2;

	/* We suggest to run renewals daily. Make sure we have 2 chances. */
	if (renew_allow < 3 * 24 * 60 * 60)
		renew_allow = 3 * 24 * 60 * 60;

	remaining_validity = notafter - time(NULL);

	if (remaining_validity < 0) {
		warnx("%s: certificate expired", certfile);
		rop = REVOKE_FORCE;
	} else if (force) {
		warnx("%s: %sforcing renewal", certfile,
		    force == 2 ? "domain list changed, " : "");
		rop = REVOKE_FORCE;
	} else if (remaining_validity < renew_allow) {
		dodbg("%s: certificate renewable: %lld days left",
		    certfile, (long long)(remaining_validity / 24 / 60 / 60));
		rop = REVOKE_EXP;
	} else {
		dodbg("%s: certificate valid: %lld days left",
		    certfile, (long long)(remaining_validity / 24 / 60 / 60));
		rop = REVOKE_OK;
	}

	/*
	 * We can re-submit it given RENEW_ALLOW time before.
	 * If netproc is down, just exit.
	 */

	if ((cc = writeop(fd, COMM_REVOKE_RESP, rop)) == 0)
		rc = 1;
	if (cc <= 0)
		goto out;

	/* Send ARI certificate id to netproc */
	ari = ari_cert_id(x);
	if (ari == NULL)
		goto out;

	cc = writestr(fd, COMM_REVOKE_ARI, ari);
	if (cc <= 0)
		goto out;

	op = REVOKE__MAX;
	if ((lval = readop(fd, COMM_REVOKE_OP)) == 0)
		op = REVOKE_STOP;
	else if (lval == REVOKE_CHECK)
		op = lval;

	if (op == REVOKE__MAX) {
		warnx("unknown operation from netproc");
		goto out;
	} else if (op == REVOKE_STOP) {
		rc = 1;
		goto out;
	}

	rc = 1;
out:
	close(fd);
	if (f != NULL)
		fclose(f);
	X509_free(x);
	GENERAL_NAMES_free(sans);
	free(ari);
	free(der);
	free(found_altnames);
	free(der64);
	ERR_print_errors_fp(stderr);
	ERR_free_strings();
	return rc;
}
