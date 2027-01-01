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
			if (runs[i].active && runs[i].serial &&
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

void tr_finish_all(void)
{
	/* What one's end starts goes the same way, as long as that is not without end */
	for (unsigned i = 0; i < 2 * 8 && tr_busy(); i++)
		tr_finish(tr_next(NULL));
}

void tr_renumber(struct tr_run *r)
{
	if (!++serial)
		++serial;
	r->serial = serial;
}

lv_obj_t *tr_view(lv_obj_t *parent, const lv_area_t *there, lv_event_cb_t draw, struct tr_run *r)
{
	lv_obj_t *v = lv_obj_create(parent);

	if (!v)
		return NULL;
	lv_obj_remove_style_all(v);
	lv_obj_set_ignore_layout(v, true);
	lv_obj_set_clickable(v, false);
	/* So that LVGL draws nothing behind it */
	lv_obj_set_style_bg_opa(v, LV_OPA_COVER, 0);
	lv_obj_set_size(v, lv_area_get_width(there), lv_area_get_height(there));
	lv_obj_set_pos(v, there->x1, there->y1);
	lv_obj_add_event_cb(v, draw, LV_EVENT_DRAW_MAIN | LV_EVENT_PREPROCESS, r);
	return v;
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
		runs[i] = (struct tr_run){ .active = true, .obj = { in, out } };
		tr_renumber(&runs[i]);
		return &runs[i];
	}
	return NULL;
}
