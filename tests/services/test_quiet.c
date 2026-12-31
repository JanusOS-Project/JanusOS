// SPDX-License-Identifier: GPL-3.0-only
/*
 * Copyright (c) 2026 Troy Mitchell <me@troy-y.org>
 *
 * The Do Not Disturb service: when it answers, what it publishes and stores, and that it hears of
 * the clock, the zone and the period. What the rules say in each case is tests/quiet/'s.
 *
 * Every quiet/now published is counted by a subscriber above the system work queue. Minutes go by
 * as virtual time does, so an hour is slept through.
 */
#include "harness.h"

#include "quiet/quiet.h"
#include "quiet/rules.h"
#include "storage/storage.h"

#include "datacenter/topics/quiet.h"
#include "datacenter/topics/settings.h"
#include "datacenter/topics/time.h"

#include <string.h>

#define RECORDER_PRIO 5
/* Longer than a load takes */
#define LOAD_MS 200

/* 2026-12-27, a Sunday, at a time in London, whose clock then shows UTC */
#define AT(h, m)  (1798329600u + (h) * 3600u + (m) * 60u)
#define MIN(h, m) ((h) * 60 + (m))
/* 2026-07-01 12:00 UTC, 13:00 in London */
#define JULY_NOON 1782907200u

#define BIT(f) (1u << (f))

static dc_exec_t s_ex;
static uint32_t s_published;
static struct dc_quiet_now s_last;

static void on_now(const struct dc_topic *t, const void *data, void *user)
{
	(void)t;
	(void)user;
	memcpy(&s_last, data, sizeof(s_last));
	s_published++;
}

/* Without a wait: storage is not to run yet */
static void record(void)
{
	osal_workq_t q = osal_workq_create("quiet", STACK_SIZE, RECORDER_PRIO);

	s_ex = q != NULL ? dc_exec_create_workq(q) : NULL;
	CHECK(s_ex != NULL);
	CHECK(dc_subscribe(&dc_quiet_now, s_ex, on_now, NULL) != NULL);
}

static int set(uint8_t choice)
{
	struct dc_quiet_set a = { .choice = choice };

	return test_call(&dc_quiet_set, &a, sizeof(a));
}

static int period(uint32_t mask, uint8_t automatic, uint16_t from, uint16_t to)
{
	struct dc_settings_quiet_set a = {
		.mask = mask, .v = { .automatic = automatic, .from_min = from, .to_min = to }
	};

	return test_call(&dc_settings_quiet_set, &a, sizeof(a));
}

static void clock_set(uint32_t epoch)
{
	struct dc_time_set a = { .epoch = epoch };

	CHECK_EQ(test_call(&dc_time_set, &a, sizeof(a)), DC_OK);
	osal_sleep_ms(10);
}

static void zone(const char *name)
{
	struct dc_settings_time_set a = { .mask = BIT(DC_TIME_ZONE) };

	snprintf(a.v.zone, sizeof(a.v.zone), "%s", name);
	CHECK_EQ(test_call(&dc_settings_time_set, &a, sizeof(a)), DC_OK);
	osal_sleep_ms(10);
}

/* What quiet/now is, and that the last one published is the same */
static void is(int line, uint8_t look, uint8_t day, uint16_t minute)
{
	struct dc_quiet_now now;

	memset(&now, 0xee, sizeof(now));
	if (dc_read(&dc_quiet_now, &now, sizeof(now)) != DC_OK || now.look != look ||
	    now.on != (look == DC_QUIET_ON) || now.day != day || now.minute != minute ||
	    memcmp(&now, &s_last, sizeof(now)) != 0) {
		printf("  FAIL %s:%d: on %u, look %u, day %u, %u:%02u\n", __FILE__, line, now.on,
		       now.look, now.day, now.minute / 60U, now.minute % 60U);
		test_failures++;
	}
}

#define IS(look, day, minute) is(__LINE__, look, day, minute)

static int choices(struct dc_quiet_choices *c)
{
	size_t len = 0;
	int rc;

	memset(c, 0, sizeof(*c));
	rc = dc_query(&dc_quiet_choices, NULL, 0, c, sizeof(*c), &len);
	if (rc == DC_OK)
		CHECK_EQ(len, sizeof(*c));
	return rc;
}

static void defaults(void)
{
	CHECK_EQ(period(BIT(DC_QUIET_AUTOMATIC) | BIT(DC_QUIET_FROM_MIN) | BIT(DC_QUIET_TO_MIN), 0,
			MIN(22, 0), MIN(7, 0)),
		 DC_OK);
}

/* Nothing on, nothing stored that a group before this one left; 14:00, no period */
static void begin(void)
{
	zone("Europe/London");
	clock_set(AT(14, 0));
	defaults();
	CHECK_EQ(set(DC_QUIET_SET_OFF), DC_OK);
	osal_sleep_ms(10);
	CHECK_EQ(sto_kv_flush(), STO_OK);
	IS(DC_QUIET_OFF, DC_QUIET_NEVER, 0);
	s_published = 0;
}

static void minutes(uint32_t n)
{
	osal_sleep_ms(n * 60000);
}

/* The first group of all: storage has not run, so nobody knows whether a night is skipped */
void test_quiet_early(void)
{
	struct dc_quiet_choices c;
	struct dc_quiet_now now;

	record();
	CHECK_EQ(dc_read(&dc_quiet_now, &now, sizeof(now)), DC_ENODATA);
	CHECK_EQ(choices(&c), DC_ENODATA);
	CHECK_EQ(set(DC_QUIET_SET_HOUR), DC_ENODATA);
	CHECK_EQ(dc_read(&dc_quiet_now, &now, sizeof(now)), DC_ENODATA);
}

/* Before the groups that set the clock: nobody has */
void test_quiet_no_clock(void)
{
	struct dc_quiet_choices c;
	struct dc_time_clock clock;
	uint16_t minute;

	/* It was left on (main.c), and nothing else was said before that was known */
	IS(DC_QUIET_ON, DC_QUIET_NEVER, 0);
	CHECK_EQ(s_published, 1);
	CHECK_EQ(set(DC_QUIET_SET_OFF), DC_OK);
	IS(DC_QUIET_OFF, DC_QUIET_NEVER, 0);
	CHECK_EQ(period(BIT(DC_QUIET_AUTOMATIC) | BIT(DC_QUIET_FROM_MIN) | BIT(DC_QUIET_TO_MIN), 1,
			0, MIN(23, 59)),
		 DC_OK);
	osal_sleep_ms(10);
	IS(DC_QUIET_OFF, DC_QUIET_NEVER, 0);
	CHECK_EQ(choices(&c), DC_OK);
	CHECK_EQ(c.count, 3);
	CHECK(c.list[0].choice == DC_QUIET_SET_HOUR && c.list[0].can == 1 &&
	      c.list[0].end.epoch == 0);
	CHECK(c.list[1].choice == DC_QUIET_SET_MORNING && c.list[1].can == 0 &&
	      c.list[1].end.day == DC_QUIET_NEVER);
	CHECK(c.list[2].choice == DC_QUIET_SET_ON && c.list[2].can == 1);
	CHECK_EQ(set(DC_QUIET_SET_MORNING), DC_EINVAL);
	CHECK_EQ(set(DC_QUIET_SET_HOUR), DC_OK);
	CHECK_EQ(dc_read(&dc_time_clock, &clock, sizeof(clock)), DC_OK);
	minute = (uint16_t)((MIN(clock.hour, clock.minute) + 60) % 1440);
	IS(DC_QUIET_ON, minute < 60 ? DC_QUIET_TOMORROW : DC_QUIET_TODAY, minute);
	CHECK_EQ(set(DC_QUIET_SET_OFF), DC_OK);
	/* As it was: the settings' own groups come later */
	defaults();
	CHECK_EQ(sto_kv_flush(), STO_OK);
}

/* The command and the query, and that a change is published once, and before the reply */
void test_quiet_set(void)
{
	struct dc_quiet_choices c;

	begin();
	CHECK_EQ(set(DC_QUIET_SET_HOUR), DC_OK);
	CHECK_EQ(s_published, 1);
	IS(DC_QUIET_ON, DC_QUIET_TODAY, MIN(15, 0));
	/* The same again is no change; what cannot be chosen, and what is no choice, is refused */
	CHECK_EQ(set(DC_QUIET_SET_HOUR), DC_OK);
	CHECK_EQ(set(DC_QUIET_SET_PERIOD), DC_EINVAL);
	CHECK_EQ(set(DC_QUIET_SET_PERIOD + 1), DC_EINVAL);
	CHECK_EQ(s_published, 1);
	CHECK_EQ(set(DC_QUIET_SET_ON), DC_OK);
	IS(DC_QUIET_ON, DC_QUIET_NEVER, 0);
	CHECK_EQ(set(DC_QUIET_SET_OFF), DC_OK);
	IS(DC_QUIET_OFF, DC_QUIET_NEVER, 0);
	CHECK_EQ(s_published, 3);

	CHECK_EQ(choices(&c), DC_OK);
	CHECK_EQ(c.count, 3);
	CHECK(c.list[1].choice == DC_QUIET_SET_MORNING && c.list[1].can == 1 &&
	      c.list[1].end.minute == MIN(9, 0) && c.list[1].end.day == DC_QUIET_TOMORROW &&
	      c.list[1].end.epoch == AT(33, 0));
	CHECK_EQ(period(BIT(DC_QUIET_AUTOMATIC), 1, 0, 0), DC_OK);
	osal_sleep_ms(10);
	IS(DC_QUIET_LATER, DC_QUIET_TODAY, MIN(22, 0));
	CHECK_EQ(choices(&c), DC_OK);
	CHECK_EQ(c.count, 2);
	CHECK(c.list[1].choice == DC_QUIET_SET_PERIOD && c.list[1].end.minute == MIN(7, 0) &&
	      c.list[1].end.day == DC_QUIET_TOMORROW);
}

/* Time goes by: at the minute, published once, stored once, and nothing at any other */
void test_quiet_minutes(void)
{
	uint32_t saves;

	begin();
	clock_set(AT(14, 0) + 30);
	CHECK_EQ(set(DC_QUIET_SET_HOUR), DC_OK);
	CHECK_EQ(sto_kv_flush(), STO_OK);
	saves = be.saves;
	minutes(59);
	IS(DC_QUIET_ON, DC_QUIET_TODAY, MIN(15, 0));
	CHECK_EQ(s_published, 1);
	CHECK_EQ(be.saves, saves);
	/* 29.99 s to the full minute */
	osal_sleep_ms(29900);
	IS(DC_QUIET_ON, DC_QUIET_TODAY, MIN(15, 0));
	osal_sleep_ms(100);
	IS(DC_QUIET_OFF, DC_QUIET_NEVER, 0);
	CHECK_EQ(s_published, 2);
	minutes(5);
	CHECK_EQ(s_published, 2);
	CHECK_EQ(be.saves, saves + 1);
	CHECK(strcmp(be.last_key, "quiet/state") == 0);
}

/* The clock and the zone */
void test_quiet_clock(void)
{
	begin();
	CHECK_EQ(set(DC_QUIET_SET_HOUR), DC_OK);
	minutes(20);
	/* An hour is a length, wherever in the minute the clock is, and is set to */
	clock_set(AT(9, 0));
	IS(DC_QUIET_ON, DC_QUIET_TODAY, MIN(9, 40));
	osal_sleep_ms(15000);
	/* 39:45 are left, to 19:10:35: the nearest full minute */
	clock_set(AT(18, 30) + 50);
	IS(DC_QUIET_ON, DC_QUIET_TODAY, MIN(19, 11));
	zone("UTC+05:45");
	IS(DC_QUIET_ON, DC_QUIET_TODAY, MIN(0, 56));
	zone("Europe/London");
	IS(DC_QUIET_ON, DC_QUIET_TODAY, MIN(19, 11));
	minutes(40);
	IS(DC_QUIET_ON, DC_QUIET_TODAY, MIN(19, 11));
	osal_sleep_ms(10000);
	IS(DC_QUIET_OFF, DC_QUIET_NEVER, 0);

	/* 9:00 is what the clock says, in any zone */
	CHECK_EQ(set(DC_QUIET_SET_MORNING), DC_OK);
	clock_set(AT(20, 0));
	zone("UTC-05:00");
	IS(DC_QUIET_ON, DC_QUIET_TOMORROW, MIN(9, 0));
	zone("Europe/London");
	clock_set(AT(33, 0));
	IS(DC_QUIET_OFF, DC_QUIET_NEVER, 0);
	/* A zone that nobody has is the default one, as for the clock: London, in summer time */
	clock_set(JULY_NOON);
	CHECK_EQ(set(DC_QUIET_SET_HOUR), DC_OK);
	zone("Europe/Atlantis");
	IS(DC_QUIET_ON, DC_QUIET_TODAY, MIN(14, 0));
	zone("Europe/London");
}

static osal_sem_t s_replied;

static void on_reply(int status, const void *result, void *user)
{
	(void)result;
	(void)user;
	CHECK_EQ(status, DC_OK);
	osal_sem_post(s_replied);
}

/* The period, also changed by the phone while the user changes it on the watch */
void test_quiet_period(void)
{
	struct dc_settings_quiet_set from = { .mask = BIT(DC_QUIET_FROM_MIN),
					      .v = { .from_min = MIN(21, 0) } };
	struct dc_settings_quiet_set to = { .mask = BIT(DC_QUIET_TO_MIN),
					    .v = { .to_min = MIN(8, 0) } };
	struct dc_quiet_set off = { .choice = DC_QUIET_SET_OFF };

	begin();
	clock_set(AT(23, 0));
	CHECK_EQ(s_published, 0);
	CHECK_EQ(period(BIT(DC_QUIET_AUTOMATIC), 1, 0, 0), DC_OK);
	osal_sleep_ms(10);
	IS(DC_QUIET_ON, DC_QUIET_TOMORROW, MIN(7, 0));
	CHECK_EQ(set(DC_QUIET_SET_OFF), DC_OK);
	IS(DC_QUIET_LATER, DC_QUIET_TOMORROW, MIN(22, 0));

	/* All three are queued before the first is handled: the skipped night stays skipped */
	s_replied = osal_sem_create(0, 3);
	CHECK_EQ(dc_call(&dc_settings_quiet_set, &from, sizeof(from), s_ex, on_reply, NULL, 1000,
			 NULL),
		 DC_OK);
	CHECK_EQ(dc_call(&dc_quiet_set, &off, sizeof(off), s_ex, on_reply, NULL, 1000, NULL),
		 DC_OK);
	CHECK_EQ(dc_call(&dc_settings_quiet_set, &to, sizeof(to), s_ex, on_reply, NULL, 1000, NULL),
		 DC_OK);
	for (int i = 0; i < 3; i++)
		CHECK_EQ(osal_sem_wait(s_replied, 1000), OSAL_OK);
	osal_sem_delete(s_replied);
	osal_sleep_ms(10);
	IS(DC_QUIET_LATER, DC_QUIET_TOMORROW, MIN(21, 0));
	/* To the end that it has now, and no longer */
	minutes(9 * 60);
	IS(DC_QUIET_LATER, DC_QUIET_TODAY, MIN(21, 0));
	minutes(13 * 60);
	IS(DC_QUIET_ON, DC_QUIET_TOMORROW, MIN(8, 0));
	CHECK_EQ(period(BIT(DC_QUIET_AUTOMATIC), 0, 0, 0), DC_OK);
	osal_sleep_ms(10);
	IS(DC_QUIET_OFF, DC_QUIET_NEVER, 0);
}

static void restart(void)
{
	CHECK_EQ(sto_kv_flush(), STO_OK);
	CHECK_EQ(quiet_reload(), 0);
	osal_sleep_ms(LOAD_MS);
}

/* What is stored, as a start finds it */
void test_quiet_stored(void)
{
	struct quiet_state s = { .manual = QUIET_MANUAL_LENGTH, .until = AT(15, 30) };
	uint32_t saves;

	begin();
	clock_set(AT(23, 0));
	CHECK_EQ(period(BIT(DC_QUIET_AUTOMATIC), 1, 0, 0), DC_OK);
	CHECK_EQ(set(DC_QUIET_SET_OFF), DC_OK);
	restart();
	/* Not on, nor published again */
	IS(DC_QUIET_LATER, DC_QUIET_TOMORROW, MIN(22, 0));
	CHECK_EQ(s_published, 2);
	saves = be.saves;
	restart();
	CHECK_EQ(be.saves, saves);

	/* One that another start left */
	CHECK_EQ(period(BIT(DC_QUIET_AUTOMATIC), 0, 0, 0), DC_OK);
	clock_set(AT(15, 0));
	CHECK_EQ(sto_kv_save("quiet/state", &s, sizeof(s)), STO_OK);
	restart();
	IS(DC_QUIET_ON, DC_QUIET_TODAY, MIN(15, 30));

	/* One that is over, which goes from the storage too */
	s.until = AT(15, 0);
	CHECK_EQ(sto_kv_save("quiet/state", &s, sizeof(s)), STO_OK);
	saves = be.saves;
	restart();
	IS(DC_QUIET_OFF, DC_QUIET_NEVER, 0);
	CHECK_EQ(sto_kv_flush(), STO_OK);
	CHECK_EQ(be.saves, saves + 2);

	/* No state of this firmware's, and one that no firmware makes, which goes there too */
	s.until = AT(15, 30);
	CHECK_EQ(sto_kv_save("quiet/state", &s, sizeof(s) - 1), STO_OK);
	restart();
	IS(DC_QUIET_OFF, DC_QUIET_NEVER, 0);
	s.manual = 77;
	CHECK_EQ(sto_kv_save("quiet/state", &s, sizeof(s)), STO_OK);
	saves = be.saves;
	restart();
	IS(DC_QUIET_OFF, DC_QUIET_NEVER, 0);
	CHECK_EQ(sto_kv_flush(), STO_OK);
	CHECK_EQ(be.saves, saves + 2);

	/* An hour over midnight, with a start on both sides of it, and the clock set after it */
	clock_set(AT(23, 40));
	CHECK_EQ(set(DC_QUIET_SET_HOUR), DC_OK);
	restart();
	IS(DC_QUIET_ON, DC_QUIET_TOMORROW, MIN(0, 40));
	minutes(30);
	restart();
	IS(DC_QUIET_ON, DC_QUIET_TODAY, MIN(0, 40));
	clock_set(AT(24, 20));
	IS(DC_QUIET_ON, DC_QUIET_TODAY, MIN(0, 50));
	restart();
	minutes(29);
	IS(DC_QUIET_ON, DC_QUIET_TODAY, MIN(0, 50));
	minutes(1);
	IS(DC_QUIET_OFF, DC_QUIET_NEVER, 0);
}
