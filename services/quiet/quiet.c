// SPDX-License-Identifier: GPL-3.0-only
/*
 * Copyright (c) 2026 Troy Mitchell <me@troy-y.org>
 *
 * The Do Not Disturb service: the state that the rules (rules.c) work on, kept in storage, and
 * "quiet/now", "quiet/choices" and "quiet/set".
 *
 * All that changes the state runs on the system work queue: the command, a new "settings/quiet"
 * and each "time/clock". That one comes at every full minute, and all moments of the rules are
 * at full minutes, so there is no timer here. Only the query runs elsewhere, on its caller's
 * thread: it takes a copy of what is known, under s_lock, and works on that.
 *
 * Until the stored state, the period and the time are all there, nothing is published and nothing
 * can be asked: a night that was skipped before a restart must not be on for a moment.
 */
#include "quiet/quiet.h"

#include "core/svc.h"
#include "quiet/rules.h"
#include "storage/storage.h"
#include "time/clock.h"
#include "time/zones.h"

#include "datacenter/datacenter.h"
#include "datacenter/topics/quiet.h"
#include "datacenter/topics/settings.h"
#include "datacenter/topics/time.h"
#include "osal/log.h"
#include "osal/osal.h"

#include <stdbool.h>
#include <stdio.h>
#include <string.h>

LOG_MODULE_DECLARE(svc, CONFIG_JANUS_SVC_LOG_LEVEL);

#define PREFIX "quiet"
/* The whole struct quiet_state */
#define KEY "state"

/* All that the rules need, written on the system work queue only, and there under s_lock */
struct known {
	struct quiet_state state;
	struct dc_settings_quiet period;
	/* As of the last "time/clock" */
	uint32_t minute;
	char zone[sizeof(((struct dc_settings_time *)0)->zone)];
	bool set;
	/* What there is of the three; the state is only looked at with all of them */
	bool have_state, have_period, have_time;
};

static struct known s_known;
static osal_mutex_t s_lock;

/* On the system work queue only: when s_known.minute began, and time_sets() then */
static uint32_t s_minute_uptime_ms, s_sets;
/* What storage was told last, and "quiet/now" as published last if s_published */
static struct quiet_state s_saved;
static struct dc_quiet_now s_now;
static bool s_published;

/* What a load reads: the storage thread's until it submits the work item */
static struct quiet_state s_load;
static osal_work_t s_loaded;

static bool ready(const struct known *k)
{
	return k->have_state && k->have_period && k->have_time;
}

static struct quiet_time time_of(const struct known *k)
{
	return (struct quiet_time){ .epoch = k->minute, .zone = k->zone, .set = k->set };
}

/* k is what is known from now on: keep it, store the state if it is another one, tell everybody */
static void commit(struct known *k)
{
	const struct quiet_time t = time_of(k);
	struct dc_quiet_now now;

	if (ready(k))
		quiet_tidy(&k->state, &k->period, &t);
	osal_mutex_lock(s_lock, OSAL_WAIT_FOREVER);
	s_known = *k;
	osal_mutex_unlock(s_lock);
	if (!ready(k))
		return;

	if (memcmp(&k->state, &s_saved, sizeof(s_saved)) != 0) {
		/* What it did not take is offered again at the next minute */
		if (sto_kv_save(PREFIX "/" KEY, &k->state, sizeof(k->state)) == STO_OK)
			s_saved = k->state;
		else
			LOG_ERR("cannot save the state");
	}
	quiet_look(&k->state, &k->period, &t, &now);
	if (s_published && memcmp(&now, &s_now, sizeof(now)) == 0)
		return;
	if (dc_publish(&dc_quiet_now, &now, sizeof(now)) != DC_OK) {
		LOG_WRN("%s unavailable", dc_quiet_now.name);
		return;
	}
	s_now = now;
	s_published = true;
}

/* The first time that everything is there: the state is one from before the start */
static void begin(struct known *k)
{
	const struct quiet_time t = time_of(k);

	if (!ready(k))
		return;
	/* What storage has, which quiet_stored() may change */
	s_saved = k->state;
	quiet_stored(&k->state, &t);
}

static void on_period(const struct dc_topic *topic, const void *data, void *user)
{
	const struct dc_settings_quiet *period = data;
	struct known k = s_known;
	const bool was_ready = ready(&k);
	const struct quiet_time t = time_of(&k);

	(void)topic;
	(void)user;
	if (was_ready)
		quiet_settings(&k.state, &k.period, period, &t);
	k.period = *period;
	k.have_period = true;
	if (!was_ready)
		begin(&k);
	commit(&k);
}

/* By how much the clock was set, in seconds, given what is known of the minute before */
static int64_t jump(const struct known *k, uint32_t minute, uint32_t uptime_ms)
{
	/* The uptime wraps: its difference is right while the two are less than 24 days apart */
	const int64_t ms =
		((int64_t)minute - k->minute) * 1000 - (int32_t)(uptime_ms - s_minute_uptime_ms);

	return (ms + (ms < 0 ? -500 : 500)) / 1000;
}

/* At every full minute, and when the clock is set or the zone changes */
static void on_clock(const struct dc_topic *topic, const void *data, void *user)
{
	const struct dc_time_clock *c = data;
	const uint32_t minute = c->epoch - c->epoch % 60;
	struct dc_settings_time settings;
	struct known k = s_known;
	const bool was_ready = ready(&k);
	int16_t offset;

	(void)topic;
	(void)user;
	if (was_ready && time_sets() != s_sets)
		quiet_clock_set(&k.state, jump(&k, minute, c->minute_uptime_ms));
	s_sets = time_sets();
	s_minute_uptime_ms = c->minute_uptime_ms;

	k.minute = minute;
	k.set = !time_unset();
	/* The zone that this time is in, as the time service has it */
	if (dc_read(&dc_settings_time, &settings, sizeof(settings)) == DC_OK)
		snprintf(k.zone, sizeof(k.zone), "%.*s", (int)sizeof(settings.zone), settings.zone);
	if (time_zone_offset(k.zone, 0, &offset) != 0)
		snprintf(k.zone, sizeof(k.zone), "%s", CONFIG_JANUS_TIME_DEFAULT_ZONE);
	k.have_time = true;
	if (!was_ready)
		begin(&k);
	commit(&k);
}

static void on_set(dc_call_t call, const void *args, void *user)
{
	const struct dc_quiet_set *a = args;
	struct known k = s_known;
	const struct quiet_time t = time_of(&k);

	(void)user;
	if (!ready(&k)) {
		dc_reply(call, DC_ENODATA, NULL);
		return;
	}
	if (!quiet_choose(&k.state, a->choice, &k.period, &t)) {
		dc_reply(call, DC_EINVAL, NULL);
		return;
	}
	commit(&k);
	dc_reply(call, DC_OK, NULL);
}

/* On the caller's thread */
static int on_choices(const void *key, void *buf, size_t size, size_t *len, void *user)
{
	struct dc_quiet_choices choices;
	struct known k;
	struct quiet_time t;

	(void)key;
	(void)user;
	if (size < sizeof(choices))
		return DC_EINVAL;
	osal_mutex_lock(s_lock, OSAL_WAIT_FOREVER);
	k = s_known;
	osal_mutex_unlock(s_lock);
	if (!ready(&k))
		return DC_ENODATA;
	t = time_of(&k);
	quiet_choices(&k.state, &k.period, &t, &choices);
	memcpy(buf, &choices, sizeof(choices));
	*len = sizeof(choices);
	return DC_OK;
}

/* On the storage thread. A state of another size is another firmware's: nothing, then */
static void on_item(const char *key, const void *val, size_t len, void *user)
{
	(void)user;
	if (strcmp(key, KEY) == 0 && len == sizeof(s_load))
		memcpy(&s_load, val, len);
	else
		LOG_INF("%s of %zu bytes left out", key, len);
}

static void on_done(int status, void *user)
{
	(void)user;
	if (status != STO_OK)
		LOG_ERR("storage failed, the state may be lost");
	osal_work_submit(s_loaded);
}

/* What was loaded, on the system work queue */
static void on_loaded(void *arg)
{
	struct known k = s_known;

	(void)arg;
	k.state = s_load;
	k.have_state = true;
	begin(&k);
	commit(&k);
}

static int load(void)
{
	memset(&s_load, 0, sizeof(s_load));
	return sto_kv_load(PREFIX, on_item, on_done, NULL) == STO_OK ? 0 : -1;
}

int quiet_reload(void)
{
	return load();
}

int quiet_start(void)
{
	dc_exec_t ex = svc_system_ex();

	s_lock = osal_mutex_create();
	s_loaded = osal_work_create(svc_system_q(), on_loaded, NULL);
	if (s_lock == NULL || s_loaded == NULL)
		return -1;
	if (dc_command_handle(&dc_quiet_set, ex, on_set, NULL) != DC_OK ||
	    dc_query_provide(&dc_quiet_choices, on_choices, NULL) != DC_OK ||
	    dc_subscribe(&dc_settings_quiet, ex, on_period, NULL) == NULL ||
	    dc_subscribe(&dc_time_clock, ex, on_clock, NULL) == NULL || load() != 0) {
		LOG_ERR("cannot start");
		return -1;
	}
	return 0;
}
