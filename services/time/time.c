// SPDX-License-Identifier: GPL-3.0-only
/*
 * Copyright (c) 2026 Troy Mitchell <me@troy-y.org>
 *
 * The time service: the local wall clock, time/clock, published at the start of every minute,
 * the commands time/set and time/set_local, and the query time/zone. Everything here runs on the
 * system work queue, the minute's work item, the command handlers and the subscription to
 * settings/time, so nothing takes a lock; but for the query, which only reads the zone table.
 *
 * The RTC keeps UTC and is read afresh every minute, never counted forward from the uptime, so
 * the clock neither drifts nor minds the uptime wrapping. The offset is looked up in the zone
 * table at every publish too: summer time starts and ends on the hour, at one of the minutes,
 * so no timer of its own is needed for it.
 *
 * Nothing is published before settings/time has given the zone, so that the first time/clock
 * is already local and not UTC for a moment.
 */
#include "core/svc.h"
#include "time/civil.h"
#include "time/clock.h"
#include "time/time_rtc.h"
#include "time/zones.h"

#include "datacenter/datacenter.h"
#include "datacenter/topics/settings.h"
#include "datacenter/topics/time.h"
#include "osal/osal.h"
#include "osal/log.h"
#ifdef CONFIG_JANUS_POWER_STATS
#include "trace/power.h"
#endif

#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>

LOG_MODULE_DECLARE(svc_time, CONFIG_JANUS_SVC_TIME_LOG_LEVEL);

#define MINUTE_MS    60000u
#define RTC_RETRY_MS 20u

static osal_work_t s_tick;
/* settings/time.zone, always NUL-terminated */
static char s_zone[sizeof(((struct dc_settings_time *)0)->zone)];
static bool s_have_zone;
/* UTC seconds at the start of the minute last published; -1 before the first */
static int64_t s_minute = -1;
static bool s_rtc_failed;
static bool s_retrying;
static bool s_force_pending;
/* time_unset(); time_sets(), and how many of them time/clock does not show yet */
static bool s_unset;
static uint32_t s_sets, s_sets_pending;

uint32_t time_sets(void)
{
	return s_sets;
}

bool time_unset(void)
{
	return s_unset;
}

/*
 * Set an uninitialized calendar once. Leave transient contention to the caller.
 */
static int read_rtc(int64_t *utc_s, uint32_t *ms)
{
	int rc = time_rtc_read(utc_s, ms);

	if (rc == TIME_RTC_UNSET) {
		LOG_INF("the RTC was never set, starting at %u",
			(unsigned int)CONFIG_JANUS_TIME_DEFAULT_EPOCH);
		s_unset = true;
		rc = time_rtc_write(CONFIG_JANUS_TIME_DEFAULT_EPOCH);
		if (rc == 0)
			rc = time_rtc_read(utc_s, ms);
	}
	return rc;
}

/*
 * Publish time/clock for the minute the RTC is in, and have the work item come back at the
 * start of the next one. Unless forced, a minute already published is not published again:
 * waking on time, the RTC may not have ticked over yet, a clock that does not count
 * milliseconds being up to a second behind when it reads as the start of a second.
 */
static void publish_now(bool force)
{
	struct dc_time_clock c = { 0 };
	int64_t utc;
	uint32_t ms, into_ms;
	int16_t off;
	int rc;

	s_force_pending |= force;
	rc = read_rtc(&utc, &ms);
	if (rc == TIME_RTC_BUSY && !s_retrying) {
		/* A calendar update can overlap the minute boundary. Yield
		 * the shared queue and retry once, preserving zone changes.
		 */
		s_retrying = true;
		osal_work_schedule(s_tick, RTC_RETRY_MS);
		return;
	}
	s_retrying = false;
	if (rc != 0) {
		if (!s_rtc_failed)
			LOG_ERR("cannot read the RTC (%d)", rc);
		s_rtc_failed = true;
#ifdef CONFIG_JANUS_POWER_STATS
		pmon_task(PMON_RTC_ERROR);
#endif
		osal_work_schedule(s_tick, MINUTE_MS);
		return;
	}
	s_rtc_failed = false;
	force = s_force_pending;
	s_force_pending = false;
	into_ms = (uint32_t)(utc % 60) * 1000 + ms;
#ifdef CONFIG_JANUS_POWER_STATS
	if (!force)
		pmon_task(utc - utc % 60 == s_minute ? PMON_RTC_EARLY : PMON_RTC);
#endif
	if (force || utc - utc % 60 != s_minute) {
		if (time_zone_offset(s_zone, utc, &off) != 0)
			time_zone_offset(CONFIG_JANUS_TIME_DEFAULT_ZONE, utc, &off);
		time_civil(utc, off, &c);
		/* Unsigned: right across the uptime wrapping, as for whoever subtracts it */
		c.minute_uptime_ms = osal_time_ms() - into_ms;
		s_sets += s_sets_pending;
		s_sets_pending = 0;
		dc_publish(&dc_time_clock, &c, sizeof(c));
		s_minute = utc - utc % 60;
	}
	osal_work_schedule(s_tick, MINUTE_MS - into_ms);
}

static void on_tick(void *arg)
{
	(void)arg;
	publish_now(false);
}

/* settings/time changed, or was published for the first time */
static void on_zone(const struct dc_topic *t, const void *data, void *user)
{
	const struct dc_settings_time *st = data;
	int16_t off;

	(void)t;
	(void)user;
	memcpy(s_zone, st->zone, sizeof(s_zone) - 1);
	s_zone[sizeof(s_zone) - 1] = '\0';
	if (time_zone_offset(s_zone, 0, &off) != 0)
		LOG_INF("no zone %s, using %s", s_zone, CONFIG_JANUS_TIME_DEFAULT_ZONE);
	s_have_zone = true;
	publish_now(true);
}

/* Set the clock, publish the new time and reply */
static void set_clock(dc_call_t call, int64_t utc_s)
{
	if (time_rtc_write(utc_s) != 0) {
		dc_reply(call, DC_EINVAL, NULL);
		return;
	}
	s_unset = false;
	s_sets_pending++;
	/* Before the zone has come, the first publish is still the zone's to make */
	if (s_have_zone)
		publish_now(true);
	dc_reply(call, DC_OK, NULL);
}

static void on_set(dc_call_t call, const void *args, void *user)
{
	const struct dc_time_set *a = args;

	(void)user;
	set_clock(call, a->epoch);
}

static void on_set_local(dc_call_t call, const void *args, void *user)
{
	const struct dc_time_set_local *a = args;
	struct dc_time_clock c;
	int64_t local, utc;

	(void)user;
	/* The years the RTC's calendar has; a day past the month's last comes back as another */
	if (a->year < 2000 || a->year > 2099 || a->month < 1 || a->month > 12 || a->hour > 23 ||
	    a->minute > 59 || a->second > 59) {
		dc_reply(call, DC_EINVAL, NULL);
		return;
	}
	local = time_days_from_civil(a->year, a->month, a->day) * 86400 + a->hour * 3600 +
		a->minute * 60 + a->second;
	time_civil(local, 0, &c);
	if (c.month != a->month || c.day != a->day) {
		dc_reply(call, DC_EINVAL, NULL);
		return;
	}
	if (time_zone_utc(s_zone, local, &utc) != 0)
		time_zone_utc(CONFIG_JANUS_TIME_DEFAULT_ZONE, local, &utc);
	set_clock(call, utc);
}

/* time/zone, on the caller's thread: the table never changes */
static int on_zone_query(const void *key, void *buf, size_t size, size_t *len, void *user)
{
	const struct dc_time_zone_key *k = key;
	struct dc_time_zone z;

	(void)user;
	if (size < sizeof(z) || memchr(k->zone, '\0', sizeof(k->zone)) == NULL)
		return DC_EINVAL;
	if (!time_zone_named(k->zone))
		return DC_ENODATA;
	time_zone_offset(k->zone, k->epoch, &z.utc_offset_min);
	memcpy(buf, &z, sizeof(z));
	*len = sizeof(z);
	return DC_OK;
}

int time_start(void)
{
	int16_t off;

	if (time_zone_offset(CONFIG_JANUS_TIME_DEFAULT_ZONE, 0, &off) != 0) {
		LOG_INF("the default zone %s is not in the zone table",
			CONFIG_JANUS_TIME_DEFAULT_ZONE);
		return -1;
	}
	snprintf(s_zone, sizeof(s_zone), "%s", CONFIG_JANUS_TIME_DEFAULT_ZONE);
	s_tick = osal_work_create(svc_system_q(), on_tick, NULL);
	if (s_tick == NULL)
		return -1;
	if (dc_command_handle(&dc_time_set, svc_system_ex(), on_set, NULL) != DC_OK) {
		LOG_ERR("cannot handle %s", dc_time_set.name);
		return -1;
	}
	if (dc_command_handle(&dc_time_set_local, svc_system_ex(), on_set_local, NULL) != DC_OK) {
		LOG_ERR("cannot handle %s", dc_time_set_local.name);
		return -1;
	}
	if (dc_query_provide(&dc_time_zone, on_zone_query, NULL) != DC_OK) {
		LOG_ERR("cannot provide %s", dc_time_zone.name);
		return -1;
	}
	if (dc_subscribe(&dc_settings_time, svc_system_ex(), on_zone, NULL) == NULL) {
		LOG_ERR("cannot subscribe to %s", dc_settings_time.name);
		return -1;
	}
	return 0;
}
