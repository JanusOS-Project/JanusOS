// SPDX-License-Identifier: GPL-3.0-only
/*
 * Copyright (c) 2026 Troy Mitchell <me@troy-y.org>
 *
 * The usage service between the time service, the storage and a stand-in for the power diary
 * (usage_fake.c): the minutes it passes on, the hours it stores, and what it does with a flash
 * that is slow, fails or is not Janus's yet.
 *
 * With CONFIG_JANUS_USAGE_SAVE the board starts three times. The first start stores hours and
 * ends with system/reboot; the second one must have every record of the first back, the one the
 * restart closed too, and ends the same way; in the third /user cannot be mounted.
 */
#include "harness.h"
#include "usage_fake.h"

#include "services/services.h"
#include "storage/log_backend.h"
#include "storage/storage.h"

#include "datacenter/topics/system.h"
#include "datacenter/topics/time.h"

#include <zephyr/fs/fs.h>
#include <zephyr/kernel.h>

#include <string.h>

/* 2026-01-05 10:00 UTC, which London shows as 10:00 too */
#define T_10H  1767607200u
#define HOUR_S 3600u

/* The hour the tests are in, from T_10H */
static uint32_t s_hour;

static void set_clock(uint32_t epoch)
{
	const struct dc_time_set a = { .epoch = epoch };

	CHECK_EQ(test_call(&dc_time_set, &a, sizeof(a)), DC_OK);
}

/* From two seconds before the end of a minute of the hour into the next minute */
static void pass_minute(uint32_t minute)
{
	uint32_t clocks;

	set_clock(T_10H + s_hour * HOUR_S + minute * 60 + 58);
	clocks = usage_fake.clocks;
	osal_sleep_ms(3000);
	CHECK_EQ(usage_fake.clocks, clocks + 1);
}

/* The hour ends, and there is time to store it */
static void pass_hour(void)
{
	pass_minute(59);
	s_hour++;
}

/* The start of the minute is passed on, whatever the second the clock was set in */
static void test_usage_clock(void)
{
	uint32_t clocks, before, after;

	osal_sleep_ms(500);
	CHECK_EQ(usage_fake.restores, 1);
	set_clock(T_10H + 10 * 60);
	clocks = usage_fake.clocks;
	before = osal_time_ms();
	set_clock(T_10H + 11 * 60 + 37);
	after = osal_time_ms();
	CHECK_EQ(usage_fake.clocks, clocks + 1);
	CHECK_EQ(usage_fake.utc, T_10H + 11 * 60);
	CHECK_EQ(usage_fake.offset_min, 0);
	CHECK(usage_fake.began_ms - (before - 37000) <= after - before);
	/* And in summer, an hour ahead of UTC */
	set_clock(T_10H + 180 * 86400);
	CHECK_EQ(usage_fake.offset_min, 60);
	set_clock(T_10H + 11 * 60);
	osal_sleep_ms(1000);
}

#ifdef CONFIG_JANUS_USAGE_SAVE
int __real_sto_be_log_append(const char *name, int which, uint32_t at, const void *head,
			     size_t head_len, const void *data, size_t len);
int __wrap_sto_be_log_append(const char *name, int which, uint32_t at, const void *head,
			     size_t head_len, const void *data, size_t len);

/* Appends asked of the backend; so many to come fail; each takes this long first, in ms */
static uint32_t s_appends, s_append_fails, s_append_delay_ms;

int __wrap_sto_be_log_append(const char *name, int which, uint32_t at, const void *head,
			     size_t head_len, const void *data, size_t len)
{
	s_appends++;
	if (s_append_delay_ms)
		osal_sleep_ms(s_append_delay_ms);
	if (s_append_fails != 0) {
		s_append_fails--;
		return -1;
	}
	return __real_sto_be_log_append(name, which, at, head, head_len, data, len);
}

#ifndef TEST_USER_LATER
/* An hour is stored as it ends, once, and nothing in the minutes between */
static void test_usage_hour(void)
{
	uint32_t made = usage_fake.made, appends = s_appends;

	/* The first minute of a session ends no hour, but the clock was set since */
	CHECK_EQ(usage_fake.stored, made);
	pass_minute(20);
	pass_minute(21);
	CHECK_EQ(s_appends, appends);
	pass_hour();
	CHECK_EQ(usage_fake.made, made + 1);
	CHECK_EQ(usage_fake.stored, made + 1);
	CHECK_EQ(s_appends, appends + 1);
	pass_minute(10);
	pass_hour();
	CHECK_EQ(usage_fake.stored, made + 2);
	CHECK_EQ(s_appends, appends + 2);
	/* More than one block holds: as many as it takes, one after the other */
	usage_fake.per_hour = 50;
	pass_hour();
	usage_fake.per_hour = 1;
	CHECK_EQ(usage_fake.stored, made + 52);
	CHECK_EQ(s_appends, appends + 5);
	CHECK_EQ(usage_fake.failures, 0);
	CHECK_EQ(usage_fake.broken, 0);
}

/* What fails to be stored is told, waits for the next hour, and is stored with it then */
static void test_usage_failure(void)
{
	uint32_t stored = usage_fake.stored, appends = s_appends, failures = usage_fake.failures;

	usage_fake.per_hour = 30;
	s_append_fails = 1;
	pass_hour();
	usage_fake.per_hour = 1;
	CHECK_EQ(usage_fake.stored, stored);
	CHECK_EQ(usage_fake.failures, failures + 1);
	CHECK_EQ(s_appends, appends + 1);
	pass_minute(5);
	pass_minute(30);
	CHECK_EQ(s_appends, appends + 1);
	pass_hour();
	CHECK_EQ(usage_fake.stored, stored + 31);
	CHECK_EQ(usage_fake.stored, usage_fake.made);
	CHECK_EQ(usage_fake.failures, failures + 1);
}

/* A flash that takes minutes holds nothing up, and is asked for one thing at a time */
static void test_usage_slow(void)
{
	uint32_t stored = usage_fake.stored, appends = s_appends;

	s_append_delay_ms = 20000;
	pass_hour();
	pass_minute(1);
	pass_hour();
	CHECK_EQ(s_appends, appends + 1);
	CHECK_EQ(usage_fake.stored, stored);
	s_append_delay_ms = 0;
	osal_sleep_ms(20000);
	CHECK_EQ(usage_fake.stored, stored + 2);
	CHECK_EQ(s_appends, appends + 2);
}

/*
 * Before the power goes the hour is closed and stored; a flash that fails or hangs holds that up a
 * second at most, and the diary goes on in case the power does
 */
static void test_usage_stopping(void)
{
	const struct dc_system_reboot menu = { .recovery = 1 };
	uint32_t made = usage_fake.made, closes = usage_fake.closes, appends = s_appends;
	uint32_t failures = usage_fake.failures, t0, took;

	services_stopping();
	CHECK_EQ(usage_fake.closes, closes + 1);
	CHECK_EQ(usage_fake.stored, made + 1);
	CHECK_EQ(s_appends, appends + 1);

	/* A restart that is refused, this board having no menu to restart into */
	CHECK_EQ(test_call(&dc_system_reboot, &menu, sizeof(menu)), DC_ENOENT);
	CHECK_EQ(usage_fake.closes, closes + 2);
	CHECK_EQ(usage_fake.stored, made + 2);

	s_append_fails = 1;
	t0 = test_next_tick();
	services_stopping();
	CHECK(osal_time_ms() - t0 < 100);
	CHECK_EQ(usage_fake.failures, failures + 1);
	CHECK_EQ(usage_fake.stored, made + 2);

	s_append_delay_ms = 10000;
	t0 = test_next_tick();
	services_stopping();
	took = osal_time_ms() - t0;
	CHECK(took >= 1000 && took <= 1002);
	/* Again, with the log still at it: the hour is not even closed */
	t0 = test_next_tick();
	services_stopping();
	took = osal_time_ms() - t0;
	CHECK(took >= 1000 && took <= 1002);
	CHECK_EQ(usage_fake.closes, closes + 4);
	s_append_delay_ms = 0;
	osal_sleep_ms(10000);
	CHECK_EQ(usage_fake.stored, usage_fake.made);
	pass_hour();
	CHECK_EQ(usage_fake.stored, usage_fake.made);
	CHECK_EQ(usage_fake.made, made + 5);
	CHECK_EQ(usage_fake.broken, 0);
}

#define MAGIC 0x05a6ed1au

/* What the next start needs to know. QEMU keeps the SRAM across a reset. */
static __noinit struct {
	uint32_t magic;
	uint32_t start;
	uint32_t made;
	int failures;
} s_kept;

int __real_sto_be_init(void);

bool test_usage_again(void)
{
	return s_kept.magic == MAGIC;
}

bool test_usage_no_mount(void)
{
	return s_kept.magic == MAGIC && s_kept.start == 3;
}

/* Restart as the user does, in the middle of an hour; the next start goes on from here */
static void test_usage_reboot(void)
{
	const struct dc_system_reboot again = { .recovery = 0 };

	s_kept.magic = MAGIC;
	s_kept.start++;
	/* The hour the restart closes makes one more */
	s_kept.made = usage_fake.made + 1;
	s_kept.failures = test_failures;
	(void)test_call(&dc_system_reboot, &again, sizeof(again));
	CHECK(false);
	s_kept.magic = 0;
}

/* Everything the start before stored is back, in order, and only then the diary goes on */
static void test_usage_restored(void)
{
	osal_sleep_ms(500);
	CHECK_EQ(usage_fake.restores, 1);
	CHECK_EQ(usage_fake.first, 1);
	CHECK_EQ(usage_fake.last, s_kept.made);
	CHECK_EQ(usage_fake.imported, s_kept.made);
	CHECK_EQ(usage_fake.foreign, 0);
	CHECK_EQ(usage_fake.closes + usage_fake.exports, 0);
	CHECK_EQ(s_appends, 0);
	/* Stored behind the others */
	pass_hour();
	pass_hour();
	CHECK_EQ(usage_fake.stored, usage_fake.made);
	CHECK_EQ(usage_fake.broken, 0);
}

/* Without /user the diary counts all the same, and keeps what it cannot store */
static void test_usage_no_volume(void)
{
	uint32_t t0;

	osal_sleep_ms(500);
	CHECK_EQ(usage_fake.restores, 1);
	CHECK_EQ(usage_fake.imported, 0);
	set_clock(T_10H);
	pass_hour();
	pass_hour();
	CHECK_EQ(usage_fake.made, usage_fake.hours);
	CHECK(usage_fake.made >= 2);
	CHECK_EQ(usage_fake.stored, 0);
	CHECK_EQ(usage_fake.failures, usage_fake.hours);
	t0 = test_next_tick();
	services_stopping();
	CHECK(osal_time_ms() - t0 <= 1);
	CHECK_EQ(usage_fake.broken, 0);
	/* Erased and mounted after all: everything is stored with the next hour */
	CHECK_EQ(services_erase_storage(), 0);
	pass_hour();
	CHECK_EQ(usage_fake.stored, usage_fake.made);
}

void test_usage(void (*run)(const char *name, void (*fn)(void)))
{
	uint32_t start = test_usage_again() ? s_kept.start : 1;

	if (start == 1) {
		s_kept.start = 1;
		run("usage: clock", test_usage_clock);
		run("usage: hours stored", test_usage_hour);
		run("usage: failure", test_usage_failure);
		run("usage: slow flash", test_usage_slow);
		run("usage: before the power goes", test_usage_stopping);
		run("usage: restart", test_usage_reboot);
		return;
	}
	test_failures = s_kept.failures;
	if (start == 2) {
		run("usage: restored", test_usage_restored);
		run("usage: restart", test_usage_reboot);
		return;
	}
	run("usage: no volume", test_usage_no_volume);
	s_kept.magic = 0;
}
#else
static osal_sem_t s_attached;

static void on_attached(int rc, void *user)
{
	(void)user;
	CHECK_EQ(rc, 0);
	osal_sem_post(s_attached);
}

/* /user not Janus's yet: nothing comes back and nothing is stored, until it is attached */
static void test_usage_later(void)
{
	pass_hour();
	pass_hour();
	CHECK_EQ(usage_fake.imported, 0);
	CHECK_EQ(s_appends, 0);
	CHECK_EQ(usage_fake.stored, 0);
	CHECK(usage_fake.failures >= 2);
	s_attached = osal_sem_create(0, 1);
	CHECK_EQ(services_attach_user(on_attached, NULL), 0);
	osal_sem_wait(s_attached, OSAL_WAIT_FOREVER);
	pass_hour();
	CHECK_EQ(usage_fake.stored, usage_fake.made);
	CHECK_EQ(usage_fake.broken, 0);
}

void test_usage(void (*run)(const char *name, void (*fn)(void)))
{
	run("usage: clock", test_usage_clock);
	run("usage: volume attached later", test_usage_later);
}
#endif
#else
/* Not stored: the diary may go on at once, and is never asked for its records */
static void test_usage_ram(void)
{
	uint32_t t0;

	pass_hour();
	pass_hour();
	CHECK(usage_fake.hours >= 2);
	t0 = test_next_tick();
	services_stopping();
	CHECK_EQ(osal_time_ms() - t0, 0);
	CHECK_EQ(usage_fake.exports + usage_fake.closes + usage_fake.failures, 0);
	CHECK_EQ(usage_fake.restores, 1);
	CHECK_EQ(usage_fake.broken, 0);
}

void test_usage(void (*run)(const char *name, void (*fn)(void)))
{
	run("usage: clock", test_usage_clock);
	run("usage: in RAM only", test_usage_ram);
}
#endif
