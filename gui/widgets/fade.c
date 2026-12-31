// SPDX-License-Identifier: GPL-3.0-only
/*
 * Copyright (c) 2026 Troy Mitchell <me@troy-y.org>
 *
 * The element for something that comes when it is needed and goes again:
 *
 *   <Fade bind="player.turning" ...>...</Fade>
 *
 * It shows all it holds while the integer is not 0. Only its opacity changes: it keeps its place,
 * and one that is not seen costs nothing.
 */
#include "core/core.h"
#include "gui/motion.h"
#include "gui/still.h"
#include "loader/loader.h"

/* It comes and it goes, in ms */
#define IN_MS  120
#define OUT_MS 300

struct fade {
	lv_obj_t *obj;
	struct gui_motion motion;
};

static void frame(void *owner, int32_t opacity, bool final)
{
	struct fade *f = owner;

	if (!final && !lv_obj_is_visible(f->obj)) {
		gui_motion_finish(&f->motion);
		return;
	}
	gui_still_changed(f->obj);
	lv_obj_set_style_opa(f->obj, (lv_opa_t)LV_CLAMP(0, opacity, 255), 0);
}

static void changed(lv_observer_t *observer, lv_subject_t *subject)
{
	struct fade *f = lv_observer_get_user_data(observer);
	int32_t to = lv_subject_get_int(subject) ? LV_OPA_COVER : LV_OPA_TRANSP;
	bool seen = !gui_dark() && lv_obj_is_visible(f->obj);

	if (to == f->motion.target)
		return;
	gui_motion_to(&f->motion, to, !seen ? 0 : to ? IN_MS : OUT_MS, frame, f);
}

static void deleted(lv_event_t *e)
{
	struct fade *f = lv_event_get_user_data(e);

	gui_motion_stop(&f->motion);
	lv_free(f);
}

static lv_obj_t *create(lv_obj_t *parent)
{
	lv_obj_t *obj = lv_obj_create(parent);
	struct fade *f = obj ? lv_malloc_zeroed(sizeof(*f)) : NULL;

	if (!f || !lv_obj_add_event_cb(obj, deleted, LV_EVENT_DELETE, f)) {
		lv_free(f);
		if (obj)
			lv_obj_delete(obj);
		return NULL;
	}
	f->obj = obj;
	lv_obj_set_user_data(obj, f);
	lv_obj_remove_style_all(obj);
	lv_obj_set_clickable(obj, false);
	lv_obj_set_scrollable(obj, false);
	lv_obj_set_style_opa(obj, LV_OPA_TRANSP, 0);
	return obj;
}

static void attribute(lv_obj_t *obj, const char *name, const char *value)
{
	lv_subject_t *subject = loader_attr_subject(value);

	LV_UNUSED(name);
	if (subject)
		(void)lv_subject_add_observer_obj(subject, changed, obj, lv_obj_get_user_data(obj));
}

int fade_init(void)
{
	static const char *const attributes[] = { "bind", NULL };

	return loader_add_widget("Fade", create, attributes, attribute);
}
