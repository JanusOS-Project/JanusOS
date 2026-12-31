// SPDX-License-Identifier: GPL-3.0-only
/*
 * Copyright (c) 2026 Troy Mitchell <me@troy-y.org>
 *
 * The Picture element of pages (gui/picture.h): an image of LVGL's whose source is what a subject
 * points at, one subject for each name.
 */
#include "gui/picture.h"

#include "core/core.h"
#include "gui/motion.h"
#include "gui/still.h"
#include "loader/loader.h"
#include "src/misc/cache/instance/lv_image_cache.h"

#include <stdlib.h>
#include <string.h>

#define NAMES 4
/* A subject once it is used, by a page or by code, whichever comes first; kept for good */
static struct {
	char name[24];
	lv_subject_t *subject;
} s_names[NAMES];

/* The spring, 1 being ONE: how it is pulled, (2 pi / its period)^2, and held back, twice its
 * damping times 2 pi / its period, both per s: 0.5 s and 0.68. It goes past by 5 percent */
#define ONE	65536
#define PULL	158
#define DRAG	17
#define STEP_MS 4
/* Less than half a px, and slow: at rest. Frames farther apart than GAP_MS are no motion */
#define NEAR   128
#define SLOW   4096
#define GAP_MS 256

struct picture {
	lv_obj_t *obj;
	struct gui_motion motion;
	/* Its size, the one it goes to and its speed a second */
	int32_t size, target, speed;
	uint32_t last;
};

/* The subject of a name. NULL for one too many or too long, and without memory */
static lv_subject_t *subject_of(const char *name)
{
	unsigned int i = 0;

	while (i < NAMES && s_names[i].subject && strcmp(s_names[i].name, name))
		i++;
	if (i == NAMES || strlen(name) >= sizeof(s_names[i].name))
		return NULL;
	if (!s_names[i].subject) {
		s_names[i].subject = lv_subject_create(LV_SUBJECT_TYPE_POINTER);
		strcpy(s_names[i].name, name);
	}
	return s_names[i].subject;
}

int gui_picture_set(const char *name, const lv_draw_buf_t *image)
{
	lv_subject_t *subject = subject_of(name);
	const void *before;

	if (!subject)
		return -1;
	before = lv_subject_get_pointer(subject);
	lv_subject_set_pointer(subject, (void *)image);
	/* Its place in memory may be another picture's next */
	if (before)
		lv_image_cache_drop(before);
	return 0;
}

static void show(lv_observer_t *observer, lv_subject_t *subject)
{
	lv_obj_t *obj = lv_observer_get_target_obj(observer);

	gui_still_changed(obj);
	lv_image_set_src(obj, lv_subject_get_pointer(subject));
}

static void draw(struct picture *p)
{
	int32_t scale = (p->size + ONE / LV_SCALE_NONE / 2) / (ONE / LV_SCALE_NONE);

	if (scale == lv_image_get_scale_x(p->obj))
		return;
	gui_still_changed(p->obj);
	lv_image_set_scale(p->obj, (uint32_t)scale);
}

static void frame(void *owner, int32_t now, bool final)
{
	struct picture *p = owner;
	uint32_t ms = (uint32_t)now - p->last;

	(void) final;
	for (; ms <= GAP_MS && ms >= STEP_MS; ms -= STEP_MS) {
		p->last += STEP_MS;
		p->speed += ((int64_t)(p->target - p->size) * PULL - (int64_t)p->speed * DRAG) *
			    STEP_MS / 1000;
		p->size += p->speed * STEP_MS / 1000;
	}
	if (ms > GAP_MS || !lv_obj_is_visible(p->obj) ||
	    (abs(p->target - p->size) < NEAR && abs(p->speed) < SLOW)) {
		gui_motion_stop(&p->motion);
		p->size = p->target;
		p->speed = 0;
	}
	draw(p);
}

static void scaled(lv_observer_t *observer, lv_subject_t *subject)
{
	struct picture *p = lv_observer_get_user_data(observer);

	p->target = lv_subject_get_int(subject) * ONE / 100;
	if (p->motion.active || p->target == p->size)
		return;
	p->last = lv_tick_get();
	/* What nobody sees is there at once */
	if (gui_dark() || !lv_obj_is_visible(p->obj) || !gui_motion_run(&p->motion, frame, p)) {
		p->size = p->target;
		draw(p);
	}
}

static void deleted(lv_event_t *e)
{
	struct picture *p = lv_event_get_user_data(e);

	gui_motion_stop(&p->motion);
	lv_free(p);
}

static lv_obj_t *create(lv_obj_t *parent)
{
	lv_obj_t *obj = lv_image_create(parent);
	struct picture *p = obj ? lv_malloc_zeroed(sizeof(*p)) : NULL;

	if (!p || !lv_obj_add_event_cb(obj, deleted, LV_EVENT_DELETE, p)) {
		lv_free(p);
		if (obj)
			lv_obj_delete(obj);
		return NULL;
	}
	p->obj = obj;
	p->size = p->target = ONE;
	lv_obj_set_user_data(obj, p);
	lv_image_set_inner_align(obj, LV_IMAGE_ALIGN_CENTER);
	return obj;
}

static void attribute(lv_obj_t *obj, const char *name, const char *value)
{
	bool image = !strcmp(name, "name");
	lv_subject_t *subject = image ? subject_of(value) : loader_attr_subject(value);

	if (image && !subject)
		LV_LOG_WARN("no room for the picture \"%s\"", value);
	if (subject)
		(void)lv_subject_add_observer_obj(subject, image ? show : scaled, obj,
						  lv_obj_get_user_data(obj));
}

int picture_init(void)
{
	static const char *const attributes[] = { "name", "scaleBind", NULL };

	return loader_add_widget("Picture", create, attributes, attribute);
}
