// SPDX-License-Identifier: GPL-3.0-only
/*
 * Copyright (c) 2026 Troy Mitchell <me@troy-y.org>
 *
 * Services tests: the runner, and the wrappers around storage's backend.
 *
 * The services start as in the firmware, from main() before the scheduler, on the port's flash:
 * the flash simulator of the board's port devicetree, with /user erased first, so that every
 * run starts from an empty flash. The real backend runs under the wrappers: littlefs, and
 * Zephyr's settings in a file on it. Time is virtual on QEMU, so every timing check is
 * exact and every run prints the same output.
 */
#include "harness.h"

#include "quiet/rules.h"
#include "services/services.h"
#include "storage/kv_backend.h"

#include "datacenter/fields.h"
#include "datacenter/topics/topics.h"
#include "janus/drivers/emul_eta4662.h"
#include "sim_vbat.h"

#include <zephyr/drivers/adc/adc_emul.h>
#include <zephyr/kernel.h>
#include <zephyr/storage/flash_map.h>

#include <stdlib.h>
#include <string.h>

int test_failures;

uint32_t be_write_delay_ms;
struct be_stats be;
uint32_t be_fail_writes;
uint32_t be_load_delay_ms;
bool be_seed_saver_on;
bool be_seed_quiet_on;

static const struct dc_field val_fields[] = {
	DC_FIELD(struct test_val, v, DC_S32),
};

DC_STATE_DEFINE(t_val, "test/val", struct test_val, val_fields);

struct thread_check {
	const char *name;
	bool match;
};

static void check_thread(const char *name, bool is_current, void *user)
{
	struct thread_check *c = user;

	if (is_current)
		c->match = strcmp(name, c->name) == 0;
}

bool on_thread(const char *name)
{
	struct thread_check c = { .name = name };

	osal_thread_foreach(check_thread, &c);
	return c.match;
}

static void note_thread(void)
{
	if (!on_thread("storage"))
		be.off_thread = true;
}

/*
 * The linker's --wrap sends storage's calls to __wrap_<fn> and gives the real one as
 * __real_<fn>; declared here as nothing else does, for -Wmissing-prototypes
 */
int __real_sto_be_init(void);
int __real_sto_be_load(const char *prefix, sto_kv_item_fn item, void *user);
int __real_sto_be_save(const char *key, const void *val, size_t len);
int __real_sto_be_delete(const char *key);
int __real_sto_be_erase(void);
int __real_sto_be_format(void);
int __real_sto_be_usage(uint64_t *size, uint64_t *avail);
int __wrap_sto_be_init(void);
int __wrap_sto_be_load(const char *prefix, sto_kv_item_fn item, void *user);
int __wrap_sto_be_save(const char *key, const void *val, size_t len);
int __wrap_sto_be_delete(const char *key);
int __wrap_sto_be_erase(void);
int __wrap_sto_be_format(void);
int __wrap_sto_be_usage(uint64_t *size, uint64_t *avail);

int __wrap_sto_be_init(void)
{
	note_thread();
	be.inits++;
#if defined(CONFIG_JANUS_USAGE_SAVE) && !defined(TEST_USER_LATER)
	if (test_usage_no_mount())
		return -1;
#endif
#ifdef CONFIG_JANUS_HEALTH_HISTORY_SAVE
	if (test_activity_no_mount())
		return -1;
#endif
	return __real_sto_be_init();
}

int __wrap_sto_be_load(const char *prefix, sto_kv_item_fn item, void *user)
{
	note_thread();
	be.loads++;
	if (be_load_delay_ms)
		osal_sleep_ms(be_load_delay_ms);
	if (be_seed_saver_on && strcmp(prefix, "power") == 0) {
		static const uint8_t on = 1;

		be_seed_saver_on = false;
		item("saver/on", &on, sizeof(on), user);
	}
	if (be_seed_quiet_on && strcmp(prefix, "quiet") == 0) {
		static const struct quiet_state good = { .manual = QUIET_MANUAL_GOOD };

		be_seed_quiet_on = false;
		item("state", &good, sizeof(good), user);
	}
	return __real_sto_be_load(prefix, item, user);
}

/* Whether this write is one of those made to fail */
static bool write_fails(const char *key)
{
	note_thread();
	if (be_write_delay_ms)
		osal_sleep_ms(be_write_delay_ms);
	snprintf(be.last_key, sizeof(be.last_key), "%s", key);
	if (be_fail_writes == 0)
		return false;
	be_fail_writes--;
	return true;
}

int __wrap_sto_be_save(const char *key, const void *val, size_t len)
{
	if (write_fails(key))
		return -1;
	be.saves++;
	return __real_sto_be_save(key, val, len);
}

int __wrap_sto_be_delete(const char *key)
{
	if (write_fails(key))
		return -1;
	be.deletes++;
	return __real_sto_be_delete(key);
}

int __wrap_sto_be_erase(void)
{
	note_thread();
	be.erases++;
	return __real_sto_be_erase();
}

int __wrap_sto_be_format(void)
{
	note_thread();
	be.formats++;
	return __real_sto_be_format();
}

int __wrap_sto_be_usage(uint64_t *size, uint64_t *avail)
{
	note_thread();
	be.usages++;
	return __real_sto_be_usage(size, avail);
}

static void run(const char *name, void (*fn)(void))
{
	int before = test_failures;
	uint32_t t0 = osal_time_ms();

	fn();
	printf("%s - %s (at %u ms, took %u ms)\n", test_failures == before ? "ok" : "not ok", name,
	       (unsigned int)t0, (unsigned int)(osal_time_ms() - t0));
}

static void runner(void *arg)
{
	(void)arg;

#ifdef CONFIG_JANUS_USAGE
	test_usage(run);
#elif defined(TEST_HEART)
	test_heart(run);
#elif defined(TEST_HEART_SIM)
	test_heart_sim(run);
#elif defined(CONFIG_JANUS_HEALTH_HISTORY_SAVE)
	test_activity(run);
#elif defined(TEST_USER_LATER)
	/* In order: each one goes on from what the one before saved */
	run("trial: boot", test_trial_boot);
#ifdef CONFIG_JANUS_STORAGE_SETTINGS
	run("trial: Zephyr's settings", test_trial_zephyr_settings);
#endif
	run("trial: saves wait", test_trial_saves_wait);
	run("trial: full table", test_trial_full);
	run("trial: posts", test_trial_posts);
	run("trial: attach", test_trial_attach);
	run("trial: posts after the attach", test_trial_posts_after);
#ifdef CONFIG_JANUS_STORAGE_SETTINGS
	run("trial: Zephyr's settings after the attach", test_trial_zephyr_settings_after);
#endif
	run("trial: then as any boot", test_trial_any_boot);
	run("trial: what the resources hear", test_trial_resources);
#elif defined(CONFIG_JANUS_POWER_MINUTE_POLL)
	run("power: boot", test_power_boot);
#if CONFIG_JANUS_POWER_DARK_POLL_S > CONFIG_JANUS_POWER_POLL_S
#ifdef CONFIG_JANUS_POWER_SMOOTH
	run("power: a charge on its way in the dark", test_power_dark_smooth);
#else
	run("power: in the dark", test_power_dark);
#endif
#else
	run("power: clock and fallback", test_power_minute);
#endif
#else
	/* First: the settings service loads once storage's thread runs, which this one is above */
	run("quiet: early", test_quiet_early);
	run("settings: boot", test_settings_boot);
	/* First: what power loads and saves at boot is over before storage is counted */
	run("power: boot", test_power_boot);
#ifdef TEST_POWER_CURVE
	run("power: curves", test_power_curve);
#else
	run("power: samples", test_power_samples);
	run("power: charger", test_power_charger);
	run("power: levels", test_power_levels);
	run("power: saver", test_power_saver);
#endif
	/* Before time's, which set the clock */
	run("quiet: no clock", test_quiet_no_clock);
	run("time: civil", test_time_civil);
	run("time: days", test_time_days);
	run("time: zones", test_time_zones);
	run("time: zones, local", test_time_zone_utc);
	run("time: zones, fixed", test_time_zones_fixed);
	run("time: boot", test_time_boot);
	run("time: minutes", test_time_minutes);
	run("time: set, summer time", test_time_set_dst);
	run("time: set local", test_time_set_local);
	run("time: zone change", test_time_zone_change);
	run("time: uptime wrap", test_time_uptime_wrap);
	run("storage: mount", test_storage_mount);
	run("storage: usage", test_storage_usage);
	run("storage: save and load", test_storage_roundtrip);
	run("storage: saves merge", test_storage_merge);
	run("storage: delete", test_storage_delete);
	run("storage: full table", test_storage_full);
	run("storage: invalid", test_storage_invalid);
	run("storage: failed writes", test_storage_fail);
	run("storage: flush", test_storage_flush);
	run("storage: saves while loading", test_storage_load_saves);
	run("storage: table filled while writing", test_storage_fill_while_writing);
	run("storage: saved again while writing", test_storage_save_while_writing);
	run("storage: broken flash", test_storage_broken);
	run("storage: posted, never waiting", test_storage_post);
#ifdef CONFIG_JANUS_STORAGE_SETTINGS
	run("storage: Zephyr's settings", test_zephyr_settings);
	run("storage: Zephyr's settings, refused", test_zephyr_settings_refused);
#endif
	run("core: system queue", test_system_queue);
	run("core: wait, nothing to load", test_wait_none);
	run("core: wait, loaded in time", test_wait_loaded);
	run("core: wait, late", test_wait_late);
	run("core: wait for storage", test_wait_storage);
	run("core: wait for slow storage", test_wait_storage_late);
	run("settings: change", test_settings_change);
	run("settings: refused", test_settings_refused);
	run("settings: two callers", test_settings_interleaved);
	run("settings: load again", test_settings_reload);
	run("settings: old data", test_settings_old_data);
	run("settings: field out of range", test_settings_bad_field);
	run("settings: automatic", test_settings_automatic);
	run("settings: locale", test_settings_locale);
	run("settings: automatic language", test_settings_locale_automatic);
	run("settings: device name", test_settings_device);
	run("settings: the reminder to get up", test_settings_sit);
	run("settings: the heart rate", test_settings_heart);
	run("settings: periods of the day", test_settings_periods);
	run("quiet: set", test_quiet_set);
	run("quiet: minutes", test_quiet_minutes);
	run("quiet: clock and zone", test_quiet_clock);
	run("quiet: period", test_quiet_period);
	run("quiet: stored", test_quiet_stored);
	run("system: device at boot", test_device_boot);
	run("system: device ID", test_device_serial);
	/* After time's: one of them publishes a clock of its own */
#ifndef TEST_NO_HEALTH_SENSOR
	run("health: boot", test_health_boot);
	run("health: readings", test_health_readings);
	run("health: no heart rate", test_health_no_heart);
	run("history: count", test_history_count);
	run("history: full", test_history_full);
	run("history: lowered", test_history_lower);
	run("history: clock set", test_history_set);
	run("history: before the clock was set", test_history_loose);
	run("history: days", test_history_days);
	run("history: stored form", test_history_blocks);
	run("history: bad blocks", test_history_bad_blocks);
	run("heart rates: count", test_rates_count);
	run("heart rates: clock set", test_rates_set);
	run("heart rates: clock set at random", test_rates_jumps);
	run("heart rates: the day", test_rates_day);
	run("heart rates: the resting rate", test_rates_resting);
	run("heart rates: stored form", test_rates_blocks);
	run("heart rates: all of it stored", test_rates_full);
	run("heart rates: old and bad blocks", test_rates_bad_blocks);
	run("activity: goal", test_activity_goal);
	run("activity: history", test_activity_history);
	run("activity: query", test_activity_query);
	run("activity: goal reached", test_activity_goal_reached);
	run("measure: rules", test_measure_rules);
	run("measure: readings", test_measure_readings);
	run("measure: anything", test_measure_anything);
	run("sitting: rules", test_sit_rules);
	run("sitting: steps", test_sitting_steps);
	run("sitting: still", test_sitting_still);
	run("sitting: charger", test_sitting_charger);
#else
	run("health: no sensor", test_health_no_sensor);
	run("health: no heart rate", test_health_no_heart);
#endif
	/*
	 * The only group to publish system/screen. In order: each one starts from what the one
	 * before left, and the last leaves the motor faulty until a restart.
	 */
	run("haptics: topic", test_haptics_topic);
	run("haptics: screen never published", test_haptics_unpublished);
	run("haptics: pulses", test_haptics_pulses);
	run("haptics: interval", test_haptics_interval);
	run("haptics: handled late", test_haptics_delayed);
	run("haptics: stamps", test_haptics_stamps);
	run("haptics: alert", test_haptics_alert);
	run("haptics: invalid patterns", test_haptics_invalid);
	run("haptics: battery", test_haptics_battery);
	run("haptics: screen", test_haptics_screen);
	run("haptics: switch", test_haptics_switch);
	run("haptics: setting", test_haptics_setting);
	run("haptics: running", test_haptics_running);
	run("haptics: switch order", test_haptics_switch_order);
	run("haptics: expiry", test_haptics_expiry);
	run("haptics: start time", test_haptics_start_time);
	run("haptics: cut short", test_haptics_cut);
	run("haptics: no callback", test_haptics_no_callback);
	run("haptics: missing motor", test_haptics_missing);
	run("haptics: failed start", test_haptics_start_fails);
	run("haptics: stop tried again", test_haptics_stop_retry);
	run("score: valid", test_score_valid);
	run("score: next pulse", test_score_next);
	run("score: longest", test_score_longest);
	run("haptics score: topic", test_haptics_score_topic);
	run("haptics score: plays", test_haptics_score_plays);
	run("haptics score: start in the past, uptime wrap", test_haptics_score_past);
	run("haptics score: replaced and ended", test_haptics_score_replaced);
	run("haptics score: invalid", test_haptics_score_invalid);
	run("haptics score: late pulses", test_haptics_score_late);
	run("haptics score: haptics/play during one", test_haptics_score_and_play);
	run("haptics score: pulses that touch", test_haptics_score_touching);
	run("haptics score: dark screen", test_haptics_score_screen);
	run("haptics score: battery", test_haptics_score_battery);
	run("haptics score: silenced", test_haptics_score_silenced);
	run("haptics score: missing motor", test_haptics_score_missing);
	run("haptics: stop fault", test_haptics_stop_fault);
	/* Last: it erases what every group before it kept */
	run("storage: erase", test_storage_erase);
#endif

	printf("%d failure(s)\n", test_failures);
	exit(test_failures == 0 ? 0 : 1);
}

/*
 * An empty /user: in simulated flash; with
 * TEST_USER_LATER, the pattern test_trial.c looks for on it. Left as it is after a restart of
 * test_usage.c's.
 */
static int erase_user(void)
{
	const struct flash_area *fa;
	int rc;

#if defined(CONFIG_JANUS_USAGE_SAVE) && !defined(TEST_USER_LATER)
	if (test_usage_again())
		return 0;
#endif
#ifdef CONFIG_JANUS_HEALTH_HISTORY_SAVE
	if (test_activity_again())
		return 0;
#endif
	if (flash_area_open(PARTITION_ID(user_partition), &fa) != 0)
		return -1;
	rc = flash_area_erase(fa, 0, fa->fa_size);
#ifdef TEST_USER_LATER
	for (int b = 0; b < TEST_VENDOR_BLOCKS && rc == 0; b++) {
		/* A whole page: the flash is written a page at a time, as NAND is */
		static uint8_t buf[2048];

		for (uint32_t off = 0; off < TEST_VENDOR_SPAN && rc == 0; off += sizeof(buf)) {
			uint32_t at = test_vendor_at(b) + off;

			for (size_t i = 0; i < sizeof(buf); i++)
				buf[i] = test_vendor_byte(at + i);
			rc = flash_area_write(fa, at, buf, sizeof(buf));
		}
	}
#endif
	flash_area_close(fa);
	return rc;
}

/* The system's topics, which the services publish and handle, then the tests' own */
static const struct dc_topic **topic_table(size_t *count)
{
	const struct dc_topic **table = osal_malloc((dc_topic_count + 1) * sizeof(*table));

	if (table == NULL)
		return NULL;
	for (size_t i = 0; i < dc_topic_count; i++)
		table[i] = dc_topics[i];
	table[dc_topic_count] = &t_val;
	*count = dc_topic_count + 1;
	return table;
}

int main(void)
{
	const struct dc_topic **table;
	size_t count = 0;

	osal_kernel_init();
	if (erase_user() != 0) {
		printf("cannot erase /user\n");
		return 1;
	}
	table = topic_table(&count);
	if (table == NULL || dc_init(table, count) != DC_OK) {
		printf("cannot start the data center\n");
		return 1;
	}
	/* Power's boot: a kept saver, and maybe the charger */
	be_seed_saver_on = true;
	/* Do Not Disturb's: it was left on */
	be_seed_quiet_on = true;
#ifdef TEST_BOOT_CHARGING
	(void)adc_emul_const_raw_value_set(SIM_VBAT_ADC, SIM_VBAT_CHANNEL, sim_vbat_mv(86, true));
	emul_eta4662_input(SIM_CHARGER, true, EMUL_ETA4662_CHARGING);
	/* Read by the charger's driver once nINT is quiet, as on a watch booted on its charger */
	k_msleep(CONFIG_CHARGER_ETA4662_DEBOUNCE_MS + 10);
#endif
#ifdef TEST_POWER_CURVE
	/* Off the charger at 3.95 V, on the test's curve (power_curve.overlay) */
	(void)adc_emul_const_raw_value_set(SIM_VBAT_ADC, SIM_VBAT_CHANNEL, 3950);
#endif
#ifdef CONFIG_JANUS_HEALTH_HISTORY_SAVE
	test_activity_rtc();
#endif
	test_power_watch();
	test_health_watch();
	services_fill_user(test_fill);
#ifdef TEST_USER_LATER
	if (services_start(true) != 0) {
#else
	if (services_start(false) != 0) {
#endif
		printf("cannot start the services\n");
		return 1;
	}
	test_device_started();
	if (osal_thread_create("runner", runner, NULL, STACK_SIZE, RUNNER_PRIO) == NULL) {
		printf("cannot create the runner thread\n");
		return 1;
	}
	osal_kernel_start();
	return 1;
}
