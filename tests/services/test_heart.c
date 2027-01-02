// SPDX-License-Identifier: GPL-3.0-only
/*
 * Copyright (c) 2026 Troy Mitchell <me@troy-y.org>
 *
 * The heart rate on a watch that has the sensor (services/health/heart.c), from the topics and the
 * clock on the one side to the light on the other. The sensor's backend and the pulse are fakes of
 * this file's: a second every second while the light is on, which finds what the test says.
 * test_measure.c has the rules alone.
 *
 * Built with TEST_HEART (testcase.yaml, janus.services.heart*) these are the only groups. In every
 * other scenario the fake says that there is no sensor. With CONFIG_JANUS_HEALTH_HISTORY_SAVE the
 * board starts three times: with an RTC that has no time yet, with one that went on through the
 * restart, and with one that has lost its time.
 */
#include "harness.h"

#include "health/heart_hw.h"
#include "health/sitting.h"
#include "services/services.h"
#include "sim_vbat.h"

#include "datacenter/topics/health.h"
#include "datacenter/topics/power.h"
#include "datacenter/topics/settings.h"
#include "datacenter/topics/system.h"
#include "datacenter/topics/time.h"
#include "janus/drivers/emul_eta4662.h"
#include "janus/drivers/sim_health.h"
#include "osal/zephyr.h"

#include <zephyr/kernel.h>

#include <errno.h>
#include <string.h>

/* ---------------------------------------------------------------- the sensor and the pulse */

bool __wrap_heart_hw_present(void);
int __wrap_heart_hw_start(heart_sink_t sink, void *user);
void __wrap_heart_hw_stop(void);
void __wrap_pulse_begin(void);
struct pulse_rate __wrap_pulse_feed(const struct pulse_second *s);

#ifndef TEST_HEART
bool __wrap_heart_hw_present(void)
{
	return false;
}

int __wrap_heart_hw_start(heart_sink_t sink, void *user)
{
	(void)sink;
	(void)user;
	CHECK(!"started");
	return -ENODEV;
}

void __wrap_heart_hw_stop(void)
{
	CHECK(!"stopped");
}

void __wrap_pulse_begin(void)
{
	CHECK(!"begun");
}

struct pulse_rate __wrap_pulse_feed(const struct pulse_second *s)
{
	(void)s;
	CHECK(!"fed");
	return (struct pulse_rate){ 0 };
}
#else
/* What the next seconds find */
static struct {
	bool bare;
	struct pulse_rate rate;
	/* heart_hw_start() fails with it; and the sensor ends with it after the next second */
	int start_err, end_err;
	/* The next second begins so many ms later than it should; what the pulse takes of each */
	uint32_t gap_ms, work_us;
} s_arm;

/* What was asked of both */
static struct {
	bool on;
	/* Starts that worked and stops that turned a light off; and seconds of light altogether */
	uint32_t starts, stops, seconds;
	/* Of the pulse */
	uint32_t begins, feeds;
	bool wrong_thread;
	heart_sink_t sink;
	void *user;
	uint32_t at_ms;
} s_hw;

static K_THREAD_STACK_DEFINE(s_hw_stack, 4096);
static struct k_work_q s_hw_q;
static struct k_work_delayable s_hw_second;

static void on_hw_second(struct k_work *w)
{
	static struct heart_second s;

	(void)w;
	s = (struct heart_second){ .at_ms = s_hw.at_ms + s_arm.gap_ms, .skin = !s_arm.bare };
	s_arm.gap_ms = 0;
	s_hw.at_ms = s.at_ms + 1000;
	if (s_arm.end_err != 0) {
		int err = s_arm.end_err;

		s_arm.end_err = 0;
		s_hw.on = false;
		s_hw.sink(NULL, err, s_hw.user);
		return;
	}
	s_hw.seconds++;
	k_work_schedule_for_queue(&s_hw_q, &s_hw_second, K_SECONDS(1));
	s_hw.sink(&s, 0, s_hw.user);
}

bool __wrap_heart_hw_present(void)
{
	static bool begun;
	static const struct k_work_queue_config cfg = { .name = "light" };

	if (!begun) {
		begun = true;
		k_work_queue_start(&s_hw_q, s_hw_stack, K_THREAD_STACK_SIZEOF(s_hw_stack),
				   osal_zephyr_prio(CONFIG_JANUS_HEART_PRIO), &cfg);
		k_work_init_delayable(&s_hw_second, on_hw_second);
	}
	return true;
}

int __wrap_heart_hw_start(heart_sink_t sink, void *user)
{
	if (on_thread("system"))
		s_hw.wrong_thread = true;
	if (s_arm.start_err != 0)
		return s_arm.start_err;
	CHECK(!s_hw.on);
	s_hw.on = true;
	s_hw.starts++;
	s_hw.sink = sink;
	s_hw.user = user;
	s_hw.at_ms = osal_time_ms();
	k_work_schedule_for_queue(&s_hw_q, &s_hw_second, K_MSEC(1050));
	return 0;
}

void __wrap_heart_hw_stop(void)
{
	struct k_work_sync sync;

	if (!s_hw.on)
		return;
	(void)k_work_cancel_delayable_sync(&s_hw_second, &sync);
	s_hw.on = false;
	s_hw.stops++;
}

void __wrap_pulse_begin(void)
{
	s_hw.begins++;
}

struct pulse_rate __wrap_pulse_feed(const struct pulse_second *s)
{
	(void)s;
	if (!on_thread("light"))
		s_hw.wrong_thread = true;
	s_hw.feeds++;
	k_busy_wait(s_arm.work_us);
	return s_arm.rate;
}

/* ---------------------------------------------------------------- what the watch does */

#define MINUTE 60000u
/* 2027-03-01 10:00 UTC, which the watch shows as such */
#define T_10H  1803895200u

static void screen(bool lit)
{
	const struct dc_system_screen s = { .state = lit ? DC_SCREEN_ON : DC_SCREEN_OFF };

	CHECK_EQ(dc_publish(&dc_system_screen, &s, sizeof(s)), DC_OK);
}

static int live(bool on)
{
	const struct dc_health_hr_live a = { .on = on };

	return test_call(&dc_health_hr_live, &a, sizeof(a));
}

static void setting(bool on)
{
	const struct dc_settings_heart_set a = { .mask = 1u << DC_HEART_ON, .v.on = on };

	CHECK_EQ(test_call(&dc_settings_heart_set, &a, sizeof(a)), DC_OK);
}

static void saver(bool on)
{
	const struct dc_power_saver_set a = { .mask = 1u << DC_SAVER_ON, .v.on = on };

	CHECK_EQ(test_call(&dc_power_saver_set, &a, sizeof(a)), DC_OK);
}

static void set_clock(uint32_t epoch)
{
	const struct dc_time_set a = { .epoch = epoch };

	CHECK_EQ(test_call(&dc_time_set, &a, sizeof(a)), DC_OK);
}

static void finds(uint8_t bpm, uint8_t confidence)
{
	s_arm.bare = false;
	s_arm.rate = (struct pulse_rate){ .bpm = bpm, .confidence = confidence };
}

static uint8_t state_now(void)
{
	struct dc_health_hr_measure m = { .state = 0xff };

	CHECK_EQ(dc_read(&dc_health_hr_measure, &m, sizeof(m)), DC_OK);
	return m.state;
}

/* ---------------------------------------------------------------- what becomes of a reading */

#define PAGE   3
#define HOUR   3600u
#define DAY    86400u

struct page {
	struct dc_health_history head;
	struct dc_health_hr_bucket b[PAGE];
};

static int read_page(uint32_t from, struct page *p)
{
	size_t len = 0;
	int rc;

	memset(p, 0, sizeof(*p));
	rc = dc_query(&dc_health_hr_history, &from, sizeof(from), p, sizeof(*p), &len);
	if (rc == DC_OK)
		CHECK_EQ(len, sizeof(p->head) + p->head.count * sizeof(p->b[0]));
	return rc;
}

static void check_bucket(const struct dc_health_hr_bucket *b, uint32_t start, uint8_t low,
			 uint8_t high, uint8_t mean, uint8_t rest, uint16_t count)
{
	CHECK_EQ(b->start, start);
	CHECK_EQ(b->low, low);
	CHECK_EQ(b->high, high);
	CHECK_EQ(b->mean, mean);
	CHECK_EQ(b->rest, rest);
	CHECK_EQ(b->count, count);
	CHECK_EQ(b->utc_offset_min, 0);
}

static struct dc_health_hr_day day_now(void)
{
	struct dc_health_hr_day d = { 0 };

	osal_sleep_ms(10);
	CHECK_EQ(dc_read(&dc_health_hr_day, &d, sizeof(d)), DC_OK);
	return d;
}

static void check_day(uint32_t date, uint8_t low, uint8_t high, uint8_t resting, uint8_t before)
{
	struct dc_health_hr_day d = day_now();

	CHECK_EQ(d.day, date);
	CHECK_EQ(d.low, low);
	CHECK_EQ(d.high, high);
	CHECK_EQ(d.resting[0], resting);
	CHECK_EQ(d.resting[1], before);
	for (int i = 2; i < DC_HR_DAYS; i++)
		CHECK_EQ(d.resting[i], 0);
}

/* A page is open for so long, and finds that from its first second on */
static void look(uint8_t bpm, uint8_t confidence, bool moving, uint32_t ms)
{
	finds(bpm, confidence);
	s_arm.rate.moving = moving;
	screen(true);
	CHECK_EQ(live(true), DC_OK);
	osal_sleep_ms(ms);
	CHECK_EQ(live(false), DC_OK);
	screen(false);
	osal_sleep_ms(20);
	CHECK(!s_hw.on);
}

/* The sensor of the steps counts so many more, and is read */
static void walk(uint32_t steps)
{
	static uint32_t count = 8432;

	count += steps;
	sim_health_set(count);
	osal_sleep_ms(CONFIG_JANUS_HEALTH_POLL_S * 1000 + 10);
}

/* Past the minute in which no other reading counts, and with steps of five minutes ago */
#define RESTED (5 * MINUTE + 1000)

/*
 * Twelve quarters with a walk and then a rest, from 60 up. There was no step before the first, so
 * that there are eleven, and the lowest fifth are 61 and 62
 */
static void rest_quarters(uint32_t from)
{
	for (uint32_t i = 0; i < 12; i++) {
		set_clock(from + i * 900);
		walk(5);
		osal_sleep_ms(RESTED);
		look((uint8_t)(60 + i), 90, false, 2000);
	}
}

#define PERIOD_MS (CONFIG_JANUS_HEALTH_HEART_PERIOD_MIN * MINUTE)

#ifndef CONFIG_JANUS_HEALTH_HISTORY_SAVE
/* What was published, on a queue of the tests' own */
static struct {
	uint32_t rates, states;
	struct dc_health_hr hr;
	uint8_t state;
} s_told;

static void on_rate(const struct dc_topic *t, const void *data, void *user)
{
	(void)t;
	(void)user;
	s_told.rates++;
	memcpy(&s_told.hr, data, sizeof(s_told.hr));
	/* Whatever else happens */
	CHECK(s_told.hr.bpm != 0 && s_told.hr.confidence >= 50);
}

static void on_state(const struct dc_topic *t, const void *data, void *user)
{
	(void)t;
	(void)user;
	s_told.states++;
	s_told.state = ((const struct dc_health_hr_measure *)data)->state;
}

/* The watch lies so: a batch of the motion stream at rest */
static void lies(int16_t x)
{
	struct motion_sample s[32];

	for (unsigned i = 0; i < DC_ARRAY_SIZE(s); i++)
		s[i] = (struct motion_sample){ .x = x, .z = 980 };
	sitting_motion(0, s, DC_ARRAY_SIZE(s));
}

/* The next daily measurement is due a period from about now */
static void period_from_now(void)
{
	finds(61, 80);
	screen(true);
	CHECK_EQ(live(true), DC_OK);
	osal_sleep_ms(1500);
	CHECK_EQ(live(false), DC_OK);
	screen(false);
	osal_sleep_ms(100);
	CHECK(!s_hw.on);
	memset(&s_told, 0, sizeof(s_told));
	s_hw.starts = s_hw.stops = s_hw.seconds = 0;
}

/* And nothing holds it back */
static void daily_from_now(void)
{
	screen(false);
	CHECK_EQ(live(false), DC_OK);
	setting(true);
	lies(0);
	osal_sleep_ms(6000);
	period_from_now();
}

/* As the services start: everybody can see that there is a heart rate, and there is none yet */
static void test_boot(void)
{
	osal_workq_t q = osal_workq_create("heart told", STACK_SIZE, RUNNER_PRIO + 1);
	dc_exec_t ex = dc_exec_create_workq(q);
	struct dc_health_hr hr;

	CHECK_EQ(state_now(), DC_HR_IDLE);
	CHECK_EQ(dc_read(&dc_health_hr, &hr, sizeof(hr)), DC_ENODATA);
	CHECK(dc_subscribe(&dc_health_hr, ex, on_rate, NULL) != NULL);
	CHECK(dc_subscribe(&dc_health_hr_measure, ex, on_state, NULL) != NULL);
	/* Nobody has set the clock: no light in hours. Power saving was on as the watch was off */
	osal_sleep_ms(1000);
	saver(false);
	finds(60, 90);
	osal_sleep_ms(30 * MINUTE);
	CHECK_EQ(s_hw.starts, 0);
}

/* The page's: with the lit screen, and not for a moment longer */
static void test_page(void)
{
	uint32_t rates;

	/* The clock is not set: a page gets its heart rate all the same, which has no time. And
	 * the pulse takes as long as it may */
	s_arm.work_us = 10000;
	finds(0, 0);
	CHECK_EQ(live(true), DC_OK);
	osal_sleep_ms(3000);
	CHECK(!s_hw.on);
	screen(true);
	osal_sleep_ms(20);
	CHECK(s_hw.on);
	CHECK_EQ(s_told.state, DC_HR_SEARCHING);
	/* Nothing, and then not sure enough */
	osal_sleep_ms(5000);
	finds(72, 49);
	osal_sleep_ms(5000);
	CHECK_EQ(s_told.rates, 0);
	CHECK_EQ(s_told.state, DC_HR_SEARCHING);
	finds(72, 50);
	osal_sleep_ms(1000);
	CHECK_EQ(s_told.rates, 1);
	CHECK(s_told.hr.bpm == 72 && s_told.hr.confidence == 50 && s_told.hr.at == 0);
	CHECK_EQ(s_told.state, DC_HR_LIVE);
	/* The clock is set: it was measured then, by the clock as it is now */
	osal_sleep_ms(2000);
	set_clock(T_10H + 100);
	osal_sleep_ms(20);
	CHECK_EQ(s_told.hr.bpm, 72);
	CHECK(s_told.hr.at >= T_10H + 97 && s_told.hr.at <= T_10H + 98);

	/* Said twice it is the same light */
	CHECK_EQ(live(true), DC_OK);
	osal_sleep_ms(1000);
	CHECK_EQ(s_hw.starts, 1);
	/* Dark: the light is out before a second has passed, and the page need not say so */
	rates = s_told.rates;
	screen(false);
	osal_sleep_ms(20);
	CHECK(!s_hw.on);
	CHECK_EQ(s_told.state, DC_HR_IDLE);
	osal_sleep_ms(30000);
	CHECK_EQ(s_told.rates, rates);
	screen(true);
	osal_sleep_ms(20);
	CHECK(s_hw.on);
	osal_sleep_ms(3000);
	CHECK_EQ(live(false), DC_OK);
	osal_sleep_ms(20);
	CHECK(!s_hw.on);
	CHECK_EQ(live(false), DC_OK);
	CHECK_EQ(s_hw.starts, 2);
	CHECK_EQ(s_hw.stops, 2);

	/* On and off so fast that the sensor has not begun */
	for (int i = 0; i < 50; i++) {
		screen(i % 2 == 0);
		CHECK_EQ(live(i % 3 != 0), DC_OK);
	}
	screen(false);
	osal_sleep_ms(20);
	CHECK(!s_hw.on);
	CHECK(!s_hw.wrong_thread);
	s_arm.work_us = 0;
}

/* The pulse goes on over seconds that follow one another, and over nothing else */
static void test_stretches(void)
{
	uint32_t begins = s_hw.begins, feeds = s_hw.feeds;

	finds(60, 90);
	screen(true);
	CHECK_EQ(live(true), DC_OK);
	osal_sleep_ms(5500);
	CHECK_EQ(s_hw.begins, begins + 1);
	CHECK_EQ(s_hw.feeds, feeds + 5);
	s_arm.gap_ms = 200;
	osal_sleep_ms(3000);
	CHECK_EQ(s_hw.begins, begins + 2);
	/* Without skin there is nothing to feed */
	s_arm.bare = true;
	feeds = s_hw.feeds;
	osal_sleep_ms(2000);
	CHECK_EQ(s_told.state, DC_HR_SEARCHING);
	osal_sleep_ms(2000);
	CHECK_EQ(s_told.state, DC_HR_NOT_WORN);
	CHECK_EQ(s_hw.feeds, feeds);
	s_arm.bare = false;
	osal_sleep_ms(3000);
	CHECK_EQ(s_told.state, DC_HR_LIVE);
	CHECK_EQ(s_hw.begins, begins + 3);
	screen(false);
	osal_sleep_ms(20);
	screen(true);
	osal_sleep_ms(3000);
	CHECK_EQ(s_hw.begins, begins + 4);
	CHECK_EQ(live(false), DC_OK);
	osal_sleep_ms(20);
}

/* On a table, as long as no accelerometer has told how the watch lies: until somebody uses it */
static void test_blind(void)
{
	struct motion_sample pose;

	CHECK(!sitting_pose(&pose));
	screen(false);
	setting(true);
	period_from_now();
	s_arm.bare = true;
	osal_sleep_ms(6 * PERIOD_MS);
	CHECK_EQ(s_hw.starts, 1);
	CHECK_EQ(s_hw.seconds, 3);
	s_arm.bare = false;
	screen(true);
	osal_sleep_ms(5000);
	screen(false);
	osal_sleep_ms(MINUTE);
	CHECK_EQ(s_hw.starts, 2);
	CHECK_EQ(s_told.rates, 1);
	CHECK(!sitting_pose(&pose));
}

/* Every ten minutes, with the clock's minute, until there is one, for half a minute at most */
static void test_daily(void)
{
	daily_from_now();
	osal_sleep_ms(PERIOD_MS + MINUTE);
	CHECK_EQ(s_hw.starts, 1);
	CHECK_EQ(s_hw.seconds, 1);
	CHECK_EQ(s_told.rates, 1);
	CHECK(!s_hw.on);
	osal_sleep_ms(5 * PERIOD_MS);
	CHECK_EQ(s_hw.starts, 6);
	CHECK_EQ(s_told.rates, 6);
	/* Nobody is sure: no more than 30 s each, and nothing is told */
	daily_from_now();
	finds(90, 49);
	osal_sleep_ms(PERIOD_MS + MINUTE);
	CHECK_EQ(s_hw.starts, 1);
	CHECK(s_hw.seconds >= 27 && s_hw.seconds <= 30);
	CHECK(!s_hw.on);
	CHECK_EQ(s_told.rates, 0);
	CHECK_EQ(s_told.state, DC_HR_IDLE);
	/* Off in the settings */
	daily_from_now();
	setting(false);
	osal_sleep_ms(3 * PERIOD_MS);
	CHECK_EQ(s_hw.starts, 0);
	/* On: the first one with the next minute, as it was due long ago */
	setting(true);
	osal_sleep_ms(MINUTE + 5000);
	CHECK_EQ(s_hw.starts, 1);
	/* A clock that is set, here and there, makes none more often */
	daily_from_now();
	for (int i = 0; i < 40; i++) {
		set_clock(T_10H + (uint32_t)(i * 7919) % 86400);
		osal_sleep_ms(1000);
	}
	CHECK_EQ(s_hw.starts, 0);
}

/* Not on a charger, not while saving power */
static void test_held_back(void)
{
	daily_from_now();
	emul_eta4662_input(SIM_CHARGER, true, EMUL_ETA4662_CHARGING);
	osal_sleep_ms(3 * PERIOD_MS);
	CHECK_EQ(s_hw.starts, 0);
	emul_eta4662_input(SIM_CHARGER, true, EMUL_ETA4662_STOPPED);
	osal_sleep_ms(3 * PERIOD_MS);
	CHECK_EQ(s_hw.starts, 0);
	/* A page on the charger is another matter: somebody asks */
	screen(true);
	CHECK_EQ(live(true), DC_OK);
	osal_sleep_ms(3000);
	CHECK_EQ(s_told.state, DC_HR_LIVE);
	CHECK_EQ(live(false), DC_OK);
	screen(false);
	s_hw.starts = 0;
	osal_sleep_ms(3 * PERIOD_MS);
	CHECK_EQ(s_hw.starts, 0);
	emul_eta4662_input(SIM_CHARGER, false, EMUL_ETA4662_CHARGING);
	osal_sleep_ms(2 * MINUTE);
	CHECK_EQ(s_hw.starts, 1);

	daily_from_now();
	saver(true);
	osal_sleep_ms(3 * PERIOD_MS);
	CHECK_EQ(s_hw.starts, 0);
	saver(false);
	osal_sleep_ms(2 * MINUTE);
	CHECK_EQ(s_hw.starts, 1);

	/* Put on the charger in the middle of one */
	daily_from_now();
	finds(90, 30);
	while (!s_hw.on)
		osal_sleep_ms(100);
	osal_sleep_ms(5000);
	emul_eta4662_input(SIM_CHARGER, true, EMUL_ETA4662_CHARGING);
	osal_sleep_ms(2000);
	CHECK(!s_hw.on);
	emul_eta4662_input(SIM_CHARGER, false, EMUL_ETA4662_CHARGING);
	osal_sleep_ms(2000);
}

/* On a table: three seconds, and no more until it is taken up; and an arm that moves */
static void test_lies(void)
{
	daily_from_now();
	lies(300);
	s_arm.bare = true;
	osal_sleep_ms(PERIOD_MS + MINUTE);
	CHECK_EQ(s_hw.starts, 1);
	CHECK_EQ(s_hw.seconds, 3);
	/* A table that is bumped, by less than an arm turns */
	lies(310);
	osal_sleep_ms(6 * PERIOD_MS);
	CHECK_EQ(s_hw.starts, 1);
	lies(-400);
	s_arm.bare = false;
	osal_sleep_ms(MINUTE + 5000);
	CHECK_EQ(s_hw.starts, 2);
	CHECK_EQ(s_told.rates, 1);

	/* The arm turns every three seconds: five minutes later it is measured all the same */
	daily_from_now();
	for (uint32_t i = 0; i < (PERIOD_MS + 5 * MINUTE) / 3000 - 15; i++) {
		lies(i % 2 ? 300 : -300);
		osal_sleep_ms(3000);
	}
	CHECK_EQ(s_hw.starts, 0);
	for (uint32_t i = 0; i < 2 * MINUTE / 3000; i++) {
		lies(i % 2 ? 300 : -300);
		osal_sleep_ms(3000);
	}
	CHECK_EQ(s_hw.starts, 1);
}

/* A sensor that does not begin, and one that ends */
static void test_fails(void)
{
	daily_from_now();
	s_arm.start_err = -EIO;
	screen(true);
	CHECK_EQ(live(true), DC_OK);
	osal_sleep_ms(100);
	CHECK_EQ(s_told.state, DC_HR_FAILED);
	CHECK_EQ(s_hw.starts, 0);
	s_arm.start_err = 0;
	/* With the next minute it is tried again */
	osal_sleep_ms(MINUTE + 3000);
	CHECK_EQ(s_told.state, DC_HR_LIVE);
	s_arm.end_err = -ETIMEDOUT;
	osal_sleep_ms(1500);
	CHECK_EQ(s_told.state, DC_HR_FAILED);
	CHECK(!s_hw.on);
	/* Or as the page opens again */
	CHECK_EQ(live(false), DC_OK);
	osal_sleep_ms(20);
	CHECK_EQ(s_told.state, DC_HR_IDLE);
	CHECK_EQ(live(true), DC_OK);
	osal_sleep_ms(3000);
	CHECK_EQ(s_told.state, DC_HR_LIVE);
	CHECK_EQ(live(false), DC_OK);
	screen(false);
	osal_sleep_ms(100);

	/* A daily one nobody hears of, as during a recording, and the next a period later */
	daily_from_now();
	s_arm.start_err = -EBUSY;
	osal_sleep_ms(PERIOD_MS + MINUTE);
	CHECK_EQ(s_told.state, DC_HR_IDLE);
	CHECK_EQ(s_hw.starts, 0);
	s_arm.start_err = 0;
	osal_sleep_ms(PERIOD_MS - 2 * MINUTE);
	CHECK_EQ(s_hw.starts, 0);
	osal_sleep_ms(2 * MINUTE);
	CHECK_EQ(s_hw.starts, 1);
}

static uint32_t s_random = 88172645u;

static uint32_t random_below(uint32_t n)
{
	s_random ^= s_random << 13;
	s_random ^= s_random >> 17;
	s_random ^= s_random << 5;
	return s_random % n;
}

/* Whatever happens, and in any order: no light without a reason for it */
static void test_anything(void)
{
	bool page = false, lit = false, on = true, saving = false;
	uint32_t i, shift = 0, dark = 0, daily = 0, since = 0;
	int before = test_failures;

	daily_from_now();
	for (i = 0; i < 10000 && test_failures == before; i++) {
		uint32_t what = random_below(16);

		if (what < 3) {
			lit = random_below(2) != 0;
			screen(lit);
		} else if (what < 6) {
			page = random_below(2) != 0;
			CHECK_EQ(live(page), DC_OK);
		} else if (what == 6) {
			on = random_below(4) != 0;
			setting(on);
		} else if (what == 7) {
			saving = random_below(4) == 0;
			saver(saving);
		} else if (what == 8) {
			finds((uint8_t)(40 + random_below(100)), (uint8_t)random_below(100));
		} else if (what == 9) {
			s_arm.bare = random_below(2) != 0;
		} else if (what == 10) {
			s_arm.end_err = random_below(4) == 0 ? -EIO : 0;
			s_arm.start_err = random_below(4) == 0 ? -EIO : 0;
		} else if (what == 11) {
			/* At times after a while in which nothing happened */
			shift += random_below(2) ? random_below(2 * PERIOD_MS) : 0;
			test_uptime_shift(shift);
			set_clock(T_10H + random_below(1000000));
		} else if (what == 12) {
			lies((int16_t)(random_below(4) * 200));
		} else {
			osal_sleep_ms(random_below(3000));
		}
		osal_sleep_ms(50);
		/* The state says what the light does */
		CHECK_EQ(s_hw.on, s_told.state != DC_HR_IDLE && s_told.state != DC_HR_FAILED);
		CHECK_EQ(s_told.state, state_now());
		if (!s_hw.on) {
			since = 0;
			dark++;
		} else if (!(page && lit)) {
			CHECK(on && !saving);
			since = since != 0 ? since : k_uptime_get_32();
			CHECK(k_uptime_get_32() - since <= 30000);
			daily++;
		} else {
			since = 0;
		}
	}
	printf("  %u events, dark after %u, a daily one under way after %u\n", (unsigned int)i,
	       (unsigned int)dark, (unsigned int)daily);
	CHECK(dark > 1000 && daily > 20);
	CHECK(!s_hw.wrong_thread);
	memset(&s_arm, 0, sizeof(s_arm));
	test_uptime_shift(0);
	saver(false);
	setting(true);
	screen(false);
	CHECK_EQ(live(false), DC_OK);
}

/* 2027-03-21 10:00 UTC: far from what the groups before this one have measured */
#define T_DAY (T_10H + 20 * DAY)

/* Quarters, the day and what was at rest */
static void test_readings(void)
{
	struct page p;

	daily_from_now();
	setting(false);
	set_clock(T_DAY);
	check_day(20270321, 0, 0, 0, 0);
	/* Nobody is sure enough, for as long as they look */
	look(44, 49, false, 2 * MINUTE);
	look(200, 49, false, 2 * MINUTE);
	CHECK_EQ(read_page(T_DAY, &p), DC_OK);
	CHECK_EQ(p.head.count, 0);
	check_day(20270321, 0, 0, 0, 0);
	/* A page that is open counts one a minute, and tells all of them */
	s_told.rates = 0;
	look(70, 50, false, 2 * MINUTE + 5000);
	CHECK(s_told.rates >= 24);
	CHECK_EQ(read_page(T_DAY, &p), DC_OK);
	CHECK_EQ(p.head.count, 1);
	check_bucket(&p.b[0], T_DAY, 70, 70, 70, 70, 3);
	check_day(20270321, 70, 70, 0, 0);
	/* Within the minute it is another look, and no other reading */
	look(75, 90, false, 5000);
	CHECK_EQ(s_told.hr.bpm, 75);
	CHECK_EQ(read_page(T_DAY, &p), DC_OK);
	check_bucket(&p.b[0], T_DAY, 70, 70, 70, 70, 3);

	/* The next quarter: an arm that moves is not at rest, nor is who walked a while ago */
	set_clock(T_DAY + 900);
	osal_sleep_ms(MINUTE);
	look(90, 90, true, 2000);
	walk(10);
	osal_sleep_ms(4 * MINUTE);
	look(120, 90, false, 2000);
	osal_sleep_ms(MINUTE);
	look(63, 90, false, 2000);
	CHECK_EQ(read_page(T_DAY + 900, &p), DC_OK);
	CHECK_EQ(p.head.count, 1);
	check_bucket(&p.b[0], T_DAY + 900, 63, 120, 91, 63, 3);
	check_day(20270321, 63, 120, 0, 0);
	CHECK_EQ(p.head.next, T_DAY + 900);
	CHECK(p.head.covered_until > T_DAY + 900 + 360);

	/* The clock goes back a little and again and again: the quarter stays what it was */
	for (int i = 0; i < 5; i++) {
		set_clock(T_DAY + 900 + 3);
		set_clock(T_DAY + 900 - 3);
		set_clock(T_DAY + 900 + 400);
	}
	CHECK_EQ(read_page(T_DAY - DAY, &p), DC_OK);
	CHECK_EQ(p.head.count, 1);
	check_bucket(&p.b[0], T_DAY, 63, 120, 81, 68, 6);
	/* An hour back what was there is gone, and the day's highest with it */
	set_clock(T_DAY - HOUR);
	CHECK_EQ(read_page(T_DAY - DAY, &p), DC_OK);
	CHECK_EQ(p.head.count, 0);
	check_day(20270321, 0, 0, 0, 0);

	/* Page by page, by the rules of health/history */
	for (uint32_t i = 0; i < 5; i++) {
		set_clock(T_DAY + i * 900);
		osal_sleep_ms(MINUTE);
		look((uint8_t)(80 + i), 90, false, 2000);
	}
	CHECK_EQ(read_page(T_DAY, &p), DC_OK);
	CHECK(p.head.count == PAGE && p.head.more == 1 && p.head.id != 0);
	CHECK(p.head.next == T_DAY + 2700 && p.head.covered_until == p.head.next);
	CHECK_EQ(read_page(p.head.next, &p), DC_OK);
	CHECK(p.head.count == 2 && p.head.more == 0);
	CHECK_EQ(p.b[1].mean, 84);

	/* Midnight, with a page that stays open over it */
	set_clock(T_DAY + 14 * HOUR - 90);
	osal_sleep_ms(MINUTE);
	look(66, 90, false, 29000);
	check_day(20270321, 66, 84, 0, 0);
	osal_sleep_ms(3000);
	check_day(20270322, 0, 0, 0, 0);
	osal_sleep_ms(MINUTE);
	look(67, 90, false, 2000);
	check_day(20270322, 67, 67, 0, 0);
}

/* The resting rate of a day, which is there the day after too */
static void test_resting(void)
{
	setting(false);
	set_clock(T_DAY + 4 * DAY);
	rest_quarters(T_DAY + 4 * DAY);
	check_day(20270325, 60, 71, 62, 0);
	set_clock(T_DAY + 5 * DAY);
	check_day(20270326, 0, 0, 0, 62);
	/* Set back to that day, it is that day's again */
	set_clock(T_DAY + 4 * DAY + 4 * HOUR);
	check_day(20270325, 60, 71, 62, 0);
	setting(true);
}

/* The system restarts while it measures: the light goes out, and stays out */
static void test_stopping(void)
{
	finds(60, 90);
	screen(true);
	CHECK_EQ(live(true), DC_OK);
	osal_sleep_ms(2000);
	CHECK(s_hw.on);
	services_stopping();
	CHECK(!s_hw.on);
	osal_sleep_ms(3 * PERIOD_MS);
	CHECK_EQ(live(true), DC_OK);
	osal_sleep_ms(1000);
	CHECK(!s_hw.on);
	CHECK_EQ(s_told.state, DC_HR_IDLE);
}

#else /* CONFIG_JANUS_HEALTH_HISTORY_SAVE */
#define SAVE_MS (CONFIG_JANUS_HEALTH_HISTORY_SAVE_H * HOUR * 1000)

/* Nobody has set the clock: what is measured is kept aside until somebody does */
static void test_first_start(void)
{
	struct dc_health_hr_day d;
	struct page p;

	osal_sleep_ms(6 * MINUTE);
	setting(false);
	saver(false);
	look(58, 90, false, 2000);
	CHECK_EQ(read_page(0, &p), DC_ENODATA);
	osal_sleep_ms(10);
	CHECK_EQ(dc_read(&dc_health_hr_day, &d, sizeof(d)), DC_ENODATA);
	set_clock(T_10H + 600);
	CHECK_EQ(read_page(0, &p), DC_OK);
	CHECK_EQ(p.head.count, 1);
	check_bucket(&p.b[0], T_10H, 58, 58, 58, 58, 1);
	check_day(20270301, 58, 58, 0, 0);
}

/* Stored with the steps, and never for themselves until the watch restarts */
static void test_saves(void)
{
	uint32_t appends;

	osal_sleep_ms(SAVE_MS + MINUTE);
	CHECK_EQ(test_activity_appends(), 1);
	for (int i = 0; i < 10; i++) {
		look((uint8_t)(70 + i), 90, false, 2000);
		osal_sleep_ms(SAVE_MS / 4);
	}
	CHECK_EQ(test_activity_appends(), 1);
	walk(3);
	osal_sleep_ms(SAVE_MS + MINUTE);
	CHECK_EQ(test_activity_appends(), 2);

	/* A new day: its resting rate has to outlive the restart */
	set_clock(T_10H + DAY);
	rest_quarters(T_10H + DAY);
	check_day(20270302, 60, 71, 62, 0);
	services_stopping();
	appends = test_activity_appends();
	services_stopping();
	CHECK_EQ(test_activity_appends(), appends);
}

static void test_restart(void)
{
	struct dc_health_hr hr;

	CHECK_EQ(dc_read(&dc_health_hr, &hr, sizeof(hr)), DC_OK);
	/* It is 23:59 when it is back */
	test_activity_restart(T_10H + DAY + 14 * HOUR - MINUTE / 1000);
}

/* All of it is there again, and what was measured last is not told as if it was now */
static void test_back(void)
{
	struct dc_health_hr hr;
	struct page p;

	osal_sleep_ms(500);
	CHECK_EQ(state_now(), DC_HR_IDLE);
	CHECK_EQ(dc_read(&dc_health_hr, &hr, sizeof(hr)), DC_ENODATA);
	check_day(20270302, 60, 71, 62, 0);
	CHECK_EQ(read_page(T_10H, &p), DC_OK);
	check_bucket(&p.b[0], T_10H, 58, 58, 58, 58, 1);
	CHECK_EQ(read_page(T_10H + DAY, &p), DC_OK);
	CHECK(p.head.count == PAGE && p.head.more == 1);
	check_bucket(&p.b[0], T_10H + DAY, 60, 60, 60, 60, 1);
	check_bucket(&p.b[2], T_10H + DAY + 1800, 62, 62, 62, 62, 1);
	/* Midnight */
	osal_sleep_ms(MINUTE);
	check_day(20270303, 0, 0, 0, 62);
	CHECK(!s_hw.on);
	test_activity_restart(0);
}

/* An empty battery: the clock starts far behind, and nothing is lost for that */
static void test_time_lost(void)
{
	struct page p;

	osal_sleep_ms(MINUTE);
	saver(false);
	look(88, 90, false, 2000);
	CHECK_EQ(read_page(0, &p), DC_ENODATA);
	set_clock(T_10H + 2 * DAY);
	check_day(20270303, 88, 88, 0, 62);
	CHECK_EQ(read_page(T_10H + DAY + DAY / 2, &p), DC_OK);
	CHECK_EQ(p.head.count, 1);
	CHECK_EQ(p.b[0].mean, 88);
	test_activity_over();
}
#endif /* CONFIG_JANUS_HEALTH_HISTORY_SAVE */

void test_heart(void (*run)(const char *name, void (*fn)(void)))
{
#ifdef CONFIG_JANUS_HEALTH_HISTORY_SAVE
	uint32_t start = test_activity_start();

	if (start == 1) {
		run("heart: before the clock is set", test_first_start);
		run("heart: stored", test_saves);
		run("heart: restart", test_restart);
	} else if (start == 2) {
		run("heart: all is back", test_back);
	} else {
		run("heart: the clock lost its time", test_time_lost);
	}
#else
	run("heart: boot", test_boot);
	run("heart: the page", test_page);
	run("heart: stretches of the pulse", test_stretches);
	run("heart: no accelerometer yet", test_blind);
	run("heart: every ten minutes", test_daily);
	run("heart: charger and power saving", test_held_back);
	run("heart: off the arm, and moving", test_lies);
	run("heart: a sensor that fails", test_fails);
	run("heart: readings", test_readings);
	run("heart: the resting rate", test_resting);
	run("heart: anything", test_anything);
	run("heart: a restart", test_stopping);
#endif
}
#endif /* TEST_HEART */
