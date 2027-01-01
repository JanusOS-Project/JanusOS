// SPDX-License-Identifier: GPL-3.0-only
/*
 * Copyright (c) 2026 Troy Mitchell <me@troy-y.org>
 *
 * The record of a press: its points as the device made them, and when what was decided of it.
 *
 * Printing takes time of the motion's that is to be looked at, and what is decided may come after
 * the finger has let go. So all is kept until a while after that, or the next press. All times are
 * in ms from when the finger went down.
 */
#include "gesture/record.h"

#ifdef CONFIG_JANUS_GESTURE_RECORD
#include "gui/gui.h"
#include "osal/log.h"

#include <stdarg.h>
#include <stdio.h>

LOG_MODULE_DECLARE(gui, CONFIG_JANUS_GUI_LOG_LEVEL);

/* So many points are kept, of more than a second with one every 8 ms */
#define POINTS 160
/* And so many printed in a line */
#define IN_LINE 8
/* A drag that is let go of waits half a second for what it moves, at most */
#define PRINT_MS 700

static struct {
	/* There is something to print */
	bool any;
	uint32_t t0;
	struct {
		uint16_t t;
		int16_t x, y;
	} points[POINTS];
	unsigned int n;
	/* What was decided, in words */
	char said[200];
	size_t used;
	/* When it moved first, a frame showed that, and it was under the finger; 0 for never */
	uint32_t moved, seen, caught;
	/* Which press it is, for a frame that comes after the next one has begun */
	unsigned int number;
} s_rec;

static lv_timer_t *s_print;

static uint32_t now(void)
{
	return LV_MAX(1, lv_tick_elaps(s_rec.t0));
}

static void add(const char *form, ...)
{
	va_list args;
	int n;

	va_start(args, form);
	n = vsnprintf(s_rec.said + s_rec.used, sizeof(s_rec.said) - s_rec.used, form, args);
	va_end(args);
	if (n > 0)
		s_rec.used = LV_MIN(s_rec.used + (size_t)n, sizeof(s_rec.said) - 1);
}

static void print(void)
{
	unsigned int kept = LV_MIN(s_rec.n, POINTS);
	char line[IN_LINE * 16 + 1];

	if (!s_rec.any)
		return;
	s_rec.any = false;
	for (unsigned int i = 0; i < kept;) {
		size_t used = 0;

		do {
			used += (size_t)snprintf(line + used, sizeof(line) - used, " %u:%d,%d",
						 s_rec.points[i].t, s_rec.points[i].x,
						 s_rec.points[i].y);
		} while (++i % IN_LINE && i < kept);
		LOG_INF("press %u:%s", s_rec.number, line);
	}
	if (s_rec.n > kept)
		LOG_INF("press %u: and %u points more", s_rec.number, s_rec.n - kept);
	LOG_INF("press %u: %s", s_rec.number, s_rec.used ? s_rec.said : "nobody was asked");
	if (s_rec.moved)
		LOG_INF("press %u: moved at %u, a frame had it at %u, under the finger at %u%s",
			s_rec.number, (unsigned int)s_rec.moved, (unsigned int)s_rec.seen,
			(unsigned int)s_rec.caught, s_rec.caught ? "" : ", which is never");
}

static void print_later(lv_timer_t *timer)
{
	LV_UNUSED(timer);
	/* It was its only time: LVGL deletes it */
	s_print = NULL;
	print();
}

void record_press(lv_point_t at, uint32_t t)
{
	unsigned int number = s_rec.number + 1;

	if (s_print)
		lv_timer_delete(s_print);
	s_print = NULL;
	print();
	lv_memzero(&s_rec, sizeof(s_rec));
	s_rec.number = number;
	s_rec.any = true;
	s_rec.t0 = t;
	record_point(at, t);
}

void record_point(lv_point_t at, uint32_t t)
{
	/* One that lies still is read again and again */
	if (s_rec.n && s_rec.n <= POINTS && s_rec.points[s_rec.n - 1].x == at.x &&
	    s_rec.points[s_rec.n - 1].y == at.y)
		return;
	if (s_rec.n < POINTS) {
		s_rec.points[s_rec.n].t = (uint16_t)LV_MIN(t - s_rec.t0, UINT16_MAX);
		s_rec.points[s_rec.n].x = (int16_t)at.x;
		s_rec.points[s_rec.n].y = (int16_t)at.y;
	}
	s_rec.n++;
}

void record_asked(const struct gesture *g, const struct tr_run *run)
{
	static const char *const ways[] = { "left", "right", "up", "down" };

	add("%s%s%s at %u: %s; ", ways[g->dir], g->trial ? " on trial" : "",
	    g->again ? " again" : "", (unsigned int)now(),
	    run == NULL		 ? "nobody's" :
	    run == GESTURE_LATER ? "later" :
	    run == GESTURE_TAKEN ? "taken" :
				   "follows");
}

static void shown(void *number)
{
	if ((unsigned int)(uintptr_t)number == s_rec.number)
		s_rec.seen = now();
}

void record_moved(void)
{
	if (s_rec.moved)
		return;
	s_rec.moved = now();
	(void)gui_after_frame(shown, (void *)(uintptr_t)s_rec.number);
}

void record_caught(void)
{
	if (!s_rec.caught)
		s_rec.caught = now();
}

void record_let_go(int32_t dist, int32_t v, bool commit)
{
	add("let go at %u, %d px on at %d px/s: goes %s; ", (unsigned int)now(), (int)dist, (int)v,
	    commit ? "all the way" : "back");
}

void record_lift(void)
{
	add("lifted at %u", (unsigned int)now());
	s_print = lv_timer_create(print_later, PRINT_MS, NULL);
	if (s_print)
		lv_timer_set_repeat_count(s_print, 1);
	else
		print();
}
#endif
