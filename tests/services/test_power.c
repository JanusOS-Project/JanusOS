// SPDX-License-Identifier: GPL-3.0-only
/*
 * Copyright (c) 2026 Troy Mitchell <me@troy-y.org>
 *
 * Power tests: the power service on the simulator's battery (ports/sim/sim_vbat.h), driven
 * through Zephyr's emulators as the "battery" debug command does, the voltage on the emulated ADC
 * and the charger's input on the emulated ETA4662, and read through Zephyr's fuel gauge and
 * charger interfaces: the composite gauge on the ADC, and the ETA4662's driver on the chip.
 *
 * Storage gives power a saved "power/saver/on" = 1 at boot (be_seed_saver_on, main.c). Built
 * with TEST_BOOT_CHARGING, the battery is on the charger at boot as well, which turns it off.
 *
 * What power publishes is watched on a work queue of the tests' own, set up before the services
 * start so that nothing published at boot is missed. A charge change is only seen at the next
 * sample, so the groups wait a whole sample period after one; a charger change is told once the
 * charger's driver has read the chip, its debounce time after nINT (CHARGER_MS).
 */
#include "harness.h"

#include "services/services.h"
#include "storage/storage.h"

#include "datacenter/topics/power.h"
#include "datacenter/topics/settings.h"
#include "datacenter/topics/system.h"
#include "datacenter/topics/time.h"
#include "janus/drivers/emul_eta4662.h"
#include "sim_vbat.h"

#include <zephyr/device.h>
#include <zephyr/drivers/adc/adc_emul.h>
#include <zephyr/drivers/charger.h>

#include <string.h>

#define POLL_MS (CONFIG_JANUS_POWER_POLL_S * 1000)

/*
 * A charger change seen by power: the driver's debounce, then the driver's work queue telling
 * power, and power's own reading and publishing it
 */
#define CHARGER_MS   (CONFIG_CHARGER_ETA4662_DEBOUNCE_MS + 10)
#define LOW	     CONFIG_JANUS_POWER_LOW_PCT
#define CRITICAL     CONFIG_JANUS_POWER_CRITICAL_PCT
#define HYST	     CONFIG_JANUS_POWER_ALERT_HYST_PCT
#define SAVER_ON_BIT (1u << DC_SAVER_ON)

static dc_exec_t s_ex;

/* Every power/alert, in order, as "<kind>@<percent> " */
static char s_alerts[256];
/* How many times power/battery was published */
static int s_battery_pubs;

struct reply {
	osal_sem_t sem;
	int status;
};

static void on_alert(const struct dc_topic *t, const void *data, void *user)
{
	static const char *const kinds[] = {
		[DC_POWER_LOW] = "LOW",		[DC_POWER_CRITICAL] = "CRITICAL",
		[DC_POWER_PLUGGED] = "PLUGGED", [DC_POWER_UNPLUGGED] = "UNPLUGGED",
		[DC_POWER_FULL] = "FULL",	[DC_POWER_SAVER_OFF] = "SAVER_OFF",
	};
	const struct dc_power_alert *a = data;
	size_t n = strlen(s_alerts);

	(void)t;
	(void)user;
	snprintf(s_alerts + n, sizeof(s_alerts) - n, "%s@%u ",
		 a->kind < DC_ARRAY_SIZE(kinds) ? kinds[a->kind] : "?", (unsigned int)a->percent);
}

static void on_battery(const struct dc_topic *t, const void *data, void *user)
{
	(void)t;
	(void)data;
	(void)user;
	s_battery_pubs++;
}

void test_power_watch(void)
{
	osal_workq_t q = osal_workq_create("watch", STACK_SIZE, RUNNER_PRIO + 1);

	s_ex = q != NULL ? dc_exec_create_workq(q) : NULL;
	if (s_ex == NULL || dc_subscribe(&dc_power_alert, s_ex, on_alert, NULL) == NULL ||
	    dc_subscribe(&dc_power_battery, s_ex, on_battery, NULL) == NULL)
		printf("cannot watch power\n");
}

/* The alerts since the last call, and forget them */
static const char *alerts(void)
{
	static char got[sizeof(s_alerts)];

	memcpy(got, s_alerts, sizeof(got));
	s_alerts[0] = '\0';
	return got;
}

#define CHECK_ALERTS(want)                                                                       \
	do {                                                                                     \
		const char *got_ = alerts();                                                     \
		if (strcmp(got_, want) != 0) {                                                   \
			printf("  FAIL %s:%d: alerts \"%s\", want \"%s\"\n", __FILE__, __LINE__, \
			       got_, want);                                                      \
			test_failures++;                                                         \
		}                                                                                \
	} while (0)

/*
 * The battery's voltage, mv, or with mv 0 the one at pct on the gauge's curve (on its charging
 * curve on the charger); on the charger or not, and the charge's state on it
 */
static void set_battery(uint8_t pct, uint32_t mv, bool on, enum emul_eta4662_charge state)
{
	(void)adc_emul_const_raw_value_set(SIM_VBAT_ADC, SIM_VBAT_CHANNEL,
					   mv ? mv : sim_vbat_mv(pct, on));
	emul_eta4662_input(SIM_CHARGER, on, state);
}

/* The battery at pct and charge, seen by power: soon for the charger, at a sample if not */
static void battery(uint8_t pct, enum dc_charge charge, uint32_t wait_ms)
{
	set_battery(pct, 0, charge != DC_CHARGE_NONE,
		    charge == DC_CHARGE_FULL ? EMUL_ETA4662_DONE : EMUL_ETA4662_CHARGING);
	osal_sleep_ms(wait_ms);
}

/* The next reading of the voltage, once: glitch mV, then steady mV again */
static uint32_t s_glitch_mv, s_steady_mv;

static int glitch_read(const struct device *dev, unsigned int chan, void *data, uint32_t *result)
{
	ARG_UNUSED(dev);
	ARG_UNUSED(chan);
	ARG_UNUSED(data);
	*result = s_glitch_mv ? s_glitch_mv : s_steady_mv;
	s_glitch_mv = 0;
	return 0;
}

static void on_reply(int status, const void *result, void *user)
{
	struct reply *r = user;

	(void)result;
	r->status = status;
	osal_sem_post(r->sem);
}

/* power/saver_set with mask and v; the status it got */
static int saver_set(uint32_t mask, uint8_t on, uint8_t available, uint8_t reason)
{
	struct dc_power_saver_set a = {
		.mask = mask,
		.v = { .on = on, .available = available, .reason = reason },
	};
	struct reply r = { .sem = osal_sem_create(0, 1), .status = 1 };

	if (dc_call(&dc_power_saver_set, &a, sizeof(a), s_ex, on_reply, &r, 1000, NULL) != DC_OK ||
	    osal_sem_wait(r.sem, 2000) != OSAL_OK)
		r.status = 1;
	osal_sem_delete(r.sem);
	return r.status;
}

static struct dc_power_saver saver(void)
{
	struct dc_power_saver s = { 0xff, 0xff, 0xff };

	dc_read(&dc_power_saver, &s, sizeof(s));
	return s;
}

static struct dc_power_battery battery_now(void)
{
	struct dc_power_battery b = { 0xff, 0xff, 0xffff, 0xff, 0xff };

	dc_read(&dc_power_battery, &b, sizeof(b));
	return b;
}

struct kept {
	osal_sem_t done;
	int on;
};

static void kept_item(const char *key, const void *val, size_t len, void *user)
{
	struct kept *k = user;

	if (strcmp(key, "saver/on") == 0 && len == 1)
		k->on = *(const uint8_t *)val;
}

static void kept_done(int status, void *user)
{
	struct kept *k = user;

	(void)status;
	osal_sem_post(k->done);
}

/* What the flash keeps for the power saver, once what waits is written: 0, 1, or -1 for none */
static int saver_kept(void)
{
	struct kept k = { .done = osal_sem_create(0, 1), .on = -1 };

	CHECK_EQ(sto_kv_flush(), STO_OK);
	if (sto_kv_load("power", kept_item, kept_done, &k) != STO_OK ||
	    osal_sem_wait(k.done, 2000) != OSAL_OK)
		k.on = -2;
	osal_sem_delete(k.done);
	return k.on;
}

void test_power_boot(void)
{
	struct dc_power_battery b;
	struct dc_power_saver s;

	CHECK_EQ(services_wait_ready(CONFIG_JANUS_SVC_BOOT_WAIT_MS), 0);
	/* Published once, from the battery at boot (main.c) */
	b = battery_now();
#ifdef TEST_POWER_CURVE
	/*
	 * The curve's charge at 3.95 V off the charger, as read: the first sample is not smoothed
	 */
	CHECK_EQ(b.percent, 45);
	CHECK_EQ(b.millivolts, 3950);
#else
	/* 86 %, on the board's curve */
	CHECK_EQ(b.percent, 86);
	CHECK_EQ(b.millivolts, 3400 + 8 * 86);
#endif
	CHECK_EQ(s_battery_pubs, 1);
	s = saver();
#ifdef TEST_BOOT_CHARGING
	/* Kept on, but booted on the charger: off, and kept off */
	CHECK_EQ(b.charging, DC_CHARGE_CHARGING);
	CHECK_EQ(s.on, 0);
	CHECK_EQ(s.available, 0);
	CHECK_EQ(s.reason, DC_SAVER_CHARGING);
	CHECK_EQ(saver_kept(), 0);
	CHECK_ALERTS("SAVER_OFF@86 ");
	/* The rest of the groups start off the charger */
	battery(86, DC_CHARGE_NONE, CHARGER_MS);
	CHECK_ALERTS("UNPLUGGED@86 ");
	CHECK_EQ(saver().available, 1);
#else
	/* Kept on, off the charger: on */
	CHECK_EQ(b.charging, DC_CHARGE_NONE);
	CHECK_EQ(s.on, 1);
	CHECK_EQ(s.available, 1);
	CHECK_EQ(s.reason, DC_SAVER_OK);
	CHECK_ALERTS("");
	/* The groups up to the saver's run with it off */
	CHECK_EQ(saver_set(SAVER_ON_BIT, 0, 0, 0), DC_OK);
	CHECK_EQ(saver_kept(), 0);
#endif
}

#ifdef CONFIG_JANUS_POWER_MINUTE_POLL
void test_power_minute(void)
{
	struct dc_time_clock c = { 0 };

	osal_sleep_ms(3100);
	set_battery(81, 0, false, EMUL_ETA4662_CHARGING);
	/* A stale publication must not be mistaken for a new minute. */
	CHECK_EQ(dc_publish(&dc_time_clock, &c, sizeof(c)), DC_OK);
	osal_sleep_ms(10);
	CHECK_EQ(battery_now().percent, 86);
	c.minute_uptime_ms = osal_time_ms();
	CHECK_EQ(dc_publish(&dc_time_clock, &c, sizeof(c)), DC_OK);
	osal_sleep_ms(10);
	CHECK_EQ(battery_now().percent, 81);

	set_battery(79, 0, false, EMUL_ETA4662_CHARGING);
	c.minute_uptime_ms = osal_time_ms();
	CHECK_EQ(dc_publish(&dc_time_clock, &c, sizeof(c)), DC_OK);
	osal_sleep_ms(10);
	CHECK_EQ(battery_now().percent, 81);

	/* A charger edge bypasses the minute and its duplicate guard. */
	battery(77, DC_CHARGE_CHARGING, CHARGER_MS);
	CHECK_EQ(battery_now().charging, DC_CHARGE_CHARGING);
	CHECK_EQ(battery_now().percent, 77);
	test_stop_rtc();
	set_battery(80, 0, true, EMUL_ETA4662_CHARGING);
	osal_sleep_ms(POLL_MS);
	CHECK_EQ(battery_now().percent, 77);
	osal_sleep_ms(2200);
	CHECK_EQ(battery_now().percent, 80);
}

#if CONFIG_JANUS_POWER_DARK_POLL_S > CONFIG_JANUS_POWER_POLL_S
#define DARK_MS (CONFIG_JANUS_POWER_DARK_POLL_S * 1000)

/* The start of a minute as the clock tells it, and the charge after it */
static uint8_t minute(void)
{
	struct dc_time_clock c = { .minute_uptime_ms = osal_time_ms() };

	CHECK_EQ(dc_publish(&dc_time_clock, &c, sizeof(c)), DC_OK);
	osal_sleep_ms(10);
	return battery_now().percent;
}

static void screen(enum dc_screen_state state)
{
	struct dc_system_screen s = { .state = state };

	CHECK_EQ(dc_publish(&dc_system_screen, &s, sizeof(s)), DC_OK);
	osal_sleep_ms(10);
}

static int broken_read(const struct device *dev, unsigned int chan, void *data, uint32_t *result)
{
	ARG_UNUSED(dev);
	ARG_UNUSED(chan);
	ARG_UNUSED(data);
	ARG_UNUSED(result);
	return -EIO;
}

/* The next reading in the dark fails, and the battery is at pct after it */
static void miss(uint8_t pct)
{
	uint8_t was = battery_now().percent;

	(void)adc_emul_raw_value_func_set(SIM_VBAT_ADC, SIM_VBAT_CHANNEL, broken_read, NULL);
	osal_sleep_ms(DARK_MS + 2200);
	set_battery(pct, 0, false, EMUL_ETA4662_CHARGING);
	CHECK_EQ(battery_now().percent, was);
}

/* A smoothed charge is followed as with the screen on until it is the one read. */
void test_power_dark_smooth(void)
{
	test_stop_rtc();
	osal_sleep_ms(3100);
	screen(DC_SCREEN_ON);
	set_battery(83, 0, false, EMUL_ETA4662_CHARGING);
	CHECK_EQ(minute(), 85);
	screen(DC_SCREEN_OFF);
	for (uint8_t pct = 84; pct >= 83; pct--) {
		osal_sleep_ms(POLL_MS - 10);
		CHECK_EQ(minute(), pct);
	}
	set_battery(82, 0, false, EMUL_ETA4662_CHARGING);
	osal_sleep_ms(POLL_MS - 10);
	CHECK_EQ(minute(), 83);

	/* One which the direction of the current keeps from moving is not on its way. */
	set_battery(90, 0, false, EMUL_ETA4662_CHARGING);
	osal_sleep_ms(DARK_MS - POLL_MS - 10);
	CHECK_EQ(minute(), 83);
	set_battery(82, 0, false, EMUL_ETA4662_CHARGING);
	osal_sleep_ms(POLL_MS - 10);
	CHECK_EQ(minute(), 83);
}

void test_power_dark(void)
{
	test_stop_rtc();
	osal_sleep_ms(3100);
	screen(DC_SCREEN_ON);
	set_battery(81, 0, false, EMUL_ETA4662_CHARGING);
	CHECK_EQ(minute(), 81);

	/* In the dark only the last minute of the longer period takes a reading. */
	screen(DC_SCREEN_OFF);
	set_battery(79, 0, false, EMUL_ETA4662_CHARGING);
	for (int at = POLL_MS; at < DARK_MS; at += POLL_MS) {
		osal_sleep_ms(POLL_MS - 10);
		CHECK_EQ(minute(), 81);
	}
	osal_sleep_ms(POLL_MS - 10);
	CHECK_EQ(minute(), 79);

	/* Without a clock its deadline follows two seconds later. */
	set_battery(77, 0, false, EMUL_ETA4662_CHARGING);
	osal_sleep_ms(DARK_MS + 1900);
	CHECK_EQ(battery_now().percent, 79);
	osal_sleep_ms(200);
	CHECK_EQ(battery_now().percent, 77);

	/* The screen shows an old reading for two seconds, a fresh one for the usual period. */
	set_battery(75, 0, false, EMUL_ETA4662_CHARGING);
	osal_sleep_ms(POLL_MS + 5000);
	screen(DC_SCREEN_ON);
	osal_sleep_ms(1900);
	CHECK_EQ(battery_now().percent, 77);
	osal_sleep_ms(200);
	CHECK_EQ(battery_now().percent, 75);
	set_battery(74, 0, false, EMUL_ETA4662_CHARGING);
	screen(DC_SCREEN_OFF);
	screen(DC_SCREEN_ON);
	osal_sleep_ms(POLL_MS);
	CHECK_EQ(battery_now().percent, 75);
	osal_sleep_ms(2200);
	CHECK_EQ(battery_now().percent, 74);

	/* A failed reading is repeated after the usual period, or soon for the screen. */
	screen(DC_SCREEN_OFF);
	miss(73);
	osal_sleep_ms(POLL_MS);
	CHECK_EQ(minute(), 73);
	miss(72);
	screen(DC_SCREEN_ON);
	osal_sleep_ms(1900);
	CHECK_EQ(battery_now().percent, 73);
	osal_sleep_ms(200);
	CHECK_EQ(battery_now().percent, 72);

	/* The charger and a low battery keep the short period in the dark. */
	screen(DC_SCREEN_OFF);
	battery(74, DC_CHARGE_CHARGING, CHARGER_MS);
	CHECK_EQ(battery_now().charging, DC_CHARGE_CHARGING);
	set_battery(76, 0, true, EMUL_ETA4662_CHARGING);
	osal_sleep_ms(POLL_MS);
	CHECK_EQ(minute(), 76);
	battery(LOW - 1, DC_CHARGE_NONE, CHARGER_MS);
	CHECK_EQ(battery_now().level, DC_BATTERY_LOW);
	set_battery(CRITICAL - 1, 0, false, EMUL_ETA4662_CHARGING);
	osal_sleep_ms(POLL_MS);
	CHECK_EQ(minute(), CRITICAL - 1);
	CHECK_EQ(battery_now().level, DC_BATTERY_CRITICAL);
}
#endif
#endif

void test_power_samples(void)
{
	struct dc_power_battery by_hand = { .percent = 5, .charging = 0, .millivolts = 3500 };
	int pubs = s_battery_pubs;

	/* Nothing changed: samples publish nothing */
	osal_sleep_ms(3 * POLL_MS);
	CHECK_EQ(s_battery_pubs, pubs);
	/* The voltage alone is not a change: still 86 % on the curve */
	set_battery(0, 3400 + 8 * 86 + 4, false, EMUL_ETA4662_CHARGING);
	osal_sleep_ms(POLL_MS);
	CHECK_EQ(s_battery_pubs, pubs);
	/* A new charge, at the next sample, with the voltage of then */
	battery(80, DC_CHARGE_NONE, POLL_MS);
	CHECK_EQ(s_battery_pubs, pubs + 1);
	CHECK_EQ(battery_now().percent, 80);
	CHECK_EQ(battery_now().millivolts, 3400 + 8 * 80);
	CHECK_ALERTS("");
	/*
	 * A value set by hand (dc set) only lasts until the next sample. Not counted: the watcher
	 * may get the two values coalesced into one.
	 */
	dc_publish(&dc_power_battery, &by_hand, sizeof(by_hand));
	osal_sleep_ms(POLL_MS);
	CHECK_EQ(battery_now().percent, 80);
	CHECK_ALERTS("");
}

void test_power_charger(void)
{
	int pubs = s_battery_pubs;

	/* Not at the next sample: once the charger's driver has read the chip */
	battery(80, DC_CHARGE_CHARGING, CHARGER_MS);
	CHECK_EQ(s_battery_pubs, pubs + 1);
	CHECK_EQ(battery_now().charging, DC_CHARGE_CHARGING);
	CHECK_ALERTS("PLUGGED@80 ");
	battery(100, DC_CHARGE_FULL, CHARGER_MS);
	CHECK_EQ(battery_now().charging, DC_CHARGE_FULL);
	CHECK_EQ(battery_now().percent, 100);
	CHECK_ALERTS("FULL@100 ");
	battery(100, DC_CHARGE_NONE, CHARGER_MS);
	CHECK_EQ(battery_now().charging, DC_CHARGE_NONE);
	CHECK_ALERTS("UNPLUGGED@100 ");
	/* Straight to full: plugged in and full */
	battery(100, DC_CHARGE_FULL, CHARGER_MS);
	CHECK_ALERTS("PLUGGED@100 FULL@100 ");
	battery(100, DC_CHARGE_NONE, CHARGER_MS);
	CHECK_ALERTS("UNPLUGGED@100 ");
	CHECK_EQ(s_battery_pubs, pubs + 5);
	/*
	 * On the charger with the charge stopped, as by a fault: not charging, through a whole
	 * sample and the charger telling it was plugged in; charging, as soon as it is told, once
	 * the charge goes on
	 */
	set_battery(70, 0, true, EMUL_ETA4662_STOPPED);
	osal_sleep_ms(POLL_MS);
	CHECK_EQ(battery_now().charging, DC_CHARGE_NONE);
	CHECK_EQ(battery_now().supply, DC_SUPPLY_EXTERNAL);
	CHECK_EQ(saver().available, 0);
	CHECK_ALERTS("PLUGGED@70 ");
	battery(70, DC_CHARGE_CHARGING, CHARGER_MS);
	CHECK_EQ(battery_now().charging, DC_CHARGE_CHARGING);
	CHECK_ALERTS("");
	battery(70, DC_CHARGE_NONE, CHARGER_MS);
	CHECK_ALERTS("UNPLUGGED@70 ");
}

void test_power_levels(void)
{
	battery(LOW + 2, DC_CHARGE_NONE, POLL_MS);
	CHECK_ALERTS("");
	/* At the level is not below it yet */
	battery(LOW, DC_CHARGE_NONE, POLL_MS);
	CHECK_ALERTS("");
	battery(LOW - 1, DC_CHARGE_NONE, POLL_MS);
	CHECK_ALERTS("LOW@9 ");
	/* Wobbling around the level, below the level and HYST above it: told once */
	battery(LOW, DC_CHARGE_NONE, POLL_MS);
	battery(LOW + 1, DC_CHARGE_NONE, POLL_MS);
	battery(LOW - 1, DC_CHARGE_NONE, POLL_MS);
	battery(LOW + HYST - 1, DC_CHARGE_NONE, POLL_MS);
	CHECK_EQ(battery_now().level, DC_BATTERY_LOW);
	battery(LOW - 1, DC_CHARGE_NONE, POLL_MS);
	CHECK_ALERTS("");
	/* Back up to the level and HYST: told again */
	battery(LOW + HYST, DC_CHARGE_NONE, POLL_MS);
	CHECK_EQ(battery_now().level, DC_BATTERY_OK);
	battery(LOW - 1, DC_CHARGE_NONE, POLL_MS);
	CHECK_ALERTS("LOW@9 ");
	battery(CRITICAL, DC_CHARGE_NONE, POLL_MS);
	CHECK_ALERTS("");
	battery(CRITICAL - 1, DC_CHARGE_NONE, POLL_MS);
	CHECK_ALERTS("CRITICAL@2 ");
	/* Both levels in one sample: LOW first */
	battery(50, DC_CHARGE_NONE, POLL_MS);
	battery(CRITICAL - 1, DC_CHARGE_NONE, POLL_MS);
	CHECK_ALERTS("LOW@2 CRITICAL@2 ");
	CHECK_EQ(battery_now().level, DC_BATTERY_CRITICAL);
	battery(86, DC_CHARGE_NONE, POLL_MS);
	CHECK_ALERTS("");
}

static int preferences(struct dc_settings_display v)
{
	struct dc_settings_display_set update = {
		.mask = BIT(DC_DISPLAY_BRIGHTNESS) | BIT(DC_DISPLAY_RAISE_TO_WAKE) |
			BIT(DC_DISPLAY_TIMEOUT_S),
		.v = v,
	};
	struct reply r = { .sem = osal_sem_create(0, 1), .status = 1 };

	if (dc_call(&dc_settings_display_set, &update, sizeof(update), s_ex, on_reply, &r, 1000,
		    NULL) != DC_OK ||
	    osal_sem_wait(r.sem, 2000) != OSAL_OK)
		r.status = 1;
	osal_sem_delete(r.sem);
	return r.status;
}

static struct dc_power_profile effective(void)
{
	struct dc_power_profile profile = { 0 };

	/* Drain the lower priority system executor. */
	osal_sleep_ms(5);
	CHECK_EQ(dc_read(&dc_power_profile, &profile, sizeof(profile)), DC_OK);
	return profile;
}

void test_power_saver(void)
{
	struct dc_power_saver s;
	struct dc_settings_display saved, changed = {
		.brightness = 73,
		.raise_to_wake = 0,
		.timeout_s = 45,
	};
	struct dc_power_profile profile;

	/* Off the charger: off and on as asked, and kept */
	CHECK_EQ(saver_set(SAVER_ON_BIT, 0, 0, 0), DC_OK);
	CHECK_EQ(saver().on, 0);
	CHECK_EQ(saver_kept(), 0);
	CHECK_EQ(saver_set(SAVER_ON_BIT, 1, 0, 0), DC_OK);
	CHECK_EQ(saver().on, 1);
	CHECK_EQ(saver_kept(), 1);

	profile = effective();
	CHECK(profile.slow_advertising && !profile.wrist);
	CHECK(profile.timeout_s <= 5 && profile.brightness <= 25);
	/* Recompute from the latest preferences after a charger exit. */
	CHECK_EQ(dc_read(&dc_settings_display, &saved, sizeof(saved)), DC_OK);
	CHECK_EQ(preferences(changed), DC_OK);
	profile = effective();
	CHECK_EQ(profile.timeout_s, 5);
	CHECK_EQ(profile.brightness, 25);
	CHECK(!profile.wrist);

	/* Only "on" may be asked for, and only 0 or 1: nothing changes otherwise */
	CHECK_EQ(saver_set(0, 0, 0, 0), DC_EINVAL);
	CHECK_EQ(saver_set(SAVER_ON_BIT | 1u << DC_SAVER_AVAILABLE, 0, 1, 0), DC_EINVAL);
	CHECK_EQ(saver_set(SAVER_ON_BIT | 1u << DC_SAVER_REASON, 0, 1, 0), DC_EINVAL);
	CHECK_EQ(saver_set(1u << 3, 0, 0, 0), DC_EINVAL);
	CHECK_EQ(saver_set(SAVER_ON_BIT, 2, 0, 0), DC_EINVAL);
	CHECK_EQ(saver().on, 1);

	/* Plugged in while on: off, not available, kept off, told after the plug */
	battery(86, DC_CHARGE_CHARGING, CHARGER_MS);
	s = saver();
	CHECK_EQ(s.on, 0);
	CHECK_EQ(s.available, 0);
	CHECK_EQ(s.reason, DC_SAVER_CHARGING);
	CHECK_EQ(saver_kept(), 0);
	CHECK_ALERTS("PLUGGED@86 SAVER_OFF@86 ");
	profile = effective();
	CHECK(!profile.slow_advertising && !profile.wrist);
	CHECK_EQ(profile.timeout_s, 45);
	CHECK_EQ(profile.brightness, 73);

	/* While charging: on is refused and changes nothing, off is fine */
	CHECK_EQ(saver_set(SAVER_ON_BIT, 1, 0, 0), DC_EBUSY);
	CHECK_EQ(saver().on, 0);
	CHECK_EQ(saver_set(SAVER_ON_BIT, 0, 0, 0), DC_OK);

	/* Full is charging too */
	battery(100, DC_CHARGE_FULL, CHARGER_MS);
	CHECK_EQ(saver_set(SAVER_ON_BIT, 1, 0, 0), DC_EBUSY);
	CHECK_EQ(saver().available, 0);

	/* Unplugged: available again, still off */
	battery(100, DC_CHARGE_NONE, CHARGER_MS);
	s = saver();
	CHECK_EQ(s.on, 0);
	CHECK_EQ(s.available, 1);
	CHECK_EQ(s.reason, DC_SAVER_OK);
	CHECK_ALERTS("FULL@100 UNPLUGGED@100 ");
	profile = effective();
	CHECK(!profile.slow_advertising && !profile.wrist);
	CHECK_EQ(profile.timeout_s, 45);
	CHECK_EQ(profile.brightness, 73);
	CHECK_EQ(preferences(saved), DC_OK);
	CHECK_EQ(saver_set(SAVER_ON_BIT, 1, 0, 0), DC_OK);
	CHECK_EQ(saver().on, 1);
	CHECK_EQ(saver_set(SAVER_ON_BIT, 0, 0, 0), DC_OK);
	/* Written now: the storage groups after this count the writes */
	CHECK_EQ(saver_kept(), 0);
}

/*
 * Wait for the next sample that publishes, up to two periods; then the charge it published.
 * Waited for rather than slept, so that the steps after it come half a period off the samples.
 */
static int next_published(void)
{
	int pubs = s_battery_pubs;

	for (int t = 0; t < 2 * POLL_MS && s_battery_pubs == pubs; t += 100)
		osal_sleep_ms(100);
	osal_sleep_ms(POLL_MS / 2);
	return battery_now().percent;
}

/*
 * janus.services.power_curve: the voltage averaged over a few readings, the highest and lowest
 * dropped; the charge from it, on the gauge's curve off the charger and on its
 * ocv-charging-capacity-table-0 on it (power_curve.overlay), and moved by 1 % a sample, up only
 * on the charger and down only off it. The gauge's own charge is not used.
 */
void test_power_curve(void)
{
	/* At 45 % off the charger. 3.8 V is 30 %: down by 1 % a sample */
	set_battery(99, 3800, false, EMUL_ETA4662_CHARGING);
	CHECK_EQ(next_published(), 44);
	CHECK_EQ(battery_now().millivolts, 3800);
	/* A reading thrown off is one of the highest, dropped from the average */
	s_steady_mv = 3800;
	s_glitch_mv = 5000;
	(void)adc_emul_raw_value_func_set(SIM_VBAT_ADC, SIM_VBAT_CHANNEL, glitch_read, NULL);
	osal_sleep_ms(2 * POLL_MS);
	CHECK_EQ(battery_now().millivolts, 3800);
	CHECK_EQ(battery_now().percent, 42);
	/* Off the charger, a higher voltage does not raise it */
	set_battery(0, 4300, false, EMUL_ETA4662_CHARGING);
	osal_sleep_ms(2 * POLL_MS);
	CHECK_EQ(battery_now().percent, 42);
	/* On the charger, 4.3 V is 70 % on its curve: up by 1 % a sample, and never down */
	set_battery(0, 4300, true, EMUL_ETA4662_CHARGING);
	CHECK_EQ(next_published(), 43);
	CHECK_EQ(battery_now().charging, DC_CHARGE_CHARGING);
	osal_sleep_ms(3 * POLL_MS);
	CHECK_EQ(battery_now().percent, 46);
	set_battery(0, 3600, true, EMUL_ETA4662_CHARGING);
	osal_sleep_ms(2 * POLL_MS);
	CHECK_EQ(battery_now().percent, 46);
	/* Off the charger again, at its curve's 0 %: down again, from the unplug's sample on */
	set_battery(0, 3500, false, EMUL_ETA4662_CHARGING);
	CHECK_EQ(next_published(), 45);
	CHECK_EQ(battery_now().charging, DC_CHARGE_NONE);
	osal_sleep_ms(POLL_MS);
	CHECK_EQ(battery_now().percent, 44);
	alerts();

	/* With no current sensor, a lost bus cannot prove a discharge. */
	emul_eta4662_silent(SIM_CHARGER, true);
	set_battery(0, 4300, false, EMUL_ETA4662_CHARGING);
	CHECK_EQ(next_published(), 45);
	CHECK_EQ(battery_now().charging, DC_CHARGE_UNKNOWN);
	CHECK_EQ(battery_now().supply, DC_SUPPLY_UNKNOWN);
	CHECK_EQ(battery_now().millivolts, 4300);
	CHECK_EQ(saver().available, 1);
	set_battery(0, 3500, false, EMUL_ETA4662_CHARGING);
	CHECK_EQ(next_published(), 44);
	emul_eta4662_silent(SIM_CHARGER, false);
	CHECK_EQ(next_published(), 43);
	CHECK_EQ(battery_now().charging, DC_CHARGE_NONE);
	CHECK_ALERTS("");
	/* Above that: it stays there, and does not run empty in the tests that follow */
	set_battery(0, 3950, false, EMUL_ETA4662_CHARGING);
}
