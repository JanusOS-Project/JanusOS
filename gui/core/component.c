// SPDX-License-Identifier: GPL-3.0-only
/*
 * Copyright (c) 2026 Troy Mitchell <me@troy-y.org>
 *
 * The system's own components, for the window management's screens: each registered once, by
 * name, and built as often as needed. They have no topics of their own, so nothing is dropped
 * when one goes; what it was bound to is let go at the next bind_sync().
 */
#include "gui/measure.h"
#include "bind/bind.h"
#include "gui/gui.h"
#include "resources/path.h"
#include "loader/loader.h"
#include "loader/view.h"

#include <string.h>

#define MAX_COMPONENTS 12

struct component {
	const char *name;
	unsigned int revision;
	unsigned int live;
};

static struct component components[MAX_COMPONENTS];

static struct component *lookup(const char *name)
{
	for (size_t i = 0; i < MAX_COMPONENTS; ++i)
		if (components[i].name && !strcmp(components[i].name, name))
			return &components[i];
	return NULL;
}

static void released(lv_event_t *event)
{
	struct component *c = lv_event_get_user_data(event);

	c->live--;
}

int gui_component_register(const char *name, const char *path)
{
	unsigned int revision = resource_revision();
	struct component *c;

	if (!name || !path)
		return -1;
	c = lookup(name);
	/* A component's fonts must outlive every object built from it. */
	if (c && (c->live || c->revision == revision))
		return 0;
	for (size_t i = 0; !c && i < MAX_COMPONENTS; ++i)
		if (!components[i].name)
			c = &components[i];
	if (!c)
		return -1;
	c->name = NULL;
	if (loader_component(name, path))
		return -1;
	c->name = name;
	c->revision = revision;
	return 0;
}

lv_obj_t *gui_component_create(lv_obj_t *parent, const char *name)
{
	struct component *c;
	lv_obj_t *obj;

	if (!parent || !name)
		return NULL;
	c = lookup(name);
	if (!c)
		return NULL;
	obj = loader_create(parent, name);
	if (obj) {
		c->live++;
		lv_obj_add_event_cb(obj, released, LV_EVENT_DELETE, c);
		bind_sync();
	}
	return obj;
}

/* At most one speculative tree, on a screen that is never loaded. */
static struct component *pending;
static lv_obj_t *stage, *view;
static int label;
static bool ready;
static struct view_builder *builder;

static void discard(void)
{
	view_end(builder, false);
	builder = NULL;
	pending = NULL;
	view = NULL;
	if (stage) {
		lv_obj_delete(stage);
		stage = NULL;
		bind_sync();
	}
}

void gui_component_release(const char *name)
{
	struct component *c = lookup(name);

	if (!c)
		return;
	if (pending == c)
		discard();
	if (!c->live) {
		bind_sync();
		loader_component_drop(c->name);
		c->name = NULL;
	}
}

/* TinyTTF fetches outlines on first draw. Limit temporary images to one label. */
static lv_obj_tree_walk_res_t warm_label(lv_obj_t *obj, void *data)
{
	int *skip = data;
	lv_draw_buf_t *image;

	if (!lv_obj_has_class(obj, &lv_label_class) || (*skip)-- > 0)
		return LV_OBJ_TREE_WALK_NEXT;
	image = gui_snapshot(obj, LV_COLOR_FORMAT_RGB565);
	if (image)
		lv_draw_buf_destroy(image);
	return LV_OBJ_TREE_WALK_END;
}

int gui_component_prepare(const char *name, const char *path)
{
	int skip, rc;
	if (!name || !path)
		return -1;
	if (pending && (strcmp(name, pending->name) || pending->revision != resource_revision()))
		gui_component_release(pending->name);
	if (!pending) {
		if (gui_component_register(name, path))
			return -1;
		pending = lookup(name);
		ready = false;
		label = 0;
	} else if (!stage) {
		stage = lv_obj_create(NULL);
		if (!stage)
			goto fail;
		builder = view_begin(stage, name);
		if (!builder)
			goto fail;
	} else if (builder) {
		loader_capture_begin();
		rc = view_step(builder);
		if (loader_capture_end() || rc < 0)
			goto fail;
		if (rc) {
			view = view_end(builder, true);
			builder = NULL;
			if (!lv_obj_add_event_cb(view, released, LV_EVENT_DELETE, pending))
				goto fail;
			pending->live++;
			bind_sync();
		}
	} else if (!ready) {
		skip = label++;
		lv_obj_tree_walk(view, warm_label, &skip);
		ready = skip >= 0;
	}
	return ready;
fail:
	gui_component_release(name);
	return -1;
}

bool gui_component_value(lv_obj_t *control, int32_t *value)
{
	return control && value && loader_value(control, value);
}

lv_obj_t *gui_component_take(lv_obj_t *parent, const char *name, const char *path)
{
	if (pending && !strcmp(name, pending->name)) {
		lv_obj_t *obj = view;

		if (pending->revision != resource_revision()) {
			gui_component_release(name);
		} else {
			if (obj)
				lv_obj_set_parent(obj, parent);
			discard();
			if (obj)
				return obj;
		}
	}
	if (gui_component_register(name, path))
		return NULL;
	return gui_component_create(parent, name);
}
