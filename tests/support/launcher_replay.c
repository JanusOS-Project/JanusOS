// SPDX-License-Identifier: GPL-3.0-only
/*
 * Copyright (c) 2026 Troy Mitchell <me@troy-y.org>
 *
 * Drive the same launcher workload across clock and rendering policies.
 */
#include "../../main/profile.h"
#include "wm/app_manager.h"
#include "wm/display.h"
#include "wm/input.h"
#include "wm/layer.h"
#include "wm/launcher.h"
#include "wm/power.h"
#include "trace/ui.h"
#include "gui/compositor.h"
#include "gui/gui.h"
#include "gui/honeycomb.h"
#include "gui/preload.h"
#include "gui/transition.h"
#include "screen/epic.h"
#include "osal/osal.h"
#include <zephyr/logging/log.h>
#include <string.h>
LOG_MODULE_REGISTER(replay, CONFIG_JANUS_REPLAY_LOG_LEVEL);

/*
 * The motion of the scene being measured has ended on a GUI turn with no transition or LVGL
 * animation running, the launcher not animating and its grid where it was on the turn before:
 * the grid glides on a timer of its own. A redraw after that, such as a face's next second, is
 * not part of the scene's cadence. The window's log says how many scan starts and frames came
 * before the first such redraw, and tests/scripts/cpu_cadence.py keeps only the intervals
 * between those scans. Motion that starts again moves the end.
 */
enum motion_state {
	STILL, /* No motion in this window yet */
	MOVING,
	ENDING, /* Still on a turn: the next refresh draws what is left of it */
	ENDED, /* Any later frame is a redraw after the motion */
	REDRAWN /* One came: motion_scans and motion_frames came before it */
};
static enum motion_state motion;
static unsigned rendered, motion_scans, motion_frames;

/* The refresh after the first still turn has drawn the motion's last step, if it had one left */
static void motion_drawn(void *user)
{
	(void)user;
	if (motion == ENDING)
		motion = ENDED;
}

static void frame_event(lv_event_t *e)
{
	if (lv_event_get_code(e) == LV_EVENT_RENDER_START) {
		rendered++;
	} else if (motion == ENDED) {
		/* LVGL starts a frame's first flush only once the previous frame's transfer is
		 * done, so every earlier scan has started and this frame's has not. */
		motion = REDRAWN;
		motion_scans = ui_trace_total(UI_TE_WAIT).count;
		motion_frames = rendered ? rendered - 1 : 0;
	}
}

static void track_motion(unsigned *failures)
{
	static struct launcher_view last;
	static bool observed;
	struct launcher_view v = launcher_viewport();
	lv_display_t *display = lv_display_get_default();
	bool moving = tr_busy() || launcher_animating() || lv_anim_count_running() ||
		      v.x != last.x || v.y != last.y || v.zoom != last.zoom ||
		      v.preview != last.preview || v.reveal != last.reveal;

	if (!observed) {
		observed = true;
		if (!lv_display_add_event_cb(display, frame_event, LV_EVENT_RENDER_START, NULL) ||
		    !lv_display_add_event_cb(display, frame_event, LV_EVENT_FLUSH_START, NULL)) {
			LOG_ERR("cannot observe frames");
			(*failures)++;
		}
	}
	last = v;
	if (moving)
		motion = MOVING;
	else if (motion == MOVING && !gui_after_frame(motion_drawn, NULL))
		motion = ENDING;
}

/* End the measured window and start the next, in motion if the scene's has not ended */
static struct frame_stats close_window(void)
{
	struct frame_stats s = profile_read(true);

	rendered = 0;
	if (motion != MOVING)
		motion = STILL;
	return s;
}

/* The crown as the port delivers it, through the layer on top */
static void crown_press(void)
{
	const struct wm_input event = { .kind = WM_INPUT_CROWN_PRESS };

	wm_crown_key(true);
	wm_input(&event);
	wm_crown_key(false);
}

static void crown_turn(int steps)
{
	const struct wm_input event = { .kind = WM_INPUT_CROWN_TURN,
					.steps = steps,
					.phases = LV_CLAMP(-20, steps, 20) * WM_CROWN_DETENT };

	wm_input(&event);
}

#if DT_HAS_CHOSEN(zephyr_touch) && defined(CONFIG_PM_DEVICE)
#define REPLAY_TOUCH
#include <zephyr/pm/device.h>
#include <zephyr/pm/device_runtime.h>
#include "wm/root.h"
#include <zephyr/input/input.h>

static const struct device *const touch = DEVICE_DT_GET(DT_CHOSEN(zephyr_touch));

static unsigned rejected;

static void contact(int x, bool down)
{
	if (input_report_abs(touch, INPUT_ABS_X, x, false, K_NO_WAIT) ||
	    input_report_abs(touch, INPUT_ABS_Y, 247, false, K_NO_WAIT) ||
	    input_report_key(touch, INPUT_BTN_TOUCH, down, true, K_NO_WAIT))
		rejected++;
}

static void gaps(unsigned round, unsigned step);
static void costs(unsigned round, unsigned step);
static void phase(unsigned id)
{
	struct frame_stats s;
	lv_mem_monitor_t mem;
	unsigned hits = ui_trace_total(UI_EPIC_DONE).count;

	gaps(5, id);
	costs(5, id);
	s = close_window();
	lv_mem_monitor(&mem);
	LOG_INF("sample 5 %u %u %u %u %u %u %u %u", id, s.frames, s.p95, s.worst, s.input, hits,
		(unsigned)s.heap_used, (unsigned)mem.free_size);
}

static void tap(void)
{
	contact(293, true);
	contact(293, false);
}

/* Exercise the actual Zephyr input callback and GUI pointer queue. */
static bool gestures(uint32_t *next, unsigned *failures)
{
	static int step;
	int n = step++;
	if (n >= 33) {
		step = 33;
		return false;
	}
	*next = lv_tick_get() + 16;
	wm_display_used();
	if (n == 0) {
		if (pm_device_runtime_is_enabled(touch) ?
			    pm_device_runtime_put(touch) :
			    pm_device_action_run(touch, PM_DEVICE_ACTION_SUSPEND))
			(*failures)++;
		*next += 170;
	} else if (n == 1) {
		if (pm_device_runtime_is_enabled(touch) ?
			    pm_device_runtime_get(touch) :
			    pm_device_action_run(touch, PM_DEVICE_ACTION_RESUME))
			(*failures)++;
		*next += 450;
	} else if (n == 2) {
		close_window();
		contact(205, true);
		*next += 930;
	} else if (n == 3) {
		contact(205, false);
		*next += 1500;
	} else if (n == 4) {
		phase(0);
		if (!layer_top() || strcmp(layer_top()->name, "picker"))
			(*failures)++;
		else
			crown_press();
		LOG_INF("picker failures %u", *failures);
		*next += 1300;
	} else if (n <= 16) {
		if (n == 5)
			phase(1);
		contact(355 - 27 * (n - 5), true);
	} else if (n == 17) {
		contact(58, false);
		*next += 800;
	} else if (n == 18) {
		phase(2);
		if (root_index() != 1 || am_foreground() != am_find("hello0"))
			(*failures)++;
		LOG_INF("swipe failures %u", *failures);
	} else if (n <= 30)
		contact(58 + 27 * (n - 19), true);
	else if (n == 31) {
		contact(355, false);
		*next += 800;
	} else {
		phase(3);
		if (root_index() != 0 || am_foreground())
			(*failures)++;
		LOG_INF("return failures %u", *failures);
	}
	return true;
}
#else
static lv_indev_t *finger;
static lv_indev_data_t point;

static void read_point(lv_indev_t *in, lv_indev_data_t *out)
{
	(void)in;
	*out = point;
}

static void tap(void)
{
	point.point = (lv_point_t){ 293, 247 };
	point.state = LV_INDEV_STATE_PRESSED;
	lv_indev_read(finger);
	point.state = LV_INDEV_STATE_RELEASED;
	lv_indev_read(finger);
}

#endif

static void gaps(unsigned round, unsigned step)
{
	static uint32_t samples[128];
	unsigned n = ui_trace_present_gaps(samples, ARRAY_SIZE(samples));
	for (unsigned i = 0; i < n; i += 6) {
		unsigned k = n - i;
		LOG_INF("present %u %u %u %u %u %u %u %u %u", round, step, i, samples[i],
			k > 1 ? samples[i + 1] : 0, k > 2 ? samples[i + 2] : 0,
			k > 3 ? samples[i + 3] : 0, k > 4 ? samples[i + 4] : 0,
			k > 5 ? samples[i + 5] : 0);
	}
	n = ui_trace_scan_gaps(samples, ARRAY_SIZE(samples));
	for (unsigned i = 0; i < n; i += 6) {
		unsigned k = n - i;
		LOG_INF("scan %u %u %u %u %u %u %u %u %u", round, step, i, samples[i],
			k > 1 ? samples[i + 1] : 0, k > 2 ? samples[i + 2] : 0,
			k > 3 ? samples[i + 3] : 0, k > 4 ? samples[i + 4] : 0,
			k > 5 ? samples[i + 5] : 0);
	}
}

static unsigned work_us(enum ui_stage stage)
{
	return (unsigned)ui_trace_total(stage).us;
}

/* Snapshot before logging. Bus and GUI work overlap. Drawing includes
 * any wait for the previous buffer, and composition can include EPIC. */
static void budget(unsigned round, unsigned step)
{
	struct ui_total draw = ui_trace_total(UI_RENDER);
	struct ui_total scan = ui_trace_total(UI_TE_WAIT);
	unsigned wait = work_us(UI_WAIT), bus = work_us(UI_BUS);
	unsigned scale = work_us(UI_CPU_SCALE), compose = work_us(UI_COMPOSE);
	unsigned device = work_us(UI_EPIC_DONE), copy = work_us(UI_EPIC_COPY);
	unsigned fence = work_us(UI_EPIC_WAIT), bands = work_us(UI_CAPTURE_BAND);
	unsigned defer = work_us(UI_DEFER), snap = work_us(UI_SNAPSHOT);
	unsigned io = work_us(UI_IO), worker = work_us(UI_WORKER_IO);
	unsigned xml = work_us(UI_XML), create = work_us(UI_CREATE);
	unsigned layout = work_us(UI_LAYOUT), dispatch = work_us(UI_DISPATCH);
	unsigned slip = ui_trace_total(UI_SLIP).worst;

	LOG_INF("pipeline %u %u %u %u %u %u %u %u %u", round, step, draw.count, (unsigned)draw.us,
		wait, scan.count, (unsigned)scan.us, bus, scale);
	LOG_INF("compose %u %u %u %u %u %u %u %u %u", round, step, compose, device, copy, fence,
		bands, snap, defer);
	LOG_INF("prepare %u %u %u %u %u %u %u %u %u", round, step, io, worker, xml, create, layout,
		dispatch, slip);
}

static void costs(unsigned round, unsigned step)
{
	static const enum ui_stage stages[] = {
		UI_TE,	      UI_TE_WAIT,    UI_BUS,	 UI_LCD,	   UI_PRESENT,
		UI_CPU_SCALE, UI_SNAPSHOT,   UI_COMPOSE, UI_EPIC_DONE,	   UI_EPIC_WAIT,
		UI_EPIC_COPY, UI_EPIC_RETRY, UI_IO,	 UI_XML,	   UI_CREATE,
		UI_LAYOUT,    UI_WORKER_IO,  UI_DEFER,	 UI_INPUT_PRESENT, UI_CAPTURE_BAND
	};
	struct gui_preload_stats ps;

	if (IS_ENABLED(CONFIG_JANUS_REPLAY_CADENCE)) {
		struct ui_total present = ui_trace_total(UI_INPUT_PRESENT);

		if (IS_ENABLED(CONFIG_JANUS_REPLAY_BUDGET))
			budget(round, step);
		LOG_INF("latency %u %u %u %u %u", round, step, present.count, present.worst,
			sys_clock_hw_cycles_per_sec());
		return;
	}
	gui_preload_stats(&ps);
	if (ps.queued)
		LOG_INF("load %u %u %u %u %u %u %u %u %u", round, step, (unsigned)ps.used,
			(unsigned)ps.peak, ps.queued, ps.hits, ps.cancelled, ps.failures,
			ps.fallback);
	for (unsigned i = 0; i < ARRAY_SIZE(stages); i++) {
		struct ui_total t = ui_trace_total(stages[i]);
		if (t.count)
			LOG_INF("work %u %u %s %u %u %u %u", round, step, ui_trace_name(stages[i]),
				t.count, (unsigned)t.us, t.worst, (unsigned)t.value);
	}
}
#ifdef CONFIG_JANUS_PANEL_BENCHMARK
/* Measure the cadence of completed writes, including TE pacing, on both
 * sides of the bus limit. Dark shades keep brightness essentially steady. */
static bool filled;
static void painted(void *user)
{
	(void)user;
	filled = true;
}

static bool throughput(uint32_t *next)
{
	static const uint16_t sides[][2] = { { 410, 494 }, { 410, 360 }, { 260, 220 }, { 64, 64 } };
	static unsigned group, updates;
	static lv_obj_t *rect;
	static bool pending;
	struct frame_stats stats;
	if (group == ARRAY_SIZE(sides))
		return false;
	wm_display_used();
	if (!rect) {
		rect = lv_obj_create(lv_screen_active());
		lv_obj_remove_style_all(rect);
		lv_obj_set_style_bg_opa(rect, 255, 0);
		lv_obj_set_style_bg_color(rect, lv_color_hex(0x101618), 0);
		lv_obj_set_size(rect, sides[group][0], sides[group][1]);
		lv_obj_center(rect);
		*next = lv_tick_get() + 160;
		return true;
	}
	if (pending && !filled)
		return true;
	pending = false;
	if (!updates)
		close_window();
	if (updates < 48) {
		lv_obj_set_style_bg_color(rect, lv_color_hex(updates % 2 ? 0x101618 : 0x101820), 0);
		filled = false;
		if (gui_after_frame(painted, NULL)) {
			LOG_ERR("cannot schedule throughput");
			lv_obj_delete(rect);
			return false;
		}
		pending = true;
		updates++;
		return true;
	}
	if (updates++ == 48) {
		*next = lv_tick_get() + 120;
		return true;
	}
	gaps(4, group);
	costs(4, group);
	stats = close_window();
	LOG_INF("area %u %u %u %u %u %u %u", sides[group][0], sides[group][1], stats.frames,
		stats.p50, stats.p95, stats.flush_wait, stats.span);
	lv_obj_delete(rect);
	rect = NULL;
	group++;
	updates = 0;
	*next = lv_tick_get() + 120;
	return true;
}

#endif

#ifdef REPLAY_TOUCH
/* The contact queue is asynchronous. Separate press, move and release
 * so a quick pan can be distinguished from a tap and a fling. */
static bool center_test(uint32_t *next, unsigned *failures)
{
	static unsigned stage, phases, sent, reversal, interruption;
	const struct layer *top = layer_top();
	struct launcher_view v = launcher_viewport();
	static struct launcher_view saved;
	static const int slow[] = { 226, 233, 239, 246 };
	bool root = stage == 0 || stage == 2 || stage == 19 || stage == 23 || stage == 25 ||
		    stage == 33;
	bool launched = stage == 17 || stage == 21 || stage == 30;
	const char *expected = root ? "root" : launched ? "launched" : "launcher";

	/* Exercise the same phase and detent notifications as the physical
	 * dial, including a burst that starts while the menu is opening. */
	if (phases) {
		const struct device *dial = DEVICE_DT_GET(DT_NODELABEL(crown));

		sent++;
		if (input_report_rel(dial, INPUT_REL_DIAL, 1, true, K_NO_WAIT) ||
		    (!(sent % 4) && input_report_rel(dial, INPUT_REL_WHEEL, 1, true, K_NO_WAIT)))
			(*failures)++;
		phases--;
		*next = lv_tick_get() + (phases ? 24 : stage == 17 || stage == 25 ? 1100 : 250);
		return true;
	}
	if (stage == 16 && interruption < 3) {
		switch (interruption++) {
		case 0:
			crown_turn(6);
			*next = lv_tick_get() + 250;
			break;
		case 1:
			LOG_INF("interrupt zoom %d preview %d", v.zoom, v.preview);
			if (!v.preview)
				(*failures)++;
			crown_press();
			*next = lv_tick_get() + 650;
			break;
		case 2:
			LOG_INF("interrupt return %d %d zoom %d", v.x, v.y, v.zoom);
			if (!top || strcmp(top->name, "launcher") || v.x != -88 || v.y ||
			    v.zoom != HONEY_NORMAL_ZOOM || v.preview || am_foreground())
				(*failures)++;
			*next = lv_tick_get() + 100;
			break;
		}
		return true;
	}
	if (stage == 20 && reversal == 1) {
		crown_turn(-3);
		reversal++;
		*next = lv_tick_get() + 1400;
		return true;
	}
	if (stage == 20 && reversal == 2) {
		LOG_INF("early reverse zoom %d preview %d", v.zoom, v.preview);
		if (!top || strcmp(top->name, "launcher") || v.zoom != saved.zoom ||
		    v.x != saved.x || v.y != saved.y || v.preview || am_foreground())
			(*failures)++;
		contact(117, true);
		contact(117, false);
		reversal++;
		stage = 19;
		*next = lv_tick_get() + 550;
		return true;
	}
	if (stage == 20 && sent) {
		LOG_INF("early turn %u zoom %d preview %d", sent, v.zoom, v.preview);
		if (!top || strcmp(top->name, "launcher") || v.zoom != 297 || !v.preview ||
		    am_foreground())
			(*failures)++;
		sent = 0;
		*next = lv_tick_get() + 1100;
		return true;
	}
	if (stage > 33)
		return false;
	LOG_INF("viewport %u %d %d %d preview %d", stage, v.x, v.y, v.zoom, v.preview);
	if (!top || strcmp(top->name, expected) ||
	    (launched ? am_foreground() != am_find("hello0") : am_foreground() != NULL) ||
	    (stage == 2 && root_index() != 0) ||
	    ((stage == 1 || stage == 24) && (v.x || v.y || v.zoom != HONEY_NORMAL_ZOOM)) ||
	    (stage >= 10 && stage <= 13 && v.zoom != slow[stage - 10]) ||
	    ((stage == 14 || stage == 16) && (v.zoom != HONEY_NORMAL_ZOOM || v.preview)) ||
	    ((stage == 28 || stage == 31) && (v.x != -88 || v.y)) ||
	    (stage == 32 && (v.x || v.y)) || (stage == 15 && (v.zoom != 336 || !v.preview)) ||
	    (stage == 20 &&
	     (!saved.x || v.x != saved.x || v.y != saved.y || v.zoom != saved.zoom))) {
		LOG_ERR("center stage %u expected %s", stage, expected);
		(*failures)++;
	}
	wm_display_used();
	*next = lv_tick_get() + 520;
	switch (stage++) {
	case 0:
	case 2:
		crown_press();
		break;
	case 19:
		crown_press();
		if (!reversal) {
			/* Reverse below the threshold while the grid is appearing. */
			crown_turn(7);
			reversal++;
			*next = lv_tick_get() + 50;
			break;
		}
		sent = 0;
		phases = 12;
		*next = lv_tick_get();
		break;
	case 1:
	case 20:
		contact(205, true);
		contact(205, false);
		break;
	case 3:
		crown_turn(12);
		*next = lv_tick_get() + 65;
		break;
	case 4:
		crown_turn(-3);
		break;
	case 5:
		break;
	case 6:
		contact(293, true);
		*next = lv_tick_get() + 55;
		break;
	case 7:
		contact(205, true);
		*next = lv_tick_get() + 140;
		break;
	case 8:
		contact(205, false);
		break;
	case 9:
	case 10:
	case 11:
	case 12: {
		const struct device *dial = DEVICE_DT_GET(DT_NODELABEL(crown));

		/* Deliver a whole detent as four slow phases plus its normal wheel
		 * event. Counting both channels would double the final displacement. */
		if (input_report_rel(dial, INPUT_REL_DIAL, 1, true, K_NO_WAIT) ||
		    (stage == 13 && input_report_rel(dial, INPUT_REL_WHEEL, 1, true, K_NO_WAIT)))
			(*failures)++;
		*next = lv_tick_get() + 430;
		break;
	}
	case 13:
		*next = lv_tick_get() + 1100;
		break;
	case 14:
		/* Stop just below the 70% aperture, then above it in case 16. */
		sent = 0;
		phases = 18;
		*next = lv_tick_get();
		break;
	case 15:
		*next = lv_tick_get() + 650;
		break;
	case 16:
		sent = 0;
		phases = 19;
		*next = lv_tick_get();
		break;
	case 17:
		crown_press();
		*next = lv_tick_get() + 850;
		break;
	case 21:
		/* Under a launched app the crown's turn is nobody's; its press returns
		 * to the menu. */
		crown_press();
		*next = lv_tick_get() + 850;
		break;
	case 18:
		saved = v;
		contact(117, true);
		contact(117, false);
		break;
	case 22:
		contact(117, true);
		contact(117, false);
		break;
	case 23:
		launcher_reclaim();
		crown_press();
		break;
	case 24:
		/* The face follows the same threshold as an ordinary app. */
		sent = 0;
		phases = 19;
		*next = lv_tick_get();
		break;
	case 25:
		crown_press();
		break;
	case 26:
		tap();
		*next = lv_tick_get() + 195;
		break;
	case 27:
		LOG_INF("tap reverse active %d", launcher_animating());
		if (!launcher_animating())
			(*failures)++;
		crown_press();
		break;
	case 28:
		contact(205, true);
		contact(205, false);
		*next = lv_tick_get() + 110;
		break;
	case 29:
		crown_turn(-1);
		break;
	case 30:
	case 31:
	case 32:
		crown_press();
		break;
	case 33:
		LOG_INF("center complete failures %u", *failures);
		return false;
	}
	return true;
}
#endif

#ifdef CONFIG_JANUS_REPLAY_CADENCE
#include "../../ports/wake_buttons.h"

/* Replays must enter through the same input path as a real contact.
 * Calling the navigation functions directly misses the input thread,
 * latency request and potentially the entire first-frame boost. */
static bool recentering;
static uint16_t held_key;
static uint32_t release_at;
#ifdef REPLAY_TOUCH
static bool tapping;
static uint32_t lift_at;
#endif

static void press_key(uint16_t code, uint32_t hold_ms, unsigned *failures)
{
	if (held_key || input_report_key(PORT_BUTTONS, code, 1, true, K_NO_WAIT)) {
		(*failures)++;
		return;
	}
	held_key = code;
	release_at = lv_tick_get() + hold_ms;
}

static void release_key(unsigned *failures)
{
	if (!held_key || (int32_t)(lv_tick_get() - release_at) < 0)
		return;
	if (input_report_key(PORT_BUTTONS, held_key, 0, true, K_NO_WAIT)) {
		(*failures)++;
		return;
	}
	held_key = 0;
}

/* Start the power gesture in window eight. Window nine starts after
 * preload and measures the actual hold deadline through first display. */
static void inject(unsigned step, uint32_t *next, unsigned *failures)
{
	const struct device *dial = DEVICE_DT_GET(DT_NODELABEL(crown));
	int turns = step == 1 ? 2 : -2;

	switch (step) {
	case 0:
	case 4:
	case 6:
	case 7:
	case 10:
		press_key(INPUT_KEY_ENTER, 65, failures);
		if (step == 7)
			*next = lv_tick_get() + 400;
		break;
	case 1:
	case 2:
		if (input_report_rel(dial, INPUT_REL_DIAL, turns * 4, false, K_NO_WAIT) ||
		    input_report_rel(dial, INPUT_REL_WHEEL, turns, true, K_NO_WAIT))
			(*failures)++;
		break;
	case 3:
	case 5:
#ifdef REPLAY_TOUCH
		/* Deliver down and up in separate reports, just like the
		 * panel. Measure the interruption from release. */
		contact(293, true);
		tapping = true;
		lift_at = lv_tick_get() + 65;
#else
		tap();
		if (step == 3)
			*next = lv_tick_get() + 85;
#endif
		break;
	case 8:
		press_key(INPUT_KEY_1, 3200, failures);
		*next = lv_tick_get() + 1800;
		break;
	case 9:
		*next = lv_tick_get() + 1750;
		break;
	}
}
#endif

void launcher_replay(void);
void launcher_replay(void)
{
	static uint32_t next = 2200;
	static unsigned step, round, failures;
	static bool centering;
	struct launcher_standby_stats cache;
	static const char *const expect[] = { "root",	  "launcher", "launcher", "launcher",
					      "launcher", "launcher", "launched", "launcher",
					      "root",	  "root",     "power",	  "root" };
	struct frame_stats s;
	lv_mem_monitor_t mem;
	unsigned hits = 0;
	const struct layer *top;

	if (round < 4)
		track_motion(&failures);
#ifdef CONFIG_JANUS_REPLAY_CADENCE
	release_key(&failures);
#ifdef REPLAY_TOUCH
	if (tapping) {
		if ((int32_t)(lv_tick_get() - lift_at) < 0)
			return;
		contact(293, false);
		tapping = false;
		/* step already points at the next checkpoint. */
		next = lv_tick_get() + (step == 4 ? 85 : 650);
		return;
	}
#endif
#endif
	if (round > 4 || (int32_t)(lv_tick_get() - next) < 0)
		return;
	if (round == 4) {
#ifdef REPLAY_TOUCH
		if (center_test(&next, &failures))
			return;
#endif
#ifdef CONFIG_JANUS_PANEL_BENCHMARK
		if (throughput(&next))
			return;
#endif
#ifdef REPLAY_TOUCH
		if (rejected) {
			LOG_ERR("input queue rejected %u contacts", rejected);
			failures += rejected;
		}
#endif
		round++;
		LOG_INF("display complete, failures %u", failures);
		return;
	}
#ifdef REPLAY_TOUCH
	if (gestures(&next, &failures))
		return;
#else
	if (!finger) {
		finger = lv_indev_create();
		lv_indev_set_type(finger, LV_INDEV_TYPE_POINTER);
		lv_indev_set_read_cb(finger, read_point);
		lv_indev_set_mode(finger, LV_INDEV_MODE_EVENT);
	}
#endif
	wm_display_used();
#ifdef CONFIG_JANUS_EPIC_DRAW
	hits = ui_trace_total(UI_EPIC_DONE).count;
	epic_draw_policy(round == 1 || round == 2 ? EPIC_AUTO : EPIC_SOFTWARE);
#endif
#ifdef CONFIG_JANUS_REPLAY_CADENCE
	if (recentering) {
		struct launcher_view v = launcher_viewport();

		top = layer_top();
		if (v.x || v.y || v.zoom != HONEY_NORMAL_ZOOM || v.preview ||
		    launcher_animating() || !top || strcmp(top->name, "launcher") ||
		    am_foreground())
			failures++;
		LOG_INF("interrupt reset %u %d %d", round, v.x, v.y);
		recentering = false;
		close_window();
		profile_input();
		next = lv_tick_get() + 650;
		inject(5, &next, &failures);
		return;
	}
#endif
	if (centering) {
		struct launcher_view v = launcher_viewport();

		top = layer_top();
		LOG_INF("clock center %u %d %d", round, v.x, v.y);
		if (v.x || v.y || !top || strcmp(top->name, "launcher") || am_foreground())
			failures++;
		centering = false;
#ifdef CONFIG_JANUS_REPLAY_CADENCE
		press_key(INPUT_KEY_ENTER, 65, &failures);
#else
		crown_press();
#endif
		next = lv_tick_get() + 650;
		return;
	}
	if (step == 7) {
		struct launcher_view v = launcher_viewport();

		LOG_INF("app center %u %d %d", round, v.x, v.y);
		if (v.x != -88 || v.y)
			failures++;
	}
	cache = launcher_standby_read();
	LOG_INF("standby %u %u built %u hits %u missed %u bytes %u", round, step, cache.built,
		cache.hits, cache.missed, cache.bytes);
	gaps(round, step);
	if (motion == REDRAWN)
		LOG_INF("motion %u %u %u %u", round, step, motion_scans, motion_frames);
	costs(round, step);
	s = close_window();
	lv_mem_monitor(&mem);
	top = layer_top();
	if (!top || strcmp(top->name, expect[step]) || ((step == 6) != (am_foreground() != NULL)) ||
	    (step != 4 && launcher_animating())) {
		struct launcher_view view = launcher_viewport();

		LOG_ERR("state %u %u %s at %d %d zoom %d", round, step, top ? top->name : "none",
			view.x, view.y, view.zoom);
		failures++;
	}
	LOG_INF("sample %u %u %u %u %u %u %u %u %u", round, step, s.frames, s.p95, s.worst, s.input,
		hits, (unsigned)osal_heap_used(), (unsigned)mem.free_size);
	LOG_INF("gaps %u %u %u %u %u %u %u %u %u", round, step, s.interval50, s.interval95,
		s.interval_max, s.over_budget, s.missed, s.input95, (unsigned)gui_surface_bytes());
	next = lv_tick_get() + 650;
	if (step < 11) {
		centering = step == 7;
#ifdef CONFIG_JANUS_REPLAY_CADENCE
		if (step == 5) {
			struct launcher_view v = launcher_viewport();

			/* A reversal after the pan keeps the app centered. An
			 * earlier reversal restores the clock. Check both and
			 * start each measured launch from the same viewport. */
			LOG_INF("interrupt center %u %d %d", round, v.x, v.y);
			if ((v.x && v.x != -88) || v.y || v.zoom != HONEY_NORMAL_ZOOM || v.preview)
				failures++;
			if (v.x == -88) {
				recentering = true;
				press_key(INPUT_KEY_ENTER, 65, &failures);
				step++;
				return;
			}
		}
		if (step != 8 && step != 9)
			profile_input();
		inject(step, &next, &failures);
#else
		if (step != 8)
			profile_input();
		switch (step) {
		case 0:
		case 4:
		case 6:
			crown_press();
			break;
		case 7:
			crown_press();
			next = lv_tick_get() + 400;
			break;
		case 1:
			crown_turn(2);
			break;
		case 2:
			crown_turn(-2);
			break;
		case 3:
			tap();
			next = lv_tick_get() + 85;
			break;
		case 5:
			tap();
			break;
		case 8:
			wm_power_prepare(1);
			break;
		case 9:
			wm_power_open();
			break;
		case 10:
			wm_power_close();
			break;
		}
#endif
		step++;
		return;
	}
	/* Start each rendering policy at the same initial viewport. */
	launcher_reclaim();
	step = 0;
	if (++round == 4) {
#ifndef REPLAY_TOUCH
		lv_indev_delete(finger);
#endif
#ifdef CONFIG_JANUS_EPIC_DRAW
		epic_draw_policy(EPIC_AUTO);
#endif
		LOG_INF("complete failures %u", failures);
	}
}
