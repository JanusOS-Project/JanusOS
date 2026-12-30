// SPDX-License-Identifier: GPL-3.0-only
/*
 * Copyright (c) 2026 Troy Mitchell <me@troy-y.org>
 *
 * The transitions running, a fixed number of them, and which objects each of them has.
 */
#include "transition/run.h"

static struct tr_run runs[8];
static uint32_t serial;

struct tr_run *tr_for(lv_obj_t *obj)
{
	if (obj)
		for (unsigned i = 0; i < 8; i++)
			if (runs[i].active && runs[i].kind != TR_KIND_REST &&
			    (runs[i].obj[IN] == obj || runs[i].obj[OUT] == obj))
				return &runs[i];
	return NULL;
}

struct tr_run *tr_next(struct tr_run *r)
{
	for (unsigned i = r ? (unsigned)(r - runs) + 1 : 0; i < 8; i++)
		if (runs[i].active)
			return &runs[i];
	return NULL;
}

uint32_t tr_serial(const struct tr_run *r)
{
	return r && r->active ? r->serial : 0;
}

bool tr_busy(void)
{
	for (unsigned i = 0; i < 8; i++)
		if (runs[i].active)
			return true;
	return false;
}

struct tr_run *tr_claim(lv_obj_t *in, lv_obj_t *out)
{
	struct tr_run *a = tr_for(in), *b = tr_for(out);
	uint32_t id = tr_serial(b);

	tr_finish(a);
	if (id && id == tr_serial(b))
		tr_finish(b);
	/* Completion may have deleted or claimed one of the objects. */
	if (tr_for(in) || tr_for(out) || (in && !lv_obj_is_valid(in)) ||
	    (out && !lv_obj_is_valid(out)))
		return NULL;
	for (unsigned i = 0; i < 8; i++) {
		if (runs[i].active)
			continue;
		if (!++serial)
			++serial;
		runs[i] = (struct tr_run){ .serial = serial, .active = true, .obj = { in, out } };
		return &runs[i];
	}
	return NULL;
}
