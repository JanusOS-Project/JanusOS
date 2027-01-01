// SPDX-License-Identifier: GPL-3.0-only
/*
 * Copyright (c) 2026 Troy Mitchell <me@troy-y.org>
 *
 * The day's activity: health/steps, and the history of the last days that health/history gives out
 * and CONFIG_JANUS_HEALTH_HISTORY_SAVE keeps across a restart, in the log "health".
 * docs/architecture/services.md, "Activity history". And health/goal, once a day.
 *
 * Steps come from the motion collector's thread or the system work queue, the clock, the goal and
 * the storage's answers on the system work queue, and a query from any thread: s_lock guards all of
 * it. health/steps is published under it, so that the values come in the order they were counted
 * in; no subscriber runs within the publish on the same thread.
 *
 * The steps of the day are always the sum of the day's buckets, and so are the same after a
 * restart, plus what was counted before the clock and the stored history were there.
 */
#include "health/activity.h"

#include "services/services.h"

#include "core/svc.h"
#include "health/history.h"
#ifdef CONFIG_JANUS_MOTION_OUTCOME
#include "health/outcome.h"
#endif
#include "storage/storage.h"
#include "time/clock.h"

#include "datacenter/datacenter.h"
#include "datacenter/topics/health.h"
#include "datacenter/topics/settings.h"
#include "datacenter/topics/time.h"
#include "osal/log.h"
#include "osal/osal.h"
#ifdef CONFIG_JANUS_POWER_STATS
#include "trace/power.h"
#endif

#include <stdbool.h>
#include <string.h>

LOG_MODULE_DECLARE(svc_health, CONFIG_JANUS_SVC_HEALTH_LOG_LEVEL);

_Static_assert(HISTORY_BUCKET_S == DC_HEALTH_BUCKET_S, "the length of a bucket");

static osal_mutex_t s_lock;
static struct history s_history;
/* The time/clock published last, and time_sets() with it; year 0 before the first */
static struct dc_time_clock s_clock;
static uint32_t s_sets;
/* Everything stored is back, or nothing is to come; and the clock's first time was looked at */
static bool s_restored, s_begun;
/* Somebody has set the clock, as far as is known: what is counted goes to its real time */
static bool s_trusted;
/* What the last stored block says; b.id is 0 until the history has a name */
static struct history_block s_block;
/* Counted, but not in the history yet, as s_begun is not true */
static uint32_t s_pending;
/* The latest reading of a sensor that counts by itself, and whether one was compared yet */
static uint32_t s_reading;
static bool s_have_reading, s_compared;
/* The local day health/steps is of, and its steps in the history */
static int32_t s_day;
static uint32_t s_today;
/* Something counts steps; the goal, 0 until the settings are there; and what was published */
static bool s_counting;
static uint32_t s_goal;
static struct dc_health_steps s_published;
/* health/hr, bpm 0 before the first one, and when it was measured by the uptime */
static struct dc_health_hr s_rate;
static uint32_t s_rate_ms;
/*
 * A step has made the day's total reach the goal, which is still to be told; the local day that was
 * told of last, and whether what is stored of it is back
 */
#define GOAL_KEY "health/goal"
static bool s_reached, s_told_known;
static int32_t s_told = INT32_MIN;

/* On the system work queue, once a minute; does nothing without CONFIG_JANUS_HEALTH_HISTORY_SAVE */
static void store_if_due(void);

/* Seconds since the epoch by the clock c, which may have been published a while ago */
static uint32_t now_of(const struct dc_time_clock *c)
{
	return c->epoch - c->epoch % 60 + (osal_time_ms() - c->minute_uptime_ms) / 1000;
}

/* s_lock held, as in all the functions down to activity_steps() */
static void tell_goal(void)
{
	const struct dc_health_goal goal = { .steps = s_goal };

	if (!s_reached || !s_told_known)
		return;
	s_reached = false;
	if (s_told == s_day)
		return;
	s_told = s_day;
	/* At once, apart from the history: after a crash the day's last steps are walked again */
	if (sto_kv_post(GOAL_KEY "/day", &s_told, sizeof(s_told)) != STO_OK)
		LOG_WRN("the day of the goal is not stored");
	dc_publish(&dc_health_goal, &goal, sizeof(goal));
}

static void publish(bool always)
{
	struct dc_health_steps steps = { .steps = s_today + s_pending, .goal = s_goal };

	tell_goal();
	if (!s_counting || !s_restored || s_goal == 0)
		return;
	if (!always && !memcmp(&steps, &s_published, sizeof(steps)))
		return;
	s_published = steps;
	dc_publish(&dc_health_steps, &steps, sizeof(steps));
#ifdef CONFIG_JANUS_POWER_STATS
	pmon_steps(steps.steps);
#endif
}

/* The one place where steps are added to the day, and so where it reaches the goal */
static void count(uint32_t steps)
{
	if (!s_begun) {
		s_pending += steps;
		return;
	}
	history_add(&s_history, now_of(&s_clock), s_clock.utc_offset_min, steps, !s_trusted);
	if (s_goal != 0 && s_today < s_goal && s_today + steps >= s_goal)
		s_reached = true;
	s_today += steps;
}

/* See activity_counter() */
static void count_to(uint32_t reading, bool first)
{
	if (reading >= s_block.counter)
		count(reading - s_block.counter);
	else if (!first)
		count(reading);
	s_block.counter = reading;
}

/*
 * The local day now, and its steps, added up again if anew: true if it is another one than before
 */
static bool look_at_day(bool anew)
{
	int32_t day = history_day(now_of(&s_clock), s_clock.utc_offset_min);
	bool other = day != s_day;

	s_day = day;
	if (anew || other)
		s_today = history_total(&s_history, day);
	return other;
}

/*
 * The heart rate measured last, if there is one, with the time of it by the clock as it is now, or
 * without one while that is not known
 */
static void publish_rate(void)
{
	if (s_rate.bpm == 0)
		return;
	s_rate.at = s_trusted ? now_of(&s_clock) - (osal_time_ms() - s_rate_ms) / 1000 : 0;
	dc_publish(&dc_health_hr, &s_rate, sizeof(s_rate));
}

/* The clock shows a time somebody has set */
static void trust(void)
{
	s_trusted = true;
	/* The time is as good a number as any other, and no two histories begin at the same one */
	if (s_block.id == 0)
		s_block.id = now_of(&s_clock);
	publish_rate();
}

/*
 * With the clock and the stored history both there, once. A clock behind what is stored has lost
 * its time, as with an empty battery: nothing is deleted for that, but nor is it believed.
 */
static void begin(void)
{
	uint32_t now;

	if (s_begun || !s_restored || s_clock.year == 0)
		return;
	s_begun = true;
	now = now_of(&s_clock);
	if (s_sets != 0) {
		/* Set in this session already, before anything was counted into the history */
		history_set(&s_history, now, s_clock.utc_offset_min, 0);
		trust();
	} else if (!time_unset() && !s_block.unset && history_last(&s_history) <= now) {
		trust();
	} else {
		LOG_INF("the clock was not set yet: the history of steps waits for it");
	}
	look_at_day(true);
	count(s_pending);
	s_pending = 0;
}

static void on_clock(const struct dc_topic *t, const void *data, void *user)
{
	const struct dc_time_clock *c = data;
	struct dc_time_clock old;
	uint32_t sets = time_sets();
	bool set = sets != s_sets, other = false;

	(void)t;
	(void)user;
	osal_mutex_lock(s_lock, OSAL_WAIT_FOREVER);
	old = s_clock;
	s_clock = *c;
	if (s_begun) {
		if (set) {
			/* What this clock shows, less what the one before it would show now */
			history_set(&s_history, now_of(c), c->utc_offset_min,
				    (int64_t)now_of(c) - now_of(&old));
			trust();
		}
		other = look_at_day(set);
	}
	s_sets = sets;
	begin();
	publish(other);
	osal_mutex_unlock(s_lock);
	/* Behind the minute, while the CPU is awake for it */
	store_if_due();
}

static void on_goal(const struct dc_topic *t, const void *data, void *user)
{
	(void)t;
	(void)user;
	osal_mutex_lock(s_lock, OSAL_WAIT_FOREVER);
	s_goal = ((const struct dc_settings_health *)data)->step_goal;
	publish(false);
	osal_mutex_unlock(s_lock);
}

/* The latest reading, unless what is stored is still to come */
static void compare(void)
{
	if (!s_restored || !s_have_reading)
		return;
	count_to(s_reading, !s_compared);
	s_compared = true;
}

/* Every stored block is back in s_history, or none is to come */
static void restored(void)
{
	osal_mutex_lock(s_lock, OSAL_WAIT_FOREVER);
	s_restored = true;
	compare();
	begin();
	publish(false);
	osal_mutex_unlock(s_lock);
}

void activity_steps(uint32_t steps)
{
#ifdef CONFIG_JANUS_MOTION_OUTCOME
	outcome_steps(steps);
#endif
	osal_mutex_lock(s_lock, OSAL_WAIT_FOREVER);
	s_counting = true;
	if (steps != 0)
		count(steps);
	publish(false);
	osal_mutex_unlock(s_lock);
}

void activity_counter(uint32_t reading)
{
	osal_mutex_lock(s_lock, OSAL_WAIT_FOREVER);
	s_counting = true;
	s_reading = reading;
	s_have_reading = true;
	compare();
	publish(false);
	osal_mutex_unlock(s_lock);
}

void activity_heart(uint8_t bpm, uint8_t confidence)
{
	osal_mutex_lock(s_lock, OSAL_WAIT_FOREVER);
	s_rate.bpm = bpm;
	s_rate.confidence = confidence;
	s_rate_ms = osal_time_ms();
	publish_rate();
	osal_mutex_unlock(s_lock);
}

void services_set_steps(uint32_t steps)
{
	uint32_t now;

	osal_mutex_lock(s_lock, OSAL_WAIT_FOREVER);
	s_counting = true;
	now = s_today + s_pending;
	if (steps >= now) {
		count(steps - now);
	} else if (!s_begun) {
		s_pending = steps;
	} else {
		history_lower(&s_history, s_day, now - steps);
		s_today = steps;
	}
	publish(false);
	osal_mutex_unlock(s_lock);
}

bool activity_clock_set(void)
{
	bool set;

	osal_mutex_lock(s_lock, OSAL_WAIT_FOREVER);
	set = s_begun && s_trusted;
	osal_mutex_unlock(s_lock);
	return set;
}

/* On the storage thread: the day that was told of last, if there is one */
static void on_told(const char *key, const void *val, size_t len, void *user)
{
	(void)user;
	if (strcmp(key, "day") != 0 || len != sizeof(s_told))
		return;
	osal_mutex_lock(s_lock, OSAL_WAIT_FOREVER);
	memcpy(&s_told, val, sizeof(s_told));
	osal_mutex_unlock(s_lock);
}

/* And that is all, or the flash does not say: then it is as on a new watch */
static void on_told_known(int status, void *user)
{
	(void)status;
	(void)user;
	osal_mutex_lock(s_lock, OSAL_WAIT_FOREVER);
	s_told_known = true;
	tell_goal();
	osal_mutex_unlock(s_lock);
}

/* ---------------------------------------------------------------- the query */

static int on_history(const void *key, void *buf, size_t size, size_t *len, void *user)
{
	struct dc_health_history head = { 0 };
	uint8_t *out = buf;
	uint32_t from, now;
	size_t place, left, room;

	(void)user;
	if (size < sizeof(head) + sizeof(struct dc_health_bucket))
		return DC_EINVAL;
	memcpy(&from, key, sizeof(from));
	room = (size - sizeof(head)) / sizeof(struct dc_health_bucket);
	osal_mutex_lock(s_lock, OSAL_WAIT_FOREVER);
	if (!s_begun || !s_trusted) {
		osal_mutex_unlock(s_lock);
		return DC_ENODATA;
	}
	now = now_of(&s_clock);
	place = history_find(&s_history, from, &left);
	head.id = s_block.id;
	head.more = left > room;
	head.count = (uint16_t)(head.more ? room : left);
	for (size_t i = 0; i < head.count; i++) {
		const struct history_bucket *b = history_at(&s_history, place + i);
		const struct dc_health_bucket to = {
			.start = b->start,
			.steps = b->steps,
			.utc_offset_min = b->offset_min,
		};

		memcpy(out + sizeof(head) + i * sizeof(to), &to, sizeof(to));
	}
	head.next = head.more ? history_at(&s_history, place + head.count)->start :
				history_start(now);
	head.covered_until = head.more ? head.next : now;
	osal_mutex_unlock(s_lock);
	memcpy(out, &head, sizeof(head));
	*len = sizeof(head) + head.count * sizeof(struct dc_health_bucket);
	return DC_OK;
}

/* The heart rate's: nothing measures it yet */
static int on_heart_history(const void *key, void *buf, size_t size, size_t *len, void *user)
{
	(void)key;
	(void)buf;
	(void)size;
	(void)len;
	(void)user;
	return DC_ENODATA;
}

/* ---------------------------------------------------------------- kept across a restart */

#ifdef CONFIG_JANUS_HEALTH_HISTORY_SAVE
#define SAVE_MS (CONFIG_JANUS_HEALTH_HISTORY_SAVE_H * 3600000u)

/* All below on the system work queue, but on_done(); the buffer is the log's while s_busy */
static sto_log_t s_log;
static osal_work_t s_work;
static osal_sem_t s_done;
static int s_rc;
static bool s_busy;
static uint8_t *s_buf;
/* Whether the last block in the log says that the clock was not set */
static bool s_stored_unset;
/* When something was stored last, or the start, by the uptime */
static uint32_t s_stored_ms;

/* On the storage thread: what was asked of the log is over */
static void on_done(int rc, void *user)
{
	(void)user;
	s_rc = rc;
	osal_sem_post(s_done);
	osal_work_submit(s_work);
}

/* Nothing more is read: the buffer goes, as what is stored later is much shorter */
static void end_reading(void)
{
	osal_free(s_buf);
	s_buf = NULL;
	s_stored_unset = s_block.unset;
	restored();
}

static void read_next(void)
{
	s_busy = sto_log_read(s_log, s_buf, STO_LOG_BLOCK_MAX, on_done, NULL) == STO_OK;
	if (!s_busy)
		end_reading();
}

/* A block read, s_rc bytes long, or the end of the log, or an error */
static void on_read(void)
{
	int rc;

	if (s_rc <= 0) {
		if (s_rc < 0)
			LOG_WRN("the stored history of steps was not read to its end");
		end_reading();
		return;
	}
	osal_mutex_lock(s_lock, OSAL_WAIT_FOREVER);
	rc = history_import(&s_history, s_buf, (size_t)s_rc, &s_block);
	osal_mutex_unlock(s_lock);
	if (rc != 0)
		LOG_WRN("%d stored bytes of the history of steps are of another version", s_rc);
	read_next();
}

/*
 * Append what has changed since the last time, if anything. The buffer is made for it: that is
 * seldom, and mostly for a few dozen bytes
 */
static void store(void)
{
	size_t left = 0, size;

	s_stored_ms = osal_time_ms();
	osal_mutex_lock(s_lock, OSAL_WAIT_FOREVER);
	s_block.unset = !s_trusted;
	if (!s_begun || (!s_history.changed && s_block.unset == s_stored_unset)) {
		osal_mutex_unlock(s_lock);
		return;
	}
	if (s_history.changed)
		history_find(&s_history, s_history.changed_from, &left);
	size = HISTORY_BLOCK_SIZE(left > 0 ? left : 1);
	if (size > STO_LOG_BLOCK_MAX)
		size = STO_LOG_BLOCK_MAX;
	s_buf = osal_malloc(size);
	if (s_buf != NULL)
		size = history_export(&s_history, &s_block, s_buf, size);
	osal_mutex_unlock(s_lock);
	if (s_buf == NULL)
		return;
	s_busy = true;
	if (sto_log_append(s_log, s_buf, size, on_done, NULL) == STO_OK)
		return;
	s_busy = false;
	osal_mutex_lock(s_lock, OSAL_WAIT_FOREVER);
	history_export_failed(&s_history, s_buf);
	osal_mutex_unlock(s_lock);
	osal_free(s_buf);
	s_buf = NULL;
}

static void on_stored(void)
{
	bool more;

	osal_mutex_lock(s_lock, OSAL_WAIT_FOREVER);
	if (s_rc != STO_OK)
		history_export_failed(&s_history, s_buf);
	else
		s_stored_unset = s_block.unset;
	/* Only a history that did not fit one block goes on at once; steps since then can wait */
	more = s_rc == STO_OK && s_history.changed &&
	       s_history.changed_from < history_start(now_of(&s_clock));
	osal_mutex_unlock(s_lock);
	if (s_rc != STO_OK)
		LOG_WRN("the history of steps is not stored, trying again later");
	osal_free(s_buf);
	s_buf = NULL;
	if (more)
		store();
}

/*
 * Take what the log has done with the buffer, waiting for it at most wait_ms: false if it is still
 * at it
 */
static bool step(uint32_t wait_ms)
{
	if (!s_busy)
		return true;
	if (osal_sem_wait(s_done, wait_ms) != OSAL_OK)
		return false;
	s_busy = false;
	if (s_restored)
		on_stored();
	else
		on_read();
	return true;
}

static void on_work(void *arg)
{
	(void)arg;
	step(OSAL_NO_WAIT);
}

/* Until the log has nothing left to do: false if that is not so wait_ms after start */
static bool finish(uint32_t start, uint32_t wait_ms)
{
	while (s_busy) {
		uint32_t waited = osal_time_ms() - start;

		if (waited >= wait_ms || !step(wait_ms - waited))
			return false;
	}
	return true;
}

void activity_stopping(uint32_t wait_ms)
{
	uint32_t start = osal_time_ms();

	if (s_log == NULL)
		return;
	if (finish(start, wait_ms)) {
		store();
		if (finish(start, wait_ms))
			return;
	}
	LOG_WRN("the storage takes too long, the last steps are not stored");
}

static void store_if_due(void)
{
	if (s_log != NULL && s_restored && !s_busy && osal_time_ms() - s_stored_ms >= SAVE_MS)
		store();
}

/* Without the log the history only starts empty: counting never depends on the flash */
static void restore(void)
{
	s_stored_ms = osal_time_ms();
	s_done = osal_sem_create(0, 1);
	s_work = osal_work_create(svc_system_q(), on_work, NULL);
	s_buf = osal_malloc(STO_LOG_BLOCK_MAX);
	if (s_done != NULL && s_work != NULL && s_buf != NULL)
		s_log = sto_log_open("health", CONFIG_JANUS_HEALTH_HISTORY_FILE_KB * 1024);
	if (s_log == NULL) {
		LOG_ERR("cannot store the history of steps");
		end_reading();
		return;
	}
	read_next();
}
#else
static void store_if_due(void)
{
}

static void restore(void)
{
	restored();
}
#endif

int activity_start(void)
{
	s_lock = osal_mutex_create();
	if (s_lock == NULL || dc_query_provide(&dc_health_history, on_history, NULL) != DC_OK ||
	    dc_query_provide(&dc_health_hr_history, on_heart_history, NULL) != DC_OK ||
	    dc_subscribe(&dc_time_clock, svc_system_ex(), on_clock, NULL) == NULL ||
	    dc_subscribe(&dc_settings_health, svc_system_ex(), on_goal, NULL) == NULL) {
		LOG_ERR("cannot count the day's steps");
		return -1;
	}
	if (sto_kv_load(GOAL_KEY, on_told, on_told_known, NULL) != STO_OK)
		on_told_known(STO_EIO, NULL);
	restore();
	return 0;
}
