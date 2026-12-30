// SPDX-License-Identifier: GPL-3.0-only
/*
 * Copyright (c) 2026 Troy Mitchell <me@troy-y.org>
 *
 * The watch's clock and zone from the time of a phone. The time service sets whole seconds, so the
 * operation goes in steps: the zone first, then a wait for the phone's next full second, then the
 * clock. The zone first, as what was counted before the clock was ever set goes to its local day
 * with the zone in force when the clock is set (services/health/history.h).
 *
 * Only while the watch's user leaves it to the phone, settings/time.automatic. Whoever turns that
 * off during the wait finds clock and zone as they were. Without a phone it goes back on
 * (feature/no_phone.c).
 */
#include "companion/feature/time.h"

#include "host/host.h"

#include "datacenter/topics/settings.h"
#include "datacenter/topics/time.h"
#include "osal/log.h"

#include <errno.h>
#include <stdio.h>
#include <string.h>

LOG_MODULE_DECLARE(companion, CONFIG_JANUS_COMPANION_LOG_LEVEL);

/* 2000-01-01 and 2100-01-01 00:00 UTC, in ms */
#define FIRST_MS 946684800000LL
#define END_MS	 4102444800000LL
/* How long a service may take to answer */
#define CALL_MS 2000
/* Later than this behind the second, wait for the next one, but not for ever */
#define LATE_MS	  50
#define WAITS	  3
#define ZONE_SIZE sizeof(((struct dc_settings_time *)0)->zone)

static struct {
	/* Under way; and who asked, NULL if that session has ended */
	bool busy;
	feature_time_done done;
	void *user;
	/* The phone's time and the one the watch showed, at this uptime */
	int64_t unix_ms, before_ms;
	uint32_t at;
	int waits;
	bool zone_known;
	/* The zone it has set, and the one before; empty if that was right already */
	char zone[ZONE_SIZE], zone_before[ZONE_SIZE];
} s_op;

static osal_work_t s_second;

/* What the watch shows at an uptime, in ms since 1970 UTC: 0, or -EAGAIN without a clock */
static int shown_ms(uint32_t uptime, int64_t *ms, int *offset_min)
{
	struct dc_time_clock c;

	if (dc_read(&dc_time_clock, &c, sizeof(c)) != DC_OK)
		return -EAGAIN;
	*ms = (int64_t)(c.epoch - c.epoch % 60) * 1000 + (uint32_t)(uptime - c.minute_uptime_ms);
	*offset_min = c.utc_offset_min;
	return 0;
}

static void finish(int rc)
{
	struct feature_time_result result = { .zone_known = s_op.zone_known };
	uint32_t uptime = osal_time_ms();
	int64_t after = 0;
	int offset;

	s_op.busy = false;
	/* What it shows now, less what it would show if nobody had come */
	if (rc == 0 && shown_ms(uptime, &after, &offset) == 0)
		result.correction_ms = after - s_op.before_ms - (uint32_t)(uptime - s_op.at);
	if (rc == -EPERM)
		LOG_INF("the user sets the clock now");
	else if (rc != 0)
		LOG_WRN("cannot set the time (%d)", rc);
	else
		LOG_INF("clock moved by %d s", (int)(result.correction_ms / 1000));
	if (s_op.user != NULL)
		s_op.done(rc, rc == 0 ? &result : NULL, s_op.user);
}

static void on_clock_set(int status, const void *result, void *user)
{
	(void)result;
	(void)user;
	finish(status == DC_OK ? 0 : -EIO);
}

/* settings/time, and whether the phone may set the clock by it: 0, -EPERM, or -EAGAIN */
static int allowed(struct dc_settings_time *now)
{
	if (dc_read(&dc_settings_time, now, sizeof(*now)) != DC_OK)
		return -EAGAIN;
	return now->automatic ? 0 : -EPERM;
}

static int set_zone(const char *name, dc_done_fn done)
{
	struct dc_settings_time_set zone = { .mask = 1u << DC_TIME_ZONE };

	snprintf(zone.v.zone, sizeof(zone.v.zone), "%s", name);
	return dc_call(&dc_settings_time_set, &zone, sizeof(zone), host_exec(), done, NULL, CALL_MS,
		       NULL) == DC_OK ?
		       0 :
		       -EIO;
}

static void on_zone_back(int status, const void *result, void *user)
{
	(void)status;
	(void)result;
	(void)user;
	finish(-EPERM);
}

/* The user has taken the clock over: the zone too is what it was, unless it is another by now */
static void give_back(const struct dc_settings_time *now)
{
	if (s_op.zone[0] == '\0' || strcmp(now->zone, s_op.zone) != 0 ||
	    set_zone(s_op.zone_before, on_zone_back) != 0)
		finish(-EPERM);
}

/* The phone's time now, and how long until its next full second */
static void wait_for_second(void)
{
	int64_t now = s_op.unix_ms + (uint32_t)(osal_time_ms() - s_op.at);

	osal_work_schedule(s_second, (uint32_t)((1000 - now % 1000) % 1000));
}

static void on_second(void *arg)
{
	int64_t now = s_op.unix_ms + (uint32_t)(osal_time_ms() - s_op.at);
	const struct dc_time_set set = { .epoch = (uint32_t)(now / 1000) };
	struct dc_settings_time settings;

	(void)arg;
	if (!s_op.busy)
		return;
	if (allowed(&settings) == -EPERM) {
		give_back(&settings);
		return;
	}
	/* The session ended meanwhile, before anything was done to the clock */
	if (s_op.user == NULL) {
		s_op.busy = false;
		return;
	}
	if (now % 1000 > LATE_MS && ++s_op.waits < WAITS) {
		wait_for_second();
		return;
	}
	if (dc_call(&dc_time_set, &set, sizeof(set), host_exec(), on_clock_set, NULL, CALL_MS,
		    NULL) != DC_OK)
		finish(-EIO);
}

static void on_zone_set(int status, const void *result, void *user)
{
	(void)result;
	(void)user;
	if (status == DC_OK)
		wait_for_second();
	else
		finish(-EIO);
}

/*
 * The name the watch keeps for t's zone: its own, if the watch has the zone and the same offset for
 * it now; else the offset. A name with another offset than the phone's comes from other
 * tables than the watch's, and the phone's time is what its user sees.
 */
static bool zone_name(const struct feature_time *t, char *out, size_t size)
{
	struct dc_time_zone_key key = { .epoch = (uint32_t)(t->unix_ms / 1000) };
	struct dc_time_zone zone;
	size_t len = strlen(t->zone);
	int off = t->utc_offset_min < 0 ? -t->utc_offset_min : t->utc_offset_min;

	if (len > 0 && len < sizeof(key.zone)) {
		memcpy(key.zone, t->zone, len);
		if (dc_query(&dc_time_zone, &key, sizeof(key), &zone, sizeof(zone), NULL) ==
			    DC_OK &&
		    zone.utc_offset_min == t->utc_offset_min) {
			snprintf(out, size, "%s", key.zone);
			return true;
		}
	}
	snprintf(out, size, "UTC%c%02d:%02d", t->utc_offset_min < 0 ? '-' : '+', off / 60,
		 off % 60);
	return false;
}

int feature_time_set(const struct feature_time *t, feature_time_done done, void *user)
{
	struct dc_settings_time now;
	int offset, rc;

	if (t->unix_ms < FIRST_MS || t->unix_ms >= END_MS ||
	    t->utc_offset_min < -FEATURE_OFFSET_MAX_MIN ||
	    t->utc_offset_min > FEATURE_OFFSET_MAX_MIN)
		return -EINVAL;
	rc = allowed(&now);
	if (rc != 0)
		return rc;
	if (s_op.busy)
		return -EBUSY;
	s_op.at = osal_time_ms();
	if (shown_ms(s_op.at, &s_op.before_ms, &offset) != 0)
		return -EAGAIN;
	s_op.unix_ms = t->unix_ms;
	s_op.waits = 0;
	s_op.done = done;
	s_op.user = user;
	s_op.zone_known = zone_name(t, s_op.zone, sizeof(s_op.zone));
	snprintf(s_op.zone_before, sizeof(s_op.zone_before), "%s", now.zone);
	if (strcmp(now.zone, s_op.zone) == 0) {
		s_op.zone[0] = '\0';
		wait_for_second();
	} else if (set_zone(s_op.zone, on_zone_set) != 0) {
		return -EIO;
	}
	s_op.busy = true;
	return 0;
}

int feature_clock(struct feature_clock *out)
{
	struct dc_settings_time settings;
	struct dc_time_zone_key key = { 0 };
	struct dc_time_zone zone;

	memset(out, 0, sizeof(*out));
	if (shown_ms(osal_time_ms(), &out->unix_ms, &out->utc_offset_min) != 0)
		return -EAGAIN;
	if (dc_read(&dc_settings_time, &settings, sizeof(settings)) != DC_OK)
		return 0;
	/* Only a name the watch goes by; otherwise the offset is all there is */
	memcpy(key.zone, settings.zone, sizeof(key.zone));
	key.epoch = (uint32_t)(out->unix_ms / 1000);
	if (dc_query(&dc_time_zone, &key, sizeof(key), &zone, sizeof(zone), NULL) == DC_OK)
		memcpy(out->zone, settings.zone, sizeof(out->zone));
	return 0;
}

/* A clock that is being set is set: only its answer goes nowhere */
void feature_time_ended(struct companion_session *s)
{
	if (s_op.busy && s_op.user == s)
		s_op.user = NULL;
}

int feature_time_start(void)
{
	s_second = osal_work_create(host_q(), on_second, NULL);
	return s_second != NULL ? 0 : -ENOMEM;
}
