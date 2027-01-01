// SPDX-License-Identifier: GPL-3.0-only
/*
 * Copyright (c) 2026 Troy Mitchell <me@troy-y.org>
 *
 * The reminder to get up (docs/architecture/alerts.md): its rules by table, with made-up minutes,
 * and the service with a made-up movement and the simulator's sensor on the tests' clock.
 */
#include "harness.h"

#include "health/sit.h"
#include "health/sitting.h"
#include "sim_vbat.h"

#include "datacenter/topics/health.h"
#include "datacenter/topics/time.h"
#include "janus/drivers/emul_eta4662.h"
#include "janus/drivers/sim_health.h"

#include <string.h>

/* ---------------------------------------------------------------- the rules */

enum {
	END,
	LOOK, /* so many looks, each after ms, with walked_ms of walking and the flags */
	CLOCK, /* the time of the first look, 10:00 without: hours and minutes as 930 */
	FROM, /* the period, from 9:00 until 21:00 without */
	TO,
	ON, /* the switch, 0 or 1 */
	INTERVAL, /* another interval, 60 minutes without */
	JUMP, /* somebody sets the clock, so many minutes on */
};

enum {
	STILL = 1,
	CHARGER = 2,
	UNSET = 4,
};

struct op {
	uint8_t what;
	int16_t n;
	uint32_t ms, walked_ms;
	uint8_t flags;
};

#define MINUTE 60000u
/* The most in one scene */
#define OPS 8
/* Looks after so many ms each, with so much walking in each; and what is no look */
#define LOOKS(count, each, walked) \
	{ .what = LOOK, .n = (count), .ms = (each), .walked_ms = (walked) }
#define SET(it, to)	 { .what = (it), .n = (to) }
#define PERIOD(from, to) SET(FROM, from), SET(TO, to)
/* Minutes on the arm without a walk, with one of so many ms in each, and other ones */
#define SIT(count)	    LOOKS(count, MINUTE, 0)
#define WALK(count, walked) LOOKS(count, MINUTE, walked)
#define MINUTES(count, is)  { .what = LOOK, .n = (count), .ms = MINUTE, .flags = (is) }
/* One look that comes after so many minutes */
#define LATE(minutes) LOOKS(1, (minutes) * MINUTE, 0)

struct scene {
	/* What it is, and the reminders that come, as "minutes@time" */
	const char *name, *told;
	struct op ops[OPS];
};

#define SCENE(title, reminders, ...)                                         \
	{                                                                    \
		.name = (title), .told = (reminders), .ops = { __VA_ARGS__ } \
	}

static const struct scene scenes[] = {
	SCENE("each interval", "60@11:00 120@12:00", SIT(130)),
	SCENE("a minute of walking", "60@11:31", SIT(30), WALK(1, 60000), SIT(60)),
	SCENE("59 s of it", "60@11:00", SIT(30), WALK(1, 59999), SIT(60)),
	SCENE("over three minutes", "60@11:33", SIT(30), WALK(3, 20000), SIT(60)),
	SCENE("over four minutes", "60@11:00", SIT(30), WALK(8, 19999), SIT(60)),
	SCENE("with a rest", "60@11:33", SIT(30), WALK(1, 30000), SIT(1), WALK(1, 30000), SIT(60)),
	SCENE("with a longer rest", "60@11:00", SIT(30), WALK(1, 30000), SIT(2), WALK(1, 30000),
	      SIT(40)),
	/* What made the count begin again does not do so a second time */
	SCENE("one walk counts once", "60@11:31", SIT(30), WALK(1, 60000), WALK(1, 5000), SIT(60)),
	SCENE("a walk as the time is up", "60@12:00", SIT(59), WALK(1, 60000), SIT(60)),
	SCENE("9 minutes on a table", "60@11:00", SIT(30), MINUTES(9, STILL), SIT(30)),
	SCENE("10 minutes on a table", "60@11:41", SIT(30), MINUTES(10, STILL), SIT(61)),
	SCENE("twice on a table", "60@11:00", SIT(30), MINUTES(9, STILL), SIT(1), MINUTES(9, STILL),
	      SIT(20)),
	SCENE("a day on a table", "", SET(CLOCK, 800), MINUTES(900, STILL)),
	SCENE("on a charger", "60@11:32", SIT(30), MINUTES(1, CHARGER), SIT(61)),
	SCENE("all day on a charger", "", SET(CLOCK, 800), MINUTES(900, CHARGER)),
	SCENE("clock not set", "60@14:21", MINUTES(200, UNSET), SIT(61)),
	SCENE("the period begins", "60@10:00", SET(CLOCK, 730), SIT(160)),
	SCENE("the last minute of the period", "60@20:59", SET(CLOCK, 1959), SIT(120)),
	SCENE("the period is over", "", SET(CLOCK, 2000), SIT(200)),
	SCENE("over midnight", "60@23:00 120@00:00", PERIOD(2200, 100), SET(CLOCK, 2130), SIT(300)),
	SCENE("over midnight until its last minute", "60@23:00 120@00:00 180@01:00",
	      PERIOD(2200, 101), SET(CLOCK, 2130), SIT(300)),
	SCENE("the next day's period", "60@10:00 60@10:00", PERIOD(900, 1030), SET(CLOCK, 900),
	      SIT(1440 + 61)),
	/* No look falls into the 5 minutes between two periods */
	SCENE("a period that is missed", "60@10:05", PERIOD(900, 855), SET(CLOCK, 830), SIT(20),
	      LATE(15), SIT(60)),
	SCENE("off and on", "60@11:31", SIT(30), SET(ON, 0), SET(ON, 1), SIT(61)),
	SCENE("off", "", SIT(30), SET(ON, 0), SIT(200)),
	SCENE("shorter, and over by now", "41@10:41 71@11:11", SIT(40), SET(INTERVAL, 30), SIT(35)),
	SCENE("shorter, and not over yet", "30@10:30", SIT(20), SET(INTERVAL, 30), SIT(20)),
	SCENE("longer", "60@11:00 150@12:30", SIT(70), SET(INTERVAL, 90), SIT(90)),
	SCENE("minutes that are late", "60@11:00", SIT(30), LATE(7), SIT(30)),
	SCENE("the time is up in a late one", "75@11:15 135@12:15", SIT(55), LATE(20), SIT(60)),
	SCENE("a look twice in a minute", "60@11:00", SIT(30), LOOKS(50, 0, 0), SIT(30)),
	SCENE("looks at no full minute", "60@11:00", LOOKS(90, 40000, 0)),
	SCENE("the first a little early", "60@10:59", LOOKS(1, 59990, 0), SIT(60)),
	SCENE("looks a little late", "60@11:00", LOOKS(20, 60900, 0), SIT(45)),
	SCENE("walking over a look that is early", "60@11:30", SIT(30), LOOKS(2, 25000, 30000),
	      SIT(61)),
	SCENE("the clock set on", "60@14:20", SIT(30), SET(JUMP, 200), SIT(30)),
	SCENE("the clock set back", "60@11:40", SET(CLOCK, 1400), SIT(30), SET(JUMP, -200),
	      SIT(30)),
	SCENE("the clock set back out of the period", "60@10:00", SIT(30), SET(JUMP, -100),
	      SIT(75)),
};

static uint16_t minutes_of(uint16_t time)
{
	return time / 100 * 60 + time % 100;
}

static void play(const struct scene *sc)
{
	struct sit sit = { 0 };
	struct dc_settings_sit set = {
		.on = 1,
		.interval_min = 60,
		.from_min = minutes_of(900),
		.to_min = minutes_of(2100),
	};
	int64_t clock_ms = (int64_t)minutes_of(1000) * MINUTE;
	bool begun = false;
	char told[128] = "";
	size_t len = 0;

	sit_set(&sit, &set);
	for (const struct op *op = sc->ops; op < sc->ops + OPS && op->what != END; op++) {
		if (op->what == CLOCK)
			clock_ms = (int64_t)minutes_of((uint16_t)op->n) * MINUTE;
		else if (op->what == FROM)
			set.from_min = minutes_of((uint16_t)op->n);
		else if (op->what == TO)
			set.to_min = minutes_of((uint16_t)op->n);
		else if (op->what == ON)
			set.on = (uint8_t)op->n;
		else if (op->what == INTERVAL)
			set.interval_min = (uint16_t)op->n;
		else if (op->what == JUMP)
			clock_ms += op->n * (int64_t)MINUTE;
		if (op->what != LOOK) {
			sit_set(&sit, &set);
			continue;
		}
		/* Before the first minute that counts there is the look it begins with, half a
		 * minute off the one before it */
		for (int i = begun ? 0 : -1; i < op->n; i++, begun = true) {
			struct sit_minute m = {
				.ms = i < 0 ? 5 * MINUTE + MINUTE / 2 : op->ms,
				.walked_ms = i < 0 ? 0 : op->walked_ms,
				.clock_set = !(op->flags & UNSET),
				.still = (op->flags & STILL) != 0,
				.charging = (op->flags & CHARGER) != 0,
			};
			uint16_t minutes;

			clock_ms += i < 0 ? 0 : op->ms;
			m.minute = (uint16_t)(clock_ms / MINUTE % 1440);
			minutes = sit_look(&sit, &m);
			if (minutes != 0 && len < sizeof(told))
				len += (size_t)snprintf(told + len, sizeof(told) - len,
							"%s%u@%02u:%02u", len ? " " : "", minutes,
							m.minute / 60u, m.minute % 60u);
		}
	}
	if (strcmp(told, sc->told) != 0) {
		printf("%s: \"%s\", not \"%s\"\n", sc->name, told, sc->told);
		CHECK(false);
	}
}

void test_sit_rules(void)
{
	for (size_t i = 0; i < DC_ARRAY_SIZE(scenes); i++)
		play(&scenes[i]);
}

/* ---------------------------------------------------------------- the service */

#ifndef TEST_NO_HEALTH_SENSOR

#define POLL_MS (CONFIG_JANUS_HEALTH_POLL_S * 1000)
/* 2027-02-01 10:00 UTC, which London shows as 10:00 too, a time after the other groups' */
#define T_10H 1801476000u

/* The reminders: the minutes they said, and the time by the uptime */
static struct {
	uint16_t minutes;
	uint32_t at;
} s_told[8];
static unsigned int s_tells;

static void on_sat(const struct dc_topic *t, const void *data, void *user)
{
	(void)t;
	(void)user;
	if (s_tells < DC_ARRAY_SIZE(s_told)) {
		s_told[s_tells].minutes = ((const struct dc_health_sat *)data)->minutes;
		s_told[s_tells].at = osal_time_ms();
	}
	s_tells++;
}

/* On or off, an hour from 9:00 until 21:00 */
static void switch_to(bool on)
{
	const struct dc_settings_sit_set a = {
		.mask = 1u << DC_SIT_ON | 1u << DC_SIT_INTERVAL_MIN | 1u << DC_SIT_FROM_MIN |
			1u << DC_SIT_TO_MIN,
		.v = { .on = on, .interval_min = 60, .from_min = 540, .to_min = 1260 },
	};

	CHECK_EQ(test_call(&dc_settings_sit_set, &a, sizeof(a)), DC_OK);
}

static void set_clock(uint32_t epoch)
{
	const struct dc_time_set a = { .epoch = epoch };

	CHECK_EQ(test_call(&dc_time_set, &a, sizeof(a)), DC_OK);
}

/* From here on nothing is counted, and it is a second past 10:00: the uptime then */
static uint32_t begin_again(void)
{
	switch_to(false);
	osal_sleep_ms(10);
	switch_to(true);
	set_clock(T_10H);
	osal_sleep_ms(1000);
	s_tells = 0;
	return osal_time_ms();
}

/* A batch of the motion stream: the watch lies so, and there was so much walking */
static void motion(uint32_t walked_ms, int16_t x, int16_t z)
{
	static int16_t knock = 700;
	struct motion_sample s[32];

	for (unsigned int i = 0; i < DC_ARRAY_SIZE(s); i++)
		s[i] = (struct motion_sample){ .x = x, .z = z };
	/* A knock as the batch begins, from either side in turn, over by its last half second */
	knock = (int16_t)-knock;
	s[0].x = knock;
	sitting_motion(walked_ms, s, DC_ARRAY_SIZE(s));
}

/* So many minutes on an arm that does not walk, and turns a degree and a half in each */
static void worn(uint32_t n)
{
	static int16_t x = 100;

	for (uint32_t i = 0; i < n; i++) {
		x = x == 100 ? 125 : 100;
		motion(0, x, 990);
		osal_sleep_ms(MINUTE);
	}
}

/* There was one reminder, in the time/clock that began minute at, or none with 0 */
static void check_told(uint32_t start, uint32_t at, uint16_t minutes)
{
	CHECK_EQ(s_tells, at != 0 ? 1 : 0);
	if (at != 0 && s_tells == 1) {
		CHECK_EQ(s_told[0].minutes, minutes);
		/* start is a second into its minute */
		CHECK_EQ((s_told[0].at - start + 2000) / MINUTE, at);
	}
	s_tells = 0;
}

/* A sensor that counts steps, as the simulator's: they are the walk, and it is never still */
void test_sitting_steps(void)
{
	osal_workq_t q = osal_workq_create("sat", STACK_SIZE, RUNNER_PRIO + 1);
	uint32_t start, count = 200000;

	CHECK(dc_subscribe(&dc_health_sat, dc_exec_create_workq(q), on_sat, NULL) != NULL);
	sim_health_set(72, count, true);
	osal_sleep_ms(POLL_MS);
	/* Nobody has touched the switch: a new watch, and one with an update, say nothing */
	set_clock(T_10H);
	osal_sleep_ms(3 * 60 * MINUTE);
	check_told(0, 0, 0);
	start = begin_again();
	osal_sleep_ms(61 * MINUTE);
	check_told(start, 60, 60);
	/* Up for 70 s, of which the 63rd minute has the last, and it takes an hour from there */
	osal_sleep_ms(MINUTE / 2);
	for (int i = 0; i < 14; i++) {
		count += 9;
		sim_health_set(72, count, true);
		osal_sleep_ms(POLL_MS);
	}
	osal_sleep_ms(60 * MINUTE);
	check_told(start, 0, 0);
	osal_sleep_ms(MINUTE);
	check_told(start, 63 + 60, 60);
	/* Steps that come all at once are no minute of walking, however many they are */
	sim_health_set(72, count + 5000, true);
	osal_sleep_ms(60 * MINUTE);
	check_told(start, 63 + 120, 120);
}

/* The motion stream says how the watch lies: on a table it is given up, and not on an arm */
void test_sitting_still(void)
{
	uint32_t start;

	/* An arm, and at rest for 9 minutes */
	motion(0, 100, 990);
	start = begin_again();
	worn(41);
	osal_sleep_ms(8 * MINUTE);
	worn(12);
	check_told(start, 60, 60);

	/* On a table, with a knock now and then that leaves it where it is */
	motion(0, 0, 1000);
	start = begin_again();
	for (int i = 0; i < 20; i++) {
		motion(0, (int16_t)(i % 3), (int16_t)(1000 - i % 2));
		osal_sleep_ms(5 * MINUTE);
	}
	check_told(start, 0, 0);
	/* Back on the arm after 100 minutes, which the next minute sees */
	worn(62);
	check_told(start, 101 + 60, 60);

	/* A minute of walking, in batches */
	start = begin_again();
	worn(5);
	for (int i = 0; i < 6; i++)
		motion(10000, 400, (int16_t)(100 * i));
	worn(62);
	check_told(start, 6 + 60, 60);
}

/* On a charger, even one that has stopped charging, and with the uptime at its wrap */
void test_sitting_charger(void)
{
	uint32_t start;

	start = begin_again();
	worn(30);
	emul_eta4662_input(SIM_CHARGER, true, EMUL_ETA4662_STOPPED);
	worn(2);
	emul_eta4662_input(SIM_CHARGER, false, EMUL_ETA4662_CHARGING);
	worn(62);
	check_told(start, 33 + 60, 60);

	/* The shift is a look after weeks, in which the watch must have moved */
	test_uptime_shift(0u - osal_time_ms() - 20 * MINUTE);
	motion(0, 400, 900);
	start = begin_again();
	worn(61);
	CHECK(osal_time_ms() < start);
	check_told(start, 60, 60);
	test_uptime_shift(0);
	set_clock(T_10H);
	/* The groups after this one hear nothing of it */
	switch_to(false);
}

#endif /* TEST_NO_HEALTH_SENSOR */
