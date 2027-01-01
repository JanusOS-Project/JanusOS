// SPDX-License-Identifier: GPL-3.0-only
/*
 * Copyright (c) 2026 Troy Mitchell <me@troy-y.org>
 *
 * A motion is one LVGL animation of the time from 0 to ONE, the value worked out from it. One
 * without a target repeats an animation whose value is the clock.
 */
#include "gui/motion.h"
#include "core/core.h"
#include "lvgl.h"
#include "trace/ui.h"

#define ONE 4096
/* Those under way that are not calm */
static unsigned running;
/* Whether they stand still for something that is to come */
static bool held;

bool gui_motion_busy(void)
{
	return running != 0 && !held;
}

void gui_motion_hold(bool hold)
{
	held = hold;
}

unsigned int motion_count(void)
{
	return running;
}

bool motion_held(void)
{
	return held;
}

/* Cubic Hermite, destination velocity zero. Evaluate against elapsed
 * time so a missed refresh never adds an extra frame to the tail. */
static void apply(void *var, int32_t t)
{
	struct gui_motion *m = var;
	int32_t u = ONE - t;
	int32_t distance = m->target - m->start;
	int32_t smooth = (int64_t)t * t * (ONE + 2 * u) / (ONE * ONE);
	int32_t tangent = (int64_t)t * u * u / (ONE * ONE);
	int64_t slope = (int64_t)6 * t * u * distance + (int64_t)u * (ONE - 3 * t) * m->tangent;

	if (!m->active || held || t == ONE)
		return;
	m->value = m->start + ((int64_t)distance * smooth + (int64_t)m->tangent * tangent) / ONE;
	m->velocity = slope * 1000 / ((int64_t)ONE * ONE * m->duration);
	m->frame(m->owner, m->value, false);
}

static void step(void *var, int32_t now)
{
	struct gui_motion *m = var;

	if (m->active && !held)
		m->frame(m->owner, now, false);
}

static int32_t clock_path(const lv_anim_t *a)
{
	LV_UNUSED(a);
	return (int32_t)lv_tick_get();
}

static void begin(struct gui_motion *m)
{
	m->active = true;
	m->calm = false;
	running++;
	ui_trace_motion();
}

static void ended(struct gui_motion *m)
{
	if (m->active && !m->calm)
		running--;
	m->active = false;
}

void gui_motion_calm(struct gui_motion *m, bool calm)
{
	if (!m->active || m->calm == calm)
		return;
	m->calm = calm;
	running += calm ? -1 : 1;
}

static void end(struct gui_motion *m)
{
	ended(m);
	m->value = m->target;
	m->velocity = 0;
	m->frame(m->owner, m->target, true);
}

static void complete(lv_anim_t *a)
{
	end(lv_anim_get_user_data(a));
}

void gui_motion_stop(struct gui_motion *m)
{
	if (m->active) {
		lv_anim_delete(m, apply);
		lv_anim_delete(m, step);
		ended(m);
	}
}

void gui_motion_finish(struct gui_motion *m)
{
	if (!m->active)
		return;
	gui_motion_stop(m);
	end(m);
}

void gui_motion_set(struct gui_motion *m, int32_t value, int32_t velocity)
{
	gui_motion_stop(m);
	m->value = m->target = value;
	m->velocity = velocity;
}

void gui_motion_to(struct gui_motion *m, int32_t target, uint32_t ms, gui_motion_frame_fn frame,
		   void *owner)
{
	int32_t distance = target - m->value;
	int32_t limit = LV_ABS(distance) * 3;
	lv_anim_t a;

	gui_motion_stop(m);
	m->start = m->value;
	m->target = target;
	m->duration = ms;
	m->tangent = LV_CLAMP(-limit, (int64_t)m->velocity * ms / 1000, limit);
	m->owner = owner;
	m->frame = frame;
	if (!ms || !distance) {
		end(m);
		return;
	}
	begin(m);
	lv_anim_init(&a);
	lv_anim_set_var(&a, m);
	lv_anim_set_user_data(&a, m);
	lv_anim_set_exec_cb(&a, apply);
	lv_anim_set_completed_cb(&a, complete);
	lv_anim_set_values(&a, 0, ONE);
	lv_anim_set_duration(&a, ms);
	lv_anim_set_early_apply(&a, false);
	if (!lv_anim_start(&a))
		end(m);
}

bool gui_motion_run(struct gui_motion *m, gui_motion_frame_fn frame, void *owner)
{
	lv_anim_t a;

	gui_motion_stop(m);
	m->owner = owner;
	m->frame = frame;
	lv_anim_init(&a);
	lv_anim_set_var(&a, m);
	lv_anim_set_exec_cb(&a, step);
	lv_anim_set_path_cb(&a, clock_path);
	lv_anim_set_duration(&a, 1000);
	lv_anim_set_repeat_count(&a, LV_ANIM_REPEAT_INFINITE);
	lv_anim_set_early_apply(&a, false);
	if (!lv_anim_start(&a))
		return false;
	begin(m);
	return true;
}
