// SPDX-License-Identifier: GPL-3.0-only
/*
 * Copyright (c) 2026 Troy Mitchell <me@troy-y.org>
 *
 * The day's steps and their history as the firmware has them: the simulator's sensor, the time
 * service on the tests' clock, health/steps and health/history. test_history.c has the
 * rules for the buckets alone.
 *
 * With CONFIG_JANUS_HEALTH_HISTORY_SAVE these are the only groups, and the board starts five times
 * (testcase.yaml, janus.services.history): with an RTC that has no time yet; with one that went on
 * through the restart; with one that has lost its time and a flash without the history's end; with
 * a clock that was set back while the watch was off; and with a /user that cannot be mounted.
 */
#include "harness.h"

#include "services/services.h"
#include "storage/log_backend.h"
#include "storage/storage.h"

#include "datacenter/topics/health.h"
#include "datacenter/topics/settings.h"
#include "datacenter/topics/system.h"
#include "datacenter/topics/time.h"
#include "health/activity.h"
#include "janus/drivers/sim_health.h"

#include <zephyr/kernel.h>

#include <string.h>

#define POLL_MS (CONFIG_JANUS_HEALTH_POLL_S * 1000)
/* What the board's sensor has counted as it powers on */
#define PRESET 8432u
/* 2027-01-05 10:00 UTC, which London shows as 10:00 too, a time after the other groups' */
#define T_10H 1799143200u
#define HOUR  3600u
#define DAY   86400u

#define PAGE 4

struct page {
	struct dc_health_history head;
	struct dc_health_bucket b[PAGE];
};

static int read_page(uint32_t from, struct page *p)
{
	size_t len = 0;
	int rc;

	memset(p, 0, sizeof(*p));
	rc = dc_query(&dc_health_history, &from, sizeof(from), p, sizeof(*p), &len);
	if (rc == DC_OK)
		CHECK_EQ(len, sizeof(p->head) + p->head.count * sizeof(p->b[0]));
	return rc;
}

static struct dc_health_steps steps_now(void)
{
	struct dc_health_steps s = { 0 };

	CHECK_EQ(dc_read(&dc_health_steps, &s, sizeof(s)), DC_OK);
	return s;
}

/* Walk: the sensor counts so many more, and the service reads it */
static uint32_t s_count = PRESET;

static void walk(uint32_t steps)
{
	s_count += steps;
	sim_health_set(s_count);
	osal_sleep_ms(POLL_MS);
}

static void set_clock(uint32_t epoch)
{
	const struct dc_time_set a = { .epoch = epoch };

	CHECK_EQ(test_call(&dc_time_set, &a, sizeof(a)), DC_OK);
}

static void set_zone(const char *zone)
{
	struct dc_settings_time_set a = { .mask = 1u << DC_TIME_ZONE };

	snprintf(a.v.zone, sizeof(a.v.zone), "%s", zone);
	CHECK_EQ(test_call(&dc_settings_time_set, &a, sizeof(a)), DC_OK);
}

static void check_page(const struct page *p, uint16_t i, uint32_t start, uint32_t steps, int offset)
{
	CHECK(i < p->head.count);
	CHECK_EQ(p->b[i].start, start);
	CHECK_EQ(p->b[i].steps, steps);
	CHECK_EQ(p->b[i].utc_offset_min, offset);
}

/* The goal is a setting, and health/steps has it at once */
void test_activity_goal(void)
{
	struct dc_settings_health_set a = {
		.mask = 1u << DC_HEALTH_STEP_GOAL,
		.v.step_goal = 6500,
	};
	uint32_t steps = steps_now().steps;

	CHECK_EQ(test_call(&dc_settings_health_set, &a, sizeof(a)), DC_OK);
	osal_sleep_ms(10);
	CHECK_EQ(steps_now().goal, 6500);
	CHECK_EQ(steps_now().steps, steps);
	a.v.step_goal = DC_STEP_GOAL_MIN - 1;
	CHECK_EQ(test_call(&dc_settings_health_set, &a, sizeof(a)), DC_EINVAL);
	a.v.step_goal = DC_STEP_GOAL_MAX + 1;
	CHECK_EQ(test_call(&dc_settings_health_set, &a, sizeof(a)), DC_EINVAL);
	CHECK_EQ(steps_now().goal, 6500);
	a.v.step_goal = CONFIG_JANUS_HEALTH_STEP_GOAL;
	CHECK_EQ(test_call(&dc_settings_health_set, &a, sizeof(a)), DC_OK);
	osal_sleep_ms(10);
	CHECK_EQ(steps_now().goal, CONFIG_JANUS_HEALTH_STEP_GOAL);
}

/* From one day into the next, page by page, and back */
void test_activity_history(void)
{
	struct page p;
	uint32_t id, today;

	/* test_health.c's last word */
	s_count = 9000;
	set_zone("Europe/London");
	set_clock(T_10H + 10);
	/* The next day of the watch, whatever was counted before */
	osal_sleep_ms(POLL_MS);
	CHECK_EQ(steps_now().steps, 0);
	walk(100);
	CHECK_EQ(read_page(T_10H, &p), DC_OK);
	id = p.head.id;
	CHECK(id != 0);
	CHECK_EQ(p.head.count, 1);
	CHECK_EQ(p.head.more, 0);
	check_page(&p, 0, T_10H, 100, 0);
	/* The bucket that counts comes again, complete up to now */
	CHECK_EQ(p.head.next, T_10H);
	CHECK(p.head.covered_until >= T_10H + 15 && p.head.covered_until <= T_10H + 25);
	walk(20);
	CHECK_EQ(read_page(p.head.next, &p), DC_OK);
	check_page(&p, 0, T_10H, 120, 0);
	CHECK_EQ(steps_now().steps, 120);

	/* Six quarters more, four to a page */
	for (uint32_t i = 1; i <= 6; i++) {
		set_clock(T_10H + i * 900);
		walk(i);
	}
	CHECK_EQ(read_page(T_10H, &p), DC_OK);
	CHECK_EQ(p.head.count, PAGE);
	CHECK_EQ(p.head.more, 1);
	CHECK_EQ(p.head.next, T_10H + PAGE * 900);
	CHECK_EQ(p.head.covered_until, p.head.next);
	CHECK_EQ(read_page(p.head.next, &p), DC_OK);
	CHECK_EQ(p.head.count, 3);
	CHECK_EQ(p.head.more, 0);
	check_page(&p, 2, T_10H + 6 * 900, 6, 0);
	CHECK_EQ(p.head.next, T_10H + 6 * 900);
	CHECK_EQ(p.head.id, id);

	/* The local day ends at 13:30 UTC with this offset, and the count starts again */
	today = steps_now().steps;
	CHECK_EQ(today, 120 + 1 + 2 + 3 + 4 + 5 + 6);
	set_zone("UTC+10:30");
	set_clock(T_10H + 3 * HOUR + 1800 - 2);
	osal_sleep_ms(1000);
	CHECK_EQ(steps_now().steps, today);
	osal_sleep_ms(2000);
	CHECK_EQ(steps_now().steps, 0);
	walk(8);
	CHECK_EQ(steps_now().steps, 8);
	/* Back west it is still the day before, by the watch and by its buckets */
	set_zone("Europe/London");
	osal_sleep_ms(10);
	CHECK_EQ(steps_now().steps, today);
	CHECK_EQ(read_page(T_10H + 2 * HOUR, &p), DC_OK);
	check_page(&p, 0, T_10H + 3 * HOUR + 1800, 8, 630);

	/* The clock set back by two hours: what is in the future now is gone, for the phone too */
	set_clock(T_10H + HOUR + 1);
	CHECK_EQ(read_page(T_10H + 3 * HOUR, &p), DC_OK);
	CHECK_EQ(p.head.count, 0);
	CHECK_EQ(p.head.next, T_10H + HOUR);
	CHECK_EQ(p.head.id, id);
	osal_sleep_ms(10);
	CHECK_EQ(steps_now().steps, 120 + 1 + 2 + 3 + 4);

	/* A sensor that starts again counts on from there */
	s_count = 0;
	walk(5);
	CHECK_EQ(steps_now().steps, 120 + 1 + 2 + 3 + 4 + 5);

	/* The day's steps set, down and up: the history says the same, and the sensor counts on */
	services_set_steps(100);
	CHECK_EQ(steps_now().steps, 100);
	CHECK_EQ(read_page(T_10H, &p), DC_OK);
	CHECK_EQ(p.head.count, 1);
	check_page(&p, 0, T_10H, 100, 0);
	walk(3);
	CHECK_EQ(steps_now().steps, 103);
	services_set_steps(7000);
	CHECK_EQ(steps_now().steps, 7000);
	CHECK_EQ(read_page(T_10H, &p), DC_OK);
	CHECK_EQ(p.head.count, 2);
	check_page(&p, 1, T_10H + HOUR, 6900, 0);
}

/* What health/goal said, and how often */
static uint32_t s_goals, s_goal_steps;

static void on_goal(const struct dc_topic *t, const void *data, void *user)
{
	(void)t;
	(void)user;
	s_goals++;
	s_goal_steps = ((const struct dc_health_goal *)data)->steps;
}

static void watch_goal(void)
{
	osal_workq_t q = osal_workq_create("goal", STACK_SIZE, RUNNER_PRIO + 1);

	CHECK(dc_subscribe(&dc_health_goal, dc_exec_create_workq(q), on_goal, NULL) != NULL);
}

static void set_goal(uint32_t steps)
{
	const struct dc_settings_health_set a = {
		.mask = 1u << DC_HEALTH_STEP_GOAL,
		.v.step_goal = steps,
	};

	CHECK_EQ(test_call(&dc_settings_health_set, &a, sizeof(a)), DC_OK);
	osal_sleep_ms(10);
}

/* Once a day, by the step that reaches it and by nothing else */
void test_activity_goal_reached(void)
{
	watch_goal();
	set_clock(T_10H + 10 * DAY);
	set_goal(1000);
	walk(999);
	CHECK_EQ(s_goals, 0);
	walk(1);
	CHECK_EQ(s_goals, 1);
	CHECK_EQ(s_goal_steps, 1000);
	walk(500);
	/* Another goal, and reached as well: this day had its turn */
	set_goal(2000);
	walk(700);
	CHECK_EQ(steps_now().steps, 2200);
	CHECK_EQ(s_goals, 1);

	/* The next day. A goal lowered below the total is not reached, by the next step neither */
	set_clock(T_10H + 11 * DAY);
	walk(1500);
	set_goal(1200);
	walk(10);
	CHECK_EQ(s_goals, 1);
	/* But one raised again is, and with more steps at once than it takes */
	set_goal(1600);
	walk(400);
	CHECK_EQ(s_goals, 2);
	CHECK_EQ(s_goal_steps, 1600);
	/* Nor by a clock that moves the steps of a day, back to one that has them */
	set_clock(T_10H + 12 * DAY);
	walk(100);
	set_clock(T_10H + 11 * DAY + HOUR);
	osal_sleep_ms(POLL_MS);
	CHECK_EQ(steps_now().steps, 1910);
	CHECK_EQ(s_goals, 2);
	set_goal(CONFIG_JANUS_HEALTH_STEP_GOAL);
}

/* What the query does not answer */
void test_activity_query(void)
{
	struct page p;
	uint32_t from = 0;

	CHECK_EQ(dc_query(&dc_health_history, &from, sizeof(from), &p, sizeof(p.head), NULL),
		 DC_EINVAL);
	CHECK_EQ(dc_query(&dc_health_history, &from, sizeof(from), &p,
			  sizeof(p.head) + sizeof(p.b[0]) - 1, NULL),
		 DC_EINVAL);
}

#ifdef CONFIG_JANUS_HEALTH_HISTORY_SAVE
int __real_sto_be_log_append(const char *name, int which, uint32_t at, const void *head,
			     size_t head_len, const void *data, size_t len);
int __wrap_sto_be_log_append(const char *name, int which, uint32_t at, const void *head,
			     size_t head_len, const void *data, size_t len);

/* Appends asked of the backend; so many to come fail; each takes this long first, in ms */
static uint32_t s_appends, s_append_fails, s_append_delay_ms;

int __wrap_sto_be_log_append(const char *name, int which, uint32_t at, const void *head,
			     size_t head_len, const void *data, size_t len)
{
	CHECK(strcmp(name, "health") == 0);
	s_appends++;
	if (s_append_delay_ms)
		osal_sleep_ms(s_append_delay_ms);
	if (s_append_fails != 0) {
		s_append_fails--;
		return -1;
	}
	return __real_sto_be_log_append(name, which, at, head, head_len, data, len);
}

#define MAGIC	0x5e9b0a11u
#define SAVE_MS (CONFIG_JANUS_HEALTH_HISTORY_SAVE_H * 3600000u)

/* What the next start needs to know. QEMU keeps the SRAM across a reset. */
static __noinit struct {
	uint32_t magic;
	uint32_t start;
	int failures;
	/* The RTC that went on through the restart, 0 for one that has no time */
	uint32_t rtc;
	uint32_t id, today;
} s_kept;

bool test_activity_again(void)
{
	return s_kept.magic == MAGIC;
}

bool test_activity_no_mount(void)
{
	return s_kept.magic == MAGIC && s_kept.start == 5;
}

void test_activity_rtc(void)
{
	if (s_kept.magic == MAGIC && s_kept.rtc != 0)
		test_rtc_set(s_kept.rtc);
}

uint32_t test_activity_start(void)
{
	if (!test_activity_again()) {
		s_kept.start = 1;
		return 1;
	}
	test_failures = s_kept.failures;
	return s_kept.start;
}

void test_activity_over(void)
{
	s_kept.magic = 0;
}

uint32_t test_activity_appends(void)
{
	return s_appends;
}

void test_activity_restart(uint32_t rtc)
{
	const struct dc_system_reboot again = { .recovery = 0 };

	s_kept.magic = MAGIC;
	s_kept.start++;
	s_kept.rtc = rtc;
	s_kept.failures = test_failures;
	s_kept.today = steps_now().steps;
	(void)test_call(&dc_system_reboot, &again, sizeof(again));
	CHECK(false);
	s_kept.magic = 0;
}

/* Nobody has set the clock yet: the steps count for the day, but not for a history */
static void test_first_start(void)
{
	struct page p;

	osal_sleep_ms(POLL_MS);
	CHECK_EQ(steps_now().steps, PRESET);
	CHECK_EQ(read_page(0, &p), DC_ENODATA);
	walk(68);
	CHECK_EQ(steps_now().steps, PRESET + 68);
	/* Set by the phone: they were counted a moment ago, by the clock as it is now */
	set_clock(T_10H + 600);
	osal_sleep_ms(10);
	CHECK_EQ(steps_now().steps, PRESET + 68);
	CHECK_EQ(read_page(0, &p), DC_OK);
	CHECK_EQ(p.head.count, 1);
	check_page(&p, 0, T_10H, PRESET + 68, 0);
	s_kept.id = p.head.id;
	CHECK(s_kept.id != 0);
}

/* Stored seldom, only if there is something, and again after a failure */
static void test_saves(void)
{
	uint32_t t0;

	CHECK_EQ(s_appends, 0);
	osal_sleep_ms(SAVE_MS + 60000);
	CHECK_EQ(s_appends, 1);
	/* Not again without a step, and all the steps of the next hours at once */
	osal_sleep_ms(SAVE_MS + 60000);
	CHECK_EQ(s_appends, 1);
	walk(10);
	walk(10);
	osal_sleep_ms(120000);
	CHECK_EQ(s_appends, 1);
	osal_sleep_ms(SAVE_MS);
	CHECK_EQ(s_appends, 2);
	walk(10);
	s_append_fails = 1;
	osal_sleep_ms(SAVE_MS + 60000);
	CHECK_EQ(s_appends, 3);
	osal_sleep_ms(SAVE_MS + 60000);
	CHECK_EQ(s_appends, 4);
	osal_sleep_ms(SAVE_MS + 60000);
	CHECK_EQ(s_appends, 4);

	/* Before the power goes, whatever has not been stored; nothing if that is nothing */
	services_stopping();
	CHECK_EQ(s_appends, 4);
	walk(10);
	services_stopping();
	CHECK_EQ(s_appends, 5);
	/* A flash that hangs holds that up a second, and the steps are kept for the next time */
	walk(10);
	s_append_delay_ms = 10000;
	t0 = test_next_tick();
	services_stopping();
	CHECK(osal_time_ms() - t0 >= 1000 && osal_time_ms() - t0 <= 1002);
	s_append_delay_ms = 0;
	osal_sleep_ms(10000);
	CHECK_EQ(steps_now().steps, PRESET + 68 + 50);
}

static void test_restart_on_time(void)
{
	/* What is not stored yet has to be there afterwards, and that the goal was reached */
	watch_goal();
	set_goal(steps_now().steps + 7);
	walk(7);
	CHECK_EQ(s_goals, 1);
	osal_sleep_ms(CONFIG_JANUS_STORAGE_SAVE_DELAY_MS + 100);
	/* Half a day has passed since test_first_start() set the clock, and it is 23:00 */
	test_activity_restart(T_10H + 13 * HOUR);
}

/* The clock went on: the day goes on where it was, and the sensor's own count is not new */
static void test_day_is_back(void)
{
	struct page p;

	osal_sleep_ms(500);
	/* The simulator's sensor has started again with the system, below what it had counted */
	CHECK_EQ(steps_now().steps, s_kept.today);
	CHECK_EQ(s_kept.today, PRESET + 68 + 57);
	CHECK_EQ(read_page(0, &p), DC_OK);
	CHECK_EQ(p.head.id, s_kept.id);
	CHECK(p.head.count >= 2);
	check_page(&p, 0, T_10H, PRESET + 68, 0);
	watch_goal();
	osal_sleep_ms(POLL_MS);
	/* It is the same day, for the goal too */
	set_goal(s_kept.today + 2);
	walk(3);
	CHECK_EQ(steps_now().steps, s_kept.today + 3);
	CHECK_EQ(s_goals, 0);
	/* The next day has its own */
	set_clock(T_10H + DAY);
	walk(12);
	CHECK_EQ(steps_now().steps, 12);
	test_activity_restart(0);
}

/*
 * The battery was empty, and the clock starts over far behind the history. That is neither deleted
 * nor added to until somebody sets the clock, and then goes on
 */
static void test_time_lost(void)
{
	struct page p;
	uint32_t next;

	osal_sleep_ms(POLL_MS);
	CHECK_EQ(read_page(0, &p), DC_ENODATA);
	walk(21);
	CHECK_EQ(steps_now().steps, 21);
	set_clock(T_10H + DAY + HOUR);
	osal_sleep_ms(10);
	/* The day's steps from before, and those since */
	CHECK_EQ(steps_now().steps, 12 + 21);
	CHECK_EQ(read_page(T_10H + DAY, &p), DC_OK);
	CHECK_EQ(p.head.id, s_kept.id);
	CHECK_EQ(p.head.count, 2);
	check_page(&p, 0, T_10H + DAY, 12, 0);
	next = p.head.next;
	/* Moved to just before now: this bucket, or the one that ended in the last seconds */
	CHECK(p.b[1].start == next || p.b[1].start == next - 900);
	CHECK_EQ(p.b[1].steps, 21);
	/* Set back a day while the watch was off, as by another system */
	test_activity_restart(T_10H + HOUR);
}

static void test_time_went_back(void)
{
	struct page p;

	osal_sleep_ms(500);
	CHECK_EQ(read_page(0, &p), DC_ENODATA);
	/* That is the right time, says the phone: only now is the future deleted */
	set_clock(T_10H + HOUR);
	CHECK_EQ(read_page(T_10H + HOUR, &p), DC_OK);
	CHECK_EQ(p.head.count, 0);
	CHECK_EQ(read_page(0, &p), DC_OK);
	check_page(&p, 0, T_10H, PRESET + 68, 0);
	test_activity_restart(T_10H + HOUR + 1000);
}

/* Without /user the history starts empty, under another name, and counting goes on */
static void test_no_volume(void)
{
	struct page p;
	uint32_t t0;

	osal_sleep_ms(POLL_MS);
	CHECK_EQ(steps_now().steps, PRESET);
	CHECK_EQ(read_page(0, &p), DC_OK);
	CHECK(p.head.id != s_kept.id);
	CHECK_EQ(p.head.count, 1);
	/* Nor is there a day that the goal was reached on */
	watch_goal();
	set_goal(PRESET + 5);
	walk(5);
	CHECK_EQ(s_goals, 1);
	t0 = test_next_tick();
	services_stopping();
	CHECK(osal_time_ms() - t0 <= 1);
	/* Erased and mounted after all: all of it is stored */
	CHECK_EQ(services_erase_storage(), 0);
	s_appends = 0;
	services_stopping();
	CHECK_EQ(s_appends, 1);
}

void test_activity(void (*run)(const char *name, void (*fn)(void)))
{
	uint32_t start = test_activity_start();

	if (start == 1) {
		run("activity: before the clock is set", test_first_start);
		run("activity: stored", test_saves);
		run("activity: restart", test_restart_on_time);
		return;
	}
	if (start == 2) {
		run("activity: the day is back", test_day_is_back);
	} else if (start == 3) {
		run("activity: the clock lost its time", test_time_lost);
	} else if (start == 4) {
		run("activity: the clock went back", test_time_went_back);
	} else {
		run("activity: no volume", test_no_volume);
		test_activity_over();
	}
}
#endif /* CONFIG_JANUS_HEALTH_HISTORY_SAVE */
