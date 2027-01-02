/* SPDX-License-Identifier: GPL-3.0-only */
/*
 * Copyright (c) 2026 Troy Mitchell <me@troy-y.org>
 *
 * What the files of the services tests share: the checks, the wrappers around storage's
 * backend, and one function per group.
 *
 * Counters and flags shared with other threads are not volatile: the runner only reads them
 * after a call that blocks, which the compiler cannot see through.
 */
#ifndef TESTS_SERVICES_HARNESS_H
#define TESTS_SERVICES_HARNESS_H

#include "../common/tick.h"
#include "datacenter/datacenter.h"
#include "osal/osal.h"

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>

#define RUNNER_PRIO 10
#define STACK_SIZE  (8 * 1024)

extern int test_failures;

#define CHECK(cond)                                                              \
	do {                                                                     \
		if (!(cond)) {                                                   \
			printf("  FAIL %s:%d: %s\n", __FILE__, __LINE__, #cond); \
			test_failures++;                                         \
		}                                                                \
	} while (0)

#define CHECK_EQ(a, b)                                                                            \
	do {                                                                                      \
		long long a_ = (long long)(a), b_ = (long long)(b);                               \
		if (a_ != b_) {                                                                   \
			printf("  FAIL %s:%d: %s == %s (%lld != %lld)\n", __FILE__, __LINE__, #a, \
			       #b, a_, b_);                                                       \
			test_failures++;                                                          \
		}                                                                                 \
	} while (0)

/*
 * What the wrappers around storage's backend saw: how many times each function was called (usages
 * counts the measurements of /user), on which thread it last ran ("storage" is right), and the
 * last key written
 */
struct be_stats {
	uint32_t inits, loads, saves, deletes, erases, formats, usages;
	bool off_thread;
	char last_key[64];
};

extern struct be_stats be;
/* Each save and delete sleeps this long first, in ms, so that others save while it writes */
extern uint32_t be_write_delay_ms;
/* The next be_fail_writes saves and deletes fail without reaching the backend */
extern uint32_t be_fail_writes;
/* Each load sleeps this long first, in ms */
extern uint32_t be_load_delay_ms;
/* Loads of "power" find "saver/on" = 1 first, as if it was kept */
extern bool be_seed_saver_on;
/* The next load of "quiet" finds a state that is on for good, as if it was kept */
extern bool be_seed_quiet_on;

/* Whether the calling thread is named name */
bool on_thread(const char *name);

/*
 * Test-only: from now on, the uptime everyone reads through osal_time_ms() is this much more
 * than the kernel's (test_time.c). Unsigned differences survive the shift; kernel delays do not
 * move. Put it back to 0 before the group that set it is over.
 */
void test_uptime_shift(uint32_t shift);

/* From now on the RTC is a clock of the tests' own that shows utc_s now (test_time.c) */
void test_rtc_set(uint32_t utc_s);

/*
 * Send a command from a queue of the tests' own, above every service, and wait for its reply:
 * its status (test_settings.c)
 */
int test_call(const struct dc_topic *c, const void *args, size_t size);

/*
 * Note what system/device holds as services_start() returns, before any other thread runs, as
 * main() does before the boot thread starts the GUI (test_device.c)
 */
void test_device_started(void);

/* A state topic of the tests' own, in the datacenter's table */
struct test_val {
	int32_t v;
};
extern const struct dc_topic t_val;

void test_time_civil(void);
void test_time_days(void);
void test_time_zones(void);
void test_time_zone_utc(void);
void test_time_zones_fixed(void);
void test_time_boot(void);
void test_time_minutes(void);
void test_time_set_dst(void);
void test_time_set_local(void);
void test_time_zone_change(void);
void test_time_uptime_wrap(void);
void test_quiet_early(void);
void test_quiet_no_clock(void);
void test_quiet_set(void);
void test_quiet_minutes(void);
void test_quiet_clock(void);
void test_quiet_period(void);
void test_quiet_stored(void);
void test_power_watch(void);
void test_health_watch(void);
void test_health_boot(void);
void test_health_readings(void);
void test_health_no_sensor(void);
void test_health_no_heart(void);
void test_history_count(void);
void test_history_full(void);
void test_history_lower(void);
void test_history_set(void);
void test_history_loose(void);
void test_history_days(void);
void test_history_blocks(void);
void test_history_bad_blocks(void);
void test_rates_count(void);
void test_rates_set(void);
void test_rates_jumps(void);
void test_rates_day(void);
void test_rates_resting(void);
void test_rates_blocks(void);
void test_rates_full(void);
void test_rates_bad_blocks(void);
void test_activity_goal(void);
void test_activity_history(void);
void test_activity_query(void);
void test_activity_goal_reached(void);
void test_sit_rules(void);
void test_measure_rules(void);
void test_measure_readings(void);
void test_measure_anything(void);
#ifdef TEST_HEART
/* The groups of the heart rate, each through run (test_heart.c) */
void test_heart(void (*run)(const char *name, void (*fn)(void)));
#endif
#ifdef TEST_HEART_SIM
/* And those with the simulated sensor (test_heart_sim.c) */
void test_heart_sim(void (*run)(const char *name, void (*fn)(void)));
#endif
void test_sitting_steps(void);
void test_sitting_still(void);
void test_sitting_charger(void);
#ifdef CONFIG_JANUS_HEALTH_HISTORY_SAVE
/* The groups of the stored history, each through run (test_activity.c), which restart the board */
void test_activity(void (*run)(const char *name, void (*fn)(void)));
/* Whether that restarted the board: /user stays as it is; and is not to be mounted */
bool test_activity_again(void);
bool test_activity_no_mount(void);
/* Before the services start: the RTC as the restart left it */
void test_activity_rtc(void);
/* Which start of the board it is, 1 for the first, with the failures of those before it */
uint32_t test_activity_start(void);
/* Restart as the user does; the clock shows rtc then, or has lost its time with 0 */
void test_activity_restart(uint32_t rtc);
/* No other start goes on from this one */
void test_activity_over(void);
/* How often the history was appended to its log in this start */
uint32_t test_activity_appends(void);
#endif
void test_power_boot(void);
#ifdef CONFIG_JANUS_POWER_MINUTE_POLL
void test_power_minute(void);
void test_power_dark(void);
void test_power_dark_smooth(void);
void test_stop_rtc(void);
#endif
void test_power_samples(void);
void test_power_charger(void);
void test_power_levels(void);
void test_power_saver(void);
void test_power_curve(void);
/* services_fill_user()'s: puts nothing there. 0, or what test_storage_erase() has it return */
int test_fill(void);
void test_storage_mount(void);
void test_storage_usage(void);
void test_storage_roundtrip(void);
void test_storage_merge(void);
void test_storage_delete(void);
void test_storage_full(void);
void test_storage_invalid(void);
void test_storage_fail(void);
void test_storage_flush(void);
void test_storage_load_saves(void);
void test_storage_fill_while_writing(void);
void test_storage_save_while_writing(void);
void test_storage_broken(void);
void test_storage_post(void);
void test_storage_erase(void);
#ifdef CONFIG_JANUS_STORAGE_SETTINGS
void test_zephyr_settings(void);
void test_zephyr_settings_refused(void);
void test_trial_zephyr_settings(void);
void test_trial_zephyr_settings_after(void);
#endif
void test_system_queue(void);
void test_wait_none(void);
void test_wait_loaded(void);
void test_wait_late(void);
void test_wait_storage(void);
void test_wait_storage_late(void);
void test_settings_boot(void);
void test_settings_change(void);
void test_settings_refused(void);
void test_settings_interleaved(void);
void test_settings_reload(void);
void test_settings_old_data(void);
void test_settings_bad_field(void);
void test_settings_automatic(void);
void test_settings_locale(void);
void test_settings_locale_automatic(void);
void test_settings_device(void);
void test_settings_sit(void);
void test_settings_heart(void);
void test_settings_periods(void);
void test_device_boot(void);
void test_device_serial(void);
void test_trial_boot(void);
void test_trial_saves_wait(void);
void test_trial_full(void);
void test_trial_attach(void);
void test_trial_resources(void);
void test_trial_posts(void);
void test_trial_posts_after(void);
void test_trial_any_boot(void);
#ifdef CONFIG_JANUS_USAGE
/* The usage service's groups, each through run (test_usage.c), which may restart the board */
void test_usage(void (*run)(const char *name, void (*fn)(void)));
#endif
#if defined(CONFIG_JANUS_USAGE_SAVE) && !defined(TEST_USER_LATER)
/* Whether test_usage() restarted the board: /user stays as it is; and is not to be mounted */
bool test_usage_again(void);
bool test_usage_no_mount(void);
#endif
void test_haptics_topic(void);
void test_haptics_unpublished(void);
void test_haptics_pulses(void);
void test_haptics_interval(void);
void test_haptics_delayed(void);
void test_haptics_stamps(void);
void test_haptics_alert(void);
void test_haptics_invalid(void);
void test_haptics_battery(void);
void test_haptics_screen(void);
void test_haptics_switch(void);
void test_haptics_setting(void);
void test_haptics_running(void);
void test_haptics_switch_order(void);
void test_haptics_expiry(void);
void test_haptics_start_time(void);
void test_haptics_cut(void);
void test_haptics_no_callback(void);
void test_haptics_missing(void);
void test_haptics_start_fails(void);
void test_haptics_stop_retry(void);
void test_haptics_score_topic(void);
void test_haptics_score_plays(void);
void test_haptics_score_past(void);
void test_haptics_score_replaced(void);
void test_haptics_score_invalid(void);
void test_haptics_score_late(void);
void test_haptics_score_and_play(void);
void test_haptics_score_touching(void);
void test_haptics_score_screen(void);
void test_haptics_score_battery(void);
void test_haptics_score_silenced(void);
void test_haptics_score_missing(void);
void test_haptics_stop_fault(void);
void test_score_valid(void);
void test_score_next(void);
void test_score_longest(void);

/*
 * Someone else's data on /user, for janus.services.user_later: TEST_VENDOR_SPAN bytes at the
 * start of each of TEST_VENDOR_BLOCKS blocks, the first two, littlefs's superblocks, and one
 * far from them, written by main.c before the services start
 */
#define TEST_VENDOR_BLOCK  0x20000u
#define TEST_VENDOR_BLOCKS 3
#define TEST_VENDOR_SPAN   4096u

static inline uint32_t test_vendor_at(int block)
{
	return (block < 2 ? (uint32_t)block : 40u) * TEST_VENDOR_BLOCK;
}

/* Not 0xff nor 0, and different from one byte to the next: no littlefs mounts it */
static inline uint8_t test_vendor_byte(uint32_t at)
{
	return (uint8_t)(at * 31u + 7u);
}

#endif /* TESTS_SERVICES_HARNESS_H */
