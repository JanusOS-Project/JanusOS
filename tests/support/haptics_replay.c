// SPDX-License-Identifier: GPL-3.0-only
/*
 * Copyright (c) 2026 Troy Mitchell <me@troy-y.org>
 *
 * The watch motor timing test of docs/architecture/input.md, "Watch timing test", for the
 * development RAM image of the HK10 Pro Max+ only (main/CMakeLists.txt, JANUS_TEST_RAM_HAPTICS;
 * haptics_replay.cmake). The launcher's haptics are driven through the Zephyr input, as the
 * crown drives them, and the real backend is timed: nothing here switches the motor or changes
 * the service or the driver.
 *
 * The link wraps the service's calls into its backend (haptics_hw_start(), haptics_hw_started()
 * and haptics_hw_stop()) and WM's layer_input(), which gives the layer on top its events. Each
 * wrapper notes the call's bounds in osal_time_ms(), the thread it came on and the vibrator pin's
 * output enable and output data registers before and after, in a small trace shared with the gui
 * thread under a spinlock, and forwards the call exactly once. A wrapper logs nothing: a stop
 * delayed by a log is a pulse measured wrong.
 *
 * The system work queue (priority 10) can preempt the gui thread (16) inside layer_input(): the
 * pulse a turn asks for is then in the trace before the layer_input() that asked for it, which is
 * noted once it returns. start, started, wm, stop is a valid order, so the backend's calls are
 * paired without regard to the layer_input() between them, and each layer_input() is judged by the
 * time it entered. The two threads are not ordered against each other, but each one's own
 * calls are: a call that began before the previous one on its thread returned, or that ended
 * after the report's snapshot, is a fault whatever the other thread was doing.
 *
 * The gui thread runs one nonblocking state machine from gui_poll(), lit or dark: the turn
 * sequence, then direct haptics/play probes, each in a window judged after it has closed.
 * With the panel dark, gui_run() sleeps until a wake, and nothing of the test makes one: at
 * every poll a static one-shot kernel timer is armed, for the earliest deadline that ends a wait,
 * at its absolute time: the kernel's 64-bit clock is read once more after the state machine has
 * returned, so no other wake moves the expiry later, and neither does the time a request or a read
 * took. A deadline that has come by then wakes the gui thread at once. Its expiry calls gui_wake()
 * alone, which osal_sem_post() permits from an interrupt; the poll that follows judges the
 * deadline. A poll that comes before it, for the reply's kick or for another wake, reads the panel
 * once more: the first fault it finds meanwhile, a failed read or a state other than off, is kept
 * for the report and fails the run there, though the panel is off again by then; nothing
 * is reported early and no wake is made. The timer is stopped before the report.
 * The trace is never cleared, so a start anywhere counts. The results are logged once, after
 * the last sample. A build is no measurement: the watch makes those.
 */
#include "../../ports/wake_buttons.h"
#include "../../wm/layer/crown_guard.h"
#include "../../wm/layer/input.h"
#include "datacenter/datacenter.h"
#include "datacenter/topics/haptics.h"
#include "datacenter/topics/power.h"
#include "datacenter/topics/system.h"
#include "gui/gui.h"
#include "gui/honeycomb.h"
#include "osal/osal.h"
#include "wm/app_manager.h"
#include "wm/input.h"
#include "wm/layer.h"
#include "wm/launcher.h"
#include <soc.h>
#include <zephyr/devicetree.h>
#include <zephyr/drivers/gpio.h>
#include <zephyr/input/input.h>
#include <zephyr/kernel.h>
#include <zephyr/logging/log.h>
#include <zephyr/sys/atomic.h>
#include <zephyr/sys/util.h>
#include <string.h>

/* The test's lines go through main's log module, at main's level, each under its own
 * "haptics test:" prefix: the test has no module and log level of its own.
 */
LOG_MODULE_DECLARE(main, CONFIG_JANUS_MAIN_LOG_LEVEL);

/* The motor as the watch has it: an active-high gpio-erm on PA20 of gpioa_00_31, whose
 * registers are its parent gpioa's (ports/hk10promax/pm/audit.c reads them the same way)
 */
#define VIBRATOR      DT_NODELABEL(vibrator)
#define VIBRATOR_PIN  DT_GPIO_PIN(VIBRATOR, gpios)
#define VIBRATOR_MASK BIT(VIBRATOR_PIN)

BUILD_ASSERT(DT_NODE_HAS_COMPAT(VIBRATOR, gpio_erm), "the timing test times the gpio-erm motor");
BUILD_ASSERT(DT_SAME_NODE(DT_GPIO_CTLR(VIBRATOR, gpios), DT_NODELABEL(gpioa_00_31)),
	     "the watch's vibrator is on gpioa_00_31");
BUILD_ASSERT(DT_SAME_NODE(DT_PARENT(DT_GPIO_CTLR(VIBRATOR, gpios)), DT_NODELABEL(gpioa)),
	     "gpioa_00_31 is gpioa's");
BUILD_ASSERT(VIBRATOR_PIN == 20, "the watch's vibrator is on PA20");
BUILD_ASSERT(!(DT_GPIO_FLAGS(VIBRATOR, gpios) & GPIO_ACTIVE_LOW), "high runs the motor");
BUILD_ASSERT(IS_ENABLED(CONFIG_HAPTICS_GPIO_ERM), "the timing test times the real motor");
BUILD_ASSERT(IS_ENABLED(CONFIG_TIMEOUT_64BIT), "the wake timer uses an absolute 64-bit deadline");

/* The service's timing, as the haptics service is configured */
#define INTERVAL_MS CONFIG_JANUS_HAPTICS_INTERVAL_MS
#define DETENT_MS   CONFIG_JANUS_HAPTICS_DETENT_MS
#define EDGE_MS	    CONFIG_JANUS_HAPTICS_EDGE_MS
/* A pulse is on time when its measured bounds meet [nominal - a tick, nominal + LATE_MS]. A tick
 * is rounded up to whole milliseconds, so a rate that does not divide 1000 keeps its tick */
#define TICK_MS ((1000 + CONFIG_SYS_CLOCK_TICKS_PER_SEC - 1) / CONFIG_SYS_CLOCK_TICKS_PER_SEC)
#define LATE_MS 5
/* The run: around 7 s of uptime, a press held at least 65 ms, the launcher's opening, then
 * turns WINDOW_MS apart; every window closes before it is judged. The first turn, less than a
 * detent from rest, waits CROWN_HOLD_MS of its window at WM before the launcher has it. A complete
 * run has every window, the press and the six turns at the launcher, four pulses it asked for and
 * two the probes did: 25 samples, and nothing lost
 */
#define START_AT_MS	 7000
#define READY_MS	 3000
#define PRESS_MS	 65
#define SETTLE_MS	 700
#define WINDOW_MS	 (CROWN_HOLD_MS + 60)
#define QUIET_MS	 (2 * INTERVAL_MS + 40)
#define REPLY_MS	 400
#define AIM_MIN_MS	 30
#define DARK_WAKE_MS	 600
#define DARK_DEADLINE_MS 30000
#define TOTAL_MS	 60000
#define PULSES_EXPECTED	 6
#define INPUTS_EXPECTED	 7
#define SAMPLES_EXPECTED (INPUTS_EXPECTED + 3 * PULSES_EXPECTED)

/* The calls the linker renames (-Wl,--wrap=..., haptics_replay.cmake) */
int __real_haptics_hw_start(void);
int __real_haptics_hw_stop(void);
void __real_haptics_hw_started(const char *pattern);
bool __real_layer_input(const struct wm_input *ev);
int __wrap_haptics_hw_start(void);
int __wrap_haptics_hw_stop(void);
void __wrap_haptics_hw_started(const char *pattern);
bool __wrap_layer_input(const struct wm_input *ev);
int test_haptics_read(const struct dc_topic *t, void *buf, size_t size);
void haptics_replay(void);

enum op {
	OP_START,
	OP_STARTED,
	OP_STOP,
	OP_WM_INPUT,
};

static const char *const op_name[] = { "start", "started", "stop", "wm" };

/* One call into the backend, or one layer_input(): its bounds, the pin's registers around it and
 * the thread it came on. The event is kept as WM received it, in int fields: a narrower one
 * would take a changed event for the one sent */
struct sample {
	uint32_t t0, t1; /* osal_time_ms() before and after the call */
	uint32_t oe0, out0; /* the pin's output enable and output data, before */
	uint32_t oe1, out1; /* and after */
	const char *name; /* OP_STARTED: the pattern */
	k_tid_t thread; /* k_current_get(), noted in the wrapper */
	int rc; /* the backend's result; OP_WM_INPUT: whether the layer took it */
	int kind, steps, phases; /* OP_WM_INPUT: the event */
	uint8_t op;
};

/* One pulse as the backend's calls pair up (pair()): a start, then its pattern, then its stop.
 * What never came stays NULL */
struct pulse {
	const struct sample *start, *started, *stop;
};

/* The sequence needs 25 samples; the rest is room for strays, which count */
#define TRACE_MAX 64

static struct k_spinlock s_lock;
static struct sample s_trace[TRACE_MAX];
static uint16_t s_count;
static uint16_t s_overflow;
/* The pulses of the trace, paired once for the verdict and the report */
static struct pulse s_pulses[TRACE_MAX];

/* The real power/battery level the service last read; the probe that asks for a critical one */
static atomic_t s_real_level;
static atomic_t s_critical;
static atomic_t s_critical_hits;
/* What is held: the crown (1), the down key (2), a touch (4) */
static atomic_t s_held;

/* Read-only, as audit.c reads them: the output enable and output data of pins 0 to 31. DIR0 is
 * the pads' input data on this SoC and says nothing about an output.
 */
static void output(uint32_t *oe, uint32_t *out)
{
	const GPIO1_TypeDef *gpio = (const GPIO1_TypeDef *)DT_REG_ADDR(DT_NODELABEL(gpioa));

	*oe = gpio->DOER0;
	*out = gpio->DOR0;
}

static void record(const struct sample *s)
{
	k_spinlock_key_t key = k_spin_lock(&s_lock);

	if (s_count < TRACE_MAX) {
		s_trace[s_count++] = *s;
	} else {
		s_overflow++;
	}
	k_spin_unlock(&s_lock, key);
}

/* How many samples there are. Entries are only appended, and only once whole, so the gui
 * thread may read them without the lock afterwards.
 */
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
	struct sample s = { .op = OP_START, .thread = k_current_get() };

	output(&s.oe0, &s.out0);
	s.t0 = osal_time_ms();
	s.rc = __real_haptics_hw_start();
	s.t1 = osal_time_ms();
	output(&s.oe1, &s.out1);
	record(&s);
	return s.rc;
}

int __wrap_haptics_hw_stop(void)
{
	struct sample s = { .op = OP_STOP, .thread = k_current_get() };

	output(&s.oe0, &s.out0);
	s.t0 = osal_time_ms();
	s.rc = __real_haptics_hw_stop();
	s.t1 = osal_time_ms();
	output(&s.oe1, &s.out1);
	record(&s);
	return s.rc;
}

void __wrap_haptics_hw_started(const char *pattern)
{
	struct sample s = { .op = OP_STARTED, .name = pattern, .thread = k_current_get() };

	output(&s.oe0, &s.out0);
	s.t0 = osal_time_ms();
	__real_haptics_hw_started(pattern);
	s.t1 = osal_time_ms();
	output(&s.oe1, &s.out1);
	record(&s);
}

bool __wrap_layer_input(const struct wm_input *ev)
{
	struct sample s = { .op = OP_WM_INPUT, .thread = k_current_get() };

	/* The event is read as it came, not through a narrower type */
	if (ev) {
		s.kind = ev->kind;
		s.steps = ev->steps;
		s.phases = ev->phases;
	}
	s.t0 = osal_time_ms();
	s.rc = __real_layer_input(ev);
	s.t1 = osal_time_ms();
	record(&s);
	return s.rc != 0;
}

/* The haptics service's dc_read() (haptics.c alone compiles it to this name). The real read
 * comes first; while a probe asks for it, only the level of the service's own copy of
 * power/battery changes, and nothing is published.
 */
int test_haptics_read(const struct dc_topic *t, void *buf, size_t size)
{
	struct dc_power_battery *battery = buf;
	int rc = dc_read(t, buf, size);

	if (t == &dc_power_battery && rc == DC_OK) {
		atomic_set(&s_real_level, battery->level);
		if (atomic_get(&s_critical)) {
			battery->level = DC_BATTERY_CRITICAL;
			atomic_inc(&s_critical_hits);
		}
	}
	return rc;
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

/* The turns of docs/architecture/input.md, and the launcher's feedback of each, in order */
static const struct turn {
	int dial, wheel; /* what the crown reports: phases, then detents */
	int steps, phases; /* what WM receives */
	const char *expect; /* the pulse that makes; "none" for silence */
} s_turns[] = {
	{ 2, 0, 0, 2, "none" }, /* two phases: half a detent */
	{ 2, 0, 0, 2, "detent" }, /* two more: the detent */
	{ -36, -9, -9, -36, "detent" }, /* nine detents down into the stop */
	{ -4, -1, -1, -4, "edge" }, /* at the stop: the edge */
	{ -4, -1, -1, -4, "none" }, /* the stop again: latched */
	{ 4, 1, 1, 4, "detent" }, /* one detent up */
};

/* Every stretch of the run is a window; a start is judged by the window it falls in */
enum window_id {
	W_START,
	W_PRESS,
	W_TURN_0,
	W_TURN_1,
	W_TURN_2,
	W_TURN_3,
	W_TURN_4,
	W_TURN_5,
	W_DRAIN,
	W_A1,
	W_A2,
	W_B1,
	W_B2,
	W_IDLE,
	W_DARK,
	W_COUNT
};

static const char *const window_name[W_COUNT] = {
	"start", "press", "turn 0", "turn 1", "turn 2", "turn 3", "turn 4", "turn 5",
	"drain", "A1",	  "A2",	    "B1",     "B2",	"idle",	  "dark",
};

struct window {
	uint32_t from, to; /* osal_time_ms(); to is 0 while the window is open */
	const char *expect; /* the one pattern the window may start; "none" for silence */
};

/* A direct request: dc_call()'s own result and the reply's status are kept apart */
struct probe {
	uint32_t at; /* the submission, osal_time_ms() */
	uint32_t reply_at;
	int sub; /* dc_call()'s result; UNSET if never sent */
	int reply; /* the reply's status; UNSET before one */
};

#define UNSET (-100)

enum stage {
	ST_BEGIN,
	ST_READY,
	ST_PRESS,
	ST_SETTLE,
	ST_TURN,
	ST_DRAIN,
	ST_A1,
	ST_A2,
	ST_B1,
	ST_B2,
	ST_IDLE,
	ST_DARK,
	ST_DONE
};

/* What a poll of the dark stage before its deadline first found wrong with the panel: a read
 * that failed, or a state other than off */
enum dark_fault {
	DARK_NONE,
	DARK_READ_FAILED,
	DARK_NOT_OFF,
};

static struct {
	enum stage stage;
	uint32_t began; /* the first call */
	uint32_t at; /* when the state machine acts next */
	uint32_t deadline; /* when waiting turns into a failure */
	uint32_t press_at; /* the crown's press */
	bool pressed; /* and not yet released */
	bool settled;
	unsigned turn; /* the turn whose window comes next */
	bool skip_turns; /* an input was not delivered as sent: no more turns */
	struct window win[W_COUNT];
	struct probe a1, a2, b1, b2, c1;
	uint32_t a_start; /* A1's pulse, once haptics_hw_start() had returned */
	bool a_seen, a_stopped;
	int a_offset; /* A2's request after A1's start, in ms; -1 if never sent */
	bool critical; /* the simulated critical reading is asked for */
	bool dark; /* the panel was seen off */
	uint32_t dark_at;
	enum dark_fault dark_fault; /* the first one a poll before the deadline found */
	int dark_fault_value; /* its read's result, or the state it read */
	uint32_t dark_fault_at;
	uint8_t screen, percent, supply, level; /* at the end */
	uint8_t screen_at_start, level_at_start;
	uint32_t final_oe, final_out;
	int press_rc, release_rc;
	int turn_rc[ARRAY_SIZE(s_turns)];
	unsigned failures;
} s;

static void fail(const char *what, int a, int b)
{
	s.failures++;
	LOG_ERR("haptics test: %s (%d, %d)", what, a, b);
}

static void fail_str(const char *what, const char *detail)
{
	s.failures++;
	LOG_ERR("haptics test: %s: %s", what, detail);
}

/* Whether time at has come; the clock wraps */
static bool due(uint32_t now, uint32_t at)
{
	return (int32_t)(now - at) >= 0;
}

/* The window holding t, or W_COUNT */
static unsigned window_of(uint32_t t, uint32_t now)
{
	unsigned w;

	for (w = 0; w < W_COUNT; w++) {
		if (!s.win[w].from) {
			continue;
		}
		if ((uint32_t)(t - s.win[w].from) <
		    (uint32_t)((s.win[w].to ? s.win[w].to : now + 1) - s.win[w].from)) {
			break;
		}
	}
	return w;
}

/* Windows follow one another without a gap, so a stray start has nowhere to hide */
static void open_window(enum window_id w, uint32_t now, const char *expect)
{
	if (w > 0 && s.win[w - 1].from && !s.win[w - 1].to) {
		s.win[w - 1].to = now;
	}
	s.win[w].from = now;
	s.win[w].to = 0;
	s.win[w].expect = expect;
}

static void replied(int status, const void *result, void *user)
{
	struct probe *p = user;

	ARG_UNUSED(result);
	p->reply = status;
	p->reply_at = osal_time_ms();
}

static void submit(struct probe *p, const char *pattern)
{
	struct dc_haptics_play a = { .at_ms = osal_time_ms() };

	strncpy(a.pattern, pattern, sizeof(a.pattern) - 1);
	p->at = a.at_ms;
	p->sub =
		dc_call(&dc_haptics_play, &a, sizeof(a), gui_dc_exec(), replied, p, REPLY_MS, NULL);
}

static int press_crown(int down)
{
	return input_report_key(PORT_BUTTONS, INPUT_KEY_ENTER, down, true, K_NO_WAIT);
}

static int inject_turn(const struct turn *t)
{
	const struct device *crown = DEVICE_DT_GET(DT_NODELABEL(crown));
	int rc = input_report_rel(crown, INPUT_REL_DIAL, t->dial, !t->wheel, K_NO_WAIT);

	if (rc || !t->wheel) {
		return rc;
	}
	return input_report_rel(crown, INPUT_REL_WHEEL, t->wheel, true, K_NO_WAIT);
}

static bool launcher_settled(void)
{
	const struct layer *top = layer_top();
	struct launcher_view v = launcher_viewport();

	return top && !strcmp(top->name, "launcher") && !launcher_animating() && !v.x && !v.y &&
	       v.zoom == HONEY_NORMAL_ZOOM && !v.preview && !am_foreground();
}

/* Whether a closed turn window got exactly the one layer_input() its input was sent to make */
static bool delivered(enum window_id w)
{
	const struct turn *t = &s_turns[w - W_TURN_0];
	unsigned count = trace_count(NULL);
	unsigned i, n = 0;
	bool match = true;

	for (i = 0; i < count; i++) {
		const struct sample *m = &s_trace[i];

		if (m->op != OP_WM_INPUT || window_of(m->t0, s.win[w].to) != w) {
			continue;
		}
		n++;
		match = m->kind == WM_INPUT_CROWN_TURN && m->steps == t->steps &&
			m->phases == t->phases && m->rc;
	}
	return n == 1 && match;
}

/* The first start, or the first stop, at or after t */
static const struct sample *first_op(uint8_t op, uint32_t t)
{
	unsigned count = trace_count(NULL);
	unsigned i;

	for (i = 0; i < count; i++) {
		if (s_trace[i].op == op && due(s_trace[i].t0, t)) {
			return &s_trace[i];
		}
	}
	return NULL;
}

/* The test's one wake, for the panel gui_run() sleeps behind: a static one-shot kernel timer,
 * never periodic, that displays nothing and waits for nothing. Its expiry runs from the timer's
 * interrupt and calls gui_wake() alone, which osal_sem_post() permits there
 * (osal/zephyr/sem.c); the gui thread's next poll judges the deadline
 */
static void wake_expired(struct k_timer *timer)
{
	ARG_UNUSED(timer);
	gui_wake();
}

static K_TIMER_DEFINE(s_wake, wake_expired, NULL);

/* Arm the wake for the earliest deadline that ends a wait: the run's whole time from its first
 * call; in the idle stage the panel's blanking from the stage's entry; in the dark stage the
 * check from C1's request. The time left is taken from the kernel's 64-bit clock, read once the
 * state machine has returned: a request or a read it made took time, and an arm for a relative
 * time from the poll's entry would expire that much later. So the timer is started for an
 * absolute deadline, which is also the expiry exactly as the low 32 bits of the state machine's
 * clock wrap. Times are compared as that clock wraps, and a deadline equal to now has come. A
 * poll for any other reason, or an expiry that came before its deadline, arms the same deadline
 * again: it is never moved later. A deadline that has come is not armed: the state machine has
 * judged it and ended the run, or its own check is still to come on a poll, which behind a dark
 * panel only a wake brings; the gui thread is woken for it at once
 */
static void arm_wake(void)
{
	int64_t now64 = k_uptime_get();
	uint32_t now32 = (uint32_t)now64;
	uint32_t deadline = s.began + TOTAL_MS;
	int32_t left;

	if (s.stage == ST_IDLE || s.stage == ST_DARK) {
		if ((int32_t)(s.at - deadline) < 0) {
			deadline = s.at;
		}
	}
	left = (int32_t)(deadline - now32);
	if (left <= 0) {
		k_timer_stop(&s_wake);
		gui_wake();
		return;
	}
	k_timer_start(&s_wake, K_TIMEOUT_ABS_MS(now64 + left), K_NO_WAIT);
}

/* Read the screen and the battery once more; false if either was never published */
static bool conditions(void)
{
	struct dc_system_screen screen;
	struct dc_power_battery battery;
	bool ok = dc_read(&dc_system_screen, &screen, sizeof(screen)) == DC_OK;

	if (ok) {
		s.screen = screen.state;
	}
	if (dc_read(&dc_power_battery, &battery, sizeof(battery)) == DC_OK) {
		s.percent = battery.percent;
		s.supply = battery.supply;
		s.level = battery.level;
	} else {
		ok = false;
	}
	return ok;
}

static void report(uint32_t now);

/* The safe end from any state: the crown released, the wake stopped, the simulated reading
 * off, the pin and the screen read once more, every window closed; then the report, once. A
 * read that fails here is a failure: the reading left over from an earlier poll vouches for
 * nothing now. It cannot wait for a later poll: with the panel dark, gui_run() may sleep
 * forever after this one
 */
static void finish(uint32_t now)
{
	unsigned w;

	if (s.pressed) {
		s.release_rc = press_crown(0);
		s.pressed = false;
	}
	/* Stopped before the report: nothing of the test wakes the gui thread after its end */
	k_timer_stop(&s_wake);
	if (s.critical) {
		atomic_set(&s_critical, 0);
		s.critical = false;
	}
	output(&s.final_oe, &s.final_out);
	if (!conditions()) {
		fail("the screen or battery was not read at the end", s.screen, s.level);
	}
	for (w = 0; w < W_COUNT; w++) {
		if (s.win[w].from && !s.win[w].to) {
			s.win[w].to = now;
		}
	}
	s.stage = ST_DONE;
	report(now);
}

/* What the pulse being paired still needs */
enum need {
	N_START,
	N_STARTED,
	N_STOP,
};

/* What a start still lacks while it is being paired */
static const char *lack(enum need need)
{
	return need == N_STARTED ? "a start without its pattern" : "a start without its stop";
}

/* Pair the backend's calls in order, leaving layer_input() out: a start opens a pulse, its pattern
 * and its stop complete it, and a start is never given the stop of a later one. A call that does
 * not fit is a failure, counted here and nowhere else: one that comes with no pulse open, a
 * start before the open pulse is complete, a second pattern, a stop before the pattern, a call
 * of an unknown kind. What the last pulse still lacks is one too. Each pulse has its start,
 * and there is at most one per backend sample, so s_pulses holds them all. Returns their number
 */
static unsigned pair(unsigned count)
{
	struct pulse *p = NULL;
	enum need need = N_START;
	unsigned i, n = 0;

	for (i = 0; i < count; i++) {
		const struct sample *m = &s_trace[i];

		if (m->op == OP_WM_INPUT) {
			continue;
		}
		if (m->op == OP_START) {
			if (p) {
				fail(lack(need), n, p->start->t0);
			}
			p = &s_pulses[n++];
			p->start = m;
			p->started = NULL;
			p->stop = NULL;
			need = N_STARTED;
		} else if (m->op == OP_STARTED) {
			if (!p) {
				fail("a pattern without a start", i, m->t0);
			} else if (need != N_STARTED) {
				fail("a second pattern for one start", n, m->t0);
			} else {
				p->started = m;
				need = N_STOP;
			}
		} else if (m->op == OP_STOP) {
			if (!p) {
				fail("a stop without a start", i, m->t0);
			} else {
				if (need == N_STARTED) {
					fail("a stop before the pattern", n, m->t0);
				}
				p->stop = m;
				p = NULL;
				need = N_START;
			}
		} else {
			fail("a call of an unknown kind", i, m->op);
		}
	}
	if (p) {
		fail(lack(need), n, p->start->t0);
	}
	return n;
}

/* The whole trace, once, at the end, from the one pairing and the one count: the thread and
 * the time of every call, each pulse against its window's expectation, registers, width and
 * distance from the last start, every layer_input() against the input sent for it, by the time it
 * entered, and the totals. Counts and logs each failure; pair() has counted what was missing
 */
static void audit(uint32_t now, unsigned count, unsigned overflow, unsigned pulses, k_tid_t gui)
{
	unsigned counts[W_COUNT] = { 0 }, wms[W_COUNT] = { 0 };
	/* The first pulse and the first layer_input() of each window, as indexes, or -1 */
	int pulse_in[W_COUNT], input_in[W_COUNT];
	/* Each thread's calls in the order it made them: when its last one returned */
	enum {
		GUI_STREAM,
		BACKEND_STREAM,
		STREAMS
	};
	uint32_t last[STREAMS] = { 0, 0 };
	bool seen[STREAMS] = { false, false };
	k_tid_t backend = NULL; /* the thread the backend's calls have come on */
	unsigned i, k, w, inputs = 0;
	int stream;
	const struct pulse *p, *prev = NULL;
	const struct sample *m, *start, *started, *stop;
	const char *expect;
	int nominal;

	for (w = 0; w < W_COUNT; w++) {
		pulse_in[w] = input_in[w] = -1;
	}
	/* Every call on its own: its time, its place among its thread's calls and its thread, and
	 * layer_input() against the input sent for it, in the window it entered */
	for (i = 0; i < count; i++) {
		m = &s_trace[i];
		stream = m->op == OP_WM_INPUT ? GUI_STREAM : BACKEND_STREAM;
		if (!due(m->t1, m->t0)) {
			fail("a call ended before it began", i, m->t0);
		}
		if (!due(now, m->t1)) {
			fail("a call ended after the report's snapshot", i, m->t1);
		}
		/* The threads are not ordered against each other, but each one's calls are: a call
		 * begins no earlier than the previous one on its thread returned */
		if (seen[stream] && !due(m->t0, last[stream])) {
			fail("a call began before the previous one on its thread returned", i,
			     (int)(m->t0 - last[stream]));
		}
		seen[stream] = true;
		last[stream] = m->t1;
		if (m->op == OP_WM_INPUT) {
			inputs++;
			if (m->thread != gui) {
				fail("layer_input off the gui thread", i, m->kind);
			}
			w = window_of(m->t0, now);
			if (w == W_COUNT) {
				fail("layer_input outside every window", i, m->t0);
				continue;
			}
			if (input_in[w] < 0) {
				input_in[w] = i;
			}
			wms[w]++;
			if (w == W_PRESS) {
				if (m->kind != WM_INPUT_CROWN_PRESS || m->steps || m->phases ||
				    !m->rc) {
					fail("the press reached WM changed or untaken", m->kind,
					     m->rc);
				}
			} else if (w >= W_TURN_0 && w <= W_TURN_5) {
				const struct turn *t = &s_turns[w - W_TURN_0];

				if (m->kind != WM_INPUT_CROWN_TURN || m->steps != t->steps ||
				    m->phases != t->phases || !m->rc) {
					fail("a turn reached WM changed or untaken", m->steps,
					     m->phases);
				}
			} else {
				fail("layer_input outside the sequence", w, m->kind);
			}
			continue;
		}
		/* The backend's calls all come from one thread, which is neither none nor the gui
		 * thread; the first call's thread is no exception */
		if (!m->thread) {
			fail("a call from no thread", i, m->op);
		} else if (m->thread == gui) {
			fail("the backend ran on the gui thread", i, m->op);
		} else if (!backend) {
			backend = m->thread;
		} else if (m->thread != backend) {
			fail("the backend ran on another thread", i, m->op);
		}
	}
	/* Each pulse as pair() made it, by the window its start fell in */
	for (k = 0; k < pulses; k++) {
		p = &s_pulses[k];
		start = p->start;
		started = p->started;
		stop = p->stop;
		w = window_of(start->t0, now);
		if (w == W_COUNT) {
			fail("a start outside every window", k + 1, start->t0);
		} else {
			counts[w]++;
			if (pulse_in[w] < 0) {
				pulse_in[w] = k;
			}
		}
		if (start->rc) {
			fail("haptics_hw_start failed", k + 1, start->rc);
		}
		if (!(start->oe0 & VIBRATOR_MASK) || !(start->oe1 & VIBRATOR_MASK)) {
			fail("the pin's output is not enabled", k + 1, start->oe1);
		}
		if (start->out0 & VIBRATOR_MASK) {
			fail("the pin was high before the start", k + 1, start->out0);
		}
		if (!(start->out1 & VIBRATOR_MASK)) {
			fail("the pin is not high after the start", k + 1, start->out1);
		}
		/* The pattern is announced while the pin is still driven: enabled and high on both
		 * sides of the call */
		if (started &&
		    (!(started->oe0 & VIBRATOR_MASK) || !(started->out0 & VIBRATOR_MASK))) {
			fail("the pin was not enabled and high before the pattern", k + 1,
			     started->out0);
		}
		if (started &&
		    (!(started->oe1 & VIBRATOR_MASK) || !(started->out1 & VIBRATOR_MASK))) {
			fail("the pin was not enabled and high after the pattern", k + 1,
			     started->out1);
		}
		/* The pattern is judged against the window, the width against the pattern played */
		nominal = DETENT_MS;
		if (started && started->name && !strcmp(started->name, "edge")) {
			nominal = EDGE_MS;
		}
		if (started && !started->name) {
			fail("a pattern that is no pattern", k + 1, 0);
		} else if (started && w < W_COUNT) {
			expect = s.win[w].expect;
			if (!strcmp(expect, "none")) {
				fail("a stray start", w, start->t0);
			} else if (strcmp(started->name, expect)) {
				fail_str("the wrong pattern", started->name);
			}
		}
		if (stop) {
			/* The motor ran from within the start call to within the stop call: the
			 * whole range between the bounds meets the pattern's time, or the pulse
			 * is off it */
			uint32_t lo = stop->t0 - start->t1;
			uint32_t hi = stop->t1 - start->t0;

			if (stop->rc) {
				fail("haptics_hw_stop failed", k + 1, stop->rc);
			}
			if (!(stop->oe0 & VIBRATOR_MASK) || !(stop->out0 & VIBRATOR_MASK) ||
			    !(stop->oe1 & VIBRATOR_MASK) || (stop->out1 & VIBRATOR_MASK)) {
				fail("the pin did not end low and enabled", k + 1, stop->out1);
			}
			if (!due(stop->t0, start->t1)) {
				fail("the stop came before the start", k + 1, lo);
			} else if (!due(lo, nominal - TICK_MS) ||
				   hi > (uint32_t)(nominal + LATE_MS)) {
				fail("the pulse is off its time", k + 1, lo);
			}
		}
		if (prev && (uint32_t)(start->t0 - prev->start->t1) < INTERVAL_MS) {
			fail("starts closer than the interval", k + 1, start->t0 - prev->start->t1);
		}
		prev = p;
	}
	/* Every window of the run: opened, with the one start it may have and the one input of
	 * the sequence. A start a turn asked for cannot have begun before that turn entered WM,
	 * which may have returned after it */
	for (w = 0; w < W_COUNT; w++) {
		if (!s.win[w].from) {
			fail("a window of the run never opened", w, 0);
			continue;
		}
		if (counts[w] != (unsigned)(strcmp(s.win[w].expect, "none") != 0)) {
			fail("a window's starts", w, counts[w]);
		}
		if ((w == W_PRESS || (w >= W_TURN_0 && w <= W_TURN_5)) && wms[w] != 1) {
			fail("an input of the sequence did not reach WM once", w, wms[w]);
		}
		if (pulse_in[w] >= 0 && input_in[w] >= 0 &&
		    !due(s_pulses[pulse_in[w]].start->t0, s_trace[input_in[w]].t0)) {
			fail("a start before the turn that asked for it entered WM", w,
			     s_pulses[pulse_in[w]].start->t0 - s_trace[input_in[w]].t0);
		}
	}
	/* A pass is the whole run: nothing lost, and the samples the sequence makes */
	if (overflow) {
		fail("samples were lost", count, overflow);
	}
	if (count != SAMPLES_EXPECTED) {
		fail("the run's samples", count, SAMPLES_EXPECTED);
	}
	if (inputs != INPUTS_EXPECTED) {
		fail("the run's inputs", inputs, INPUTS_EXPECTED);
	}
	if (pulses != PULSES_EXPECTED) {
		fail("the run's pulses", pulses, PULSES_EXPECTED);
	}
}

/* The probes' own expectations */
static void audit_probes(void)
{
	if (s.a1.sub != DC_OK || s.a1.reply != DC_OK) {
		fail("A1 was not played", s.a1.sub, s.a1.reply);
	}
	if (s.a_offset < 0) {
		fail("A2 was not sent within the interval", s.a2.sub, s.a2.reply);
	} else if (s.a2.sub != DC_OK || s.a2.reply != DC_EBUSY) {
		fail("A2 was not refused", s.a2.sub, s.a2.reply);
	}
	if (s.b1.sub != DC_OK || s.b1.reply != DC_EBUSY || atomic_get(&s_critical_hits) < 1) {
		fail("B1 was not refused by the critical reading", s.b1.reply,
		     atomic_get(&s_critical_hits));
	}
	/* UNSET until the service's own read of power/battery has gone through here */
	if (atomic_get(&s_real_level) != UNSET &&
	    atomic_get(&s_real_level) == DC_BATTERY_CRITICAL) {
		fail("the real battery reads critical", atomic_get(&s_real_level), 0);
	}
	if (s.b2.sub != DC_OK || s.b2.reply != DC_OK) {
		fail("B2 was not played", s.b2.sub, s.b2.reply);
	}
	if (!s.dark || s.screen != DC_SCREEN_OFF) {
		fail("the panel was not off", s.dark, s.screen);
	}
	/* A fault the panel showed behind C1, before the deadline, fails the run though the panel
	 * was off again at the end: the first one, once, here and not when it was seen */
	if (s.dark_fault == DARK_READ_FAILED) {
		fail("the screen was not read while dark", s.dark_fault_value, s.dark_fault_at);
	} else if (s.dark_fault == DARK_NOT_OFF) {
		fail("the panel was not off while dark", s.dark_fault_value, s.dark_fault_at);
	}
	if (s.c1.sub != DC_OK || s.c1.reply != DC_EBUSY) {
		fail("C1 was not refused", s.c1.sub, s.c1.reply);
	}
	if (!(s.final_oe & VIBRATOR_MASK) || (s.final_out & VIBRATOR_MASK)) {
		fail("the pin did not end low and enabled", s.final_oe, s.final_out);
	}
}

/* Everything the run kept, then the verdict: logged after the last sample, when nothing pulses.
 * The count, the loss and the pairing are each taken once, for the verdict and for the log alike
 */
static void report(uint32_t now)
{
	/* This runs on the gui thread, from gui_poll(); no backend call does */
	k_tid_t gui = k_current_get();
	unsigned overflow, count = trace_count(&overflow);
	unsigned i, w, pulses, at;
	const struct pulse *p;
	const struct sample *m;
	const char *pattern, *where, *call;
	const char *result;
	int gap;

	audit_probes();
	pulses = pair(count);
	audit(now, count, overflow, pulses, gui);
	result = s.failures ? "FAIL" : "pass";

	LOG_INF("haptics test: began %u screen %u battery %u%% supply %u level %u held %d", s.began,
		s.screen_at_start, s.percent, s.supply, s.level_at_start, (int)atomic_get(&s_held));
	LOG_INF("haptics test: detent %d ms edge %d ms interval %d ms tick %u ms", DETENT_MS,
		EDGE_MS, INTERVAL_MS, TICK_MS);
	LOG_INF("haptics test: press %d release %d settled %d", s.press_rc, s.release_rc,
		s.settled);
	for (i = 0; i < ARRAY_SIZE(s_turns); i++) {
		LOG_INF("haptics test: turn %u dial %d wheel %d expect %s rc %d", i,
			s_turns[i].dial, s_turns[i].wheel, s_turns[i].expect, s.turn_rc[i]);
	}
	LOG_INF("haptics test: A1 sub %d reply %d start %u; A2 sub %d reply %d offset %d", s.a1.sub,
		s.a1.reply, s.a_start, s.a2.sub, s.a2.reply, s.a_offset);
	LOG_INF("haptics test: B1 sub %d reply %d hits %d real level %d; B2 sub %d reply %d",
		s.b1.sub, s.b1.reply, (int)atomic_get(&s_critical_hits),
		(int)atomic_get(&s_real_level), s.b2.sub, s.b2.reply);
	LOG_INF("haptics test: dark %d at %u; C1 sub %d reply %d; final screen %u oe %x out %x",
		s.dark, s.dark_at, s.c1.sub, s.c1.reply, s.screen, s.final_oe, s.final_out);
	for (w = 0; w < W_COUNT; w++) {
		if (s.win[w].from) {
			LOG_INF("haptics test: window %u %s %u..%u expect %s", w, window_name[w],
				s.win[w].from, s.win[w].to, s.win[w].expect);
		}
	}
	/* Every sample as it was taken */
	for (i = 0; i < count; i++) {
		m = &s_trace[i];

		if (m->op == OP_WM_INPUT) {
			LOG_INF("haptics test: %u wm kind %d steps %d phases %d taken %d at %u..%u",
				i, m->kind, m->steps, m->phases, m->rc, m->t0, m->t1);
		} else {
			call = m->op < ARRAY_SIZE(op_name) ? op_name[m->op] : "?";
			LOG_INF("haptics test: %u %s %s at %u..%u oe %x->%x out %x->%x "
				"rc %d gui %u",
				i, call, m->name ? m->name : "-", m->t0, m->t1, m->oe0, m->oe1,
				m->out0, m->out1, m->rc, (unsigned)(m->thread == gui));
		}
	}
	/* Each pulse from the one pairing: its pattern, its window, the bounds of its width and
	 * the distance from its start to the next */
	for (i = 0; i < pulses; i++) {
		p = &s_pulses[i];
		pattern = p->started ? (p->started->name ? p->started->name : "(none)") : "-";
		w = window_of(p->start->t0, now);
		where = w < W_COUNT ? window_name[w] : "-";
		gap = i + 1 < pulses ? (int)(s_pulses[i + 1].start->t0 - p->start->t1) : -1;
		at = (unsigned)(p->start - s_trace);
		if (p->stop) {
			LOG_INF("haptics test: pulse %u %s in %s (%u) width %u..%u gap %d", i + 1,
				pattern, where, at, p->stop->t0 - p->start->t1,
				p->stop->t1 - p->start->t0, gap);
		} else {
			LOG_INF("haptics test: pulse %u %s in %s (%u) no stop gap %d", i + 1,
				pattern, where, at, gap);
		}
	}
	LOG_INF("haptics test: %s: %u failures, %u pulses, %u samples, %u lost", result, s.failures,
		pulses, count, overflow);
}

/* One poll of the state machine, as of now */
static void step(uint32_t now)
{
	const struct sample *start, *stop;
	uint32_t elapsed;
	int level;
	bool ok;

	if (s.stage == ST_BEGIN) {
		s.began = now;
		s.a1.sub = s.a1.reply = UNSET;
		s.a2.sub = s.a2.reply = UNSET;
		s.b1.sub = s.b1.reply = UNSET;
		s.b2.sub = s.b2.reply = UNSET;
		s.c1.sub = s.c1.reply = UNSET;
		s.a_offset = -1;
		atomic_set(&s_real_level, UNSET);
		open_window(W_START, now, "none");
		s.stage = ST_READY;
		s.at = START_AT_MS;
		return;
	}
	/* The run's whole time from its first call, judged at equality too: the wake timer brings
	 * a poll for it when nothing else does */
	if (due(now, s.began + TOTAL_MS)) {
		fail("the run overran its time", now - s.began, s.stage);
		finish(now);
		return;
	}
	switch (s.stage) {
	case ST_READY:
		if (!due(now, s.at)) {
			return;
		}
		level = atomic_get(&s_held);
		if (!conditions() || s.screen != DC_SCREEN_ON || s.level > DC_BATTERY_LOW ||
		    level || !layer_top() || strcmp(layer_top()->name, "root")) {
			if (!due(now, s.at + READY_MS)) {
				return;
			}
			fail("not ready: screen, battery, held or layer", s.screen, s.level);
			finish(now);
			return;
		}
		s.screen_at_start = s.screen;
		s.level_at_start = s.level;
		s.press_rc = press_crown(1);
		s.press_at = now;
		s.pressed = true;
		open_window(W_PRESS, now, "none");
		s.stage = ST_PRESS;
		s.at = now + PRESS_MS;
		return;
	case ST_PRESS:
		if (!due(now, s.at)) {
			return;
		}
		/* Released whatever the press made of it */
		s.release_rc = press_crown(0);
		s.pressed = false;
		s.stage = ST_SETTLE;
		s.at = s.press_at + SETTLE_MS;
		s.deadline = s.press_at + 3000;
		return;
	case ST_SETTLE:
		if (!s.settled && launcher_settled()) {
			s.settled = true;
		}
		if (!due(now, s.at)) {
			return;
		}
		if (!s.settled) {
			if (!due(now, s.deadline)) {
				return;
			}
			fail("the launcher did not settle", 0, 0);
			s.skip_turns = true;
		}
		s.turn = 0;
		break;
	case ST_TURN:
		if (!due(now, s.at)) {
			return;
		}
		/* The window's end: was the turn delivered as sent? */
		s.win[W_TURN_0 + s.turn].to = now;
		if (!delivered(W_TURN_0 + s.turn)) {
			fail("a turn did not reach WM as sent", s.turn, s.turn_rc[s.turn]);
			s.skip_turns = true;
		}
		s.turn++;
		break;
	case ST_DRAIN:
		if (!due(now, s.at)) {
			return;
		}
		submit(&s.a1, "detent");
		open_window(W_A1, now, "detent");
		s.stage = ST_A1;
		s.at = s.a1.at + REPLY_MS + 20;
		return;
	case ST_A1:
		if (!s.a_seen) {
			start = first_op(OP_START, s.a1.at);
			if (!start) {
				if (due(now, s.at) || s.a1.reply != UNSET) {
					fail("A1 did not start the motor", s.a1.sub, s.a1.reply);
					goto a2;
				}
				return;
			}
			s.a_start = start->t1;
			s.a_seen = true;
		}
		if (!s.a_stopped) {
			stop = first_op(OP_STOP, s.a_start);
			if (!stop) {
				if (due(now, s.at)) {
					/* The driver's own limit ends the pulse; read the pin */
					fail("A1's pulse did not stop", s.a_start, now);
					finish(now);
				}
				return;
			}
			s.a_stopped = true;
		}
		elapsed = now - s.a_start;
		if (elapsed < AIM_MIN_MS) {
			return;
		}
		if (elapsed < INTERVAL_MS) {
			s.a_offset = elapsed;
			submit(&s.a2, "detent");
		} else {
			fail("the window for A2 was missed", elapsed, INTERVAL_MS);
		}
a2:
		open_window(W_A2, now, "none");
		s.stage = ST_A2;
		s.at = now + QUIET_MS;
		return;
	case ST_A2:
		if (!due(now, s.at)) {
			return;
		}
		atomic_set(&s_critical, 1);
		s.critical = true;
		submit(&s.b1, "detent");
		open_window(W_B1, now, "none");
		s.stage = ST_B1;
		s.at = now + REPLY_MS + 20;
		return;
	case ST_B1:
		/* The reading is asked for only until the reply is in */
		if (s.critical && s.b1.reply != UNSET) {
			atomic_set(&s_critical, 0);
			s.critical = false;
		}
		if (!due(now, s.at)) {
			return;
		}
		if (s.critical) {
			fail("B1 was not answered in time", s.b1.sub, now - s.b1.at);
			atomic_set(&s_critical, 0);
			s.critical = false;
		}
		submit(&s.b2, "detent");
		open_window(W_B2, now, "detent");
		s.stage = ST_B2;
		s.at = now + REPLY_MS + 20;
		return;
	case ST_B2:
		if (!due(now, s.at)) {
			return;
		}
		open_window(W_IDLE, now, "none");
		s.stage = ST_IDLE;
		s.at = now + DARK_DEADLINE_MS;
		return;
	case ST_IDLE:
		/* Nothing triggers activity now: the panel turns off by its own timeout. Only
		 * a read that succeeded, before the deadline, says so: a failed one keeps the
		 * earlier reading, which says nothing about the panel now. The reads take time,
		 * so the clock is read again once they are done: a reading that ended at the
		 * panel's deadline, or at the end of the run's whole time, came too late */
		ok = conditions();
		now = osal_time_ms();
		if (due(now, s.began + TOTAL_MS)) {
			fail("the run overran its time", now - s.began, s.stage);
			finish(now);
		} else if (due(now, s.at)) {
			fail("the panel did not turn off", s.screen, now - s.b2.at);
			finish(now);
		} else if (ok && s.screen == DC_SCREEN_OFF) {
			s.dark = true;
			s.dark_at = now;
			/* The window opens before the request, so a start the request makes is
			 * its own */
			open_window(W_DARK, now, "none");
			submit(&s.c1, "detent");
			/* Judged once the request has had its time to be refused: behind a dark
			 * panel only the wake timer brings that poll */
			s.at = s.c1.at + DARK_WAKE_MS;
			s.stage = ST_DARK;
		}
		return;
	case ST_DARK:
		if (!due(now, s.at)) {
			/* Only a wake or the reply brings a poll before the deadline: the panel is
			 * read once more, for a fault that came and may go before the end. The
			 * first one is kept for the report, which waits for the deadline; the
			 * reading of s.screen is left to the final read */
			struct dc_system_screen screen;
			int rc = dc_read(&dc_system_screen, &screen, sizeof(screen));

			if (s.dark_fault == DARK_NONE) {
				if (rc != DC_OK) {
					s.dark_fault = DARK_READ_FAILED;
					s.dark_fault_value = rc;
					s.dark_fault_at = now;
				} else if (screen.state != DC_SCREEN_OFF) {
					s.dark_fault = DARK_NOT_OFF;
					s.dark_fault_value = screen.state;
					s.dark_fault_at = now;
				}
			}
			return;
		}
		finish(now);
		return;
	default:
		return;
	}
	/* ST_SETTLE and ST_TURN come here to send the next turn, or to drain */
	if (s.turn < ARRAY_SIZE(s_turns) && !s.skip_turns) {
		s.turn_rc[s.turn] = inject_turn(&s_turns[s.turn]);
		open_window(W_TURN_0 + s.turn, now, s_turns[s.turn].expect);
		s.stage = ST_TURN;
		s.at = now + WINDOW_MS;
		return;
	}
	open_window(W_DRAIN, now, "none");
	s.stage = ST_DRAIN;
	s.at = now + QUIET_MS;
}

/* One poll from gui_poll(): the state machine, then the wake for the deadline it waits on.
 * finish() has stopped the wake; every other outcome waits for a wake or for that deadline,
 * which arm_wake() arms from the clock as it is then, or has already brought with a wake
 */
void haptics_replay(void)
{
	uint32_t now = osal_time_ms();

	if (s.stage == ST_DONE) {
		return;
	}
	step(now);
	if (s.stage != ST_DONE) {
		arm_wake();
	}
}
