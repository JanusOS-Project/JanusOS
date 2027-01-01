// SPDX-License-Identifier: GPL-3.0-only
/*
 * Copyright (c) 2026 Troy Mitchell <me@troy-y.org>
 *
 * Haptics tests: haptics/play and haptics/score sent through the data center, handled by the real
 * service on the system work queue and played on the real gpio-erm driver, whose output pin on the
 * emulated GPIO is read back (gpio_emul_output_get_dt). Time is virtual on QEMU, so every edge is
 * checked to the millisecond.
 *
 * The service's calls into its backend go through wrappers (CMakeLists.txt), which note when
 * and on which thread the motor was started and stopped, can make the motor missing or a start
 * or stop fail as the driver would (a failed stop has dropped the driver's time limit and left
 * the output on), and can make a start take time. The service's calls to schedule its two
 * delayed work items are counted the same way: each is a time the watch wakes. dc_reply() is
 * wrapped too, to count the replies; only the haptics commands are called while these groups run,
 * and settings/haptics_set in one of them.
 *
 * No other group publishes system/screen. power/battery is published here by hand with only
 * its level changed, which power's next sample would put back, so the groups check it is still
 * what they set. The switch is set by a subscriber on the system executor, as the service's own
 * callbacks are. The uptime is moved with test_time.c's shift: stamps and starts are checked
 * across its wrap through the command, and a start remembered over a full cycle is seen to
 * expire.
 */
#include "harness.h"

#include "core/svc.h"
#include "haptics/haptics.h"
#include "haptics/haptics_hw.h"
#include "storage/storage.h"

#include "datacenter/fields.h"
#include "datacenter/topics/haptics.h"
#include "datacenter/topics/power.h"
#include "datacenter/topics/settings.h"
#include "datacenter/topics/system.h"

#include <zephyr/devicetree.h>
#include <zephyr/drivers/gpio.h>
#include <zephyr/drivers/gpio/gpio_emul.h>

#include <errno.h>
#include <string.h>

#define DETENT_MS CONFIG_JANUS_HAPTICS_DETENT_MS
#define EDGE_MS	  CONFIG_JANUS_HAPTICS_EDGE_MS
#define IV	  CONFIG_JANUS_HAPTICS_INTERVAL_MS
#define ALERT_MS  CONFIG_JANUS_HAPTICS_ALERT_MS
/* Into a pulse, before any width ends */
#define INTO_MS 5

static const struct gpio_dt_spec s_motor = GPIO_DT_SPEC_GET(DT_NODELABEL(vibrator), gpios);

/* What the backend's wrappers saw */
static struct {
	uint32_t starts, stops;
	/* osal_time_ms() at the last start and stop */
	uint32_t start_at, stop_at;
	/* Times the service scheduled the motor's work item, and the score's */
	uint32_t schedules, beats;
	/* A start, stop or scheduling ran off the system work queue */
	bool off_system;
} hw;

/* The motor's work item, noted at the first scheduling that follows a start */
static osal_work_t s_stop_w;
static bool s_after_start;
/* The score's, noted at the first other one that follows a score */
static osal_work_t s_beat_w;
static bool s_after_score;
/* The motor reads as absent */
static bool s_missing;
/* The next starts and stops that fail */
static uint32_t s_fail_starts, s_fail_stops;
/* Each start takes this long first, on the system work queue */
static uint32_t s_start_delay_ms;
/* dc_reply() calls */
static uint32_t s_replies;

static dc_exec_t s_ex;
static osal_sem_t s_done;
static int s_status;
static uint32_t s_done_at;
static bool s_result;
static osal_work_t s_flush_w;
static osal_sem_t s_flushed;
static osal_work_t s_block_w;
static osal_sem_t s_blocked, s_unblock;
/* The switch, set on the system executor: how many of the next t_val deliveries are ours, the
 * pin right after the disable, and whether one was made */
static uint32_t s_switch_pending;
static bool s_pin_after_off;
static bool s_disabled;
/* power/battery as power published it, before these groups */
static struct dc_power_battery s_battery;

bool __real_haptics_hw_ready(void);
int __real_haptics_hw_start(void);
int __real_haptics_hw_stop(void);
int __real_osal_work_schedule(osal_work_t w, uint32_t delay_ms);
int __real_dc_reply(dc_call_t call, int status, const void *result);
bool __wrap_haptics_hw_ready(void);
int __wrap_haptics_hw_start(void);
int __wrap_haptics_hw_stop(void);
int __wrap_osal_work_schedule(osal_work_t w, uint32_t delay_ms);
int __wrap_dc_reply(dc_call_t call, int status, const void *result);

static void note(uint32_t *count, uint32_t *at)
{
	(*count)++;
	*at = osal_time_ms();
	if (!on_thread("system"))
		hw.off_system = true;
}

bool __wrap_haptics_hw_ready(void)
{
	return !s_missing && __real_haptics_hw_ready();
}

/* A start that takes time first, as a driver's might; then a failed one as a driver's whose
 * output switched on though it said not: no time limit */
int __wrap_haptics_hw_start(void)
{
	note(&hw.starts, &hw.start_at);
	if (s_start_delay_ms)
		osal_sleep_ms(s_start_delay_ms);
	if (s_fail_starts) {
		s_fail_starts--;
		(void)gpio_pin_set_dt(&s_motor, 1);
		return -EIO;
	}
	/* The service schedules its stop next, on this thread: that is the item to count */
	s_after_start = true;
	return __real_haptics_hw_start();
}

/* A failed stop as the driver's: its time limit dropped first, the output left on */
int __wrap_haptics_hw_stop(void)
{
	int rc;

	note(&hw.stops, &hw.stop_at);
	rc = __real_haptics_hw_stop();
	if (s_fail_stops) {
		s_fail_stops--;
		(void)gpio_pin_set_dt(&s_motor, 1);
		return -EIO;
	}
	return rc;
}

/* The service's schedulings: a pulse's end or its start's expiry, and a score's next pulse */
int __wrap_osal_work_schedule(osal_work_t w, uint32_t delay_ms)
{
	if (s_after_start) {
		s_after_start = false;
		if (s_stop_w == NULL)
			s_stop_w = w;
	}
	/* Not the data center's, which times the call on the caller's thread */
	if (s_after_score && w != s_stop_w && on_thread("system")) {
		s_after_score = false;
		if (s_beat_w == NULL)
			s_beat_w = w;
	}
	if (w == s_stop_w || w == s_beat_w) {
		(*(w == s_stop_w ? &hw.schedules : &hw.beats))++;
		if (!on_thread("system"))
			hw.off_system = true;
	}
	return __real_osal_work_schedule(w, delay_ms);
}

int __wrap_dc_reply(dc_call_t call, int status, const void *result)
{
	s_replies++;
	return __real_dc_reply(call, status, result);
}

static int motor(void)
{
	return gpio_emul_output_get_dt(&s_motor);
}

static void sleep_until(uint32_t t)
{
	int32_t left = (int32_t)(t - osal_time_ms());

	if (left > 0)
		osal_sleep_ms((uint32_t)left);
	CHECK_EQ(osal_time_ms(), t);
}

static void on_done(int status, const void *result, void *user)
{
	(void)user;
	s_status = status;
	s_done_at = osal_time_ms();
	if (result != NULL)
		s_result = true;
	osal_sem_post(s_done);
}

static void on_flush(void *arg)
{
	(void)arg;
	osal_sem_post(s_flushed);
}

/* Everything queued on the system work queue so far has run */
static void system_flush(void)
{
	CHECK_EQ(osal_work_submit(s_flush_w), OSAL_OK);
	CHECK_EQ(osal_sem_wait(s_flushed, 1000), OSAL_OK);
}

static void on_block(void *arg)
{
	(void)arg;
	osal_sem_post(s_blocked);
	osal_sem_wait(s_unblock, OSAL_WAIT_FOREVER);
}

/* Hold the system work queue until unblock(), so that what is sent meanwhile is handled late */
static void block(void)
{
	CHECK_EQ(osal_work_submit(s_block_w), OSAL_OK);
	CHECK_EQ(osal_sem_wait(s_blocked, 1000), OSAL_OK);
}

static void unblock(void)
{
	osal_sem_post(s_unblock);
}

/* t_val as the switch, on the system executor: 0 disables, 1 enables, 2 disables then enables */
static void on_switch_val(const struct dc_topic *t, const void *data, void *user)
{
	const struct test_val *v = data;

	(void)t;
	(void)user;
	if (s_switch_pending == 0)
		return;
	s_switch_pending--;
	if (v->v == 1) {
		haptics_set_enabled(true);
		s_disabled = false;
		return;
	}
	haptics_set_enabled(false);
	s_pin_after_off = motor();
	s_disabled = true;
	if (v->v == 2) {
		haptics_set_enabled(true);
		s_disabled = false;
	}
}

/* Queue one switch change on the system executor, to run once the queue is next run */
static void switch_queue(int mode)
{
	struct test_val v = { .v = mode };

	s_switch_pending++;
	CHECK_EQ(dc_publish(&t_val, &v, sizeof(v)), DC_OK);
}

static void setup(void)
{
	osal_workq_t q;

	if (s_ex != NULL)
		return;
	q = osal_workq_create("haptics_reply", STACK_SIZE, RUNNER_PRIO + 1);
	s_ex = q != NULL ? dc_exec_create_workq(q) : NULL;
	s_done = osal_sem_create(0, 1);
	s_flushed = osal_sem_create(0, 1);
	s_blocked = osal_sem_create(0, 1);
	s_unblock = osal_sem_create(0, 1);
	s_flush_w = osal_work_create(svc_system_q(), on_flush, NULL);
	s_block_w = osal_work_create(svc_system_q(), on_block, NULL);
	CHECK(s_ex != NULL && s_done != NULL && s_flushed != NULL && s_blocked != NULL &&
	      s_unblock != NULL && s_flush_w != NULL && s_block_w != NULL);
	CHECK_EQ(dc_read(&dc_power_battery, &s_battery, sizeof(s_battery)), DC_OK);
	/* Its current value comes first, unasked for: not one of the test's */
	CHECK(dc_subscribe(&t_val, svc_system_ex(), on_switch_val, NULL) != NULL);
	system_flush();
	CHECK_EQ(s_switch_pending, 0);
}

/* Send these exact arguments now, the reply to come to on_done() */
static void send(const struct dc_haptics_play *a, uint32_t timeout_ms)
{
	CHECK_EQ(dc_call(&dc_haptics_play, a, sizeof(*a), s_ex, on_done, NULL, timeout_ms, NULL),
		 DC_OK);
}

static int wait_reply(void)
{
	s_status = 1;
	CHECK_EQ(osal_sem_wait(s_done, 1000), OSAL_OK);
	CHECK(!s_result);
	return s_status;
}

/* The status for these arguments, handled and answered once, in the millisecond sent */
static int play_args(const struct dc_haptics_play *a)
{
	uint32_t replies = s_replies;
	uint32_t sent = osal_time_ms();
	int status;

	send(a, 1000);
	status = wait_reply();
	CHECK_EQ(s_done_at, sent);
	CHECK_EQ(s_replies, replies + 1);
	return status;
}

static struct dc_haptics_play args(const char *pattern, uint32_t at_ms)
{
	struct dc_haptics_play a;

	memset(&a, 0, sizeof(a));
	strncpy(a.pattern, pattern, sizeof(a.pattern));
	a.at_ms = at_ms;
	return a;
}

static int play_at(const char *pattern, uint32_t at_ms)
{
	struct dc_haptics_play a = args(pattern, at_ms);

	return play_args(&a);
}

static int play(const char *pattern)
{
	return play_at(pattern, osal_time_ms());
}

/*
 * A pulse of pattern from now, watched on the output: on for exactly on_ms, one start and one
 * stop, on the system work queue. Returns its start.
 */
static uint32_t pulse(const char *pattern, uint32_t on_ms)
{
	uint32_t starts = hw.starts, stops = hw.stops;
	uint32_t t0 = osal_time_ms();

	CHECK_EQ(motor(), 0);
	CHECK_EQ(play(pattern), DC_OK);
	CHECK_EQ(hw.starts, starts + 1);
	CHECK_EQ(hw.start_at, t0);
	CHECK_EQ(motor(), 1);
	sleep_until(t0 + on_ms - 1);
	CHECK_EQ(motor(), 1);
	CHECK_EQ(hw.stops, stops);
	sleep_until(t0 + on_ms + 1);
	CHECK_EQ(motor(), 0);
	CHECK_EQ(hw.stops, stops + 1);
	CHECK_EQ(hw.stop_at, t0 + on_ms);
	CHECK(!hw.off_system);
	return t0;
}

/* Two intervals after any pulse: a request in time now meets no interval */
static void settle(void)
{
	setup();
	osal_sleep_ms(2 * IV);
	CHECK_EQ(motor(), 0);
}

/* The uptime everyone reads moves by delta from now on: put it back before the group ends */
static uint32_t s_shift;

static void uptime_move(int32_t delta)
{
	s_shift += (uint32_t)delta;
	test_uptime_shift(s_shift);
}

static void screen(uint8_t state)
{
	struct dc_system_screen s = { .state = state };

	CHECK_EQ(dc_publish(&dc_system_screen, &s, sizeof(s)), DC_OK);
	system_flush();
}

static void battery_level(uint8_t level)
{
	struct dc_power_battery b = s_battery;

	b.level = level;
	CHECK_EQ(dc_publish(&dc_power_battery, &b, sizeof(b)), DC_OK);
	system_flush();
}

/* power/battery still has the level set here, not a sample's */
static void check_level(uint8_t level)
{
	struct dc_power_battery b;

	CHECK_EQ(dc_read(&dc_power_battery, &b, sizeof(b)), DC_OK);
	CHECK_EQ(b.level, level);
}

/* The switch changed on the system queue and left the motor as the service keeps it */
static void enabled(bool on)
{
	switch_queue(on ? 1 : 0);
	system_flush();
	CHECK_EQ(s_switch_pending, 0);
	CHECK_EQ(s_disabled, !on);
}

/* Registered once, as a command with two fields and no result */
void test_haptics_topic(void)
{
	const struct dc_topic *t = dc_topic_find("haptics/play");

	CHECK(t == &dc_haptics_play);
	CHECK_EQ(dc_haptics_play.kind, DC_COMMAND);
	CHECK_EQ(dc_haptics_play.size, sizeof(struct dc_haptics_play));
	CHECK_EQ(dc_haptics_play.reply_size, 0);
	CHECK_EQ(dc_haptics_play.nfields, 2);
	if (dc_haptics_play.nfields == 2) {
		CHECK(strcmp(dc_haptics_play.fields[0].name, "pattern") == 0);
		CHECK_EQ(dc_haptics_play.fields[0].type, DC_STR);
		CHECK_EQ(dc_haptics_play.fields[0].size, 8);
		CHECK(strcmp(dc_haptics_play.fields[1].name, "at_ms") == 0);
		CHECK_EQ(dc_haptics_play.fields[1].type, DC_U32);
	}
}

/* Before system/screen is ever published: nothing plays, and boot left the motor off */
void test_haptics_unpublished(void)
{
	struct dc_system_screen sc;

	setup();
	CHECK_EQ(dc_read(&dc_system_screen, &sc, sizeof(sc)), DC_ENODATA);
	battery_level(DC_BATTERY_OK);
	CHECK_EQ(motor(), 0);
	CHECK_EQ(play("detent"), DC_EBUSY);
	CHECK_EQ(play("edge"), DC_EBUSY);
	CHECK_EQ(hw.starts, 0);
	CHECK_EQ(hw.stops, 0);
	CHECK_EQ(motor(), 0);
}

/* Both widths, on then off at the exact millisecond, and nothing after */
void test_haptics_pulses(void)
{
	uint32_t t;

	settle();
	screen(DC_SCREEN_ON);
	t = pulse("detent", DETENT_MS);
	sleep_until(t + IV);
	t = pulse("edge", EDGE_MS);
	osal_sleep_ms(2 * IV);
	CHECK_EQ(hw.starts, 2);
	CHECK_EQ(hw.stops, 2);
	CHECK_EQ(motor(), 0);
	check_level(DC_BATTERY_OK);
}

/*
 * The shared interval: busy while running, without extending the pulse; dropped up to one
 * millisecond before the interval's end and played at it; and a request made within the
 * interval stays dropped when handled after it. Nothing dropped plays later.
 */
void test_haptics_interval(void)
{
	uint32_t t, t2, starts;

	settle();
	t = osal_time_ms();
	CHECK_EQ(play("detent"), DC_OK);
	starts = hw.starts;
	sleep_until(t + 1);
	CHECK_EQ(play("edge"), DC_EBUSY);
	CHECK_EQ(play("detent"), DC_EBUSY);
	CHECK_EQ(motor(), 1);
	sleep_until(t + DETENT_MS + 1);
	CHECK_EQ(motor(), 0);
	CHECK_EQ(hw.stop_at, t + DETENT_MS);
	sleep_until(t + IV - 1);
	CHECK_EQ(play("detent"), DC_EBUSY);
	CHECK_EQ(play("edge"), DC_EBUSY);
	CHECK_EQ(hw.starts, starts);
	sleep_until(t + IV);
	t2 = pulse("edge", EDGE_MS);
	CHECK_EQ(t2, t + IV);
	/* Made 1 ms inside the interval, handled at its end */
	sleep_until(t2 + IV);
	CHECK_EQ(play_at("detent", t2 + IV - 1), DC_EBUSY);
	/* Made at its end, handled 1 ms later */
	sleep_until(t2 + IV + 1);
	CHECK_EQ(play_at("detent", t2 + IV), DC_OK);
	CHECK_EQ(hw.start_at, t2 + IV + 1);
	starts = hw.starts;
	osal_sleep_ms(2 * IV);
	CHECK_EQ(hw.starts, starts);
	CHECK_EQ(motor(), 0);
}

/*
 * Requests handled late, the system work queue held: one made inside the interval is dropped
 * though handled after it; one handled an interval after it was made is dropped; one handled
 * just in time plays, then; and one whose caller timed out still runs, and replies.
 */
void test_haptics_delayed(void)
{
	struct dc_haptics_play a;
	uint32_t t, sent, starts, replies;

	settle();
	t = osal_time_ms();
	CHECK_EQ(play("detent"), DC_OK);
	sleep_until(t + IV - 5);
	starts = hw.starts;
	block();
	a = args("detent", osal_time_ms());
	send(&a, 1000);
	sleep_until(t + IV + 5);
	unblock();
	CHECK_EQ(wait_reply(), DC_EBUSY);
	CHECK_EQ(s_done_at, t + IV + 5);
	CHECK_EQ(hw.starts, starts);
	CHECK_EQ(motor(), 0);

	settle();
	block();
	sent = osal_time_ms();
	a = args("edge", sent);
	send(&a, 1000);
	sleep_until(sent + IV);
	unblock();
	CHECK_EQ(wait_reply(), DC_EBUSY);
	CHECK_EQ(hw.starts, starts);

	settle();
	block();
	sent = osal_time_ms();
	a = args("edge", sent);
	send(&a, 1000);
	sleep_until(sent + IV - 1);
	unblock();
	CHECK_EQ(wait_reply(), DC_OK);
	CHECK_EQ(hw.starts, starts + 1);
	CHECK_EQ(hw.start_at, sent + IV - 1);
	sleep_until(sent + IV - 1 + EDGE_MS + 1);
	CHECK_EQ(motor(), 0);
	CHECK_EQ(hw.stop_at, sent + IV - 1 + EDGE_MS);

	settle();
	replies = s_replies;
	block();
	sent = osal_time_ms();
	a = args("detent", sent);
	send(&a, 1);
	CHECK_EQ(wait_reply(), DC_ETIMEOUT);
	CHECK_EQ(s_done_at, sent + 1);
	sleep_until(sent + 5);
	unblock();
	system_flush();
	CHECK_EQ(s_replies, replies + 1);
	CHECK_EQ(hw.starts, starts + 2);
	CHECK_EQ(hw.start_at, sent + 5);
	CHECK_EQ(motor(), 1);
	sleep_until(sent + 5 + DETENT_MS + 1);
	CHECK_EQ(motor(), 0);
	/* The late reply went nowhere */
	CHECK_EQ(osal_sem_wait(s_done, 0), OSAL_ETIMEOUT);
}

/* Stale and future stamps through the command; wrap and zero on the rule, then through it */
void test_haptics_stamps(void)
{
	struct dc_haptics_play a;
	uint32_t now, starts;

	settle();
	starts = hw.starts;
	now = osal_time_ms();
	CHECK_EQ(play_at("detent", now - IV), DC_EBUSY);
	CHECK_EQ(play_at("detent", now + 1), DC_EBUSY);
	CHECK_EQ(play_at("edge", now + 0x80000000u), DC_EBUSY);
	CHECK_EQ(play_at("edge", now - 0x80000000u), DC_EBUSY);
	CHECK_EQ(play_at("edge", 0), DC_EBUSY);
	CHECK_EQ(hw.starts, starts);
	CHECK_EQ(osal_time_ms(), now);
	CHECK_EQ(play_at("detent", now - (IV - 1)), DC_OK);
	CHECK_EQ(hw.starts, starts + 1);
	sleep_until(now + DETENT_MS + 1);
	CHECK_EQ(motor(), 0);

	/* Made before the uptime wrapped, handled after */
	CHECK(haptics_in_time(10, 0xfffffffau, false, 0, IV));
	CHECK(!haptics_in_time(IV - 6, 0xfffffffau, false, 0, IV));
	CHECK(haptics_in_time(IV - 6, 0xfffffffbu, false, 0, IV));
	/* Zero is a time like any other */
	CHECK(haptics_in_time(0, 0, false, 0, IV));
	CHECK(haptics_in_time(IV - 1, 0, false, 0, IV));
	CHECK(!haptics_in_time(IV, 0, false, 0, IV));
	CHECK(!haptics_in_time(0xfffffff0u, 0, false, 0, IV));
	CHECK(!haptics_in_time(5, 6, false, 0, IV));
	/* The last start before the wrap */
	CHECK(!haptics_in_time(0xfffffff6u + IV - 1, 0xfffffff6u + IV - 1, true, 0xfffffff6u, IV));
	CHECK(haptics_in_time(0xfffffff6u + IV, 0xfffffff6u + IV, true, 0xfffffff6u, IV));
	CHECK(!haptics_in_time(0xfffffff6u + IV, 0xfffffff6u + IV - 1, true, 0xfffffff6u, IV));
	CHECK(haptics_in_time(0xfffffff6u + IV + 1, 0xfffffff6u + IV, true, 0xfffffff6u, IV));
	/* A start at 0 */
	CHECK(!haptics_in_time(IV - 1, IV - 1, true, 0, IV));
	CHECK(haptics_in_time(IV, IV, true, 0, IV));
	/* Made before that start, handled after the interval: dropped */
	CHECK(!haptics_in_time(IV + 2, 0xffffffffu, true, 0, IV));

	/* The same through the command, over the uptime's wrap, nothing started at first */
	settle();
	starts = hw.starts;
	uptime_move((int32_t)(0xfffffff6u - osal_time_ms()));
	/* 10 ms before the wrap */
	CHECK_EQ(play_at("detent", 0), DC_EBUSY);
	CHECK_EQ(play_at("detent", 0xfffffff7u), DC_EBUSY);
	sleep_until(54);
	/* Stamped just before the wrap, handled after it: 60 ms old, then 59 */
	CHECK_EQ(play_at("detent", 0xfffffffau), DC_EBUSY);
	CHECK_EQ(play_at("detent", 0xfffffffbu), DC_OK);
	CHECK_EQ(hw.starts, starts + 1);
	CHECK_EQ(hw.start_at, 54);
	settle();

	/* The last start before the wrap */
	starts = hw.starts;
	uptime_move((int32_t)(0xfffffff6u - osal_time_ms()));
	now = osal_time_ms();
	CHECK_EQ(play("detent"), DC_OK);
	CHECK_EQ(hw.start_at, now);
	sleep_until(49);
	CHECK_EQ(play("detent"), DC_EBUSY);
	block();
	a = args("detent", 49);
	send(&a, 1000);
	sleep_until(50);
	unblock();
	/* Made inside the interval, handled at its end, over the wrap */
	CHECK_EQ(wait_reply(), DC_EBUSY);
	CHECK_EQ(play("detent"), DC_OK);
	CHECK_EQ(hw.start_at, 50);
	CHECK_EQ(hw.starts, starts + 2);
	settle();

	/* Zero is a time like any other */
	starts = hw.starts;
	uptime_move((int32_t)(0xfffffff6u - osal_time_ms()));
	sleep_until(0);
	CHECK_EQ(play_at("detent", 0), DC_OK);
	CHECK_EQ(hw.start_at, 0);
	sleep_until(IV - 1);
	CHECK_EQ(play("detent"), DC_EBUSY);
	CHECK_EQ(play_at("detent", 0), DC_EBUSY);
	sleep_until(IV);
	CHECK_EQ(play_at("detent", 0), DC_EBUSY);
	CHECK_EQ(play("detent"), DC_OK);
	CHECK_EQ(hw.starts, starts + 2);
	settle();
	CHECK_EQ(play_at("detent", 0), DC_EBUSY);
	CHECK_EQ(hw.starts, starts + 2);
	uptime_move(-(int32_t)s_shift);
	CHECK_EQ(s_shift, 0);
}

/* An alert runs past the interval: what comes meanwhile is dropped and does not shorten it, and the
 * next pulse may start as soon as it has ended */
void test_haptics_alert(void)
{
	uint32_t t0, starts;

	settle();
	pulse("alert", ALERT_MS);
	settle();
	starts = hw.starts;
	t0 = osal_time_ms();
	CHECK_EQ(play("alert"), DC_OK);
	for (uint32_t at = IV + 1; at < ALERT_MS - 1; at += IV) {
		sleep_until(t0 + at);
		CHECK_EQ(play("detent"), DC_EBUSY);
		CHECK_EQ(play("alert"), DC_EBUSY);
		CHECK_EQ(motor(), 1);
	}
	sleep_until(t0 + ALERT_MS - 1);
	CHECK_EQ(motor(), 1);
	sleep_until(t0 + ALERT_MS + 1);
	CHECK_EQ(motor(), 0);
	CHECK_EQ(hw.starts, starts + 1);
	pulse("detent", DETENT_MS);
}

/* Unknown and unterminated patterns: refused before any other check */
void test_haptics_invalid(void)
{
	static const char *const names[] = { "Alert", "", "Detent", "detents", "edge ", "det" };
	struct dc_haptics_play a;
	uint32_t starts, now;

	settle();
	starts = hw.starts;
	now = osal_time_ms();
	for (size_t i = 0; i < DC_ARRAY_SIZE(names); i++) {
		CHECK_EQ(play(names[i]), DC_EINVAL);
		CHECK_EQ(play_at(names[i], now - IV), DC_EINVAL);
	}
	a = args("", now);
	memcpy(a.pattern, "detentxx", sizeof(a.pattern));
	CHECK_EQ(play_args(&a), DC_EINVAL);
	memcpy(a.pattern, "edgeedge", sizeof(a.pattern));
	CHECK_EQ(play_args(&a), DC_EINVAL);
	CHECK_EQ(hw.starts, starts);
	CHECK_EQ(motor(), 0);
	/* Nothing charged: a valid request plays at once */
	CHECK_EQ(osal_time_ms(), now);
	pulse("detent", DETENT_MS);
}

/* Low plays; critical, or a level power never publishes, does not */
void test_haptics_battery(void)
{
	uint32_t starts;

	settle();
	battery_level(DC_BATTERY_LOW);
	pulse("detent", DETENT_MS);
	check_level(DC_BATTERY_LOW);
	settle();
	starts = hw.starts;
	battery_level(DC_BATTERY_CRITICAL);
	CHECK_EQ(play("detent"), DC_EBUSY);
	CHECK_EQ(play("edge"), DC_EBUSY);
	check_level(DC_BATTERY_CRITICAL);
	battery_level(DC_BATTERY_CRITICAL + 1);
	CHECK_EQ(play("edge"), DC_EBUSY);
	CHECK_EQ(hw.starts, starts);
	battery_level(DC_BATTERY_OK);
	pulse("edge", EDGE_MS);
	check_level(DC_BATTERY_OK);
}

/* Off and an unknown state suppress; on plays */
void test_haptics_screen(void)
{
	uint32_t starts;

	settle();
	starts = hw.starts;
	screen(DC_SCREEN_OFF);
	CHECK_EQ(play("detent"), DC_EBUSY);
	screen(DC_SCREEN_ON + 1);
	CHECK_EQ(play("edge"), DC_EBUSY);
	CHECK_EQ(hw.starts, starts);
	screen(DC_SCREEN_ON);
	pulse("detent", DETENT_MS);
}

/* The service's own switch, on the system queue: off suppresses, on plays */
void test_haptics_switch(void)
{
	uint32_t starts;

	settle();
	starts = hw.starts;
	enabled(false);
	CHECK_EQ(play("detent"), DC_EBUSY);
	CHECK_EQ(play("edge"), DC_EBUSY);
	CHECK_EQ(hw.starts, starts);
	enabled(true);
	pulse("edge", EDGE_MS);
}

static void cut_screen_off(void)
{
	screen(DC_SCREEN_OFF);
}

static void cut_critical(void)
{
	battery_level(DC_BATTERY_CRITICAL);
}

static void cut_disabled(void)
{
	enabled(false);
}

static void restore(void)
{
	screen(DC_SCREEN_ON);
	battery_level(DC_BATTERY_OK);
	enabled(true);
}

static void setting(uint8_t on)
{
	struct dc_settings_haptics_set a = { .mask = 1u << DC_HAPTICS_ON, .v = { .on = on } };

	CHECK_EQ(test_call(&dc_settings_haptics_set, &a, sizeof(a)), DC_OK);
	system_flush();
}

/* settings/haptics is the switch: off cuts a pulse at once, and nothing starts until it is on but
 * the search for the watch, which runs to its end whatever happens to the switch and the battery */
void test_haptics_setting(void)
{
	struct dc_settings_haptics s;
	uint32_t starts, t;

	settle();
	CHECK_EQ(dc_read(&dc_settings_haptics, &s, sizeof(s)), DC_OK);
	CHECK_EQ(s.on, 1);
	t = osal_time_ms();
	CHECK_EQ(play("alert"), DC_OK);
	starts = hw.starts;
	sleep_until(t + INTO_MS);
	CHECK_EQ(motor(), 1);
	setting(0);
	CHECK_EQ(motor(), 0);
	settle();
	CHECK_EQ(play("alert"), DC_EBUSY);
	CHECK_EQ(play("detent"), DC_EBUSY);
	CHECK_EQ(play("edge"), DC_EBUSY);
	CHECK_EQ(hw.starts, starts);
	pulse("search", ALERT_MS);
	settle();
	t = osal_time_ms();
	CHECK_EQ(play("search"), DC_OK);
	sleep_until(t + INTO_MS);
	battery_level(DC_BATTERY_LOW);
	CHECK_EQ(motor(), 1);
	setting(1);
	setting(0);
	CHECK_EQ(motor(), 1);
	sleep_until(t + ALERT_MS + 1);
	CHECK_EQ(motor(), 0);
	CHECK_EQ(hw.stop_at, t + ALERT_MS);
	/* The other two reasons not to start hold for it too */
	settle();
	battery_level(DC_BATTERY_CRITICAL);
	CHECK_EQ(play("search"), DC_EBUSY);
	battery_level(DC_BATTERY_OK);
	screen(DC_SCREEN_OFF);
	CHECK_EQ(play("search"), DC_EBUSY);
	screen(DC_SCREEN_ON);
	CHECK_EQ(motor(), 0);
	setting(1);
	CHECK_EQ(motor(), 0);
	pulse("edge", EDGE_MS);
	CHECK_EQ(sto_kv_flush(), STO_OK);
}

/*
 * While the motor runs, a request is dropped even when its stamp and the interval allow it:
 * the system work queue is held from inside the pulse until an interval after its start, so a
 * request then is handled, by the queue's order, before the stop that is overdue. The stop is
 * neither moved nor cancelled: the pin goes low when it runs, and at no other time.
 */
void test_haptics_running(void)
{
	struct dc_haptics_play a;
	uint32_t t, sent, starts, stops;

	settle();
	t = osal_time_ms();
	CHECK_EQ(play("edge"), DC_OK);
	starts = hw.starts;
	stops = hw.stops;
	sleep_until(t + INTO_MS);
	block();
	sleep_until(t + IV + 5);
	CHECK_EQ(motor(), 1);
	CHECK_EQ(hw.stops, stops);
	sent = osal_time_ms();
	a = args("detent", sent);
	send(&a, 1000);
	unblock();
	CHECK_EQ(wait_reply(), DC_EBUSY);
	CHECK_EQ(s_done_at, sent);
	CHECK_EQ(hw.starts, starts);
	/* Then the overdue stop, at the same millisecond */
	system_flush();
	CHECK_EQ(motor(), 0);
	CHECK_EQ(hw.stops, stops + 1);
	CHECK_EQ(hw.stop_at, sent);
	CHECK(!hw.off_system);
	settle();
	CHECK_EQ(hw.stops, stops + 1);
}

/*
 * The switch on the system queue, a pulse running: a disable cuts the pulse before it returns,
 * even with an enable following in the same run of the executor, and its delayed stop is
 * cancelled: the motor is not stopped a second time and nothing replays. A disable on its own
 * cuts before it returns too.
 */
void test_haptics_switch_order(void)
{
	uint32_t t, starts, stops, schedules;

	settle();
	t = osal_time_ms();
	CHECK_EQ(play("edge"), DC_OK);
	starts = hw.starts;
	stops = hw.stops;
	schedules = hw.schedules;
	sleep_until(t + INTO_MS);
	CHECK_EQ(motor(), 1);
	switch_queue(2);
	system_flush();
	CHECK_EQ(s_switch_pending, 0);
	CHECK(!s_disabled);
	CHECK_EQ(s_pin_after_off, 0);
	CHECK_EQ(motor(), 0);
	CHECK_EQ(hw.stops, stops + 1);
	CHECK_EQ(hw.stop_at, t + INTO_MS);
	/* The item was the pulse's end; now it is the start's expiry */
	CHECK_EQ(hw.schedules, schedules + 1);
	sleep_until(t + EDGE_MS + 1);
	CHECK_EQ(motor(), 0);
	CHECK_EQ(hw.stops, stops + 1);
	sleep_until(t + IV - 1);
	CHECK_EQ(play("detent"), DC_EBUSY);
	sleep_until(t + IV);
	CHECK_EQ(pulse("detent", DETENT_MS), t + IV);
	CHECK_EQ(hw.starts, starts + 1);

	/* On its own */
	t = osal_time_ms() + IV;
	sleep_until(t);
	CHECK_EQ(play("edge"), DC_OK);
	stops = hw.stops;
	sleep_until(t + INTO_MS);
	CHECK_EQ(motor(), 1);
	enabled(false);
	CHECK_EQ(osal_time_ms(), t + INTO_MS);
	CHECK_EQ(s_pin_after_off, 0);
	CHECK_EQ(motor(), 0);
	CHECK_EQ(hw.stops, stops + 1);
	CHECK_EQ(hw.stop_at, t + INTO_MS);
	enabled(true);
	sleep_until(t + EDGE_MS + 1);
	CHECK_EQ(motor(), 0);
	CHECK_EQ(hw.stops, stops + 1);
}

/*
 * Whether the start at last is still remembered, seen as after a full cycle of inactivity: the
 * uptime is moved to last + 1, where now - last has wrapped round to 1, and a request stamped
 * now is sent. While the start is remembered the interval drops it; once it is forgotten the
 * request plays. The uptime is put back either way; a pulse that played is left to settle().
 */
static bool remembered(uint32_t last)
{
	int status;

	uptime_move((int32_t)(last + 1 - osal_time_ms()));
	CHECK_EQ(osal_time_ms(), last + 1);
	status = play("detent");
	uptime_move(-(int32_t)s_shift);
	CHECK_EQ(s_shift, 0);
	return status == DC_EBUSY;
}

/*
 * After a pulse, its start is remembered until two intervals after it, then forgotten: seen
 * from after a full cycle of inactivity, a fresh request plays then. The expiry calls no
 * backend and schedules nothing more, neither at once nor again while idle. A new start inside
 * the window keeps the interval rule and puts its own stop where the expiry was, so that the
 * expiry comes two intervals after that start instead.
 */
void test_haptics_expiry(void)
{
	uint32_t t, starts, stops, schedules;

	settle();
	schedules = hw.schedules;
	t = pulse("detent", DETENT_MS);
	starts = hw.starts;
	stops = hw.stops;
	/* Scheduled at the start as the pulse's end, again by the stop as the expiry */
	CHECK_EQ(hw.schedules, schedules + 2);
	CHECK(remembered(t));
	sleep_until(t + 2 * IV - 1);
	system_flush();
	CHECK_EQ(hw.starts, starts);
	CHECK_EQ(hw.stops, stops);
	sleep_until(t + 2 * IV + 1);
	system_flush();
	/* The expiry has run: no call into the backend, nothing scheduled */
	CHECK_EQ(hw.starts, starts);
	CHECK_EQ(hw.stops, stops);
	CHECK_EQ(hw.schedules, schedules + 2);
	/* Forgotten, as seen from after a full cycle of inactivity: the request plays */
	CHECK(!remembered(t));
	CHECK_EQ(hw.starts, starts + 1);
	/* Its start, stamped last + 1, is two intervals old once the uptime is back: no expiry */
	settle();
	system_flush();
	CHECK_EQ(hw.schedules, schedules + 3);

	/* A new start inside the window, an interval after the first */
	t = pulse("edge", EDGE_MS);
	sleep_until(t + IV);
	schedules = hw.schedules;
	CHECK_EQ(pulse("detent", DETENT_MS), t + IV);
	CHECK_EQ(hw.schedules, schedules + 2);
	sleep_until(t + 2 * IV - 1);
	CHECK_EQ(play("detent"), DC_EBUSY);
	sleep_until(t + 2 * IV + 1);
	system_flush();
	/* The first start's expiry time: nothing ran; the second start is still remembered */
	CHECK_EQ(hw.schedules, schedules + 2);
	CHECK(remembered(t + IV));
	CHECK_EQ(hw.schedules, schedules + 2);
	sleep_until(t + 3 * IV + 1);
	system_flush();
	CHECK(!remembered(t + IV));
	settle();
}

/*
 * The interval runs from the start the backend confirmed, not from the call before it: with a
 * start taking 5 ms, a request an interval after the call is still dropped, and one plays an
 * interval after the start.
 */
void test_haptics_start_time(void)
{
	struct dc_haptics_play a;
	uint32_t t, starts;

	settle();
	s_start_delay_ms = 5;
	t = osal_time_ms();
	a = args("edge", t);
	send(&a, 1000);
	CHECK_EQ(motor(), 0);
	CHECK_EQ(wait_reply(), DC_OK);
	CHECK_EQ(s_done_at, t + 5);
	/* Called at t, the output on from t + 5 */
	CHECK_EQ(hw.start_at, t);
	CHECK_EQ(motor(), 1);
	starts = hw.starts;
	s_start_delay_ms = 0;
	sleep_until(t + 5 + EDGE_MS + 1);
	CHECK_EQ(motor(), 0);
	CHECK_EQ(hw.stop_at, t + 5 + EDGE_MS);
	sleep_until(t + IV);
	CHECK_EQ(play("detent"), DC_EBUSY);
	sleep_until(t + 5 + IV - 1);
	CHECK_EQ(play("detent"), DC_EBUSY);
	CHECK_EQ(hw.starts, starts);
	sleep_until(t + 5 + IV);
	CHECK_EQ(pulse("detent", DETENT_MS), t + 5 + IV);
}

/*
 * A pulse cut short by each suppression: off at once, its delayed stop cancelled, nothing
 * replayed when allowed again, and the interval still counted from its start
 */
void test_haptics_cut(void)
{
	static void (*const cuts[])(void) = { cut_screen_off, cut_critical, cut_disabled };
	uint32_t t, starts, stops;

	for (size_t i = 0; i < DC_ARRAY_SIZE(cuts); i++) {
		settle();
		t = osal_time_ms();
		CHECK_EQ(play("edge"), DC_OK);
		starts = hw.starts;
		stops = hw.stops;
		sleep_until(t + INTO_MS);
		CHECK_EQ(motor(), 1);
		cuts[i]();
		CHECK_EQ(osal_time_ms(), t + INTO_MS);
		CHECK_EQ(motor(), 0);
		CHECK_EQ(hw.stops, stops + 1);
		CHECK_EQ(hw.stop_at, t + INTO_MS);
		restore();
		CHECK_EQ(motor(), 0);
		sleep_until(t + EDGE_MS + 1);
		CHECK_EQ(motor(), 0);
		CHECK_EQ(hw.stops, stops + 1);
		CHECK_EQ(hw.starts, starts);
		sleep_until(t + IV - 1);
		CHECK_EQ(play("detent"), DC_EBUSY);
		sleep_until(t + IV);
		pulse("detent", DETENT_MS);
	}
	check_level(DC_BATTERY_OK);
}

/*
 * Without a callback: each call is handled and replied to, which frees it, and the one in time
 * plays
 */
void test_haptics_no_callback(void)
{
	struct dc_haptics_play ok, bad, stale;
	uint32_t t, starts, replies;
	size_t heap;

	settle();
	starts = hw.starts;
	replies = s_replies;
	heap = osal_heap_used();
	t = osal_time_ms();
	ok = args("detent", t);
	bad = args("buzz", t);
	stale = args("edge", t - IV);
	CHECK_EQ(dc_call(&dc_haptics_play, &ok, sizeof(ok), NULL, NULL, NULL, DC_NO_TIMEOUT, NULL),
		 DC_OK);
	CHECK_EQ(dc_call(&dc_haptics_play, &ok, sizeof(ok), NULL, NULL, NULL, DC_NO_TIMEOUT, NULL),
		 DC_OK);
	CHECK_EQ(dc_call(&dc_haptics_play, &bad, sizeof(bad), NULL, NULL, NULL, 1000, NULL), DC_OK);
	CHECK_EQ(dc_call(&dc_haptics_play, &stale, sizeof(stale), NULL, NULL, NULL, 1000, NULL),
		 DC_OK);
	system_flush();
	CHECK_EQ(osal_time_ms(), t);
	CHECK_EQ(s_replies, replies + 4);
	CHECK_EQ(osal_heap_used(), heap);
	CHECK_EQ(hw.starts, starts + 1);
	CHECK_EQ(hw.start_at, t);
	CHECK_EQ(motor(), 1);
	sleep_until(t + DETENT_MS + 1);
	CHECK_EQ(motor(), 0);
	CHECK_EQ(hw.stop_at, t + DETENT_MS);
}

/* No motor: refused without touching it, and no interval charged once it is back */
void test_haptics_missing(void)
{
	uint32_t starts, stops;

	settle();
	starts = hw.starts;
	stops = hw.stops;
	s_missing = true;
	CHECK_EQ(play("detent"), DC_ENOENT);
	CHECK_EQ(play("edge"), DC_ENOENT);
	CHECK_EQ(hw.starts, starts);
	CHECK_EQ(hw.stops, stops);
	CHECK_EQ(motor(), 0);
	s_missing = false;
	pulse("detent", DETENT_MS);
}

/* A failed start: the output switched all the same is stopped, and no interval is charged */
void test_haptics_start_fails(void)
{
	uint32_t t, starts, stops;

	settle();
	starts = hw.starts;
	stops = hw.stops;
	s_fail_starts = 1;
	t = osal_time_ms();
	CHECK_EQ(play("edge"), DC_ENOENT);
	CHECK_EQ(hw.starts, starts + 1);
	CHECK_EQ(hw.stops, stops + 1);
	CHECK_EQ(hw.stop_at, t);
	CHECK_EQ(motor(), 0);
	CHECK_EQ(pulse("edge", EDGE_MS), t);
}

/* A stop that fails once is tried again at once; nothing else changes */
void test_haptics_stop_retry(void)
{
	uint32_t t, stops;

	settle();
	stops = hw.stops;
	s_fail_stops = 1;
	t = osal_time_ms();
	CHECK_EQ(play("detent"), DC_OK);
	sleep_until(t + DETENT_MS + 1);
	CHECK_EQ(motor(), 0);
	CHECK_EQ(hw.stops, stops + 2);
	CHECK_EQ(hw.stop_at, t + DETENT_MS);
	sleep_until(t + IV);
	pulse("edge", EDGE_MS);
}

/* The status of a score, handled and answered once, in the millisecond sent */
static int score_args(const struct dc_haptics_score *a)
{
	uint32_t replies = s_replies;
	uint32_t sent = osal_time_ms();
	int status;

	s_after_score = true;
	CHECK_EQ(dc_call(&dc_haptics_score, a, sizeof(*a), s_ex, on_done, NULL, 1000, NULL), DC_OK);
	status = wait_reply();
	s_after_score = false;
	CHECK_EQ(s_done_at, sent);
	CHECK_EQ(s_replies, replies + 1);
	return status;
}

/* Rounds of a second from start_ms, with pulses of 20, 35 and 50 ms in it */
static struct dc_haptics_score rhythm(uint32_t start_ms, uint8_t rounds)
{
	return (struct dc_haptics_score){
		.start_ms = start_ms,
		.round_ms = 1000,
		.rounds = rounds,
		.count = 3,
		.pulse = { { 0, 20 }, { 300, 35 }, { 600, 50 } },
	};
}

static int score(uint32_t start_ms, uint8_t rounds)
{
	struct dc_haptics_score a = rhythm(start_ms, rounds);

	return score_args(&a);
}

static int score_end(void)
{
	/* The rest is not looked at */
	static const struct dc_haptics_score none = { .round_ms = 1, .pulse = { { 7, 9999 } } };

	return score_args(&none);
}

/* Nothing starts before t, where a pulse of on_ms does: the only one until it is over */
static void beat_at(uint32_t t, uint32_t on_ms)
{
	uint32_t starts = hw.starts, stops = hw.stops;

	sleep_until(t - 1);
	CHECK_EQ(motor(), 0);
	CHECK_EQ(hw.starts, starts);
	sleep_until(t + 1);
	CHECK_EQ(motor(), 1);
	CHECK_EQ(hw.starts, starts + 1);
	CHECK_EQ(hw.start_at, t);
	sleep_until(t + on_ms - 1);
	CHECK_EQ(motor(), 1);
	sleep_until(t + on_ms + 1);
	CHECK_EQ(motor(), 0);
	CHECK_EQ(hw.stops, stops + 1);
	CHECK_EQ(hw.stop_at, t + on_ms);
	CHECK(!hw.off_system);
}

/* No pulse until t */
static void silent_until(uint32_t t)
{
	uint32_t starts = hw.starts;

	sleep_until(t);
	CHECK_EQ(hw.starts, starts);
	CHECK_EQ(motor(), 0);
}

void test_haptics_score_topic(void)
{
	CHECK(dc_topic_find("haptics/score") == &dc_haptics_score);
	CHECK_EQ(dc_haptics_score.kind, DC_COMMAND);
	CHECK_EQ(dc_haptics_score.size, sizeof(struct dc_haptics_score));
	CHECK_EQ(dc_haptics_score.reply_size, 0);
}

/*
 * Two rounds, each pulse to the millisecond, with the screen off: a wake for the start of each and
 * one for its end, one more to forget the last start, and none once it is over.
 */
void test_haptics_score_plays(void)
{
	uint32_t t, schedules, beats, starts;

	settle();
	screen(DC_SCREEN_OFF);
	starts = hw.starts;
	schedules = hw.schedules;
	beats = hw.beats;
	t = osal_time_ms() + 50;
	CHECK_EQ(score(t, 2), DC_OK);
	CHECK(s_beat_w != NULL);
	for (uint32_t round = t; round != t + 2000; round += 1000) {
		beat_at(round, 20);
		beat_at(round + 300, 35);
		beat_at(round + 600, 50);
	}
	silent_until(t + 8000);
	CHECK_EQ(hw.starts, starts + 6);
	CHECK_EQ(hw.beats, beats + 6);
	CHECK_EQ(hw.schedules, schedules + 7);

	/* It is over already, or was before it came: nothing plays and nothing is scheduled */
	CHECK_EQ(score(t, 2), DC_OK);
	silent_until(t + 9000);
	CHECK_EQ(hw.beats, beats + 6);
	screen(DC_SCREEN_ON);
	/* The start of its last pulse was forgotten */
	pulse("detent", DETENT_MS);
}

/* A start in the past goes on where it is, and one before the uptime's wrap as well */
void test_haptics_score_past(void)
{
	uint32_t t, wrap;

	settle();
	t = osal_time_ms() - 1200;
	CHECK_EQ(score(t, 3), DC_OK);
	beat_at(t + 1300, 35);
	beat_at(t + 1600, 50);
	beat_at(t + 2000, 20);
	CHECK_EQ(score_end(), DC_OK);
	settle();

	wrap = 0u - osal_time_ms() - 700;
	uptime_move((int32_t)wrap);
	t = osal_time_ms();
	CHECK_EQ(t, 0u - 700);
	CHECK_EQ(score(t + 1, 2), DC_OK);
	beat_at(t + 1, 20);
	beat_at(t + 301, 35);
	beat_at(t + 601, 50);
	beat_at(t + 1001, 20);
	CHECK_EQ(osal_time_ms(), 322);
	CHECK_EQ(score_end(), DC_OK);
	settle();
	uptime_move(-(int32_t)wrap);
}

/* A new score takes the place of the one that plays, one without pulses ends it, and either stops
 * the pulse it finds. A pulse that haptics/play started is none of theirs */
void test_haptics_score_replaced(void)
{
	struct dc_haptics_score other;
	uint32_t t, beats;

	settle();
	t = osal_time_ms() + 10;
	CHECK_EQ(score(t, 9), DC_OK);
	sleep_until(t + 600 + INTO_MS);
	CHECK_EQ(motor(), 1);
	other = rhythm(t + 700, 9);
	other.count = 1;
	other.pulse[0].on_ms = 70;
	CHECK_EQ(score_args(&other), DC_OK);
	CHECK_EQ(motor(), 0);
	CHECK_EQ(hw.stop_at, t + 600 + INTO_MS);
	beat_at(t + 700, 70);
	beat_at(t + 1700, 70);

	sleep_until(t + 2700 + INTO_MS);
	CHECK_EQ(motor(), 1);
	beats = hw.beats;
	CHECK_EQ(score_end(), DC_OK);
	CHECK_EQ(motor(), 0);
	silent_until(t + 5000);
	CHECK_EQ(hw.beats, beats);
	/* Nothing to end */
	CHECK_EQ(score_end(), DC_OK);

	t = osal_time_ms();
	CHECK_EQ(play("alert"), DC_OK);
	CHECK_EQ(score_end(), DC_OK);
	CHECK_EQ(motor(), 1);
	sleep_until(t + ALERT_MS + 1);
	CHECK_EQ(hw.stop_at, t + ALERT_MS);

	/* Ended between two pulses, the start of the last one is forgotten: two intervals after it,
	 * or at once if that is over */
	settle();
	t = osal_time_ms() + 10;
	CHECK_EQ(score(t, 9), DC_OK);
	beat_at(t, 20);
	CHECK_EQ(score_end(), DC_OK);
	CHECK(remembered(t));
	sleep_until(t + 2 * IV + 1);
	system_flush();
	CHECK(!remembered(t));
	settle();
	t = osal_time_ms() + 10;
	CHECK_EQ(score(t, 9), DC_OK);
	beat_at(t, 20);
	sleep_until(t + 2 * IV + 1);
	CHECK_EQ(score_end(), DC_OK);
	CHECK(!remembered(t));
}

/* What is no score is refused, and the one that plays goes on */
void test_haptics_score_invalid(void)
{
	struct dc_haptics_score bad;
	uint32_t t;

	settle();
	t = osal_time_ms() + 10;
	CHECK_EQ(score(t, 2), DC_OK);
	bad = rhythm(t, 0);
	CHECK_EQ(score_args(&bad), DC_EINVAL);
	bad = rhythm(t, 1);
	bad.pulse[1].at_ms = 10;
	CHECK_EQ(score_args(&bad), DC_EINVAL);
	bad = rhythm(t, 1);
	bad.pulse[2].on_ms = ALERT_MS + 1;
	CHECK_EQ(score_args(&bad), DC_EINVAL);
	beat_at(t, 20);
	beat_at(t + 300, 35);
	CHECK_EQ(score_end(), DC_OK);
}

/* The system work queue held over a pulse: 40 ms late it still plays, later it is left out */
void test_haptics_score_late(void)
{
	uint32_t t;

	settle();
	t = osal_time_ms() + 10;
	CHECK_EQ(score(t, 2), DC_OK);
	block();
	sleep_until(t + 40);
	unblock();
	sleep_until(t + 40 + 1);
	CHECK_EQ(motor(), 1);
	CHECK_EQ(hw.start_at, t + 40);
	sleep_until(t + 40 + 20 + 1);
	CHECK_EQ(motor(), 0);
	CHECK_EQ(hw.stop_at, t + 60);
	block();
	sleep_until(t + 300 + 41);
	unblock();
	silent_until(t + 599);
	beat_at(t + 600, 50);
	CHECK_EQ(score_end(), DC_OK);
}

/* haptics/play while a score plays: refused during a pulse, and for the interval from its start as
 * after any other; between two it plays, and a pulse it is in the way of is left out */
void test_haptics_score_and_play(void)
{
	uint32_t t;

	settle();
	t = osal_time_ms() + 10;
	CHECK_EQ(score(t, 3), DC_OK);
	sleep_until(t + INTO_MS);
	CHECK_EQ(play("detent"), DC_EBUSY);
	sleep_until(t + 20 + 1);
	CHECK_EQ(motor(), 0);
	CHECK_EQ(play("detent"), DC_EBUSY);
	sleep_until(t + IV);
	CHECK_EQ(pulse("detent", DETENT_MS), t + IV);

	sleep_until(t + 550);
	CHECK_EQ(play("alert"), DC_OK);
	sleep_until(t + 550 + ALERT_MS + 1);
	CHECK_EQ(hw.start_at, t + 550);
	CHECK_EQ(hw.stop_at, t + 550 + ALERT_MS);
	beat_at(t + 1000, 20);
	CHECK_EQ(score_end(), DC_OK);
}

/* A pulse that begins in the ms the one ahead ends in, in the round and from one to the next */
void test_haptics_score_touching(void)
{
	struct dc_haptics_score a = {
		.round_ms = 1000,
		.rounds = 2,
		.count = 3,
		.pulse = { { 0, 100 }, { 100, 200 }, { 700, 300 } },
	};
	uint32_t starts, stops, t;

	settle();
	starts = hw.starts;
	stops = hw.stops;
	t = a.start_ms = osal_time_ms() + 10;
	CHECK_EQ(score_args(&a), DC_OK);
	sleep_until(t + 101);
	CHECK_EQ(hw.starts, starts + 2);
	CHECK_EQ(hw.start_at, t + 100);
	sleep_until(t + 301);
	CHECK_EQ(motor(), 0);
	sleep_until(t + 1001);
	CHECK_EQ(hw.starts, starts + 4);
	CHECK_EQ(hw.start_at, t + 1000);
	sleep_until(t + 2001);
	CHECK_EQ(hw.starts, starts + 6);
	CHECK_EQ(hw.stops, stops + 6);
	CHECK_EQ(motor(), 0);

	/* The first one comes late, and makes room for the one after it, which is in time */
	settle();
	starts = hw.starts;
	stops = hw.stops;
	a.rounds = 1;
	t = a.start_ms = osal_time_ms() + 10;
	CHECK_EQ(score_args(&a), DC_OK);
	block();
	sleep_until(t + 30);
	unblock();
	sleep_until(t + 99);
	CHECK_EQ(motor(), 1);
	CHECK_EQ(hw.start_at, t + 30);
	CHECK_EQ(hw.stops, stops);
	sleep_until(t + 101);
	CHECK_EQ(motor(), 1);
	CHECK_EQ(hw.stop_at, t + 100);
	CHECK_EQ(hw.starts, starts + 2);
	CHECK_EQ(hw.start_at, t + 100);
	sleep_until(t + 301);
	CHECK_EQ(motor(), 0);
	CHECK_EQ(hw.stop_at, t + 300);
	CHECK_EQ(hw.stops, stops + 2);
	CHECK_EQ(score_end(), DC_OK);
}

/* The screen has no say: it goes off in a pulse, and on again */
void test_haptics_score_screen(void)
{
	uint32_t t;

	settle();
	t = osal_time_ms() + 10;
	CHECK_EQ(score(t, 2), DC_OK);
	sleep_until(t + INTO_MS);
	screen(DC_SCREEN_OFF);
	CHECK_EQ(motor(), 1);
	sleep_until(t + 21);
	CHECK_EQ(hw.stop_at, t + 20);
	beat_at(t + 300, 35);
	sleep_until(t + 600 + INTO_MS);
	screen(DC_SCREEN_ON);
	CHECK_EQ(motor(), 1);
	sleep_until(t + 651);
	CHECK_EQ(hw.stop_at, t + 650);
	/* A pulse of haptics/play while a score plays still minds it */
	sleep_until(t + 700);
	CHECK_EQ(play("alert"), DC_OK);
	screen(DC_SCREEN_OFF);
	CHECK_EQ(motor(), 0);
	beat_at(t + 1000, 20);
	CHECK_EQ(score_end(), DC_OK);
	screen(DC_SCREEN_ON);
}

/* A critical battery stops the pulse, and nothing wakes for the others; then it goes on in time */
void test_haptics_score_battery(void)
{
	uint32_t t, beats;

	settle();
	t = osal_time_ms() + 10;
	CHECK_EQ(score(t, 3), DC_OK);
	sleep_until(t + 300 + INTO_MS);
	CHECK_EQ(motor(), 1);
	beats = hw.beats;
	battery_level(DC_BATTERY_CRITICAL);
	CHECK_EQ(motor(), 0);
	silent_until(t + 1500);
	CHECK_EQ(hw.beats, beats);
	check_level(DC_BATTERY_CRITICAL);
	battery_level(DC_BATTERY_LOW);
	beat_at(t + 1600, 50);
	battery_level(DC_BATTERY_OK);
	CHECK_EQ(score_end(), DC_OK);
}

static void vibration(bool on)
{
	struct dc_settings_haptics_set a = { .mask = 1u << DC_HAPTICS_ON, .v = { .on = on } };
	struct dc_settings_haptics v;

	CHECK_EQ(dc_call(&dc_settings_haptics_set, &a, sizeof(a), s_ex, on_done, NULL, 1000, NULL),
		 DC_OK);
	CHECK_EQ(osal_sem_wait(s_done, 1000), OSAL_OK);
	CHECK_EQ(s_status, DC_OK);
	system_flush();
	CHECK_EQ(dc_read(&dc_settings_haptics, &v, sizeof(v)), DC_OK);
	CHECK_EQ(v.on, on);
}

/* settings/haptics, the wearer's switch: silent at once and not over, and on again in time. A
 * score that comes meanwhile is taken, and one that ends meanwhile is over */
void test_haptics_score_silenced(void)
{
	uint32_t t, beats;

	settle();
	t = osal_time_ms() + 10;
	CHECK_EQ(score(t, 3), DC_OK);
	sleep_until(t + 300 + INTO_MS);
	CHECK_EQ(motor(), 1);
	beats = hw.beats;
	vibration(false);
	CHECK_EQ(motor(), 0);
	sleep_until(t + 450);
	CHECK_EQ(play("detent"), DC_EBUSY);
	silent_until(t + 1200);
	CHECK_EQ(hw.beats, beats);
	vibration(true);
	beat_at(t + 1300, 35);

	vibration(false);
	t = osal_time_ms();
	CHECK_EQ(score(t, 2), DC_OK);
	silent_until(t + 800);
	vibration(true);
	beat_at(t + 1000, 20);
	vibration(false);
	silent_until(t + 2500);
	beats = hw.beats;
	vibration(true);
	silent_until(t + 4000);
	CHECK_EQ(hw.beats, beats);
	pulse("detent", DETENT_MS);
}

/* No motor to play it on; ending one needs none. One that does not start is left out, no more */
void test_haptics_score_missing(void)
{
	uint32_t t, starts;

	settle();
	s_missing = true;
	starts = hw.starts;
	CHECK_EQ(score(osal_time_ms(), 1), DC_ENOENT);
	CHECK_EQ(score_end(), DC_OK);
	CHECK_EQ(hw.starts, starts);
	s_missing = false;

	t = osal_time_ms() + 10;
	CHECK_EQ(score(t, 1), DC_OK);
	s_fail_starts = 1;
	sleep_until(t + 1);
	CHECK_EQ(hw.starts, starts + 1);
	CHECK_EQ(motor(), 0);
	beat_at(t + 300, 35);
	beat_at(t + 600, 50);
}

/*
 * Last: a stop that fails twice leaves the motor as the driver left it, and no start follows
 * until a restart. The test then switches the output off itself.
 */
void test_haptics_stop_fault(void)
{
	uint32_t t, starts, stops;

	settle();
	stops = hw.stops;
	s_fail_stops = 2;
	t = osal_time_ms();
	CHECK_EQ(play("edge"), DC_OK);
	starts = hw.starts;
	sleep_until(t + EDGE_MS + 1);
	CHECK_EQ(hw.stops, stops + 2);
	CHECK_EQ(motor(), 1);
	sleep_until(t + IV);
	CHECK_EQ(play("detent"), DC_ENOENT);
	osal_sleep_ms(2 * IV);
	CHECK_EQ(play("edge"), DC_ENOENT);
	CHECK_EQ(score(osal_time_ms(), 1), DC_ENOENT);
	CHECK_EQ(hw.starts, starts);
	CHECK_EQ(hw.stops, stops + 2);
	CHECK(!hw.off_system);

	CHECK_EQ(__real_haptics_hw_stop(), 0);
	CHECK_EQ(motor(), 0);
	CHECK_EQ(dc_publish(&dc_power_battery, &s_battery, sizeof(s_battery)), DC_OK);
	system_flush();
}
