/*	$OpenBSD: name2id.c,v 1.17 2026/12/10 08:30:34 claudio Exp $ */

/*
 * Copyright (c) 2004, 2005 Henning Brauer <henning@openbsd.org>
 *
 * Permission to use, copy, modify, and distribute this software for any
 * purpose with or without fee is hereby granted, provided that the above
 * copyright notice and this permission notice appear in all copies.
 *
 * THE SOFTWARE IS PROVIDED "AS IS" AND THE AUTHOR DISCLAIMS ALL WARRANTIES
 * WITH REGARD TO THIS SOFTWARE INCLUDING ALL IMPLIED WARRANTIES OF
 * MERCHANTABILITY AND FITNESS. IN NO EVENT SHALL THE AUTHOR BE LIABLE FOR
 * ANY SPECIAL, DIRECT, INDIRECT, OR CONSEQUENTIAL DAMAGES OR ANY DAMAGES
 * WHATSOEVER RESULTING FROM LOSS OF MIND, USE, DATA OR PROFITS, WHETHER IN
 * AN ACTION OF CONTRACT, NEGLIGENCE OR OTHER TORTIOUS ACTION, ARISING OUT
 * OF OR IN CONNECTION WITH THE USE OR PERFORMANCE OF THIS SOFTWARE.
 */

#include <sys/types.h>
#include <sys/socket.h>

#include <net/route.h>

#include <errno.h>
#include <stdlib.h>
#include <string.h>

#include "bgpd.h"
#include "log.h"

#define	IDVAL_MAX	50000

struct n2id_label {
	char			*name;
	int			 ref;
};

struct n2id_labels {
	struct bitmap		 bitmap;
	struct n2id_label	*labels;
	size_t			 labelslen;
};

static uint16_t		 _name2id(struct n2id_labels *, const char *);
static const char	*_id2name(struct n2id_labels *, uint16_t);
static void		 _unref(struct n2id_labels *, uint16_t);
static uint16_t		 _ref(struct n2id_labels *, uint16_t);

struct n2id_labels	rt_labels;
struct n2id_labels	pftable_labels;

uint16_t
rtlabel_name2id(const char *name)
{
	return (_name2id(&rt_labels, name));
}

const char *
rtlabel_id2name(uint16_t id)
{
	return (_id2name(&rt_labels, id));
}

void
rtlabel_unref(uint16_t id)
{
	_unref(&rt_labels, id);
}

uint16_t
rtlabel_ref(uint16_t id)
{
	return (_ref(&rt_labels, id));
}

uint16_t
pftable_name2id(const char *name)
{
	return (_name2id(&pftable_labels, name));
}

const char *
pftable_id2name(uint16_t id)
{
	return (_id2name(&pftable_labels, id));
}

void
pftable_unref(uint16_t id)
{
	_unref(&pftable_labels, id);
}

uint16_t
pftable_ref(uint16_t id)
{
	return (_ref(&pftable_labels, id));
}

static struct n2id_label *
_namelookup(struct n2id_labels *head, const char *name, uint16_t *id)
{
	struct n2id_label	*label;
	size_t			 i;

	if (!name[0])
		return (NULL);

	for (i = 0; i < head->labelslen; i++) {
		label = &head->labels[i];
		if (label->name != NULL && strcmp(name, label->name) == 0) {
			*id = i;
			return (label);
		}
	}

	return (NULL);
}

static struct n2id_label *
_idlookup(struct n2id_labels *head, uint16_t id)
{
	if (id == 0)
		return (NULL);

	if (id >= head->labelslen)
		return (NULL);

	if (head->labels[id].name == NULL)
		return (NULL);

	return (&head->labels[id]);
}

static void
_free(struct n2id_labels *head, struct n2id_label *label, uint16_t id)
{
	bitmap_id_put(&head->bitmap, id);
	free(label->name);
	label->name = NULL;
}

/*
 * Try to convert a name into id. If something fails 0 is returned which
 * is the ID of the empty label.
 */
static uint16_t
_name2id(struct n2id_labels *head, const char *name)
{
	struct n2id_label	*label;
	uint32_t		 bid;
	uint16_t		 id;

	if ((label = _namelookup(head, name, &id)) != NULL) {
		label->ref++;
		return (id);
	}

	/* no name, no id */
	if (!name[0])
		return (0);

	if (bitmap_id_get(&head->bitmap, &bid) == -1)
		return (0);

	if (bid > IDVAL_MAX)
		return (0);

	id = bid;
	if (id >= head->labelslen) {
		struct n2id_label *new;
		size_t newsize;

		newsize = bitmap_get_size(&head->bitmap);
		if ((new = reallocarray(head->labels, newsize,
		    sizeof(*new))) == NULL)
			fatal(__func__);
		memset(&new[head->labelslen], 0,
		    sizeof(*new) * (newsize - head->labelslen));
		head->labels = new;
		head->labelslen = newsize;
	}

	label = &head->labels[id];
	if ((label->name = strdup(name)) == NULL) {
		_free(head, label, id);
		return (0);
	}
	label->ref++;

	return (id);
}

static const char *
_id2name(struct n2id_labels *head, uint16_t id)
{
	struct n2id_label	*label;

	if ((label = _idlookup(head, id)) != NULL) 
		return (label->name);

	return ("");
}

static void
_unref(struct n2id_labels *head, uint16_t id)
{
	struct n2id_label	*label;

	if ((label = _idlookup(head, id)) != NULL) {
		if (--label->ref == 0)
			_free(head, label, id);
	}
}

static uint16_t
_ref(struct n2id_labels *head, uint16_t id)
{
	struct n2id_label	*label;

	if ((label = _idlookup(head, id)) != NULL) {
		++label->ref;
		return (id);
	}

	/* id not found, treat like no id  */
	return (0);
}
