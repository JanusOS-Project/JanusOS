// SPDX-License-Identifier: GPL-3.0-only
/*
 * Copyright (c) 2026 Troy Mitchell <me@troy-y.org>
 *
 * The data bridge.
 *
 * Integer fields get an int subject, string fields a string subject with room for the field and
 * a terminator, and series a pointer subject with a copy of the values. Each subject, and each
 * buffer of one, is an allocation of its own: LVGL frees them one by one when it drops the scope
 * they are registered in.
 */
#include "bind/bind.h"
#include "gui/gui.h"
#include "gui/still.h"
#include "loader/loader.h"

#include "datacenter/fields.h"
#include "datacenter/topics/topics.h"

#include <string.h>

struct bind_topic {
	struct bind_topic *next;
	const struct dc_topic *t;
	/* The component its subjects are registered in, NULL for every page's */
	char *component;
	/* One per field, in field order */
	lv_subject_t **subj;
	/* Room for the longest string field and a terminator: a value need not hold one */
	char *scratch;
	/* NULL while nothing is bound to the topic */
	dc_sub_t sub;
};

static struct bind_topic *s_topics;

static int32_t clamp_i32(int64_t v)
{
	if (v > INT32_MAX)
		return INT32_MAX;
	if (v < INT32_MIN)
		return INT32_MIN;
	return (int32_t)v;
}

void bind_changes(lv_subject_t *subject)
{
	lv_observer_t *o = lv_ll_get_head(&subject->subs_ll);

	for (; o != NULL; o = lv_ll_get_next(&subject->subs_ll, o)) {
		lv_obj_t *obj = lv_observer_get_target_obj(o);

		if (obj != NULL)
			gui_still_changed(obj);
	}
}

/* The buffer of a series goes with its subject. That it is this function's says that the subject
 * is one: LVGL has pointer subjects for anything */
static void series_free(void *series)
{
	lv_free(series);
}

const struct bind_series *bind_series(lv_subject_t *subject)
{
	if (subject->type != LV_SUBJECT_TYPE_POINTER || subject->ext_data.free_cb != series_free)
		return NULL;
	return lv_subject_get_pointer(subject);
}

/* The pointer stays the same, which says nothing to LVGL: whether the values changed shows here */
static void series_update(lv_subject_t *s, const uint16_t *values)
{
	struct bind_series *series = s->ext_data.data;
	size_t size = series->count * sizeof(series->values[0]);

	if (memcmp(series->values, values, size) == 0)
		return;
	bind_changes(s);
	memcpy(series->values, values, size);
	lv_subject_notify(s);
}

/* A value of the topic into its subjects; LVGL only notifies those that changed */
static void update(struct bind_topic *bt, const void *data)
{
	const struct dc_topic *t = bt->t;
	int64_t v;

	for (size_t i = 0; i < t->nfields; i++) {
		const struct dc_field *f = &t->fields[i];
		lv_subject_t *s = bt->subj[i];

		if (f->type == DC_STR) {
			memcpy(bt->scratch, (const char *)data + f->offset, f->size);
			bt->scratch[f->size] = '\0';
			if (strcmp(lv_subject_get_string(s), bt->scratch))
				bind_changes(s);
			lv_subject_set_string(s, bt->scratch);
		} else if (f->type == DC_U16S) {
			series_update(s, (const uint16_t *)((const char *)data + f->offset));
		} else if (dc_field_get_int(f, data, &v) == DC_OK) {
			if (lv_subject_get_int(s) != clamp_i32(v))
				bind_changes(s);
			lv_subject_set_int(s, clamp_i32(v));
		}
	}
}

static void on_state(const struct dc_topic *t, const void *data, void *user)
{
	LV_UNUSED(t);
	update(user, data);
}

static lv_subject_t *series_create(const struct dc_field *f)
{
	lv_subject_t *s = lv_subject_create(LV_SUBJECT_TYPE_POINTER);
	struct bind_series *series = lv_malloc_zeroed(sizeof(*series) + f->size);

	if (s == NULL || series == NULL) {
		lv_free(series);
		if (s != NULL)
			lv_subject_delete(s);
		return NULL;
	}
	series->count = f->size / sizeof(series->values[0]);
	lv_subject_set_external_data(s, series, series_free);
	lv_subject_set_pointer(s, series);
	return s;
}

static lv_subject_t *subject_create(const struct dc_field *f)
{
	lv_subject_t *s;
	char *buffers;
	size_t size = f->size + 1;

	if (f->type == DC_U16S)
		return series_create(f);
	if (f->type != DC_STR)
		return lv_subject_create(LV_SUBJECT_TYPE_INT);
	s = lv_subject_create(LV_SUBJECT_TYPE_STRING);
	if (!s)
		return NULL;
	buffers = lv_malloc(2 * size);
	if (!buffers) {
		lv_subject_delete(s);
		return NULL;
	}
	lv_subject_set_string_buffer_static(s, buffers, buffers + size, size);
	lv_subject_set_external_data(s, buffers, lv_free);
	return s;
}

/*
 * The topic's subjects, registered as "<name>.<field>" in component, or where every page sees
 * them if component is NULL. Once registered, a subject is LVGL's: it goes with its scope.
 */
static struct bind_topic *topic_add(const struct dc_topic *t, const char *component,
				    const char *name)
{
	struct bind_topic *bt = lv_malloc_zeroed(sizeof(*bt));
	size_t longest = 0, i = 0;
	char *full = NULL;

	if (bt == NULL)
		return NULL;
	bt->t = t;
	if (component != NULL) {
		bt->component = lv_strdup(component);
		if (bt->component == NULL)
			goto err;
	}
	bt->subj = lv_malloc_zeroed(t->nfields * sizeof(*bt->subj));
	for (size_t k = 0; k < t->nfields; k++) {
		if (t->fields[k].type == DC_STR && t->fields[k].size > longest)
			longest = t->fields[k].size;
	}
	bt->scratch = lv_malloc(longest + 1);
	if (bt->subj == NULL || bt->scratch == NULL)
		goto err;
	for (i = 0; i < t->nfields; i++) {
		const struct dc_field *f = &t->fields[i];
		size_t len = strlen(name) + 1 + strlen(f->name) + 1;

		full = lv_malloc(len);
		bt->subj[i] = subject_create(f);
		if (full == NULL || bt->subj[i] == NULL)
			goto err;
		lv_snprintf(full, len, "%s.%s", name, f->name);
		if (loader_subject(component, full, bt->subj[i]) != 0)
			goto err;
		lv_free(full);
		full = NULL;
	}
	bt->next = s_topics;
	s_topics = bt;
	return bt;

err:
	/* The subjects before the i-th are registered, and stay with their scope */
	LV_LOG_WARN("cannot give %s its subjects", t->name);
	lv_free(full);
	if (bt->subj != NULL && i < t->nfields && bt->subj[i] != NULL)
		lv_subject_delete(bt->subj[i]);
	lv_free(bt->subj);
	lv_free(bt->scratch);
	lv_free(bt->component);
	lv_free(bt);
	return NULL;
}

int bind_init(void)
{
	for (size_t i = 0; i < dc_topic_count; i++) {
		const struct dc_topic *t = dc_topics[i];

		if (t->kind == DC_STATE && topic_add(t, NULL, t->name) == NULL)
			return -1;
	}
	return 0;
}

int bind_app(const char *component, const char *app, const struct dc_topic *const *topics,
	     size_t ntopics)
{
	size_t len = strlen(app);

	for (size_t i = 0; i < ntopics; i++) {
		const struct dc_topic *t = topics[i];

		if (t->kind != DC_STATE || strncmp(t->name, app, len) != 0 || t->name[len] != '/' ||
		    topic_add(t, component, t->name + len + 1) == NULL) {
			bind_drop(component);
			return -1;
		}
	}
	return 0;
}

void bind_drop(const char *component)
{
	struct bind_topic **pp = &s_topics;

	while (*pp != NULL) {
		struct bind_topic *bt = *pp;

		if (bt->component == NULL || strcmp(bt->component, component) != 0) {
			pp = &bt->next;
			continue;
		}
		*pp = bt->next;
		dc_unsubscribe(bt->sub);
		/* The subjects themselves are the component's */
		lv_free(bt->subj);
		lv_free(bt->scratch);
		lv_free(bt->component);
		lv_free(bt);
	}
}

static bool bound(const struct bind_topic *bt)
{
	for (size_t i = 0; i < bt->t->nfields; i++) {
		if (lv_ll_get_head(&bt->subj[i]->subs_ll) != NULL)
			return true;
	}
	return false;
}

/* The latest value at once, so that a new page does not show zeros until the first delivery */
static void refresh(struct bind_topic *bt)
{
	void *buf = lv_malloc(bt->t->size);

	if (buf == NULL)
		return;
	if (dc_read(bt->t, buf, bt->t->size) == DC_OK)
		update(bt, buf);
	lv_free(buf);
}

void bind_sync(void)
{
	for (struct bind_topic *bt = s_topics; bt != NULL; bt = bt->next) {
		bool want = bound(bt);

		if (want && bt->sub == NULL) {
			refresh(bt);
			bt->sub = dc_subscribe(bt->t, gui_dc_exec(), on_state, bt);
		} else if (!want && bt->sub != NULL) {
			dc_unsubscribe(bt->sub);
			bt->sub = NULL;
		}
	}
}
