// SPDX-License-Identifier: GPL-3.0-only
/*
 * Copyright (c) 2026 Troy Mitchell <me@troy-y.org>
 *
 * The element for a line of text from outside that may be longer than there is room for:
 *
 *   <Marquee bind="phone/music.title" x="40" y="262" width="330" height="38" textStyle="title"/>
 *
 * One that fits stands at the left. A longer one waits, runs through to the left with itself
 * following behind, and waits again: for the ms of wait, 2000 unless the page says otherwise, and
 * by speed px a second, 40 unless it does. It has the font and the color of the element. It runs
 * only while it is in sight: whatever hides it stops it, and drawing it starts it from its
 * beginning. While the motions are held (gui/motion.h) it stands, as something draws the page then.
 */
#include "core/core.h"
#include "gui/still.h"
#include "gui/text.h"
#include "loader/loader.h"

#include <stdlib.h>
#include <string.h>

#define WAIT_MS 2000
#define SPEED	40
/* px between the end of the text and the next beginning */
#define GAP 48

struct marquee {
	lv_obj_t *obj;
	/* Holds the text twice, and moves */
	lv_obj_t *belt;
	lv_obj_t *text[2];
	/* The wait, one shot, and whether it runs */
	lv_timer_t *wait;
	bool runs;
	/* px from one beginning to the next, 0 for a text that fits */
	int32_t way;
	uint32_t wait_ms, speed;
};

static void move(struct marquee *m, int32_t x)
{
	if (lv_obj_get_style_x(m->belt, LV_PART_MAIN) == x)
		return;
	gui_still_changed(m->obj);
	lv_obj_set_x(m->belt, x);
}

static void step(void *var, int32_t gone)
{
	struct marquee *m = var;

	if (motion_held())
		return;
	if (lv_obj_is_visible(m->obj)) {
		move(m, -gone);
		return;
	}
	/* It is at its beginning when it is shown again */
	m->runs = false;
	lv_anim_delete(m, step);
	move(m, 0);
}

static void stop(struct marquee *m)
{
	if (m->wait)
		lv_timer_delete(m->wait);
	m->wait = NULL;
	if (m->runs)
		lv_anim_delete(m, step);
	m->runs = false;
}

static void begin(struct marquee *m);

static void arrived(lv_anim_t *a)
{
	struct marquee *m = lv_anim_get_user_data(a);

	m->runs = false;
	/* The second one has come to where the first began: nothing is seen of this */
	move(m, 0);
	begin(m);
}

static void waited(lv_timer_t *timer)
{
	struct marquee *m = lv_timer_get_user_data(timer);
	lv_anim_t a;

	m->wait = NULL;
	if (!m->way || !lv_obj_is_visible(m->obj))
		return;
	lv_anim_init(&a);
	lv_anim_set_var(&a, m);
	lv_anim_set_user_data(&a, m);
	lv_anim_set_exec_cb(&a, step);
	lv_anim_set_completed_cb(&a, arrived);
	lv_anim_set_values(&a, 0, m->way);
	lv_anim_set_duration(&a, (uint32_t)m->way * 1000 / m->speed);
	m->runs = lv_anim_start(&a) != NULL;
}

static void begin(struct marquee *m)
{
	if (!m->way || m->wait || m->runs)
		return;
	m->wait = lv_timer_create(waited, m->wait_ms, m);
	if (m->wait)
		lv_timer_set_repeat_count(m->wait, 1);
}

/* The text or the room for it is another: how far it has to go, from its beginning */
static void measure(struct marquee *m)
{
	int32_t text = lv_obj_get_width(m->text[0]), room = lv_obj_get_content_width(m->obj);

	stop(m);
	move(m, 0);
	m->way = text > room ? text + GAP : 0;
	/* The second one of a text that fits is out of sight */
	lv_obj_set_x(m->text[1], LV_MAX(text, room) + GAP);
}

static void changed(lv_observer_t *observer, lv_subject_t *subject)
{
	struct marquee *m = lv_observer_get_user_data(observer);
	const char *text = lv_subject_get_string(subject);

	/* It is another text, as the same one again is not told. It starts at its beginning, be it
	 * as long as the last one */
	stop(m);
	move(m, 0);
	gui_still_changed(m->obj);
	for (int i = 0; i < 2; i++)
		(void)gui_text_set(m->text[i], text);
}

/* The label has its text, or has it in another font: at once, or once its glyphs are read */
static void resized(lv_event_t *e)
{
	measure(lv_event_get_user_data(e));
}

static void event(lv_event_t *e)
{
	struct marquee *m = lv_event_get_user_data(e);

	switch (lv_event_get_code(e)) {
	case LV_EVENT_DRAW_MAIN:
		/* Drawn for a picture of the page it stays where it is */
		if (lv_obj_is_visible(m->obj) && !gui_dark())
			begin(m);
		break;
	case LV_EVENT_SIZE_CHANGED:
		measure(m);
		break;
	case LV_EVENT_DELETE:
		stop(m);
		lv_free(m);
		break;
	default:
		break;
	}
}

static lv_obj_t *bare(lv_obj_t *obj)
{
	if (obj) {
		lv_obj_remove_style_all(obj);
		lv_obj_set_size(obj, LV_SIZE_CONTENT, LV_SIZE_CONTENT);
		lv_obj_set_clickable(obj, false);
		lv_obj_set_scrollable(obj, false);
	}
	return obj;
}

static lv_obj_t *create(lv_obj_t *parent)
{
	lv_obj_t *obj = bare(lv_obj_create(parent));
	struct marquee *m = obj ? lv_malloc_zeroed(sizeof(*m)) : NULL;

	if (!m || !lv_obj_add_event_cb(obj, event, LV_EVENT_ALL, m)) {
		lv_free(m);
		if (obj)
			lv_obj_delete(obj);
		return NULL;
	}
	m->obj = obj;
	m->wait_ms = WAIT_MS;
	m->speed = SPEED;
	lv_obj_set_user_data(obj, m);
	m->belt = bare(lv_obj_create(obj));
	for (int i = 0; m->belt && i < 2; i++)
		m->text[i] = bare(lv_label_create(m->belt));
	if (!m->text[0] || !m->text[1] ||
	    !lv_obj_add_event_cb(m->text[0], resized, LV_EVENT_SIZE_CHANGED, m)) {
		lv_obj_delete(obj);
		return NULL;
	}
	lv_label_set_text_static(m->text[0], "");
	lv_label_set_text_static(m->text[1], "");
	return obj;
}

static void attribute(lv_obj_t *obj, const char *name, const char *value)
{
	struct marquee *m = lv_obj_get_user_data(obj);
	lv_subject_t *subject;

	if (strcmp(name, "bind") != 0) {
		int number = atoi(value);

		if (number <= 0)
			LV_LOG_WARN("%s=\"%s\" is no number", name, value);
		else if (!strcmp(name, "wait"))
			m->wait_ms = (uint32_t)number;
		else
			m->speed = (uint32_t)number;
		return;
	}
	subject = loader_attr_subject(value);
	if (subject)
		(void)lv_subject_add_observer_obj(subject, changed, obj, m);
}

int marquee_init(void)
{
	static const char *const attributes[] = { "wait", "speed", "bind", NULL };

	return loader_add_widget("Marquee", create, attributes, attribute);
}
