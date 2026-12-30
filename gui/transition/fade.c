// SPDX-License-Identifier: GPL-3.0-only
/*
 * Copyright (c) 2026 Troy Mitchell <me@troy-y.org>
 *
 * The fade: the caller's image of the old page, in front of the new one, goes from opaque to
 * clear. Each frame only draws that one image at a lower opacity over the new page as it is;
 * the new page is never blended itself.
 */
#include "transition/run.h"

#include <string.h>

/* The image is put back as it was given, hidden; done may start the next transition */
static void end(struct tr_run *r)
{
	void (*done)(void *user, bool completed) = r->done;
	void *user = r->user;

	lv_obj_set_hidden(r->obj[OUT], true);
	lv_obj_remove_local_style_prop(r->obj[OUT], LV_STYLE_OPA, 0);
	r->active = false;
	if (done != NULL)
		done(user, true);
}

static void frame(void *user, int32_t value, bool final)
{
	struct tr_run *r = user;
	if (final)
		end(r);
	else
		lv_obj_set_style_opa(r->obj[OUT], value, 0);
}

struct tr_run *tr_fade(lv_obj_t *in, lv_obj_t *out, void (*done)(void *user, bool completed),
		       void *user)
{
	struct tr_run *r;

	if (in == NULL || out == NULL || in == out)
		return NULL;
	r = tr_claim(in, out);
	if (!r)
		return NULL;
	r->kind = TR_KIND_FADE;
	r->obj[IN] = in;
	r->obj[OUT] = out;
	r->done = done;
	r->user = user;
	r->active = true;
	lv_obj_set_hidden(in, false);
	/* An image over the new page that took input would keep it from the page */
	lv_obj_set_clickable(out, false);
	lv_obj_set_hidden(out, false);
	lv_obj_move_foreground(out);
	lv_obj_set_style_opa(out, LV_OPA_COVER, 0);
	gui_motion_set(&r->motion, 255, 0);
	gui_motion_to(&r->motion, 0, CONFIG_JANUS_TR_FADE_MS, frame, r);
	return r;
}

void tr_fade_finish(struct tr_run *r)
{
	gui_motion_stop(&r->motion);
	end(r);
}
