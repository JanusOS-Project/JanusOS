// SPDX-License-Identifier: GPL-3.0-only
/*
 * Copyright (c) 2026 Troy Mitchell <me@troy-y.org>
 *
 * The gui's main loop and its executor.
 *
 * The datacenter queues callbacks for the gui on its executor and kicks it, from whatever thread
 * published; the kick posts the semaphore the loop sleeps on, so the gui thread wakes up and
 * runs them before LVGL's timers.
 */
#include "bind/bind.h"
#include "core/core.h"
#include "gui/gesture.h"
#include "gui/gui.h"
#include "gui/motion.h"
#include "gui/preload.h"
#include "gui/transition.h"
#include "trace/ui.h"
#include "loader/fonts.h"
#include "loader/loader.h"
#include "text/text.h"
#include "zephyr/sysfs.h"
#include "zephyr/preload.h"

#include "osal/osal.h"

static lv_display_t *s_disp;
static osal_sem_t s_wake;
static dc_exec_t s_exec;

/* Any thread, maybe more than once before the loop wakes up: the semaphore counts to 1 */
static void kick(void *user)
{
	LV_UNUSED(user);
	osal_sem_post(s_wake);
}

/*
 * The display's own screen, which lies under every page, black as a panel that is off. LVGL's
 * theme makes it nearly white, and the first frames show it bare: the panel is lit with the first
 * one, while the first page still comes from /sys.
 */
static void screen_init(lv_display_t *disp)
{
	lv_obj_t *scr = lv_display_get_screen_active(disp);

	lv_obj_set_style_bg_color(scr, lv_color_black(), 0);
	lv_obj_set_style_bg_opa(scr, LV_OPA_COVER, 0);
}

int gui_init(lv_display_t *disp)
{
	s_disp = disp;
	screen_init(disp);
	frame_init(disp);
	snapshot_init();
	scroll_init(disp);
	still_init(disp);
	gui_sys_register();
	loader_init();
	if (picture_init() != 0 || fade_init() != 0 || marquee_init() != 0 || flower_init() != 0 ||
	    heart_init() != 0)
		return -1;
	s_wake = osal_sem_create(0, 1);
	if (s_wake == NULL)
		return -1;
	s_exec = dc_exec_create(kick, NULL);
	if (s_exec == NULL)
		return -1;
	if (bind_init() != 0)
		return -1;
	/* The language follows settings/locale, whose subjects bind has just made */
	text_init();
	return 0;
}

lv_display_t *gui_display(void)
{
	return s_disp;
}

dc_exec_t gui_dc_exec(void)
{
	return s_exec;
}

struct job {
	void (*step)(void *);
	void *owner;
	bool visible;
#ifdef CONFIG_JANUS_GUI_PROFILE
	uint32_t asked;
#endif
};
static struct job jobs[16];
static unsigned count;
static lv_indev_t *ready;
static uint32_t frame_end;
static bool late;
static bool dark;
/* A visible step waits for room in a turn, since then or since the last one that went without */
static bool starved;
static uint32_t starved_since;

void gui_set_dark(bool value)
{
	dark = value;
	if (dark)
		late = starved = false;
}

bool gui_dark(void)
{
	return dark;
}

void gui_wake(void)
{
	if (s_wake)
		osal_sem_post(s_wake);
}

void gui_input_ready(lv_indev_t *indev)
{
	osal_irq_state_t key = osal_irq_lock();
	ready = indev;
	osal_irq_unlock(key);
	gui_wake();
}

static lv_indev_t *take_input(void)
{
	osal_irq_state_t key = osal_irq_lock();
	lv_indev_t *device = ready;
	ready = NULL;
	osal_irq_unlock(key);
	return device;
}

static bool has_input(void)
{
	osal_irq_state_t key = osal_irq_lock();
	bool pending = ready != NULL;
	osal_irq_unlock(key);
	return pending;
}

bool gui_frame_busy(void)
{
	return has_input() || gui_motion_busy() || tr_busy() ||
	       (late && lv_tick_elaps(frame_end) < CONFIG_LV_DEF_REFR_PERIOD);
}

bool gui_pressed(void)
{
	if (gesture_down())
		return true;
	for (lv_indev_t *in = lv_indev_get_next(NULL); in; in = lv_indev_get_next(in))
		if (lv_indev_get_state(in) == LV_INDEV_STATE_PRESSED)
			return true;
	return false;
}

void gui_cancel(void *owner)
{
	for (unsigned i = 0; i < count; i++) {
		if (jobs[i].owner == owner) {
			for (unsigned j = i + 1; j < count; j++)
				jobs[j - 1] = jobs[j];
			count--;
			return;
		}
	}
}

int gui_schedule(void (*step)(void *), void *owner, bool visible)
{
	struct job job = { .step = step, .owner = owner, .visible = visible };

	if (!step || !owner)
		return -1;
#ifdef CONFIG_JANUS_GUI_PROFILE
	job.asked = ui_trace_begin();
#endif
	for (unsigned i = 0; i < count; i++) {
		if (jobs[i].owner == owner) {
			jobs[i] = job;
			return 0;
		}
	}
	/* Keep two slots available to finish a visible request under load. */
	if (count >= sizeof(jobs) / sizeof(jobs[0]) - (visible ? 0u : 2u))
		return -1;
	jobs[count++] = job;
	return 0;
}

int gui_defer(void (*step)(void *), void *owner)
{
	return gui_schedule(step, owner, false);
}

/* The next step to run: visible content's first, each kind in the order it was asked for */
static unsigned next_job(void)
{
	for (unsigned i = 0; i < count; i++)
		if (jobs[i].visible)
			return i;
	return 0;
}

/* So long, about two scans of the panel, a visible step waits for room at the most */
#define STARVED_MS (2 * CONFIG_LV_DEF_REFR_PERIOD)
/* What steps without room may take together, so that short ones do not wait for one another */
#define SHARE_MS (CONFIG_LV_DEF_REFR_PERIOD / 2)

/* No room for the visible step that comes next: whether that has been so for too long */
static bool overdue(void)
{
	if (!starved)
		starved_since = lv_tick_get();
	starved = true;
	return lv_tick_elaps(starved_since) >= STARVED_MS;
}

/*
 * Run queued steps in what is left of a turn that began at start, LVGL's timers having said they
 * have idle ms. A step that would run into the next timer or past the refresh period waits: the
 * longest one of this turn is what the next may take, and beyond it a visible step leaves 2 ms
 * and another 4 ms for the input. Never accumulate elapsed time as credit.
 *
 * Steps share a turn only while nothing moves and the file worker has nothing to do. A motion
 * wants its next frame first, with one visible step between two frames, and the worker, which a
 * step may be waiting for, runs only while this thread sleeps.
 *
 * A motion that changes all of the screen leaves no room at all: LVGL waits in each refresh until
 * the panel has the frame before. A visible step then goes after a frame all the same, once every
 * STARVED_MS, and never before an input. A page is built of many short ones: more follow it for as
 * long as they are likely to end within SHARE_MS.
 */
static uint32_t admit(uint32_t start, uint32_t idle)
{
	uint32_t from = lv_tick_get(), longest = 0;
	bool ran = false, forced = false;

	if (!count || !jobs[next_job()].visible)
		starved = false;
	while (count) {
		unsigned index = next_job();
		struct job j = jobs[index];
		uint32_t need = longest + (j.visible ? 2U : 4U), stamp, began;
		bool room = (j.visible || !gui_frame_busy()) &&
			    idle >= need + lv_tick_elaps(from) &&
			    lv_tick_elaps(start) + need < CONFIG_LV_DEF_REFR_PERIOD;
		bool share = forced && j.visible && lv_tick_elaps(from) + longest < SHARE_MS;

		if (has_input())
			return 0;
		if (!room && !share && (ran || !j.visible || !overdue()))
			return ran ? 1 : LV_MIN(idle, 2U);
		gui_cancel(j.owner);
#ifdef CONFIG_JANUS_GUI_PROFILE
		ui_trace_end(UI_JOB_WAIT, j.asked, j.visible);
#endif
		began = lv_tick_get();
		stamp = ui_trace_begin();
		j.step(j.owner);
		ui_trace_end(UI_DEFER, stamp, j.visible);
		longest = LV_MAX(longest, lv_tick_elaps(began));
		ran = true;
		starved = !room;
		starved_since = lv_tick_get();
		forced |= !room;
		if ((gui_frame_busy() && !forced) || !gui_preload_settled())
			break;
	}
	return ran ? 1 : idle;
}

uint32_t gui_step(void)
{
	uint32_t start = lv_tick_get(), stamp = ui_trace_begin(), idle;
	lv_indev_t *device;
	bool more;

	if (dark) {
		/* A background delivery must not restart presentation. Leave any
		 * final pointer release queued for the first active turn. */
		return dc_exec_run_slice(s_exec, 8, 1) ? 0 : OSAL_WAIT_FOREVER;
	}
	device = take_input();
	if (device)
		lv_indev_read(device);
	more = dc_exec_run_slice(s_exec, 8, 1);
	ui_trace_end(UI_DISPATCH, stamp, more);
	if (stage_collect() | gui_sys_collect_fonts()) {
		text_resume();
		loader_refresh_fonts();
	}
	/* Unused font faces of a replaced resource revision go now, not at the next page */
	font_collect();
	idle = lv_timer_handler();
	frame_end = lv_tick_get();
	late = frame_end - start > CONFIG_LV_DEF_REFR_PERIOD;
	if (late)
		ui_trace_end(UI_SLIP, stamp, frame_end - start);
	if (more || has_input())
		return 0;
	return stage_delay(admit(start, idle));
}

void gui_run(void (*poll)(void), uint32_t max_sleep_ms)
{
	for (;;) {
		uint32_t idle;

		if (poll)
			poll();
		idle = gui_step();
		if (dark && idle == OSAL_WAIT_FOREVER) {
			/* The binary semaphore also retains a press racing this wait. */
			osal_wdog_idle();
			osal_sem_wait(s_wake, OSAL_WAIT_FOREVER);
			osal_wdog_feed();
			continue;
		}
		/* LV_NO_TIMER_READY, when no timer is running, is the largest value there is */
		if (idle > max_sleep_ms)
			idle = max_sleep_ms;
		else if (idle == 0)
			idle = 1;
		osal_sem_wait(s_wake, idle);
	}
}
