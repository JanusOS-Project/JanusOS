// SPDX-License-Identifier: GPL-3.0-only
/*
 * Copyright (c) 2026 Troy Mitchell <me@troy-y.org>
 *
 * Register named controls with static attribute schemas and typed factories.
 */
#include "loader/loader.h"
#include "loader/plan.h"
#include <string.h>

#define MAX_WIDGETS 16
struct widget_def {
	const char *name;
	lv_obj_t *(*create)(lv_obj_t *parent);
	const char *const *attrs;
	void (*attr)(lv_obj_t *obj, const char *name, const char *value);
};

static struct widget_def s_widgets[MAX_WIDGETS];
static size_t s_nwidgets;
/* The component of the page whose attributes are applied now */
static const char *s_component;
static void def_marker(lv_event_t *e)
{
	LV_UNUSED(e);
}

static const struct widget_def *widget_of(lv_obj_t *obj)
{
	uint32_t n = obj ? lv_obj_get_event_count(obj) : 0;

	for (uint32_t i = 0; i < n; i++) {
		lv_event_dsc_t *d = lv_obj_get_event_dsc(obj, i);

		if (lv_event_dsc_get_cb(d) == def_marker)
			return lv_event_dsc_get_user_data(d);
	}
	return NULL;
}

int loader_add_widget(const char *name, lv_obj_t *(*create)(lv_obj_t *parent),
		      const char *const *attrs,
		      void (*attr)(lv_obj_t *obj, const char *name, const char *value))
{
	if (!name || !create || (attrs && !attr) || s_nwidgets == MAX_WIDGETS ||
	    !ui_register(name, attrs))
		return -1;
	s_widgets[s_nwidgets++] =
		(struct widget_def){ .name = name, .create = create, .attrs = attrs, .attr = attr };
	return 0;
}

bool loader_is_widget(lv_obj_t *obj, const char *name)
{
	const struct widget_def *w = widget_of(obj);

	if (!w && !strcmp(name, "Label"))
		return lv_obj_check_type(obj, &lv_label_class);
	return w && !strcmp(w->name, name);
}

lv_obj_t *plan_widget(const char *tag, lv_obj_t *parent)
{
	for (size_t i = 0; i < s_nwidgets; i++) {
		const struct widget_def *w = &s_widgets[i];
		lv_obj_t *obj;

		if (strcmp(tag, w->name))
			continue;
		obj = w->create(parent);
		if (obj && !lv_obj_add_event_cb(obj, def_marker, LV_EVENT_DELETE, (void *)w)) {
			lv_obj_delete(obj);
			return NULL;
		}
		return obj;
	}
	return NULL;
}

lv_subject_t *loader_attr_subject(const char *name)
{
	lv_subject_t *subject = loader_subject_find(s_component, name);

	if (!subject)
		LV_LOG_WARN("%s: no subject \"%s\"", s_component, name);
	return subject;
}

bool plan_apply_widget(const struct ui_node *node, lv_obj_t *obj, const char *component)
{
	const struct widget_def *w = widget_of(obj);

	if (!w)
		return false;
	/* Keep registration order. A later field can depend on a slot or
	 * mode selected by an earlier one, regardless of file ordering. */
	s_component = component;
	for (const char *const *p = w->attrs; p && *p; p++)
		for (unsigned i = 0; i < node->count; i++) {
			const struct ui_field *f = &node->fields[i];

			if (f->key == UI_EXTENSION && !strcmp(*p, f->extension))
				w->attr(obj, *p, f->text);
		}
	return true;
}
