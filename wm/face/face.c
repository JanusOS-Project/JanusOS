// SPDX-License-Identifier: GPL-3.0-only
/*
 * Copyright (c) 2026 Troy Mitchell <me@troy-y.org>
 *
 * The system page "face": what the gui's watch face engine builds, put on the root layer by the
 * page manager like an app's home page; a finger held on it opens the face picker (picker.c).
 *
 * All of it runs on the gui thread.
 */
#include "wm/face.h"

#include "gui/face.h"
#include "gui/gui.h"
#include "gui/still.h"
#include "gui/crown.h"

#include "osal/osal.h"
#include "osal/log.h"
#include "signs.h"
#include "wm/input.h"

#include <stdio.h>

LOG_MODULE_DECLARE(wm, CONFIG_JANUS_WM_LOG_LEVEL);

/*
 * The face page, while it is built: its box; the view, a plain box filling it, which create()
 * returns and the page manager hands back to destroy(); and the face in the view. Another face
 * put on is built into the same view, so the view the page manager holds stays the page's. The
 * system's signs (signs.h) lie over any of them.
 */
static lv_obj_t *s_host;
static lv_obj_t *s_view;
static lv_obj_t *s_face;

static lv_obj_t *face_create(lv_obj_t *host)
{
	lv_obj_t *view = lv_obj_create(host);

	if (view == NULL)
		return NULL;
	lv_obj_remove_style_all(view);
	lv_obj_set_clickable(view, false);
	lv_obj_set_scrollable(view, false);
	lv_obj_set_size(view, lv_pct(100), lv_pct(100));
	s_face = gui_face_create(view);
	if (s_face == NULL) {
		lv_obj_delete(view);
		return NULL;
	}
	s_host = host;
	s_view = view;
	signs_show(view);
	return view;
}

static void face_destroy(lv_obj_t *view)
{
	/* The picker is beside the face page, and goes with it */
	picker_close();
	if (view != s_view) {
		/* Not the view create() gave: leave it, rather than delete what may be gone */
		LOG_INF("face: asked to delete a view that is not the face page's");
		return;
	}
	signs_drop();
	gui_face_delete(s_face);
	lv_obj_delete(view);
	s_host = NULL;
	s_view = NULL;
	s_face = NULL;
}

/* Held on the face: the picker opens */
static int face_hold(void)
{
	return picker_open();
}

/*
 * A crown turn on the face page: the face's own crown targets, with the face in use, which is
 * rebuilt into the same view when another is put on. Another view, which the page manager does
 * not ask with, leaves the turn.
 */
static bool face_turn(lv_obj_t *view, const struct wm_input *ev)
{
	if (view != s_view)
		return false;
	return gui_crown_turn(s_face, ev->steps, ev->phases);
}

const struct pm_sys_page face_page = {
	.name = "face",
	.create = face_create,
	.destroy = face_destroy,
	.hold = face_hold,
	.turn = face_turn,
};

lv_obj_t *face_host(void)
{
	return s_host;
}

/*
 * The engine put another face on: the face page, if it is built, shows it at once. The picker,
 * which puts faces on, has the face page hidden and zooms a picture of it up afterwards; another
 * face put on through face/watchface_set alone just shows.
 */
static void face_changed(void *user)
{
	(void)user;
	if (s_view == NULL)
		return;
	gui_still_changed(s_host);
	gui_face_delete(s_face);
	s_face = gui_face_create(s_view);
	if (s_face == NULL)
		LOG_INF("face: the new face does not build");
	signs_raise();
}

static uint32_t validation_begin;
static bool validating;

static void check_faces(void *owner)
{
	int rc = gui_face_check();

	if (rc < 0) {
		if (!gui_defer(check_faces, owner))
			return;
		gui_face_check_cancel();
	} else if (rc) {
		LOG_INF("face: %d faces tried in %u ms", rc,
			(unsigned)(osal_time_ms() - validation_begin));
	}
	validating = false;
}

void face_check_background(bool enable)
{
	if (enable) {
		if (!validating) {
			validation_begin = osal_time_ms();
			validating = !gui_defer(check_faces, &validating);
		}
	} else if (validating) {
		gui_cancel(&validating);
		validating = false;
		gui_face_check_cancel();
	}
}

int face_init(void)
{
	if (gui_face_init() != 0)
		return -1;
	gui_face_on_change(face_changed, NULL);
	return 0;
}
