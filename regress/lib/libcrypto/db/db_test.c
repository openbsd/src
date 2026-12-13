/*	$OpenBSD: db_test.c,v 1.1.1.1 2026/12/13 16:34:32 tb Exp $ */

/*
 * Copyright (c) 2026 Nora Dossche <nora.dossche@ugent.be>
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

#include <openssl/bio.h>
#include <openssl/txt_db.h>

#include <err.h>

#include "test.h"

static const char *bad_dbs[] = {
	"a\tb\nc\td\ntoo_few\n",
	"a\tb\nc\td\ntoo\tmany\tfields\n",
	"too_few\n",
};

#define N_BAD_DBS (sizeof(bad_dbs) / sizeof(bad_dbs[0]))

static TXT_DB *
read_db(const char *data, int num)
{
	BIO *in;
	TXT_DB *db;

	if ((in = BIO_new_mem_buf(data, -1)) == NULL)
		err(1, "BIO_new_mem_buf");

	db = TXT_DB_read(in, num);
	BIO_free(in);

	return db;
}

static void
test_txt_db_read_bad(struct test *t, const void *arg)
{
	TXT_DB *db;
	size_t idx = *(const size_t *)arg;

	if ((db = read_db(bad_dbs[idx], 2)) != NULL)
		test_errorf(t, "bad DB %zu read successfully", idx);

	TXT_DB_free(db);
}

int
main(void)
{
	struct test *t;
	size_t i;

	t = test_init();

	for (i = 0; i < N_BAD_DBS; i++)
		test_run(t, "Bad TXT_DB_read()", test_txt_db_read_bad, &i);

	return test_result(t);
}
