/*
 * Copyright (c) 2019 Ori Bernstein <ori@openbsd.org>
 * Copyright (c) 2020, 2022 Stefan Sperling <stsp@openbsd.org>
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

#include <sys/queue.h>
#include <sys/stat.h>
#include <sys/time.h>
#include <sys/types.h>
#include <sys/uio.h>
#include <sys/mman.h>

#include <stdint.h>
#include <errno.h>
#include <imsg.h>
#include <limits.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <ctype.h>
#include <sha1.h>
#include <sha2.h>
#include <endian.h>
#include <fcntl.h>
#include <unistd.h>
#include <zlib.h>
#include <err.h>
#include <assert.h>
#include <dirent.h>

#include "got_error.h"
#include "got_object.h"

#include "got_lib_hash.h"
#include "got_lib_delta.h"
#include "got_lib_inflate.h"
#include "got_lib_object.h"
#include "got_lib_object_parse.h"
#include "got_lib_object_idset.h"
#include "got_lib_privsep.h"
#include "got_lib_pack.h"
#include "got_lib_ratelimit.h"
#include "got_lib_pack_index.h"
#include "got_lib_delta_cache.h"

struct got_indexed_object {
	struct got_object_id id;

	/*
	 * Has this object been fully resolved?
	 * If so, we know its ID, otherwise we don't and 'id' is invalid.
	 */
	int valid;

	/* Offset of type+size field for this object in pack file. */
	off_t off;

	/* Type+size values parsed from pack file. */
	uint8_t type;
	uint64_t size;

	/* Length of on-disk type+size data. */
	size_t tslen;

	/* Length of object data following type+size. */
	size_t len;

	uint32_t crc;

	union {
		struct {
			/* For ref deltas. */
			struct got_object_id ref_id;
		} ref;
		struct {
			/* For offset deltas. */
			off_t base_offset;
			size_t base_offsetlen;
		} ofs;
	} delta;
};

static void
putbe32(char *b, uint32_t n)
{
	b[0] = n >> 24;
	b[1] = n >> 16;
	b[2] = n >> 8;
	b[3] = n >> 0;
}

static const struct got_error *
read_checksum(uint32_t *crc, struct got_hash *ctx, int fd, size_t len)
{
	uint8_t buf[8192];
	size_t n;
	ssize_t r;

	for (n = len; n > 0; n -= r){
		r = read(fd, buf, n > sizeof(buf) ? sizeof(buf) : n);
		if (r == -1)
			return got_error_from_errno("read");
		if (r == 0)
			break;
		if (crc)
			*crc = crc32(*crc, buf, r);
		if (ctx)
			got_hash_update(ctx, buf, r);
	}

	return NULL;
}

static const struct got_error *
read_file_digest(struct got_hash *ctx, FILE *f, size_t len)
{
	uint8_t buf[8192];
	size_t n, r;

	for (n = len; n > 0; n -= r) {
		r = fread(buf, 1, n > sizeof(buf) ? sizeof(buf) : n, f);
		if (r == 0) {
			if (feof(f))
				return NULL;
			return got_ferror(f, GOT_ERR_IO);
		}
		got_hash_update(ctx, buf, r);
	}

	return NULL;
}

static const struct got_error *
read_packed_object(struct got_pack *pack, struct got_indexed_object *obj,
    FILE *tmpfile, struct got_hash *pack_hash_ctx)
{
	const struct got_error *err = NULL;
	struct got_hash ctx;
	uint8_t *data = NULL;
	size_t datalen = 0;
	ssize_t n;
	char *header;
	size_t headerlen;
	const char *obj_label;
	size_t mapoff = obj->off;
	struct got_inflate_checksum csum;
	size_t digest_len;

	memset(&csum, 0, sizeof(csum));
	csum.input_ctx = pack_hash_ctx;
	csum.input_crc = &obj->crc;

	digest_len = got_hash_digest_length(pack->algo);

	err = got_pack_parse_object_type_and_size(&obj->type, &obj->size,
	    &obj->tslen, pack, obj->off);
	if (err)
		return err;

	if (pack->map) {
		obj->crc = crc32(obj->crc, pack->map + mapoff, obj->tslen);
		got_hash_update(pack_hash_ctx, pack->map + mapoff, obj->tslen);
		mapoff += obj->tslen;
	} else {
		/* XXX Seek back and get the CRC of on-disk type+size bytes. */
		if (lseek(pack->fd, obj->off, SEEK_SET) == -1)
			return got_error_from_errno("lseek");
		err = read_checksum(&obj->crc, pack_hash_ctx,
		    pack->fd, obj->tslen);
		if (err)
			return err;
	}

	switch (obj->type) {
	case GOT_OBJ_TYPE_BLOB:
	case GOT_OBJ_TYPE_COMMIT:
	case GOT_OBJ_TYPE_TREE:
	case GOT_OBJ_TYPE_TAG:
		if (obj->size > GOT_DELTA_RESULT_SIZE_CACHED_MAX) {
			if (fseek(tmpfile, 0L, SEEK_SET) == -1) {
				err = got_error_from_errno("fseek");
				break;
			}
			if (pack->map) {
				err = got_inflate_to_file_mmap(&datalen,
				    &obj->len, &csum, pack->map, mapoff,
				    pack->filesize - mapoff, tmpfile);
			} else {
				err = got_inflate_to_file_fd(&datalen,
				    &obj->len, &csum, pack->fd, tmpfile);
			}
		} else {
			if (pack->map) {
				err = got_inflate_to_mem_mmap(&data, &datalen,
				    &obj->len, &csum, pack->map, mapoff,
				    pack->filesize - mapoff);
			} else {
				err = got_inflate_to_mem_fd(&data, &datalen,
				    &obj->len, &csum, obj->size, pack->fd);
			}
		}
		if (err)
			break;
		got_hash_init(&ctx, pack->algo);
		err = got_object_type_label(&obj_label, obj->type);
		if (err) {
			free(data);
			break;
		}
		if (asprintf(&header, "%s %lld", obj_label,
		    (long long)obj->size) == -1) {
			err = got_error_from_errno("asprintf");
			free(data);
			break;
		}
		headerlen = strlen(header) + 1;
		got_hash_update(&ctx, header, headerlen);
		if (obj->size > GOT_DELTA_RESULT_SIZE_CACHED_MAX) {
			err = read_file_digest(&ctx, tmpfile, datalen);
			if (err) {
				free(header);
				free(data);
				break;
			}
		} else
			got_hash_update(&ctx, data, datalen);
		got_hash_final_object_id(&ctx, &obj->id);
		free(header);
		free(data);
		break;
	case GOT_OBJ_TYPE_REF_DELTA:
		memset(obj->id.hash, 0xff, digest_len);
		obj->id.algo = pack->algo;
		if (pack->map) {
			if (mapoff + digest_len >= pack->filesize) {
				err = got_error(GOT_ERR_BAD_PACKFILE);
				break;
			}
			memcpy(obj->delta.ref.ref_id.hash, pack->map + mapoff,
			    digest_len);
			obj->crc = crc32(obj->crc, pack->map + mapoff,
			    digest_len);
			got_hash_update(pack_hash_ctx, pack->map + mapoff,
			    digest_len);
			mapoff += digest_len;
			err = got_inflate_to_mem_mmap(NULL, &datalen,
			    &obj->len, &csum, pack->map, mapoff,
			    pack->filesize - mapoff);
			if (err)
				break;
		} else {
			n = read(pack->fd, obj->delta.ref.ref_id.hash,
			    digest_len);
			if (n == -1) {
				err = got_error_from_errno("read");
				break;
			}
			if (n < digest_len) {
				err = got_error(GOT_ERR_BAD_PACKFILE);
				break;
			}
			obj->crc = crc32(obj->crc, obj->delta.ref.ref_id.hash,
			    digest_len);
			got_hash_update(pack_hash_ctx,
			    obj->delta.ref.ref_id.hash, digest_len);
			err = got_inflate_to_mem_fd(NULL, &datalen, &obj->len,
			    &csum, obj->size, pack->fd);
			if (err)
				break;
		}
		obj->len += digest_len;
		break;
	case GOT_OBJ_TYPE_OFFSET_DELTA:
		memset(obj->id.hash, 0xff, digest_len);
		obj->id.algo = pack->algo;
		err = got_pack_parse_offset_delta(&obj->delta.ofs.base_offset,
		    &obj->delta.ofs.base_offsetlen, pack, obj->off,
		    obj->tslen);
		if (err)
			break;

		if (pack->map) {
			if (mapoff + obj->delta.ofs.base_offsetlen >=
			    pack->filesize) {
				err = got_error(GOT_ERR_BAD_PACKFILE);
				break;
			}

			if (mapoff + obj->delta.ofs.base_offsetlen >
			    SIZE_MAX) {
				err = got_error_fmt(GOT_ERR_RANGE,
				    "mapoff %lld would overflow size_t",
				    (long long)mapoff
				    + obj->delta.ofs.base_offsetlen);
				break;
			}

			obj->crc = crc32(obj->crc, pack->map + mapoff,
			    obj->delta.ofs.base_offsetlen);
			got_hash_update(pack_hash_ctx, pack->map + mapoff,
			    obj->delta.ofs.base_offsetlen);
			mapoff += obj->delta.ofs.base_offsetlen;
			err = got_inflate_to_mem_mmap(NULL, &datalen,
			    &obj->len, &csum, pack->map, mapoff,
			    pack->filesize - mapoff);
			if (err)
				break;
		} else {
			/*
			 * XXX Seek back and get CRC and hash digest
			 * of on-disk offset bytes.
			 */
			if (lseek(pack->fd, obj->off + obj->tslen, SEEK_SET)
			    == -1) {
				err = got_error_from_errno("lseek");
				break;
			}
			err = read_checksum(&obj->crc, pack_hash_ctx,
			    pack->fd, obj->delta.ofs.base_offsetlen);
			if (err)
				break;

			err = got_inflate_to_mem_fd(NULL, &datalen, &obj->len,
			    &csum, obj->size, pack->fd);
			if (err)
				break;
		}
		obj->len += obj->delta.ofs.base_offsetlen;
		break;
	default:
		err = got_error(GOT_ERR_OBJ_TYPE);
		break;
	}

	return err;
}

const struct got_error *
got_pack_hwrite(int fd, void *buf, int len, struct got_hash *ctx)
{
	ssize_t w;

	got_hash_update(ctx, buf, len);

	w = write(fd, buf, len);
	if (w == -1)
		return got_error_from_errno("write");
	if (w != len)
		return got_error(GOT_ERR_IO);

	return NULL;
}

static const struct got_error *
resolve_deltified_object(int *resolved_type, uint64_t *resolved_size,
    struct got_pack *pack, struct got_packidx *packidx,
    struct got_indexed_object *obj, FILE *tmpfile,
    FILE *delta_base_file, FILE *delta_accum_file)
{
	const struct got_error *err = NULL;
	struct got_delta_chain deltas;
	struct got_delta *delta;
	uint8_t *buf = NULL;
	size_t len = 0;
	struct got_hash ctx;
	char *header = NULL;
	size_t headerlen;
	uint64_t max_size;
	int base_obj_type;
	const char *obj_label;

	*resolved_size = 0;
	*resolved_type = GOT_OBJ_TYPE_ANY;

	deltas.nentries = 0;
	STAILQ_INIT(&deltas.entries);

	err = got_pack_resolve_delta_chain(&deltas, packidx, pack,
	    obj->off, obj->tslen, obj->type, obj->size,
	    GOT_DELTA_CHAIN_RECURSION_MAX);
	if (err)
		goto done;

	err = got_pack_get_delta_chain_max_size(&max_size, &deltas, pack);
	if (err)
		goto done;
	if (max_size > GOT_DELTA_RESULT_SIZE_CACHED_MAX) {
		rewind(tmpfile);
		rewind(delta_base_file);
		rewind(delta_accum_file);
		err = got_pack_dump_delta_chain_to_file(&len, &deltas,
		    pack, tmpfile, delta_base_file, delta_accum_file);
		if (err)
			goto done;
	} else {
		err = got_pack_dump_delta_chain_to_mem(&buf, &len,
		    &deltas, pack);
	}
	if (err)
		goto done;

	err = got_delta_chain_get_base_type(&base_obj_type, &deltas);
	if (err)
		goto done;
	err = got_object_type_label(&obj_label, base_obj_type);
	if (err)
		goto done;
	if (asprintf(&header, "%s %zd", obj_label, len) == -1) {
		err = got_error_from_errno("asprintf");
		goto done;
	}
	headerlen = strlen(header) + 1;
	got_hash_init(&ctx, pack->algo);
	got_hash_update(&ctx, header, headerlen);
	if (max_size > GOT_DELTA_RESULT_SIZE_CACHED_MAX) {
		err = read_file_digest(&ctx, tmpfile, len);
		if (err)
			goto done;
	} else
		got_hash_update(&ctx, buf, len);
	got_hash_final_object_id(&ctx, &obj->id);
done:
	if (err == NULL) {
		*resolved_type = base_obj_type;
		*resolved_size = len;
	}
	free(buf);
	free(header);
	while (!STAILQ_EMPTY(&deltas.entries)) {
		delta = STAILQ_FIRST(&deltas.entries);
		STAILQ_REMOVE_HEAD(&deltas.entries, entry);
		free(delta);
	}
	return err;
}

/* Determine the slot in the pack index a given object ID should use. */
static int
find_object_idx(struct got_packidx *packidx, uint8_t *hash)
{
	uint8_t id0 = hash[0];
	uint32_t nindexed = be32toh(packidx->hdr.fanout_table[0xff]);
	int left = 0, right = nindexed - 1;
	int cmp = 0, i = 0;
	size_t digest_len = got_hash_digest_length(packidx->algo);

	if (id0 > 0)
		left = be32toh(packidx->hdr.fanout_table[id0 - 1]);

	while (left <= right) {
		uint8_t *oid;

		i = ((left + right) / 2);
		oid = packidx->hdr.sorted_ids + i * digest_len;

		cmp = memcmp(hash, oid, digest_len);
		if (cmp == 0)
			return -1; /* object already indexed */
		else if (cmp > 0)
			left = i + 1;
		else if (cmp < 0)
			right = i - 1;
	}

	return left;
}

#if 0
static void
print_packidx(struct got_packidx *packidx)
{
	uint32_t nindexed = be32toh(packidx->hdr.fanout_table[0xff]);
	size_t digest_len = got_hash_digest_length(packidx->algo);
	int i;

	fprintf(stderr, "object IDs:\n");
	for (i = 0; i < nindexed; i++) {
		char hex[GOT_HASH_DIGEST_STRING_MAXLEN];
		got_hash_digest_to_str(packidx->hdr.sorted_ids + i * digest_len,
		    hex, sizeof(hex), packidx->algo);
		fprintf(stderr, "%s\n", hex);
	}
	fprintf(stderr, "\n");

	fprintf(stderr, "object offsets:\n");
	for (i = 0; i < nindexed; i++) {
		uint32_t offset = be32toh(packidx->hdr.offsets[i]);
		if (offset & GOT_PACKIDX_OFFSET_VAL_IS_LARGE_IDX) {
			int j = offset & GOT_PACKIDX_OFFSET_VAL_MASK;
			fprintf(stderr, "%u -> %llu\n", offset,
			    be64toh(packidx->hdr.large_offsets[j]));
		} else
			fprintf(stderr, "%u\n", offset);
	}
	fprintf(stderr, "\n");

	fprintf(stderr, "fanout table:");
	for (i = 0; i <= 0xff; i++)
		fprintf(stderr, " %u", be32toh(packidx->hdr.fanout_table[i]));
	fprintf(stderr, "\n");
}
#endif

static void
add_indexed_object(struct got_packidx *packidx, uint32_t idx,
    struct got_indexed_object *obj)
{
	int i;
	uint8_t *oid;
	size_t digest_len = got_hash_digest_length(packidx->algo);

	oid = packidx->hdr.sorted_ids + idx * digest_len;
	memcpy(oid, obj->id.hash, digest_len);
	obj->id.algo = packidx->algo;
	packidx->hdr.crc32[idx] = htobe32(obj->crc);
	if (obj->off < GOT_PACKIDX_OFFSET_VAL_IS_LARGE_IDX)
		packidx->hdr.offsets[idx] = htobe32(obj->off);
	else {
		packidx->hdr.offsets[idx] = htobe32(packidx->nlargeobj |
		    GOT_PACKIDX_OFFSET_VAL_IS_LARGE_IDX);
		packidx->hdr.large_offsets[packidx->nlargeobj] =
		    htobe64(obj->off);
		packidx->nlargeobj++;
	}

	for (i = obj->id.hash[0]; i <= 0xff; i++) {
		uint32_t n = be32toh(packidx->hdr.fanout_table[i]);
		packidx->hdr.fanout_table[i] = htobe32(n + 1);
	}
}

static int
indexed_obj_cmp(const void *pa, const void *pb)
{
	struct got_indexed_object *a, *b;

	a = (struct got_indexed_object *)pa;
	b = (struct got_indexed_object *)pb;
	return got_object_id_cmp(&a->id, &b->id);
}

static void
make_packidx(struct got_packidx *packidx, uint32_t nobj,
    struct got_indexed_object *objects)
{
	struct got_indexed_object *obj;
	int i;
	uint32_t idx = 0;

	qsort(objects, nobj, sizeof(struct got_indexed_object),
	    indexed_obj_cmp);

	memset(packidx->hdr.fanout_table, 0,
	    GOT_PACKIDX_V2_FANOUT_TABLE_ITEMS * sizeof(uint32_t));
	packidx->nlargeobj = 0;

	for (i = 0; i < nobj; i++) {
		obj = &objects[i];
		if (obj->valid)
			add_indexed_object(packidx, idx++, obj);
	}
}

static void
update_packidx(struct got_packidx *packidx, uint32_t nobj,
    struct got_indexed_object *obj)
{
	int idx;
	uint32_t nindexed = be32toh(packidx->hdr.fanout_table[0xff]);
	size_t digest_len = got_hash_digest_length(packidx->algo);
	uint8_t *from, *to;

	idx = find_object_idx(packidx, obj->id.hash);
	if (idx == -1)
		return; /* object already indexed */

	from = packidx->hdr.sorted_ids + idx * digest_len;
	to = from + digest_len;
	memmove(to, from, digest_len * (nindexed - idx));
	memmove(&packidx->hdr.offsets[idx + 1], &packidx->hdr.offsets[idx],
	    sizeof(uint32_t) * (nindexed - idx));

	add_indexed_object(packidx, idx, obj);
}

static const struct got_error *
report_progress(uint32_t nobj_total, uint32_t nobj_indexed, uint32_t nobj_loose,
    uint32_t nobj_resolved, struct got_ratelimit *rl,
    got_pack_index_progress_cb progress_cb, void *progress_arg)
{
	const struct got_error *err;
	int elapsed = 0;

	if (rl) {
		err = got_ratelimit_check(&elapsed, rl);
		if (err || !elapsed)
			return err;
	}

	return progress_cb(progress_arg, nobj_total, nobj_indexed, nobj_loose,
	    nobj_resolved);
}

const struct got_error *
got_pack_index(struct got_pack *pack, int idxfd, FILE *tmpfile,
    FILE *delta_base_file, FILE *delta_accum_file,
    struct got_object_id *pack_hash_expected,
    got_pack_index_progress_cb progress_cb, void *progress_arg,
    got_pack_object_verification_cb verification_cb, void *verification_arg,
    struct got_ratelimit *rl)
{
	const struct got_error *err;
	struct got_packfile_hdr hdr;
	struct got_packidx packidx;
	char buf[8];
	struct got_object_id pack_hash;
	uint32_t nobj, nvalid, nloose, nresolved = 0, i;
	struct got_indexed_object *objects = NULL, *obj;
	struct got_hash ctx;
	uint8_t packidx_hash[GOT_HASH_DIGEST_MAXLEN];
	ssize_t r, w;
	int pass, have_ref_deltas = 0, first_delta_idx = -1;
	size_t mapoff = 0;
	int p_indexed = 0, last_p_indexed = -1;
	int p_resolved = 0, last_p_resolved = -1;
	ssize_t digest_len;

	/* This has to be signed for lseek(2) later */
	digest_len = got_hash_digest_length(pack->algo);

	/* Require that pack file header and hash trailer are present. */
	if (pack->filesize < sizeof(hdr) + digest_len)
		return got_error_msg(GOT_ERR_BAD_PACKFILE,
		    "short pack file");

	if (pack->map) {
		memcpy(&hdr, pack->map, sizeof(hdr));
		mapoff += sizeof(hdr);
	} else {
		r = read(pack->fd, &hdr, sizeof(hdr));
		if (r == -1)
			return got_error_from_errno("read");
		if (r < sizeof(hdr))
			return got_error_msg(GOT_ERR_BAD_PACKFILE,
			    "short pack file");
	}

	if (hdr.signature != htobe32(GOT_PACKFILE_SIGNATURE))
		return got_error_msg(GOT_ERR_BAD_PACKFILE,
		    "bad packfile signature");
	if (hdr.version != htobe32(GOT_PACKFILE_VERSION))
		return got_error_msg(GOT_ERR_BAD_PACKFILE,
		    "bad packfile version");
	nobj = be32toh(hdr.nobjects);
	if (nobj == 0)
		return got_error_msg(GOT_ERR_BAD_PACKFILE,
		    "bad packfile with zero objects");

	/* We compute the hash of pack file contents and verify later on. */
	got_hash_init(&ctx, pack->algo);
	got_hash_update(&ctx, &hdr, sizeof(hdr));

	/*
	 * Create an in-memory pack index which will grow as objects
	 * IDs in the pack file are discovered. Only fields used to
	 * read deltified objects will be needed by the pack.c library
	 * code, so setting up just a pack index header is sufficient.
	 */
	memset(&packidx, 0, sizeof(packidx));
	packidx.hdr.magic = malloc(sizeof(uint32_t));
	if (packidx.hdr.magic == NULL)
		return got_error_from_errno("malloc");
	*packidx.hdr.magic = htobe32(GOT_PACKIDX_V2_MAGIC);
	packidx.hdr.version = malloc(sizeof(uint32_t));
	if (packidx.hdr.version == NULL) {
		err = got_error_from_errno("malloc");
		goto done;
	}
	*packidx.hdr.version = htobe32(GOT_PACKIDX_VERSION);
	packidx.hdr.fanout_table = calloc(GOT_PACKIDX_V2_FANOUT_TABLE_ITEMS,
	    sizeof(uint32_t));
	if (packidx.hdr.fanout_table == NULL) {
		err = got_error_from_errno("calloc");
		goto done;
	}
	packidx.hdr.sorted_ids = calloc(nobj, digest_len);
	if (packidx.hdr.sorted_ids == NULL) {
		err = got_error_from_errno("calloc");
		goto done;
	}
	packidx.hdr.crc32 = calloc(nobj, sizeof(uint32_t));
	if (packidx.hdr.crc32 == NULL) {
		err = got_error_from_errno("calloc");
		goto done;
	}
	packidx.hdr.offsets = calloc(nobj, sizeof(uint32_t));
	if (packidx.hdr.offsets == NULL) {
		err = got_error_from_errno("calloc");
		goto done;
	}
	packidx.algo = pack->algo;
	/* Large offsets table is empty for pack files < 2 GB. */
	if (pack->filesize >= GOT_PACKIDX_OFFSET_VAL_IS_LARGE_IDX) {
		packidx.hdr.large_offsets = calloc(nobj, sizeof(uint64_t));
		if (packidx.hdr.large_offsets == NULL) {
			err = got_error_from_errno("calloc");
			goto done;
		}
	}

	nvalid = 0;
	nloose = 0;
	objects = calloc(nobj, sizeof(struct got_indexed_object));
	if (objects == NULL)
		return got_error_from_errno("calloc");

	/*
	 * First pass: locate all objects and identify un-deltified objects.
	 *
	 * When this pass has completed we will know offset, type, size, and
	 * CRC information for all objects in this pack file. We won't know
	 * any of the actual object IDs of deltified objects yet since we
	 * will not yet attempt to combine deltas.
	 */
	pass = 1;
	for (i = 0; i < nobj; i++) {
		/* Don't send too many progress privsep messages. */
		p_indexed = ((i + 1) * 100) / nobj;
		if (p_indexed != last_p_indexed) {
			err = report_progress(nobj, i + 1, nloose, 0,
			    rl, progress_cb, progress_arg);
			if (err)
				goto done;
			last_p_indexed = p_indexed;
		}

		obj = &objects[i];
		obj->crc = crc32(0L, NULL, 0);

		/* Store offset to type+size information for this object. */
		if (pack->map) {
			obj->off = mapoff;
		} else {
			obj->off = lseek(pack->fd, 0, SEEK_CUR);
			if (obj->off == -1) {
				err = got_error_from_errno("lseek");
				goto done;
			}
		}

		err = read_packed_object(pack, obj, tmpfile, &ctx);
		if (err)
			goto done;

		if (pack->map) {
			mapoff += obj->tslen + obj->len;
		} else {
			if (lseek(pack->fd, obj->off + obj->tslen + obj->len,
			    SEEK_SET) == -1) {
				err = got_error_from_errno("lseek");
				goto done;
			}
		}

		if (obj->type == GOT_OBJ_TYPE_BLOB ||
		    obj->type == GOT_OBJ_TYPE_TREE ||
		    obj->type == GOT_OBJ_TYPE_COMMIT ||
		    obj->type == GOT_OBJ_TYPE_TAG) {
			if (verification_cb) {
				err = verification_cb(verification_arg,
				    &obj->id, obj->type, obj->size);
				if (err)
					goto done;
			}
			obj->valid = 1;
			nloose++;
		} else {
			if (first_delta_idx == -1)
				first_delta_idx = i;
			if (obj->type == GOT_OBJ_TYPE_REF_DELTA)
				have_ref_deltas = 1;
		}
	}
	nvalid = nloose;

	/*
	 * Having done a full pass over the pack file and can now
	 * verify its checksum.
	 */
	got_hash_final_object_id(&ctx, &pack_hash);

	if (got_object_id_cmp(pack_hash_expected, &pack_hash) != 0) {
		err = got_error(GOT_ERR_PACKFILE_CSUM);
		goto done;
	}

	/* Verify the hash checksum stored at the end of the pack file. */
	if (pack->map) {
		if (pack->filesize > SIZE_MAX) {
			err = got_error_fmt(GOT_ERR_RANGE,
			    "filesize %lld overflows size_t",
			    (long long)pack->filesize);
			goto done;
		}

		memcpy(pack_hash_expected, pack->map +
		    pack->filesize - digest_len,
		    digest_len);
	} else {
		ssize_t n;
		if (lseek(pack->fd, -digest_len, SEEK_END) == -1) {
			err = got_error_from_errno("lseek");
			goto done;
		}
		n = read(pack->fd, pack_hash_expected, digest_len);
		if (n == -1) {
			err = got_error_from_errno("read");
			goto done;
		}
		if (n != digest_len) {
			err = got_error(GOT_ERR_IO);
			goto done;
		}
	}
	if (got_object_id_cmp(pack_hash_expected, &pack_hash) != 0) {
		err = got_error_msg(GOT_ERR_BAD_PACKFILE,
		    "bad checksum in pack file trailer");
		goto done;
	}

	if (first_delta_idx == -1)
		first_delta_idx = 0;

	/* In order to resolve ref deltas we need an in-progress pack index. */
	if (have_ref_deltas)
		make_packidx(&packidx, nobj, objects);

	/*
	 * Second pass: We can now resolve deltas to compute the IDs of
	 * objects which appear in deltified form. Because deltas can be
	 * chained this pass may require a couple of iterations until all
	 * IDs of deltified objects have been discovered.
	 */
	pass++;
	while (nvalid != nobj) {
		int n = 0;
		/*
		 * This loop will only run once unless the pack file
		 * contains ref deltas which refer to objects located
		 * later in the pack file, which is unusual.
		 * Offset deltas can always be resolved in one pass
		 * unless the packfile is corrupt.
		 */
		for (i = first_delta_idx; i < nobj; i++) {
			int resolved_type;
			uint64_t resolved_size;

			obj = &objects[i];
			if (obj->type != GOT_OBJ_TYPE_REF_DELTA &&
			    obj->type != GOT_OBJ_TYPE_OFFSET_DELTA)
				continue;

			if (obj->valid)
				continue;

			if (pack->map == NULL && lseek(pack->fd,
			    obj->off + obj->tslen, SEEK_SET) == -1) {
				err = got_error_from_errno("lseek");
				goto done;
			}

			err = resolve_deltified_object(&resolved_type,
			    &resolved_size, pack, &packidx, obj,
			    tmpfile, delta_base_file, delta_accum_file);
			if (err) {
				if (err->code != GOT_ERR_NO_OBJ)
					goto done;
				/*
				 * We cannot resolve this object yet because
				 * a delta base is unknown. Try again later.
				 */
				continue;
			}
			if (verification_cb) {
				err = verification_cb(verification_arg,
				    &obj->id, resolved_type, resolved_size);
				if (err)
					goto done;
			}
			obj->valid = 1;
			n++;
			if (have_ref_deltas)
				update_packidx(&packidx, nobj, obj);
			/* Don't send too many progress privsep messages. */
			p_resolved = ((nresolved + n) * 100) / nobj;
			if (p_resolved != last_p_resolved) {
				err = report_progress(nobj, nobj,
				    nloose, nresolved + n, rl,
				    progress_cb, progress_arg);
				if (err)
					goto done;
				last_p_resolved = p_resolved;
			}

		}
		if (pass++ > 3 && n == 0) {
			err = got_error_msg(GOT_ERR_BAD_PACKFILE,
			    "could not resolve any of deltas; packfile could "
			    "be corrupt");
			goto done;
		}
		nresolved += n;
		nvalid += n;
	}

	if (nloose + nresolved != nobj) {
		static char msg[64];
		snprintf(msg, sizeof(msg), "discovered only %d of %d objects",
		    nloose + nresolved, nobj);
		err = got_error_msg(GOT_ERR_BAD_PACKFILE, msg);
		goto done;
	}

	err = report_progress(nobj, nobj, nloose, nresolved, NULL,
	    progress_cb, progress_arg);
	if (err)
		goto done;

	make_packidx(&packidx, nobj, objects);

	free(objects);
	objects = NULL;

	got_hash_init(&ctx, pack->algo);
	putbe32(buf, GOT_PACKIDX_V2_MAGIC);
	putbe32(buf + 4, GOT_PACKIDX_VERSION);
	err = got_pack_hwrite(idxfd, buf, 8, &ctx);
	if (err)
		goto done;
	err = got_pack_hwrite(idxfd, packidx.hdr.fanout_table,
	    GOT_PACKIDX_V2_FANOUT_TABLE_ITEMS * sizeof(uint32_t), &ctx);
	if (err)
		goto done;
	err = got_pack_hwrite(idxfd, packidx.hdr.sorted_ids,
	    nobj * digest_len, &ctx);
	if (err)
		goto done;
	err = got_pack_hwrite(idxfd, packidx.hdr.crc32,
	    nobj * sizeof(uint32_t), &ctx);
	if (err)
		goto done;
	err = got_pack_hwrite(idxfd, packidx.hdr.offsets,
	    nobj * sizeof(uint32_t), &ctx);
	if (err)
		goto done;
	if (packidx.nlargeobj > 0) {
		err = got_pack_hwrite(idxfd, packidx.hdr.large_offsets,
		    packidx.nlargeobj * sizeof(uint64_t), &ctx);
		if (err)
			goto done;
	}
	err = got_pack_hwrite(idxfd, &pack_hash.hash, digest_len, &ctx);
	if (err)
		goto done;

	got_hash_final(&ctx, packidx_hash);
	w = write(idxfd, packidx_hash, digest_len);
	if (w == -1) {
		err = got_error_from_errno("write");
		goto done;
	}
	if (w != digest_len) {
		err = got_error(GOT_ERR_IO);
		goto done;
	}
done:
	free(objects);
	free(packidx.hdr.magic);
	free(packidx.hdr.version);
	free(packidx.hdr.fanout_table);
	free(packidx.hdr.sorted_ids);
	free(packidx.hdr.offsets);
	free(packidx.hdr.large_offsets);
	return err;
}
