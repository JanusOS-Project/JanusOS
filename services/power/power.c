// SPDX-License-Identifier: GPL-3.0-only
/*
 * Copyright (c) 2026 Troy Mitchell <me@troy-y.org>
 *
 * The power service: the battery and the power saver.
 *
 * One work item on the system work queue samples the battery, every CONFIG_JANUS_POWER_POLL_S
 * and as soon as the charger says it was plugged in, unplugged or is full. In the dark, off the
 * charger and not yet low, every CONFIG_JANUS_POWER_DARK_POLL_S is enough. power/battery is
 * published when a reading's charge or charging state is not what it holds (the voltage only
 * comes along); power/alert when, from the last reading, the charge fell below a level, or
 * the charger was plugged in, unplugged or got full.
 *
 * With CONFIG_JANUS_POWER_SMOOTH, the charge published moves by 1 % a sample towards the one
 * read. A known state constrains direction. With unknown status, track the voltage estimate
 * in either direction. The backend can average the voltage and select a battery curve.
 *
 * The power saver's rule is the service's own: it cannot be on while charging. Plugged in, it
 * goes off and stays off once unplugged; power/saver_set asking for it while charging gets
 * DC_EBUSY. Only "on" is kept, in storage under power/saver/on, loaded at boot before the UI
 * starts (services_wait_ready()).
 *
 * The charger's current follows the screen (system/screen):
 * CONFIG_JANUS_POWER_SCREEN_ON_MA while it is on, CONFIG_JANUS_POWER_SCREEN_OFF_MA while it is
 * dark; left as JBM set it until the screen's state is first published.
 */
#include "core/svc.h"
#include "power/power_hw.h"
#include "services/services.h"
#ifdef CONFIG_JANUS_POWER_MONITOR
#include "trace/power.h"
#endif
#ifdef CONFIG_JANUS_USAGE
#include "trace/usage.h"
#endif
#include "storage/storage.h"

#include "datacenter/datacenter.h"
#include "datacenter/topics/power.h"
#include "power/level.h"
#include "datacenter/topics/system.h"
#include "datacenter/topics/time.h"
#include "osal/osal.h"
#include "osal/log.h"

#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>

LOG_MODULE_DECLARE(svc_power, CONFIG_JANUS_SVC_POWER_LOG_LEVEL);

#define SAVER_KEY "power/saver/on"

_Static_assert(CONFIG_JANUS_POWER_CRITICAL_PCT < CONFIG_JANUS_POWER_LOW_PCT,
	       "CONFIG_JANUS_POWER_CRITICAL_PCT must be below CONFIG_JANUS_POWER_LOW_PCT");

static osal_work_t s_sample;
static osal_work_t s_deadline;

#ifdef CONFIG_JANUS_POWER_MINUTE_POLL
#define SLOP_MS 2000u
#else
#define SLOP_MS 0u
#endif
/* From the screen coming on to the reading that replaces an old one */
#define WAKE_MS 2000u

/* The rest of this block is only touched on the system work queue */
/* When the last reading was tried, and whether one was */
static uint32_t s_attempt;
static bool s_attempted;
static bool s_dark;
/* The last reading, and whether there was one */
static struct dc_power_battery s_battery;
static bool s_sampled;
/* The last try to read failed */
static bool s_failed;
/* The last reading moved the published charge, which is not the one read yet */
static bool s_moving;
/* Whether the loaded saver was applied */
static bool s_saver_final;

/*
 * Guards the saver, which the boot thread may publish with its defaults (saver_defaults()),
 * and the charging state it is judged by.
 */
static osal_mutex_t s_lock;
static struct dc_power_saver s_saver;
/* Whether s_saver was published, with the defaults or the loaded value */
static bool s_saver_published;
/* Keep the last known input across unreadable samples. */
static uint8_t s_supply;
/* A gauge can report charging even when no online sensor exists. */
static bool s_on_power;

/* Written on the storage thread before the load is done, read on the system work queue after */
static uint8_t s_loaded_on;
static bool s_load_done;

static struct svc_boot s_boot;

static bool charging_or_full(uint8_t state)
{
	return state == DC_CHARGE_CHARGING || state == DC_CHARGE_FULL;
}

static void alert(enum dc_power_alert_kind kind, uint8_t percent)
{
	struct dc_power_alert a = { .kind = kind, .percent = percent };

	dc_publish(&dc_power_alert, &a, sizeof(a));
}

/*
 * Apply the rule to s_saver for the current power source and publish it if it changed, or
 * always if force. Turning the saver off for the charger is kept and told (SAVER_OFF).
 * s_lock held.
 */
static void saver_update(bool force)
{
	struct dc_power_saver was = s_saver;
	bool charging = s_on_power;

	s_saver.available = !charging;
	s_saver.reason = charging ? DC_SAVER_CHARGING : DC_SAVER_OK;
	if (charging && s_saver.on) {
		s_saver.on = 0;
		sto_kv_save(SAVER_KEY, &s_saver.on, sizeof(s_saver.on));
		alert(DC_POWER_SAVER_OFF, s_battery.percent);
	}
	if (force || memcmp(&was, &s_saver, sizeof(was)) != 0)
		dc_publish(&dc_power_saver, &s_saver, sizeof(s_saver));
	s_saver_published = true;
}

/* svc_boot_loaded()'s publish: the saver as loaded, under the rule. On the system work queue. */
static void saver_loaded(void *arg)
{
	(void)arg;
	osal_mutex_lock(s_lock, OSAL_WAIT_FOREVER);
	s_saver.on = s_loaded_on;
	saver_update(true);
	osal_mutex_unlock(s_lock);
}

/*
 * The boot is late: the saver off, until the loaded value comes. On the boot thread. Before the
 * first sample, there is no evidence of external power.
 */
static void saver_defaults(void)
{
	osal_mutex_lock(s_lock, OSAL_WAIT_FOREVER);
	s_saver.on = 0;
	saver_update(true);
	osal_mutex_unlock(s_lock);
}

/* Keep the band on the state as well as the edge on power/alert.
 * The GUI may start after the first reading or miss a queued event. */
static uint8_t level(uint8_t percent)
{
	uint8_t previous = s_battery.level;

	if (power_below(previous == DC_BATTERY_CRITICAL, percent, CONFIG_JANUS_POWER_CRITICAL_PCT,
			CONFIG_JANUS_POWER_ALERT_HYST_PCT))
		return DC_BATTERY_CRITICAL;
	if (power_below(previous >= DC_BATTERY_LOW, percent, CONFIG_JANUS_POWER_LOW_PCT,
			CONFIG_JANUS_POWER_ALERT_HYST_PCT))
		return DC_BATTERY_LOW;
	return DC_BATTERY_OK;
}

/*
 * The charge to publish for one read, with CONFIG_JANUS_POWER_SMOOTH: from the last one
 * published, one point toward the estimate when the charge direction permits it
 */
static uint8_t smoothed(const struct power_sample *s)
{
#ifdef CONFIG_JANUS_POWER_SMOOTH
	uint8_t was = s_battery.percent;

	if (!s_sampled)
		return s->percent;
	if (s->percent > was && s->charge != DC_CHARGE_NONE)
		return was + 1;
	if (s->percent < was && !charging_or_full(s->charge))
		return was - 1;
	return was;
#else
	return s->percent;
#endif
}

/*
 * What one reading changes: power/battery when the charge or the charging state is not the
 * value it has now (so that a value set by hand, dc set, goes at the next sample), the alerts
 * against the last reading, and the saver when the charging state changed.
 */
static void sampled(const struct power_sample *s)
{
	struct dc_power_battery b = {
		.percent = smoothed(s),
		.charging = s->charge,
		.millivolts = s->millivolts,
		.supply = s->supply,
	};
	struct dc_power_battery now;
	uint8_t supply = b.supply;
	bool charge_changed = s_sampled && b.charging != s_battery.charging;
	bool input_changed = supply != DC_SUPPLY_UNKNOWN && supply != s_supply;

	b.level = level(b.percent);

#ifdef CONFIG_JANUS_POWER_MONITOR
	pmon_sample(&(struct pmon_reading){
		.mv = s->millivolts,
		.raw_pct = s->percent,
		.pct = b.percent,
		.charge = s->charge,
		.quality = s->quality,
	});
#endif
	if (dc_read(&dc_power_battery, &now, sizeof(now)) != DC_OK || now.percent != b.percent ||
	    now.charging != b.charging || now.supply != b.supply || now.level != b.level) {
		if (b.charging == DC_CHARGE_UNKNOWN)
			LOG_INF("battery %u%%, %u mV, charge unknown", b.percent, b.millivolts);
		else
			LOG_INF("battery %u%%, %u mV, charge state %u", b.percent, b.millivolts,
				b.charging);
		dc_publish(&dc_power_battery, &b, sizeof(b));
	}
	if (input_changed && s_supply != DC_SUPPLY_UNKNOWN)
		alert(supply == DC_SUPPLY_EXTERNAL ? DC_POWER_PLUGGED : DC_POWER_UNPLUGGED,
		      b.percent);
	if (charge_changed && b.charging == DC_CHARGE_FULL &&
	    s_battery.charging != DC_CHARGE_UNKNOWN)
		alert(DC_POWER_FULL, b.percent);
	/* Keep LOW before CRITICAL when one sample crosses both. */
	if (b.level >= DC_BATTERY_LOW && s_battery.level < DC_BATTERY_LOW)
		alert(DC_POWER_LOW, b.percent);
	if (b.level == DC_BATTERY_CRITICAL && s_battery.level != DC_BATTERY_CRITICAL)
		alert(DC_POWER_CRITICAL, b.percent);
	s_moving = b.percent != s->percent && b.percent != s_battery.percent;
	s_battery = b;
	s_sampled = true;

	osal_mutex_lock(s_lock, OSAL_WAIT_FOREVER);
	if (input_changed)
		s_supply = supply;
	if (supply != DC_SUPPLY_UNKNOWN || b.charging != DC_CHARGE_UNKNOWN)
		s_on_power = s_supply == DC_SUPPLY_EXTERNAL || charging_or_full(b.charging);
#ifdef CONFIG_JANUS_USAGE
	usage_set(USAGE_SUPPLY, s_on_power);
#endif
	if (s_saver_published)
		saver_update(false);
	osal_mutex_unlock(s_lock);
}

/* The time from one reading to the next. The long one is for a charge that is known. */
static uint32_t period_ms(void)
{
	if (s_dark && !s_on_power && s_battery.level == DC_BATTERY_OK && !s_failed && !s_moving)
		return CONFIG_JANUS_POWER_DARK_POLL_S * 1000u;
	return CONFIG_JANUS_POWER_POLL_S * 1000u;
}

/*
 * The deadline of the next reading: a period after the last one, or soon if that is over. A
 * charger edge can queue s_sample even during a read. Rearming the periodic deadline must never
 * unlink that pending work, so it is an item of its own.
 */
static void plan(void)
{
	uint32_t due = period_ms() + SLOP_MS;
	uint32_t since = osal_time_ms() - s_attempt;

	osal_work_schedule(s_deadline, since < due ? due - since : WAKE_MS);
}

static void on_sample(void *arg)
{
	struct power_sample s;

	(void)arg;
	s_attempt = osal_time_ms();
	s_attempted = true;
	s_failed = power_hw_read(&s) != 0;
	if (!s_failed) {
		sampled(&s);
	} else {
#ifdef CONFIG_JANUS_POWER_MONITOR
		pmon_sample(NULL);
#endif
		LOG_ERR("cannot read the battery");
	}
	plan();

	/*
	 * The saver once loaded, even without a reading: judged by the last one, or as off the
	 * charger. Outside s_lock: svc_boot_loaded() takes core's lock first, as
	 * saver_defaults() does.
	 */
	if (s_load_done && !s_saver_final) {
		s_saver_final = true;
		svc_boot_loaded(&s_boot, saver_loaded, NULL);
	}
}

void services_read_battery(void)
{
	osal_work_submit(s_sample);
}

static void on_deadline(void *arg)
{
	(void)arg;
#ifdef CONFIG_JANUS_POWER_STATS
	pmon_task(PMON_POLL);
#endif
	osal_work_submit(s_sample);
}

#ifdef CONFIG_JANUS_POWER_MINUTE_POLL
static void on_minute(const struct dc_topic *t, const void *data, void *user)
{
	const struct dc_time_clock *c = data;
	uint32_t now = osal_time_ms();
	/* Skip the minutes before the last one of a longer period */
	uint32_t covered = period_ms() - CONFIG_JANUS_POWER_POLL_S * 1000u + SLOP_MS;

	(void)t;
	(void)user;
	/* Ignore a replay, a mid-minute clock change or a minute already
	 * covered by a fresh reading. Uptime subtraction allows wrap. */
	if (now - c->minute_uptime_ms > SLOP_MS || (s_attempted && now - s_attempt <= covered))
		return;
#ifdef CONFIG_JANUS_POWER_STATS
	pmon_task(PMON_ALIGNED);
#endif
	osal_work_submit(s_sample);
}
#endif

/* The charger changed: sample now. Maybe in an interrupt. */
static void on_changed(void)
{
#ifdef CONFIG_JANUS_POWER_STATS
	pmon_task(PMON_CHARGER);
#endif
	osal_work_submit(s_sample);
}

/* Each key loaded under "power", on the storage thread */
static void on_item(const char *key, const void *val, size_t len, void *user)
{
	(void)user;
	if (strcmp(key, "saver/on") != 0) {
		/* Not one of ours any more: drop it */
		char full[CONFIG_JANUS_STORAGE_KEY_MAX + 1];

		snprintf(full, sizeof(full), "power/%s", key);
		sto_kv_delete(full);
		return;
	}
	/* Of another size: the default, off, as settings does with a field whose type changed */
	if (len == sizeof(s_loaded_on))
		s_loaded_on = *(const uint8_t *)val != 0;
}

/* Loading is over, on the storage thread: the saver comes with the next sample */
static void on_done(int status, void *user)
{
	(void)user;
	if (status != STO_OK)
		LOG_ERR("cannot load the power saver, it is off");
	s_load_done = true;
	osal_work_submit(s_sample);
}

/*
 * power/saver_set: only "on" may be set, and not on while charging. On the system work queue,
 * where the samples run, so the input cannot change under it.
 */
static void on_saver_set(dc_call_t call, const void *args, void *user)
{
	const struct dc_power_saver_set *a = args;
	int rc = DC_OK;

	(void)user;
	if (a->mask != 1u << DC_SAVER_ON || a->v.on > 1) {
		dc_reply(call, DC_EINVAL, NULL);
		return;
	}
	osal_mutex_lock(s_lock, OSAL_WAIT_FOREVER);
	if (!s_saver_published) {
		rc = DC_ENODATA;
	} else if (a->v.on && s_on_power) {
		rc = DC_EBUSY;
	} else if (a->v.on != s_saver.on) {
		s_saver.on = a->v.on;
		sto_kv_save(SAVER_KEY, &s_saver.on, sizeof(s_saver.on));
		dc_publish(&dc_power_saver, &s_saver, sizeof(s_saver));
	}
	osal_mutex_unlock(s_lock);
	dc_reply(call, rc, NULL);
}

/* system/screen: the charger's current and the time to the next reading, on the system queue */
static void on_screen(const struct dc_topic *t, const void *data, void *user)
{
	const struct dc_system_screen *sc = data;
	bool on = sc->state != DC_SCREEN_OFF;
	unsigned int ma = on ? CONFIG_JANUS_POWER_SCREEN_ON_MA : CONFIG_JANUS_POWER_SCREEN_OFF_MA;

	(void)t;
	(void)user;
	if (power_hw_charge_ma(ma) != 0)
		LOG_DBG("no charger to charge at %u mA", ma);
	else
		LOG_INF("charge current set to %u mA, the screen %s", ma, on ? "on" : "off");
	if (s_dark == on) {
		s_dark = !on;
		if (on && s_failed)
			osal_work_schedule(s_deadline, WAKE_MS);
		else if (s_attempted)
			plan();
	}
}

int power_start(void)
{
	s_lock = osal_mutex_create();
	s_sample = osal_work_create(svc_system_q(), on_sample, NULL);
	s_deadline = osal_work_create(svc_system_q(), on_deadline, NULL);
	if (s_lock == NULL || s_sample == NULL || s_deadline == NULL) {
		LOG_INF("out of memory");
		return -1;
	}
	s_supply = DC_SUPPLY_UNKNOWN;
	if (power_hw_init(on_changed) != 0)
		return -1;
	if (dc_command_handle(&dc_power_saver_set, svc_system_ex(), on_saver_set, NULL) != DC_OK) {
		LOG_ERR("cannot handle %s", dc_power_saver_set.name);
		return -1;
	}
	if (dc_subscribe(&dc_system_screen, svc_system_ex(), on_screen, NULL) == NULL) {
		LOG_ERR("cannot subscribe to %s", dc_system_screen.name);
		return -1;
	}

#ifdef CONFIG_JANUS_POWER_MINUTE_POLL
	if (dc_subscribe(&dc_time_clock, svc_system_ex(), on_minute, NULL) == NULL)
		LOG_WRN("clock subscription unavailable, using battery deadline");
#endif
	s_boot.name = "power";
	s_boot.defaults = saver_defaults;
	svc_boot_hold(&s_boot);
	if (sto_kv_load("power", on_item, on_done, NULL) != STO_OK) {
		LOG_ERR("cannot load the power saver, it is off");
		s_load_done = true;
	}
	/* The battery at once; the saver once loaded */
	osal_work_submit(s_sample);
	return 0;
}
