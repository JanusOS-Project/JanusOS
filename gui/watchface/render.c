// SPDX-License-Identifier: GPL-3.0-only
/*
 * Copyright (c) 2026 Troy Mitchell <me@troy-y.org>
 *
 * Incremental off-screen watch face renderer: registers or prepares a face,
 * builds its widget tree one view_step() per GUI turn on a detached screen,
 * then syncs bindings, lays out and captures an RGB565 snapshot. The active
 * face's text directory is restored before every return. GUI thread only.
 */
#include "watchface/check.h"
#include "watchface/watchface.h"

#include "bind/bind.h"
#include "gui/face.h"
#include "gui/gui.h"
#include "gui/measure.h"
#include "loader/loader.h"
#include "loader/view.h"
#include "text/text.h"

#include <string.h>

int watchface_render_begin(struct face_render *r, const char *name)
{
	int cur, prev_ready, k;
	bool other, prepared = false;

	if (!r || !name)
		return -1;
	memset(r, 0, sizeof(*r));
	r->index = -1;

	/* Foreground render wins over background validation. */
	if (watchface_check_active())
		gui_face_check_cancel();

	cur = watchface_cur();
	prev_ready = watchface_ready();
	other = cur < 0 || strcmp(name, gui_face_current()) != 0;
	if (other) {
		if (cur < 0) {
			k = watchface_register(name);
		} else if (gui_face_prepare(name) == 0) {
			k = watchface_ready();
			prepared = k != prev_ready;
		} else {
			k = -1;
		}
		if (k < 0)
			return -1;
	} else {
		k = cur;
	}

	r->scr = lv_obj_create(NULL);
	if (!r->scr)
		goto fail;
	lv_obj_remove_style_all(r->scr);
	lv_obj_set_style_bg_color(r->scr, lv_color_black(), 0);
	lv_obj_set_style_bg_opa(r->scr, LV_OPA_COVER, 0);

	r->view = view_begin(r->scr, watchface_comp_name(k));
	if (!r->view) {
		lv_obj_delete(r->scr);
		r->scr = NULL;
		goto fail;
	}

	r->index = k;
	r->other = other;
	r->prepared = prepared;
	watchface_hold(k);
	return 0;

fail:
	if (prepared && watchface_ready() == k)
		gui_face_prepare(NULL);
	else if (other && cur < 0)
		watchface_release(k);
	return -1;
}

int watchface_render_step(struct face_render *r, lv_draw_buf_t **out)
{
	lv_draw_buf_t *buf = NULL;
	uint32_t stamp;
	lv_obj_t *view;
	int warnings, rc;

	if (out)
		*out = NULL;
	if (!r || !r->view || !r->scr)
		return -1;

	if (r->other)
		text_set_face_dir(watchface_dir(r->index));

	loader_capture_begin();
	stamp = ui_trace_begin();
	watchface_set_building(r->index);
	rc = view_step(r->view);
	watchface_set_building(-1);
	ui_trace_end(UI_CREATE, stamp, rc == 1);
	warnings = loader_capture_end();

	if (warnings > 0 || rc < 0) {
		if (r->other)
			text_set_face_dir(watchface_dir(watchface_cur()));
		watchface_render_cancel(r);
		return -1;
	}
	if (rc == 0) {
		if (r->other)
			text_set_face_dir(watchface_dir(watchface_cur()));
		return 0;
	}

	view = view_end(r->view, true);
	r->view = NULL;
	if (view) {
		bind_sync();
		gui_layout(r->scr);
		buf = gui_snapshot(r->scr, LV_COLOR_FORMAT_RGB565);
	}
	if (r->other)
		text_set_face_dir(watchface_dir(watchface_cur()));

	lv_obj_delete(r->scr);
	r->scr = NULL;
	watchface_unhold(r->index);
	bind_sync();
	if (!buf && r->prepared && watchface_ready() == r->index)
		gui_face_prepare(NULL);
	else
		watchface_release(r->index);
	r->index = -1;
	r->other = false;
	r->prepared = false;

	if (out)
		*out = buf;
	return buf ? 1 : -1;
}

void watchface_render_cancel(struct face_render *r)
{
	if (!r || (!r->view && !r->scr))
		return;
	if (r->view) {
		view_end(r->view, false);
		r->view = NULL;
	}
	if (r->scr) {
		lv_obj_delete(r->scr);
		r->scr = NULL;
	}
	watchface_unhold(r->index);
	bind_sync();
	if (r->prepared && watchface_ready() == r->index)
		gui_face_prepare(NULL);
	else
		watchface_release(r->index);
	r->index = -1;
	r->other = false;
	r->prepared = false;
}
