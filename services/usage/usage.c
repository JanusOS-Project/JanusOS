// SPDX-License-Identifier: GPL-3.0-only
/*
 * Copyright (c) 2026 Troy Mitchell <me@troy-y.org>
 *
 * The usage service: gives the power diary (trace/usage.h) its clock, and with
 * CONFIG_JANUS_USAGE_SAVE keeps its finished records in the log "usage" (storage/storage.h), from
 * which it has them back at the next start. docs/architecture/power-usage.md.
 *
 * Everything here runs on the system work queue, the diary's calls for its records too: the
 * subscription to time/clock, the work item the storage thread submits as it has done what was
 * asked of the log, and the last store before a restart. So nothing takes a lock. There is no
 * timer: what is to be stored is stored behind the minute that ended the hour, while the CPU is
 * awake for it.
 *
 * One buffer goes back and forth between this service and the log. At start the stored blocks are
 * read into it one by one and given to the diary, up to the last or to an error: either way the
 * diary is told that nothing more comes, as it ends no hour before. Then, once an hour, the
 * records finished since are exported into it and appended, again until there are none. What cannot
 * be stored stays with the diary and is tried again with the next hour's.
 */
#include "core/svc.h"

#include "datacenter/datacenter.h"
#include "datacenter/topics/time.h"
#include "osal/osal.h"
#include "osal/log.h"
#include "trace/usage.h"
#ifdef CONFIG_JANUS_USAGE_SAVE
#include "storage/storage.h"
#endif

#include <stdbool.h>
#include <stdint.h>

LOG_MODULE_DECLARE(svc, CONFIG_JANUS_SVC_LOG_LEVEL);

#ifdef CONFIG_JANUS_USAGE_SAVE
_Static_assert(STO_LOG_BLOCK_MAX >= USAGE_RECORD_MAX, "a block holds any record");

static sto_log_t s_log;
static osal_work_t s_work;
/* The buffer is the log's: it has been asked for something, whose end s_done and s_rc tell */
static bool s_busy;
static osal_sem_t s_done;
static int s_rc;
/* Every stored record is back, or none is to come */
static bool s_restored;
/* There may be more to store: until an export gives nothing, or a block could not be stored */
static bool s_storing;
static uint8_t s_buf[STO_LOG_BLOCK_MAX] __attribute__((aligned(4)));

/* On the storage thread: what was asked of the log is over */
static void on_done(int rc, void *user)
{
	(void)user;
	s_rc = rc;
	osal_sem_post(s_done);
	osal_work_submit(s_work);
}

static void restored(void)
{
	s_restored = true;
	usage_restored();
}

/* Ask the log for its next block; it answers, unless this fails */
static void read_next(void)
{
	s_busy = true;
	if (sto_log_read(s_log, s_buf, sizeof(s_buf), on_done, NULL) == STO_OK)
		return;
	s_busy = false;
	restored();
}

/* Have the log append what the diary has finished, if anything */
static void store_next(void)
{
	size_t n = usage_export(s_buf, sizeof(s_buf));

	if (n == 0) {
		s_storing = false;
		return;
	}
	s_busy = true;
	if (sto_log_append(s_log, s_buf, n, on_done, NULL) == STO_OK)
		return;
	s_busy = false;
	s_storing = false;
	usage_failed();
}

/* A block read, s_rc bytes long, or the end of the log, or an error */
static void on_read(void)
{
	size_t taken;

	if (s_rc <= 0) {
		if (s_rc < 0)
			LOG_WRN("usage: the stored diary was not read to its end");
		restored();
		return;
	}
	taken = usage_import(s_buf, (size_t)s_rc);
	if (taken != (size_t)s_rc)
		LOG_WRN("usage: %u of %d stored bytes are of another version",
			(unsigned int)((size_t)s_rc - taken), s_rc);
	read_next();
}

static void on_stored(void)
{
	if (s_rc == STO_OK) {
		usage_stored();
		return;
	}
	LOG_WRN("usage: not stored, trying again in an hour");
	s_storing = false;
	usage_failed();
}

/*
 * Take what the log has done with the buffer, waiting for it at most wait_ms, and go on: false if
 * it is still at it
 */
static bool step(uint32_t wait_ms)
{
	if (s_busy) {
		if (osal_sem_wait(s_done, wait_ms) != OSAL_OK)
			return false;
		s_busy = false;
		if (s_restored)
			on_stored();
		else
			on_read();
	}
	if (!s_busy && s_restored && s_storing)
		store_next();
	return true;
}

static void on_work(void *arg)
{
	(void)arg;
	step(OSAL_NO_WAIT);
}

/*
 * The hour a minute is in, by the clock the watch shows. The first one stores nothing: nothing can
 * have ended before it.
 */
static void on_minute(uint32_t utc, int offset_min)
{
	static int64_t last = -1;
	int64_t hour = ((int64_t)utc + offset_min * 60) / 3600;

	if (last >= 0 && hour != last && s_log != NULL) {
		s_storing = true;
		step(OSAL_NO_WAIT);
	}
	last = hour;
}

/* Go on until the log has nothing left to do: false if that is not so wait_ms after start */
static bool finish(uint32_t start, uint32_t wait_ms)
{
	uint32_t waited;

	while (s_busy) {
		waited = osal_time_ms() - start;
		if (waited >= wait_ms || !step(wait_ms - waited))
			return false;
	}
	return true;
}

/* What the log is still at comes first: the diary closes no hour before it is restored */
void usage_service_stopping(uint32_t wait_ms)
{
	uint32_t start = osal_time_ms();

	if (s_log == NULL)
		return;
	if (finish(start, wait_ms)) {
		usage_close();
		s_storing = true;
		step(OSAL_NO_WAIT);
		if (finish(start, wait_ms))
			return;
	}
	LOG_WRN("usage: the storage takes too long, the last of the diary is not stored");
}

/*
 * Without the log or a part of it the diary only starts empty and is not stored: counting never
 * depends on the flash
 */
static void restore(void)
{
	s_done = osal_sem_create(0, 1);
	s_work = osal_work_create(svc_system_q(), on_work, NULL);
	if (s_done != NULL && s_work != NULL)
		s_log = sto_log_open("usage", CONFIG_JANUS_USAGE_FILE_KB * 1024);
	if (s_log == NULL) {
		LOG_ERR("usage: cannot store the diary");
		restored();
		return;
	}
	read_next();
}
#else
static void on_minute(uint32_t utc, int offset_min)
{
	(void)utc;
	(void)offset_min;
}

static void restore(void)
{
	usage_restored();
}
#endif

/*
 * time/clock comes a moment into its minute, or anywhere in it as the time is set, and says the
 * second it is; the diary wants the minute's start
 */
static void on_clock(const struct dc_topic *t, const void *data, void *user)
{
	const struct dc_time_clock *c = data;

	(void)t;
	(void)user;
	usage_clock(c->epoch - c->epoch % 60, c->utc_offset_min, c->minute_uptime_ms);
	on_minute(c->epoch, c->utc_offset_min);
}

int usage_service_start(void)
{
	if (dc_subscribe(&dc_time_clock, svc_system_ex(), on_clock, NULL) == NULL) {
		LOG_ERR("cannot subscribe to %s", dc_time_clock.name);
		return -1;
	}
	/* The scheduler has not started: nothing of the diary runs on another thread yet */
	restore();
	return 0;
}
