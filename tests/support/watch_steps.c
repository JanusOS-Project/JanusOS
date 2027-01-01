// SPDX-License-Identifier: GPL-3.0-only
/*
 * Copyright (c) 2026 Troy Mitchell <me@troy-y.org>
 *
 * The runner of the watch tests that are tables of steps (watch_steps.h), for a development
 * image of the HK10 Pro Max+ only: watch_steps.cmake adds it, and main/CMakeLists.txt has
 * checked the configuration. Nothing here switches the motor or changes a layer, a page or the
 * haptics service: the events come in through the input devices, as the hardware's do.
 *
 * The link wraps WM's layer_input(), through which wm_input() hands an event on to the layer on
 * top once it is no press's (docs/architecture/input.md), and the haptics service's calls into its
 * backend, haptics_hw_start(), haptics_hw_started() and haptics_hw_stop(). Each wrapper notes the
 * call's bounds in osal_time_ms() and what it was given or returned in a small trace, under a
 * spinlock, and forwards the call exactly once. A wrapper logs nothing: the log is immediate on
 * the watch, and a stop delayed by a log is a pulse measured wrong.
 *
 * The run is a nonblocking state machine on the gui thread, from gui_poll(). Each step opens a
 * window and sends its event, or runs its action; the window closes once the event has been sent
 * whole and has settled: QUIET_MS after it reached WM, the haptics service's minimum interval after
 * the last start, which has stopped, no motion of the gui going on, a Scroll's and a wheel's among
 * them, no transition, slide, launch, page build or launcher motion, the panel dark or lit again
 * for two frames' time if the step expects it so, and what else the step waits for come. No pulse
 * can then be dropped or merged between two windows. The window is judged as it closes, its line
 * logged, and the next one opens in the same turn of the gui thread, so windows follow one another
 * without a gap and a start outside every window, including the swipes' and taps', is a stray one.
 * Each window line comes after its pulses have stopped.
 */
#include "watch_steps.h"

#include "../../main/profile.h"
#include "../../ports/wake_buttons.h"
#include "../../wm/launcher/model.h"
#include "../../wm/layer/input.h"
#include "apps/apps.h"
#include "datacenter/datacenter.h"
#include "datacenter/topics/power.h"
#include "datacenter/topics/settings.h"
#include "datacenter/topics/system.h"
#include "gui/crown.h"
#include "gui/gui.h"
#include "gui/honeycomb.h"
#include "gui/motion.h"
#include "gui/transition.h"
#include "lvgl.h"
#include "osal/osal.h"
#include "trace/ui.h"
#include "wm/app_manager.h"
#include "wm/input.h"
#include "wm/layer.h"
#include "wm/launcher.h"
#include "wm/navigation.h"
#include "wm/page_manager.h"
#include "wm/root.h"
#include <zephyr/devicetree.h>
#include <zephyr/input/input.h>
#include <zephyr/kernel.h>
#include <zephyr/logging/log.h>
#include <zephyr/sys/atomic.h>
#include <zephyr/sys/printk.h>
#include <zephyr/sys/util.h>
#include <errno.h>
#include <stdarg.h>
#include <stdlib.h>
#include <string.h>

/* The lines go through main's log module, at main's level, each under the test's name */
LOG_MODULE_DECLARE(main, CONFIG_JANUS_MAIN_LOG_LEVEL);

/* The crown as the Plus has it, which the port reads: detents on the wheel axis, quarter
 * detents on the dial (main/boards/hk10promax.overlay, ports/port_default.c) */
#define CROWN DT_NODELABEL(crown)

BUILD_ASSERT(DT_NODE_HAS_STATUS_OKAY(CROWN), "the steps turn the crown device");
BUILD_ASSERT(DT_PROP(CROWN, zephyr_axis) == INPUT_REL_WHEEL, "the port counts detents on WHEEL");
BUILD_ASSERT(DT_PROP_OR(CROWN, phase_axis, -1) == INPUT_REL_DIAL, "and quarters on DIAL");
BUILD_ASSERT(DT_PROP(DT_ALIAS(crown_key), zephyr_code) == INPUT_KEY_ENTER &&
		     DT_PROP(DT_ALIAS(down_key), zephyr_code) == INPUT_KEY_1,
	     "the steps press the two keys by the codes the port knows them by");
BUILD_ASSERT(DT_HAS_CHOSEN(zephyr_touch), "the steps touch through the chosen touch device");
BUILD_ASSERT(IS_ENABLED(CONFIG_JANUS_SCREEN_TOUCH), "the panel's points go to LVGL");
BUILD_ASSERT(IS_ENABLED(CONFIG_HAPTICS_GPIO_ERM), "the pulses are the real motor's");

/* The haptics service's timing, as it is configured */
#define INTERVAL_MS CONFIG_JANUS_HAPTICS_INTERVAL_MS
#define DETENT_MS   CONFIG_JANUS_HAPTICS_DETENT_MS
#define EDGE_MS	    CONFIG_JANUS_HAPTICS_EDGE_MS
#define ALERT_MS    CONFIG_JANUS_HAPTICS_ALERT_MS
/* A tick in whole milliseconds, rounded up: a pulse's width is within one of its pattern's */
#define TICK_MS ((1000 + CONFIG_SYS_CLOCK_TICKS_PER_SEC - 1) / CONFIG_SYS_CLOCK_TICKS_PER_SEC)

/* The run: the first step 5 s after the root, once the watch is ready, which it may take 3 s
 * more to be; a window settles within 3 s unless its step gives it longer, and the whole run
 * within 2 minutes unless its table does; what the table does at its end has 20 s of its own */
#define START_MS  5000
#define READY_MS  3000
#define SETTLE_MS 3000
#define TOTAL_MS  120000
#define FINISH_MS 20000
/* How long after its event a window settles at the soonest: what the event sets off by way of
 * another thread, such as the page a button's action opens, has begun by then */
#define QUIET_MS 200
/* What a settled window waits beyond that and the interval: two frames */
#define MARGIN_MS 50
/* How long a press of the crown, one of the side key and a tap are held */
#define PRESS_MS      65
#define SIDE_PRESS_MS 100
#define TAP_MS	      60
/* A drag: a finger down at a point, a move of (dx, dy) every 16 ms, a contact where it is every
 * 16 ms while it is held, and the lift there. The point is from the middle row for a drag across
 * and from the middle column for one along it */
struct drag {
	int from;
	int dx, dy;
	uint8_t moves, held;
};

#define DRAG_GAP_MS 16
/* An edge swipe is the swipe mirrored and starts within the gestures' edge */
#define EDGE_X 8
BUILD_ASSERT(EDGE_X < CONFIG_JANUS_GESTURE_EDGE_PX, "an edge swipe starts at the edge");

/* The drag an event is, NULL for one that is none. The swipe is tests/support/launcher_replay.c's
 * across the watch's root */
static const struct drag *drag_of(enum ws_event event)
{
	static const struct drag swipe = { .from = 355, .dx = -27, .moves = 11 };
	static const struct drag edge = { .from = EDGE_X, .dx = 27, .moves = 11 };
	static const struct drag up = { .from = 100, .dy = -5, .moves = 40, .held = 8 };
	static const struct drag down = { .from = -100, .dy = 5, .moves = 40, .held = 8 };

	switch (event) {
	case WS_SWIPE:
		return &swipe;
	case WS_EDGE_SWIPE:
		return &edge;
	case WS_DRAG_UP:
		return &up;
	case WS_DRAG_DOWN:
		return &down;
	default:
		return NULL;
	}
}
/* How long the settings service may take to reply */
#define REPLY_MS 2000
/* A wake for the gui thread while the run goes on, lit or dark: with the panel dark, gui_run()
 * sleeps until a wake, and the run's deadlines would wait with it */
#define WAKE_MS 200

const char ws_page_root[] = "root";
const char ws_none[] = "none";

bool ws_launcher_icon(const char *name, int *x, int *y)
{
	struct launcher_view view = launcher_viewport();
	lv_display_t *disp = lv_display_get_default();
	struct launcher_model model = { 0 };
	struct honey_cell c;
	bool drawn = false;

	if (!launcher_model_open(&model, apps_catalog(), lv_display_get_horizontal_resolution(disp),
				 lv_display_get_vertical_resolution(disp))) {
		return false;
	}
	honey_set_zoom(&model.grid, view.zoom);
	model.grid.x = view.x;
	model.grid.y = view.y;
	for (unsigned i = name ? 1 : 0; i < model.grid.count; i++) {
		if (!name || (model.slots[i] && strcmp(model.slots[i]->name, name) == 0)) {
			drawn = honey_cell_at(&model.grid, i, &c);
			break;
		}
	}
	launcher_model_close(&model);
	if (drawn) {
		*x = c.x;
		*y = c.y;
	}
	return drawn;
}

bool ws_launcher_rests(const char *name, char *note, size_t size)
{
	struct launcher_view view = launcher_viewport();
	lv_display_t *disp = lv_display_get_default();
	int x, y;

	if (!ws_launcher_icon(name, &x, &y)) {
		snprintk(note, size, "its icon not drawn");
		return false;
	}
	snprintk(note, size, "%s's icon at %d,%d", name ? name : "the face", x, y);
	return view.zoom == HONEY_NORMAL_ZOOM && !view.preview && view.reveal < 0 &&
	       x == lv_display_get_horizontal_resolution(disp) / 2 &&
	       y == lv_display_get_vertical_resolution(disp) / 2;
}

/* The change of the language asked for: its status is 1 until the reply has come */
static struct {
	bool asked;
	int status;
} s_language;

static void language_set(int status, const void *result, void *user)
{
	ARG_UNUSED(result);
	ARG_UNUSED(user);
	s_language.status = status;
}

int ws_set_language(const char *language)
{
	struct dc_settings_locale_set change = { .mask = BIT(DC_LOCALE_LANGUAGE) };

	if (!s_language.asked) {
		s_language.asked = true;
		s_language.status = 1;
		strncpy(change.v.language, language, sizeof(change.v.language) - 1);
		if (dc_call(&dc_settings_locale_set, &change, sizeof(change), gui_dc_exec(),
			    language_set, NULL, REPLY_MS, NULL) != DC_OK) {
			s_language.status = -EIO;
		}
	}
	if (s_language.status == 1) {
		return 1;
	}
	s_language.asked = false;
	return s_language.status == DC_OK ? 0 : -EIO;
}

/* Whether text has a Han character: UTF-8 from E4 B8 80, U+4E00, to E9 BF BF, U+9FFF */
static bool has_han(const char *text)
{
	const uint8_t *p = (const uint8_t *)text;

	for (; *p; p++) {
		if ((*p == 0xE4 && p[1] >= 0xB8) || (*p >= 0xE5 && *p <= 0xE9)) {
			return true;
		}
	}
	return false;
}

static lv_obj_tree_walk_res_t count_label(lv_obj_t *obj, void *user)
{
	struct ws_labels *labels = user;

	if (lv_obj_check_type(obj, &lv_label_class) && lv_obj_is_visible(obj)) {
		labels->all++;
		if (has_han(lv_label_get_text(obj))) {
			labels->han++;
		}
	}
	return LV_OBJ_TREE_WALK_NEXT;
}

struct ws_labels ws_labels(void)
{
	struct ws_labels labels = { 0 };

	lv_obj_tree_walk(lv_screen_active(), count_label, &labels);
	return labels;
}

/* gui_font_stats().missing as the first window opened */
static uint32_t s_missing;

static uint32_t missing(void)
{
	struct gui_font_stats fonts;

	gui_font_stats(&fonts);
	return fonts.missing;
}

unsigned ws_missing(void)
{
	return missing() - s_missing;
}

/* The calls the linker renames (-Wl,--wrap=..., watch_steps.cmake) */
int __real_haptics_hw_start(void);
int __real_haptics_hw_stop(void);
void __real_haptics_hw_started(const char *pattern);
bool __real_layer_input(const struct wm_input *ev);
int __wrap_haptics_hw_start(void);
int __wrap_haptics_hw_stop(void);
void __wrap_haptics_hw_started(const char *pattern);
bool __wrap_layer_input(const struct wm_input *ev);

enum op {
	OP_START,
	OP_STARTED,
	OP_STOP,
	OP_WM,
};

/* One call: its bounds; for a pattern, its name; for layer_input(), the event as the layer has it,
 * the layer on top as it came and whether that layer took it */
struct sample {
	uint32_t t0, t1; /* osal_time_ms() before and after the call */
	const char *name; /* OP_STARTED: the pattern; OP_WM: the layer on top, or NULL */
	int rc; /* the backend's result; OP_WM: whether the layer took it */
	int kind, steps, phases; /* OP_WM */
	uint8_t op;
};

/* Three samples for each pulse and one for each event at WM. The table daily_pages takes about 460,
 * most of them for the rhythm of two sessions of Breathe; the rest is room for strays, which
 * count */
#define TRACE_MAX 640

static struct k_spinlock s_lock;
static struct sample s_trace[TRACE_MAX];
static unsigned s_count;
static unsigned s_overflow;
/* The open window's action uses the crown or the side key itself (ws_step::scripted) */
static bool s_scripted;

/* What is held: the crown (1), the down key (2), a finger (4) */
static atomic_t s_held;

static void record(const struct sample *m)
{
	k_spinlock_key_t key = k_spin_lock(&s_lock);

	if (s_scripted) {
		k_spin_unlock(&s_lock, key);
		return;
	}
	if (s_count < TRACE_MAX) {
		s_trace[s_count++] = *m;
	} else {
		s_overflow++;
	}
	k_spin_unlock(&s_lock, key);
}

/* How many samples there are. Entries are only appended, and only once whole, so the gui thread
 * reads those below the count without the lock */
static unsigned trace_count(unsigned *overflow)
{
	k_spinlock_key_t key = k_spin_lock(&s_lock);
	unsigned count = s_count;

	if (overflow) {
		*overflow = s_overflow;
	}
	k_spin_unlock(&s_lock, key);
	return count;
}

int __wrap_haptics_hw_start(void)
{
	struct sample m = { .op = OP_START };

	m.t0 = osal_time_ms();
	m.rc = __real_haptics_hw_start();
	m.t1 = osal_time_ms();
	record(&m);
	return m.rc;
}

int __wrap_haptics_hw_stop(void)
{
	struct sample m = { .op = OP_STOP };

	m.t0 = osal_time_ms();
	m.rc = __real_haptics_hw_stop();
	m.t1 = osal_time_ms();
	record(&m);
	return m.rc;
}

void __wrap_haptics_hw_started(const char *pattern)
{
	struct sample m = { .op = OP_STARTED, .name = pattern };

	m.t0 = osal_time_ms();
	__real_haptics_hw_started(pattern);
	m.t1 = osal_time_ms();
	record(&m);
}

/* On the gui thread, as every layer_input() is: the layer on top is read there */
bool __wrap_layer_input(const struct wm_input *ev)
{
	const struct layer *top = layer_top();
	struct sample m = { .op = OP_WM, .name = top ? top->name : NULL };

	/* The event is kept as it came, in int fields: a narrower one would take a changed event
	 * for the one sent */
	if (ev) {
		m.kind = ev->kind;
		m.steps = ev->steps;
		m.phases = ev->phases;
	}
	m.t0 = osal_time_ms();
	m.rc = __real_layer_input(ev);
	m.t1 = osal_time_ms();
	record(&m);
	return m.rc != 0;
}

static void held(struct input_event *ev, void *user)
{
	int bit = 0;

	ARG_UNUSED(user);
	if (ev->type == INPUT_EV_KEY) {
		if (ev->code == INPUT_KEY_ENTER) {
			bit = 1;
		} else if (ev->code == INPUT_KEY_1) {
			bit = 2;
		} else if (ev->code == INPUT_BTN_TOUCH) {
			bit = 4;
		}
	}
	if (!bit) {
		return;
	}
	if (ev->value) {
		atomic_or(&s_held, bit);
	} else {
		atomic_and(&s_held, ~bit);
	}
}

INPUT_CALLBACK_DEFINE(NULL, held, NULL);

/* The wake: its expiry calls gui_wake() alone, which osal_sem_post() permits from the timer's
 * interrupt (osal/zephyr/sem.c) */
static void wake_expired(struct k_timer *timer)
{
	ARG_UNUSED(timer);
	gui_wake();
}

static K_TIMER_DEFINE(s_wake, wake_expired, NULL);

/* What a window found wrong, one bit each, named in its line in this order */
enum {
	BAD_SEND = BIT(0), /* a report of the event or the action was refused, or nothing to tap */
	BAD_WM = BIT(1), /* the event did not reach WM once, as sent, with its result */
	BAD_LAYER = BIT(2),
	BAD_APP = BIT(3),
	BAD_DEPTH = BIT(4),
	BAD_TARGET = BIT(5),
	BAD_FOCUS = BIT(6), /* another object than the target has LV_STATE_FOCUSED */
	BAD_VALUE = BIT(7),
	BAD_PULSE = BIT(8), /* not the pulse or pulses expected, or a pattern that is none */
	BAD_WIDTH = BIT(9), /* a pulse failed, did not stop, or is off its pattern's width */
	BAD_SETTLE = BIT(10),
	BAD_SCREEN = BIT(11), /* the panel is not as expected, or was not off for a wake */
	BAD_FRONT = BIT(12),
	BAD_LABEL = BIT(13), /* the label is not there, not on the screen, or shows another text */
	BAD_VIEW = BIT(14), /* another viewport, or no earlier window kept to compare with */
	BAD_CHECK = BIT(15), /* the table's own check */
	BAD_SPEED = BIT(16), /* the first motion came too late, or too many scans had no frame */
	BAD_COUNT = 17
};

static const char *const bad_name[BAD_COUNT] = {
	"send",	 "wm",	   "layer",  "app",   "depth", "target", "focus", "value", "pulse",
	"width", "settle", "screen", "front", "label", "view",	 "check", "speed",
};

enum stage {
	ST_BEGIN,
	ST_READY,
	ST_LANGUAGE,
	ST_WINDOW,
	ST_FINISH,
	ST_DONE
};

static struct {
	enum stage stage;
	uint32_t began; /* the first call, the root's start */
	uint32_t at; /* ST_READY: when the run starts; ST_FINISH: when its last window closed */
	size_t step; /* the step whose window is open */
	uint32_t from; /* when it opened */
	unsigned sent; /* the reports of its event sent so far */
	uint32_t next; /* when the next report goes */
	uint32_t last; /* when the last report went */
	int x, y; /* WS_TAP: where; a drag: where the finger goes down */
	bool as_expected; /* the panel has been as the step expects since panel_at */
	uint32_t panel_at;
	unsigned bad; /* BAD_* of the open window */
	int rc; /* the first report refused */
	uint32_t first_from, last_to; /* the windows' span: first opening, last closing */
	unsigned windows, pulses, failures;
	bool stop; /* no window after the open one */
	bool views; /* a step compares viewports: each line shows its window's */
	struct launcher_view view[WS_VIEWS]; /* each window's launcher viewport, as it closed */
	uint8_t share[WS_VIEWS]; /* and the share of the scans its motions gave a frame, in % */
} s;

/* Whether time at has come; the clock wraps */
static bool due(uint32_t now, uint32_t at)
{
	return (int32_t)(now - at) >= 0;
}

/* Whether t is in [from, to) */
static bool within(uint32_t t, uint32_t from, uint32_t to)
{
	return (uint32_t)(t - from) < (uint32_t)(to - from);
}

static bool named(const char *a, const char *b)
{
	return a && b ? !strcmp(a, b) : a == b;
}

static const char *shown(const char *name)
{
	return name ? name : "-";
}

static const char *top_name(void)
{
	const struct layer *top = layer_top();

	return top ? top->name : NULL;
}

/* The panel's state, DC_SCREEN_*, or -1 for none read */
static int panel_state(void)
{
	struct dc_system_screen screen;

	if (dc_read(&dc_system_screen, &screen, sizeof(screen)) != DC_OK) {
		return -1;
	}
	return screen.state;
}

static const char *screen_name(int state)
{
	return state == DC_SCREEN_ON ? "on" : state == DC_SCREEN_OFF ? "off" : "unread";
}

/* The panel's state the step expects as its window closes */
static int panel_wanted(const struct ws_step *st)
{
	return st->panel == WS_DARK ? DC_SCREEN_OFF : DC_SCREEN_ON;
}

/* A turn: the contacts on the dial, then the whole detents they make on the wheel, which ends the
 * report. The input thread takes both before the gui thread's next turn, whose port poll sends them
 * to WM as one event */
int ws_crown(int phases, int detents)
{
	const struct device *crown = DEVICE_DT_GET(CROWN);
	int rc = input_report_rel(crown, INPUT_REL_DIAL, phases, false, K_NO_WAIT);

	return rc ? rc : input_report_rel(crown, INPUT_REL_WHEEL, detents, true, K_NO_WAIT);
}

int ws_crown_key(bool down)
{
	return input_report_key(PORT_BUTTONS, INPUT_KEY_ENTER, down, true, K_NO_WAIT);
}

int ws_side_key(bool down)
{
	return input_report_key(PORT_BUTTONS, INPUT_KEY_1, down, true, K_NO_WAIT);
}

/* As the touch driver reports a point: x, y, then the contact, which ends it
 * (tests/support/launcher_replay.c, contact()) */
int ws_touch(int x, int y, bool down)
{
	const struct device *panel = DEVICE_DT_GET(DT_CHOSEN(zephyr_touch));
	int rc = input_report_abs(panel, INPUT_ABS_X, x, false, K_NO_WAIT);

	if (!rc) {
		rc = input_report_abs(panel, INPUT_ABS_Y, y, false, K_NO_WAIT);
	}
	return rc ? rc : input_report_key(panel, INPUT_BTN_TOUCH, down, true, K_NO_WAIT);
}

/* Whether the screen is a layer's own (layer_screen()), as the control center's is */
static bool own_screen(void)
{
	return lv_screen_active() != layer_screen();
}

/* Whether a launch has committed, from the launcher or as a visit from the face: its destination
 * in front, under the layer of a launched or a visited destination or of a page it opened, or
 * under one with a screen of its own.
 * Navigation is busy from the launch's start until the destination has left again
 * (wm/navigation/navigation.c) */
static bool launched(void)
{
	const char *top = top_name();

	return nav_busy() && am_foreground() &&
	       (named(top, "launched") || named(top, "visited") || named(top, "app") ||
		own_screen());
}

/* Nothing that a window waits for goes on: no transition or slide, no launch under way, no page
 * being built or opened, no launcher motion while the launcher is on top or a destination it
 * launched is, and, with the root on top, both of its neighbours built, so that a swipe finds
 * the one it brings */
static bool still(void)
{
	const char *top = top_name();
	size_t i = root_index();
	bool left = i > 0 && !root_host(i - 1);
	bool right = i + 1 < root_size() && !root_host(i + 1);
	bool in_front = launched();

	if (tr_busy() || (nav_busy() && !in_front) || pm_open_pending() || gui_motion_busy()) {
		return false;
	}
	if ((named(top, "launcher") || in_front) && launcher_animating()) {
		return false;
	}
	return !named(top, "root") || (!left && !right);
}

/* The box of the home page of the destination in front, which its launch holds: the runner
 * takes a reference to the page and gives it back at once */
static lv_obj_t *launched_host(void)
{
	const struct am_app *a = am_foreground();
	const struct apps_desc *d = a ? am_desc(a) : NULL;
	const struct apps_page *home = apps_resolve(d, 0);
	struct pm_page *p = home ? pm_acquire(d, home->path) : NULL;
	lv_obj_t *host = p ? pm_page_host(p) : NULL;

	pm_page_drop(p);
	return host;
}

/* The box of the page on a layer's own screen: the one that is not hidden, as every page but the
 * one shown is */
static lv_obj_t *own_host(void)
{
	lv_obj_t *screen = lv_screen_active(), *box;
	uint32_t i, n = lv_obj_get_child_count(screen);

	for (i = 0; i < n; i++) {
		box = lv_obj_get_child(screen, (int32_t)i);
		if (!lv_obj_is_hidden(box)) {
			return box;
		}
	}
	return NULL;
}

/* The page shown (watch_steps.h), the root of the tree in its box: the one of a layer that has a
 * screen of its own loaded, the page on top of the page manager's stack, the root's middle cell's
 * with the root on top, or the home page of a launched or visited destination with its layer on
 * top; NULL with another layer on top. Called only while still(): pm_settle() then has no slide to
 * finish nor open to abort */
static lv_obj_t *page_shown(void)
{
	lv_obj_t *host = NULL;

	if (own_screen()) {
		host = own_host();
	} else if (pm_depth()) {
		host = pm_settle();
	} else if (named(top_name(), "root")) {
		host = root_host(root_index());
	} else if ((named(top_name(), "launched") || named(top_name(), "visited")) && launched()) {
		host = launched_host();
	}
	return host ? lv_obj_get_child(host, 0) : NULL;
}

/* The samples of the trace, the first index of kind op in [from, to) at or after i, or count */
static unsigned next_op(unsigned i, unsigned count, uint8_t op, uint32_t from, uint32_t to)
{
	for (; i < count; i++) {
		if (s_trace[i].op == op && within(s_trace[i].t0, from, to)) {
			break;
		}
	}
	return i;
}

/* Whether the haptics have settled at now: the last start has stopped, and the minimum interval
 * has passed since it */
static bool haptics_quiet(uint32_t now)
{
	unsigned count = trace_count(NULL);
	unsigned i, start = count;
	bool stopped = true;

	for (i = 0; i < count; i++) {
		if (s_trace[i].op == OP_START) {
			start = i;
			stopped = false;
		} else if (s_trace[i].op == OP_STOP) {
			stopped = true;
		}
	}
	if (start == count) {
		return true;
	}
	return stopped && due(now, s_trace[start].t1 + INTERVAL_MS + MARGIN_MS);
}

/* The reports an event takes: a press and a tap are down, then up; a drag is down, the moves and
 * the contacts held, then up; an action is one, sent once done */
static unsigned reports(enum ws_event event)
{
	const struct drag *d = drag_of(event);

	if (d) {
		return d->moves + d->held + 2;
	}
	switch (event) {
	case WS_TURN:
	case WS_ACTION:
		return 1;
	case WS_PRESS:
	case WS_SIDE_PRESS:
	case WS_TAP:
		return 2;
	default:
		return 0;
	}
}

/* Send the open window's next report, if it is due; returns whether the event has been sent
 * whole. A refused report ends the event and the run after this window */
static bool send(const struct ws_step *st, uint32_t now)
{
	unsigned n = reports(st->event);
	const struct drag *d = drag_of(st->event);
	int moved, rc = 0;

	if (s.sent >= n) {
		return true;
	}
	if (!due(now, s.next)) {
		return false;
	}
	switch (st->event) {
	case WS_TURN:
		rc = ws_crown(st->contacts, st->contacts / 4);
		break;
	case WS_PRESS:
		rc = ws_crown_key(s.sent == 0);
		s.next = now + PRESS_MS;
		break;
	case WS_SIDE_PRESS:
		rc = ws_side_key(s.sent == 0);
		s.next = now + SIDE_PRESS_MS;
		break;
	case WS_TAP:
		rc = ws_touch(s.x, s.y, s.sent == 0);
		s.next = now + TAP_MS;
		break;
	case WS_SWIPE:
	case WS_EDGE_SWIPE:
	case WS_DRAG_UP:
	case WS_DRAG_DOWN:
		moved = MIN(s.sent, d->moves);
		rc = ws_touch(s.x + d->dx * moved, s.y + d->dy * moved, s.sent + 1 < n);
		s.next = now + DRAG_GAP_MS;
		break;
	case WS_ACTION:
		rc = st->action ? st->action() : -EINVAL;
		if (rc > 0) {
			/* Not done: called again at the next turn */
			return false;
		}
		break;
	default:
		break;
	}
	s.sent++;
	s.last = now;
	if (rc) {
		s.rc = rc;
		s.bad |= BAD_SEND;
		s.stop = true;
		/* A key or a finger left down would hold the rest of the watch's run */
		if (st->event == WS_PRESS) {
			(void)ws_crown_key(false);
		} else if (st->event == WS_SIDE_PRESS) {
			(void)ws_side_key(false);
		} else if (st->event == WS_TAP || d) {
			(void)ws_touch(s.x, s.y, false);
		}
		s.sent = n;
	}
	return s.sent >= n;
}

/* Whether the panel has been as the open window's step expects for two frames' time at now, so
 * that what its change set off on the gui thread has run; at once for a step that expects it
 * lit, whose window only judges it as it closes */
static bool panel_settled(const struct ws_step *st, uint32_t now)
{
	if (st->panel == WS_LIT) {
		return true;
	}
	if (panel_state() != panel_wanted(st)) {
		s.as_expected = false;
		return false;
	}
	if (!s.as_expected) {
		s.as_expected = true;
		s.panel_at = now;
	}
	return due(now, s.panel_at + MARGIN_MS);
}

/* Whether the open window has settled at now: its event sent whole, QUIET_MS since it
 * reached WM (or since its last report, for an event that does not), the haptics quiet, nothing
 * going on, the panel as the step expects, and what else the step waits for come */
static bool settled(const struct ws_step *st, uint32_t now)
{
	unsigned count = trace_count(NULL);
	unsigned i = next_op(0, count, OP_WM, s.from, now + 1);
	uint32_t quiet;
	bool panel;

	if (!send(st, now)) {
		return false;
	}
	quiet = s.last;
	for (; i < count; i = next_op(i + 1, count, OP_WM, s.from, now + 1)) {
		if (due(s_trace[i].t1, quiet)) {
			quiet = s_trace[i].t1;
		}
	}
	/* Followed at every turn from here, so that its two frames count from the change */
	panel = panel_settled(st, now);
	return due(now, quiet + QUIET_MS + MARGIN_MS) && haptics_quiet(now) && still() && panel &&
	       (!st->until || st->until());
}

/* Where the open window's tap goes, into s.x and s.y: the center of its object, on the screen,
 * on the page shown, or the point the step works out; returns false for nowhere */
static bool tap_point(const struct ws_step *st)
{
	lv_obj_t *page, *obj;
	lv_area_t a;

	if (!st->id) {
		return st->at && st->at(&s.x, &s.y);
	}
	page = page_shown();
	obj = page ? lv_obj_find_by_name(page, st->id) : NULL;
	if (!obj || !lv_obj_is_visible(obj)) {
		return false;
	}
	lv_obj_get_coords(obj, &a);
	s.x = (a.x1 + a.x2) / 2;
	s.y = (a.y1 + a.y2) / 2;
	return true;
}

/* Open the window of step i at now and send the first report of its event, or run its action. A
 * tap finds its point first; without one on the screen the run stops after the window, as it
 * does after a wake whose press would not find the panel off */
static void open_window(const struct ws_test *test, size_t i, uint32_t now)
{
	const struct ws_step *st = &test->steps[i];
	const struct drag *d = drag_of(st->event);
	int32_t w = lv_display_get_horizontal_resolution(lv_display_get_default());
	int32_t h = lv_display_get_vertical_resolution(lv_display_get_default());

	s.step = i;
	s.from = now;
	s_scripted = st->scripted;
	s.sent = 0;
	s.next = now;
	s.last = now;
	s.as_expected = false;
	s.bad = 0;
	s.rc = 0;
	if (!s.windows++) {
		(void)profile_read(true);
		s.first_from = now;
		s_missing = missing();
	}
	if (st->panel == WS_LIT_AGAIN &&
	    (st->event != WS_PRESS || panel_state() != DC_SCREEN_OFF)) {
		s.bad |= BAD_SCREEN;
		s.stop = true;
		s.sent = reports(st->event);
		return;
	}
	if (st->event == WS_TAP) {
		if (!tap_point(st) || s.x < 0 || s.x >= w || s.y < 0 || s.y >= h) {
			s.bad |= BAD_SEND;
			s.stop = true;
			s.sent = reports(WS_TAP);
			return;
		}
	} else if (d) {
		s.x = d->dx ? d->from : w / 2;
		s.y = d->dx ? h / 2 : h / 2 + d->from;
	}
	(void)send(st, now);
}

struct focus_walk {
	lv_obj_t *target;
	unsigned count; /* objects with LV_STATE_FOCUSED that are not hidden */
	bool target_focused;
};

/* A target that is hidden keeps the state until a turn moves another one (gui/crown.h) */
static lv_obj_tree_walk_res_t focus_cb(lv_obj_t *obj, void *user)
{
	struct focus_walk *f = user;

	if (lv_obj_is_hidden(obj)) {
		return LV_OBJ_TREE_WALK_SKIP_CHILDREN;
	}
	if (lv_obj_has_state(obj, LV_STATE_FOCUSED)) {
		f->count++;
		f->target_focused |= obj == f->target;
	}
	return LV_OBJ_TREE_WALK_NEXT;
}

/* A target's value: a Picker's, the number its selected option shows; a Slider's; a Scroll's, its
 * scroll position along its direction, with the last one it can take in *end */
static int value_of(lv_obj_t *target, int *end)
{
	char text[16];
	int32_t value;

	*end = 0;
	if (lv_obj_check_type(target, &lv_roller_class)) {
		lv_roller_get_selected_str(target, text, sizeof(text));
		return (int)strtol(text, NULL, 10);
	}
	if (gui_component_value(target, &value)) {
		return (int)value;
	}
	if (lv_obj_get_style_flex_flow(target, LV_PART_MAIN) == LV_FLEX_FLOW_ROW) {
		*end = lv_obj_get_scroll_left(target) + lv_obj_get_scroll_right(target);
		return lv_obj_get_scroll_left(target);
	}
	*end = lv_obj_get_scroll_top(target) + lv_obj_get_scroll_bottom(target);
	return lv_obj_get_scroll_top(target);
}

/* Append to a line of size bytes, of which len are taken or would be */
static void add(char *buf, size_t size, size_t *len, const char *fmt, ...)
{
	size_t at = MIN(*len, size - 1);
	va_list ap;

	va_start(ap, fmt);
	*len += vsnprintk(buf + at, size - at, fmt, ap);
	va_end(ap);
}

/* Whether two launcher viewports are the same */
static bool same_view(const struct launcher_view *a, const struct launcher_view *b)
{
	return a->x == b->x && a->y == b->y && a->zoom == b->zoom && a->preview == b->preview &&
	       a->reveal == b->reveal;
}

/* The time from the event to its motion, and the pace of the motions, against the step's limits.
 * Nothing in an image without CONFIG_JANUS_GUI_PROFILE */
static void judge_speed(const struct ws_step *st)
{
#ifdef CONFIG_JANUS_GUI_PROFILE
	struct ui_pace p;
	unsigned share;

	ui_trace_pace(&p);
	share = p.gaps ? 100 * p.gaps / (p.gaps + p.skipped) : 0;
	if (s.windows <= WS_VIEWS) {
		s.share[s.windows - 1] = share;
	}
	if (st->respond_ms && (!p.answers || p.answer_longest > st->respond_ms * 1000U)) {
		s.bad |= BAD_SPEED;
	}
	if (st->pace_as && (st->pace_as >= s.windows || st->pace_as > WS_VIEWS ||
			    share + 5 < s.share[st->pace_as - 1])) {
		s.bad |= BAD_SPEED;
	}
#else
	ARG_UNUSED(st);
#endif
}

/* The open window's checks that only some tables use: the destination in front; and, once
 * settled, a label's text on the page shown, the launcher's viewport against an earlier
 * window's, and the table's own check. Keeps the window's viewport, and writes what they saw
 * into extra, size bytes, for the line, with the panel's state, screen, for a step that expects
 * it otherwise than lit: nothing for a step that uses none of them */
static void judge_more(const struct ws_step *st, lv_obj_t *page, bool settle, int screen,
		       char *extra, size_t size)
{
	const struct am_app *a = am_foreground();
	const struct apps_desc *d = a ? am_desc(a) : NULL;
	const char *front = d ? d->name : ws_none, *text = NULL;
	struct launcher_view view = launcher_viewport();
	const struct launcher_view *was = NULL;
	lv_obj_t *label;
	char note[48];
	size_t len = 0;

	extra[0] = '\0';
	judge_speed(st);
	if (s.windows <= WS_VIEWS) {
		s.view[s.windows - 1] = view;
	}
	if (st->panel != WS_LIT) {
		add(extra, size, &len, ", panel %s", screen_name(screen));
	}
	if (st->front) {
		if (!named(front, st->front)) {
			s.bad |= BAD_FRONT;
		}
		add(extra, size, &len, ", front %s", front);
	}
	if (st->label) {
		label = page ? lv_obj_find_by_name(page, st->label) : NULL;
		if (label && lv_obj_check_type(label, &lv_label_class) &&
		    lv_obj_is_visible(label)) {
			text = lv_label_get_text(label);
		}
		if (settle && !named(text, st->text)) {
			s.bad |= BAD_LABEL;
		}
		add(extra, size, &len, ", label %s \"%s\"", st->label, shown(text));
	}
	if (st->view) {
		if (st->view < s.windows && st->view <= WS_VIEWS) {
			was = &s.view[st->view - 1];
		}
		if (settle && (!was || !same_view(&view, was))) {
			s.bad |= BAD_VIEW;
		}
	}
	if (s.views) {
		add(extra, size, &len, ", view %d,%d zoom %d preview %d reveal %d", view.x, view.y,
		    view.zoom, view.preview, view.reveal);
	}
	if (st->check && settle) {
		note[0] = '\0';
		if (!st->check(note, sizeof(note))) {
			s.bad |= BAD_CHECK;
		}
		if (note[0]) {
			add(extra, size, &len, ", %s", note);
		}
	}
}

/* How the window went, on lines of their own, each short enough for the watch's log, for a person
 * to compare with another image's: how long its event waited for a motion and the share of the
 * panel's scans that got a frame, each with the step's limit; what the pages asked for meanwhile
 * cost the file worker and the gui thread; and how long LVGL took to draw a frame, and how far
 * apart they were. Nothing for a window without any, or in an image without
 * CONFIG_JANUS_GUI_PROFILE */
static void log_speed(const struct ws_test *test)
{
	struct frame_stats f;

#ifdef CONFIG_JANUS_GUI_PROFILE
	const struct ws_step *st = &test->steps[s.step];
	struct ui_total files = ui_trace_total(UI_PREPARE);
	struct ui_total steps = ui_trace_total(UI_DEFER);
	struct ui_pace p;

	ui_trace_pace(&p);
	if (p.answers || p.gaps || st->respond_ms) {
		LOG_INF("%s: speed %u: moved after %u ms of %u, %u%% of %u scans, as %u",
			test->name, s.windows, p.answer_longest / 1000, st->respond_ms,
			p.gaps ? 100 * p.gaps / (p.gaps + p.skipped) : 0, p.gaps + p.skipped,
			st->pace_as);
	}
	if (files.count) {
		LOG_INF("%s: files %u: %u, waited %u us, took %u, fonts %u", test->name, s.windows,
			files.count, (uint32_t)ui_trace_total(UI_PREPARE_WAIT).us,
			(uint32_t)files.us, (uint32_t)ui_trace_total(UI_RESOLVE).us);
	}
	if (steps.count) {
		LOG_INF("%s: steps %u: %u, waited %u us, took %u, worst %u", test->name, s.windows,
			steps.count, (uint32_t)ui_trace_total(UI_JOB_WAIT).us, (uint32_t)steps.us,
			steps.worst);
	}
#endif
	f = profile_read(true);
	if (!f.frames) {
		return;
	}
	LOG_INF("%s: window %u: %u frames, drawn in %u us, p95 %u, worst %u, apart %u us, p95 %u, "
		"most %u",
		test->name, s.windows, f.frames, f.p50, f.p95, f.worst, f.interval50, f.interval95,
		f.interval_max);
}

/* The event WM must have had of the open window's, or -1 for none */
static int wm_kind(const struct ws_step *st)
{
	/* The port keeps a press that wakes the panel to itself */
	if (st->panel == WS_LIT_AGAIN) {
		return -1;
	}
	switch (st->event) {
	case WS_TURN:
		return WM_INPUT_CROWN_TURN;
	case WS_PRESS:
		return WM_INPUT_CROWN_PRESS;
	case WS_SIDE_PRESS:
		return WM_INPUT_SIDE_PRESS;
	default:
		return -1;
	}
}

/* How long a pulse of a pattern is, in ms: that of a rhythm as long as the step says; 0 for a
 * pattern there is none of */
static int pulse_ms(const struct ws_step *st, const char *pattern)
{
	if (named(pattern, "detent")) {
		return DETENT_MS;
	}
	if (named(pattern, "edge")) {
		return EDGE_MS;
	}
	if (named(pattern, "alert")) {
		return ALERT_MS;
	}
	return named(pattern, "score") ? (int)st->score_ms : 0;
}

/* Judge the open window, closed at now, once settled or past its time, and log its line */
static void close_window(const struct ws_test *test, uint32_t now, bool settle)
{
	const struct ws_step *st = &test->steps[s.step];
	unsigned count = trace_count(NULL);
	unsigned i, k, wms = 0, starts = 0, scores = 0;
	const struct sample *wm = NULL, *start = NULL, *started = NULL, *stop = NULL;
	const char *last = NULL;
	const char *layer = top_name(), *app = root_current(), *target_name = NULL;
	int screen = panel_state();
	struct focus_walk f = { 0 };
	lv_obj_t *page = NULL;
	int value = 0, end = 0, nominal = 0, lo = -1, hi = -1, off_lo = -1, off_hi = -1;
	int kind = wm_kind(st);
	unsigned depth = pm_depth();
	char why[96];
	char extra[160];
	char line[384];
	size_t len = 0;

	s.last_to = now;
	if (!settle) {
		s.bad |= BAD_SETTLE;
		s.stop = true;
	}
	if (screen != panel_wanted(st)) {
		s.bad |= BAD_SCREEN;
		s.stop = true;
	}
	/* The event at WM: once, as sent, and taken by the layer it was for, or none at all, as for
	 * a press that wakes the panel */
	for (i = next_op(0, count, OP_WM, s.from, now); i < count;
	     i = next_op(i + 1, count, OP_WM, s.from, now)) {
		wms++;
		wm = &s_trace[i];
	}
	if (kind >= 0) {
		if (wms != 1 || wm->kind != kind ||
		    (st->event == WS_TURN ?
			     wm->steps != st->contacts / 4 || wm->phases != st->contacts :
			     wm->steps || wm->phases) ||
		    !wm->rc != !st->taker || (st->taker && !named(wm->name, st->taker))) {
			s.bad |= BAD_WM;
		}
	} else if (wms) {
		s.bad |= BAD_WM;
	}
	if (!named(layer, st->layer)) {
		s.bad |= BAD_LAYER;
	}
	if (!named(app, st->app)) {
		s.bad |= BAD_APP;
	}
	if (depth != st->depth) {
		s.bad |= BAD_DEPTH;
	}
	/* The page, only once nothing moves: its target, the focused state, the value */
	if (settle) {
		page = page_shown();
		f.target = page ? gui_crown_active(page) : NULL;
		if (page) {
			lv_obj_tree_walk(page, focus_cb, &f);
		}
		if (f.target) {
			target_name = f.target == page ? ws_page_root : lv_obj_get_name(f.target);
			value = value_of(f.target, &end);
		}
		if (st->target == ws_page_root ? !f.target || f.target != page :
						 !named(target_name, st->target)) {
			s.bad |= BAD_TARGET;
		}
		if (f.count != (f.target ? 1u : 0u) || (f.target && !f.target_focused)) {
			s.bad |= BAD_FOCUS;
		}
		if (st->target && f.target && !st->any_value &&
		    value != (st->from_end ? end + st->value : st->value)) {
			s.bad |= BAD_VALUE;
		}
	}
	judge_more(st, page, settle, screen, extra, sizeof(extra));
	/* The pulses that started in the window, each with the pattern and the stop that follow
	 * its start before the next one */
	for (i = next_op(0, count, OP_START, s.from, now); i < count;
	     i = next_op(i + 1, count, OP_START, s.from, now)) {
		starts++;
		start = &s_trace[i];
		started = stop = NULL;
		for (k = i + 1; k < count && s_trace[k].op != OP_START; k++) {
			if (s_trace[k].op == OP_STARTED && !started) {
				started = &s_trace[k];
			} else if (s_trace[k].op == OP_STOP && !stop) {
				stop = &s_trace[k];
			}
		}
		nominal = pulse_ms(st, started ? started->name : NULL);
		if (!nominal) {
			s.bad |= BAD_PULSE;
		}
		/* The motor ran from within the start call to within the stop call: the whole
		 * range between those bounds is within a tick of the pattern's width */
		lo = stop ? (int)(stop->t0 - start->t1) : -1;
		hi = stop ? (int)(stop->t1 - start->t0) : -1;
		if (start->rc || !stop || stop->rc || lo < nominal - TICK_MS ||
		    hi > nominal + TICK_MS) {
			s.bad |= BAD_WIDTH;
			off_lo = lo;
			off_hi = hi;
		}
		/* Those of a rhythm come by themselves, whatever else does */
		if (started && named(started->name, "score")) {
			scores++;
			continue;
		}
		/* Another one after it: only a detent, on the way to the last */
		if (last && !named(last, "detent")) {
			s.bad |= BAD_PULSE;
		}
		last = started ? started->name : NULL;
	}
	/* The line has the last pulse, or of a rhythm the one that is off */
	if (s.bad & BAD_WIDTH) {
		lo = off_lo;
		hi = off_hi;
	}
	s.pulses += starts;
	if (st->pulse ? !last || !named(last, st->pulse) || (starts - scores > 1 && !st->several) :
			starts > scores) {
		s.bad |= BAD_PULSE;
	}
	if (st->score != WS_ANY && scores != st->score) {
		s.bad |= BAD_PULSE;
	}

	why[0] = '\0';
	for (k = 0; k < BAD_COUNT; k++) {
		if (s.bad & BIT(k)) {
			len += snprintk(why + MIN(len, sizeof(why) - 1),
					sizeof(why) - MIN(len, sizeof(why) - 1), "%s%s",
					len ? " " : "", bad_name[k]);
			s.failures++;
		}
	}
	snprintk(line, sizeof(line),
		 "window %u %s: wm %u %d by %s, top %s app %s depth %u, target %s value %d end %d "
		 "focused %u%s, pulses %u %s %d..%d ms, %u..%u: %s%s",
		 s.windows, st->what, wms, wm ? wm->rc : -1, shown(wm ? wm->name : NULL),
		 shown(layer), shown(app), depth, shown(target_name), value, end, f.count, extra,
		 starts, shown(started ? started->name : NULL), lo, hi, s.from, now,
		 s.bad ? "FAIL " : "ok", why);
	if (s.bad) {
		LOG_ERR("%s: %s", test->name, line);
	} else {
		LOG_INF("%s: %s", test->name, line);
	}
	if (s.bad & BAD_SEND) {
		LOG_ERR("%s: report refused (%d) or nothing to tap", test->name, s.rc);
	}
	log_speed(test);
}

static void fail(const struct ws_test *test, const char *what, int a, int b)
{
	s.failures++;
	LOG_ERR("%s: %s (%d, %d)", test->name, what, a, b);
}

/* The run's result: what no window held, then the verdict, once */
static void verdict(const struct ws_test *test, uint32_t now)
{
	unsigned overflow, count = trace_count(&overflow);
	unsigned i, strays = 0, outside = 0;

	k_timer_stop(&s_wake);
	/* Every start and every event at WM falls in a window, which follow one another from the
	 * first opening to the last closing; none before the first or after the last */
	for (i = 0; i < count; i++) {
		if (s.windows && within(s_trace[i].t0, s.first_from, s.last_to)) {
			continue;
		}
		if (s_trace[i].op == OP_START) {
			strays++;
		} else if (s_trace[i].op == OP_WM) {
			outside++;
		}
	}
	if (strays) {
		fail(test, "a start outside every window", strays, now);
	}
	if (outside) {
		fail(test, "a crown event outside every window", outside, now);
	}
	if (overflow) {
		fail(test, "the trace is full", count, overflow);
	}
	if (s.windows != test->nsteps) {
		fail(test, "the run stopped before its last window", s.windows, test->nsteps);
	}
	LOG_INF("%s: %s: %u failures, %u windows, %u pulses, %u samples, %u lost", test->name,
		s.failures ? "FAIL" : "pass", s.failures, s.windows, s.pulses, count, overflow);
	s.stage = ST_DONE;
}

#ifdef JANUS_TEST_LANGUAGE
/* The language the watch was in, empty until the run has asked for its own */
static char s_found[SIZEOF_FIELD(struct dc_settings_locale, language)];

/* Set the language of the run: more than 0 until that is done, less than 0 if it cannot be */
static int run_language(void)
{
	struct dc_settings_locale locale;

	if (!s_found[0]) {
		if (dc_read(&dc_settings_locale, &locale, sizeof(locale)) != DC_OK ||
		    !locale.language[0]) {
			return -EIO;
		}
		strcpy(s_found, locale.language);
	}
	return ws_set_language(JANUS_TEST_LANGUAGE);
}
#endif

/* As ws_test::finish: the table's, then the language as the run found it */
static int put_back(const struct ws_test *test)
{
	static bool done;
	int rc = 0;

	if (!done) {
		rc = test->finish ? test->finish() : 0;
		if (rc) {
			return rc;
		}
		done = true;
	}
#ifdef JANUS_TEST_LANGUAGE
	rc = s_found[0] ? ws_set_language(s_found) : 0;
#endif
	return rc;
}

/* The run's end, whatever ended it: what the table puts back, at this turn and the next ones until
 * it is done, then the result */
static void finish(const struct ws_test *test, uint32_t now)
{
	int rc;

	if (s.stage != ST_FINISH) {
		s.stage = ST_FINISH;
		s.at = now;
	}
	rc = put_back(test);
	if (rc > 0 && !due(now, s.at + FINISH_MS)) {
		return;
	}
	if (rc) {
		fail(test, "the table's end failed or took too long", rc, now - s.at);
	}
	verdict(test, now);
}

/* Whether the watch is ready for the first step: lit, on a normal or low battery reading, as
 * the haptics service plays only then, nothing held and the root on top, still */
static bool ready(int *screen_state, int *level)
{
	struct dc_system_screen screen;
	struct dc_power_battery battery;
	bool ok = dc_read(&dc_system_screen, &screen, sizeof(screen)) == DC_OK &&
		  dc_read(&dc_power_battery, &battery, sizeof(battery)) == DC_OK;

	*screen_state = ok ? screen.state : -1;
	*level = ok ? battery.level : -1;
	return ok && screen.state == DC_SCREEN_ON && battery.level <= DC_BATTERY_LOW &&
	       !atomic_get(&s_held) && named(top_name(), "root") && still();
}

/* An installed image has its screen dark at the first start after an update: one press of the crown
 * lights it, and nothing else. A RAM image starts lit, or its run fails */
static void light(int screen, uint32_t now)
{
	static bool down, done;
	static uint32_t up_at;

	if (IS_ENABLED(CONFIG_JANUS_RAM_IMAGE) || done) {
		return;
	}
	if (down && due(now, up_at)) {
		(void)ws_crown_key(false);
		done = true;
		s.at = now;
	} else if (!down && screen != DC_SCREEN_ON) {
		(void)ws_crown_key(true);
		down = true;
		up_at = now + PRESS_MS;
	}
}

#ifdef CONFIG_JANUS_GUI_PROFILE
/* The performance monitor hears of a frame from the write to the display that ends it
 * (screen/screen.c, send_update()). Without a display none does: here it is what was drawn last of
 * a frame, as it is let go */
static void frame_drawn(lv_event_t *e)
{
	if (lv_display_flush_is_last(lv_event_get_current_target(e))) {
		ui_trace_presented(ui_trace_stamp(true));
		ui_trace_record(UI_PRESENT, 0, 1);
	}
}
#endif

/* Have the performance monitor told of frames on a board without a display (watch_steps.h) */
static void frames_without_display(const struct ws_test *test)
{
#ifdef CONFIG_JANUS_GUI_PROFILE
	lv_display_t *disp = lv_display_get_default();

	if (lv_display_get_driver_data(disp)) {
		return;
	}
	lv_display_add_event_cb(disp, frame_drawn, LV_EVENT_FLUSH_FINISH, NULL);
	LOG_INF("%s: no display: a frame counts as shown once it is drawn", test->name);
#else
	ARG_UNUSED(test);
#endif
}

void watch_steps_poll(void)
{
	const struct ws_test *test = &ws_table;
	const struct ws_step *st;
	uint32_t now = osal_time_ms();
	int screen, level;
	size_t i;
#ifdef JANUS_TEST_LANGUAGE
	static bool in_language;
	int rc;
#endif

	switch (s.stage) {
	case ST_BEGIN:
		for (i = 0; i < test->nsteps; i++) {
			s.views |= test->steps[i].view != 0;
		}
		frames_without_display(test);
		s.began = now;
		s.at = now + START_MS;
		s.stage = ST_READY;
		k_timer_start(&s_wake, K_MSEC(WAKE_MS), K_MSEC(WAKE_MS));
		return;
	case ST_READY:
		if (!due(now, s.at)) {
			return;
		}
		if (!ready(&screen, &level)) {
			light(screen, now);
			if (due(now, s.at + READY_MS)) {
				fail(test, "not ready: screen, battery level", screen, level);
				fail(test, "not ready: held, root on top", (int)atomic_get(&s_held),
				     named(top_name(), "root"));
				finish(test, now);
			}
			return;
		}
#ifdef JANUS_TEST_LANGUAGE
		if (!in_language) {
			s.stage = ST_LANGUAGE;
			return;
		}
		LOG_INF("%s: in %s, its files from %s", test->name, JANUS_TEST_LANGUAGE,
			IS_ENABLED(CONFIG_JANUS_RAM_IMAGE) ? "RAM" : "the flash");
#endif
		s.stage = ST_WINDOW;
		open_window(test, 0, now);
		return;
#ifdef JANUS_TEST_LANGUAGE
	case ST_LANGUAGE:
		rc = run_language();
		if (rc > 0) {
			return;
		}
		if (rc < 0) {
			fail(test, "the language was not set", rc, 0);
			finish(test, now);
			return;
		}
		/* What the change asks of the flash is no page's: the run begins after it */
		in_language = true;
		s.began = now;
		s.at = now + START_MS;
		s.stage = ST_READY;
		return;
#endif
	case ST_WINDOW:
		if (due(now, s.began + (test->total_ms ? test->total_ms : TOTAL_MS))) {
			close_window(test, now, false);
			fail(test, "the run overran its time", now - s.began, (int)s.step);
			finish(test, now);
			return;
		}
		st = &test->steps[s.step];
		if (!settled(st, now)) {
			if (!due(now, s.from + (st->settle_ms ? st->settle_ms : SETTLE_MS))) {
				return;
			}
			close_window(test, now, false);
		} else {
			close_window(test, now, true);
		}
		if (s.stop || s.step + 1 == test->nsteps) {
			finish(test, now);
			return;
		}
		open_window(test, s.step + 1, now);
		return;
	case ST_FINISH:
		finish(test, now);
		return;
	default:
		return;
	}
}
