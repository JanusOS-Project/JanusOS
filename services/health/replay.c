// SPDX-License-Identifier: GPL-3.0-only
/*
 * Copyright (c) 2026 Troy Mitchell <me@troy-y.org>
 *
 * Writes down what recorded movement gives, each with its time in the recording. Everything but the
 * reading of the rows runs on the collector's thread.
 */
#ifdef CONFIG_JANUS_MOTION_REPLAY
#include "health/motion.h"
#include "health/outcome.h"
#include "health/replay.h"

#include "osal/irq.h"
#include "osal/log.h"

#include <errno.h>
#include <stdio.h>

LOG_MODULE_DECLARE(svc_health, CONFIG_JANUS_SVC_HEALTH_LOG_LEVEL);

static const char *const names[] = {
	[OUTCOME_RESET] = "reset",   [OUTCOME_RESUME] = "resume", [OUTCOME_WRIST] = "wrist",
	[OUTCOME_SCREEN] = "screen", [OUTCOME_RAISE] = "raise",	  [OUTCOME_LOWER] = "lower",
	[OUTCOME_CANCEL] = "cancel", [OUTCOME_STEPS] = "steps",	  [OUTCOME_TURN] = "turn",
	[OUTCOME_WORN] = "worn",
};

struct row {
	uint32_t ms, extra;
	uint16_t value;
	uint8_t kind;
};

/* Written by the collector's thread, read by any with interrupts locked, a row at a time */
static struct row rows[CONFIG_JANUS_MOTION_REPLAY_ROWS];
static uint32_t end;

/* The batch under way is of a recording. Its first sample: when it was, and where it is there */
static bool recorded;
static uint32_t batch_ms, batch_at;
/* The position after the batch before */
static uint32_t next_at;

static void add(enum outcome_kind kind, uint32_t ms, uint16_t value, uint32_t extra)
{
	osal_irq_state_t lock = osal_irq_lock();

	rows[end++ % CONFIG_JANUS_MOTION_REPLAY_ROWS] = (struct row){
		.ms = ms,
		.extra = extra,
		.value = value,
		.kind = (uint8_t)kind,
	};
	osal_irq_unlock(lock);
}

/* An uptime as a time of the recording. It lies before the batch where a gesture began earlier */
static uint32_t in_recording(uint32_t uptime)
{
	return batch_at * MOTION_SAMPLE_MS + (uptime - batch_ms);
}

static struct outcome_watcher watcher;

static void on_tell(enum outcome_kind kind, uint32_t ms, uint16_t value, uint32_t extra)
{
	if (!recorded)
		return;
	/* A panel's first state has no change to be told */
	if (kind == OUTCOME_LOWER || (kind == OUTCOME_SCREEN && watcher.screen >= 0))
		extra = in_recording(extra);
	else
		extra = 0;
	add(kind, in_recording(ms), value, extra);
}

static void on_batch(const struct motion_sample *samples, unsigned count, uint32_t first,
		     enum motion_boundary boundary)
{
	bool before = recorded;
	uint32_t last;

	(void)samples;
	recorded = replay_hw_last(&last);
	if (recorded != before)
		motion_forget();
	if (!recorded) {
		if (before)
			LOG_INF("replay done, %u rows", (unsigned)end);
		return;
	}
	batch_ms = first;
	batch_at = last + 1 - count;
	if (!before) {
		next_at = batch_at;
		watcher.screen = watcher.wrist = -1;
	}
	if (boundary != MOTION_CONTINUE)
		add(boundary == MOTION_RESET ? OUTCOME_RESET : OUTCOME_RESUME,
		    batch_at * MOTION_SAMPLE_MS, 0, (batch_at - next_at) * MOTION_SAMPLE_MS);
	next_at = last + 1;
}

static struct outcome_watcher watcher = { .batch = on_batch, .tell = on_tell };

void replay_forget(void)
{
	osal_irq_state_t lock = osal_irq_lock();

	end = 0;
	osal_irq_unlock(lock);
}

static uint32_t oldest(uint32_t last)
{
	return last > CONFIG_JANUS_MOTION_REPLAY_ROWS ? last - CONFIG_JANUS_MOTION_REPLAY_ROWS : 0;
}

void replay_range(uint32_t *first, uint32_t *last)
{
	osal_irq_state_t lock = osal_irq_lock();

	*last = end;
	osal_irq_unlock(lock);
	*first = oldest(*last);
}

int replay_rows(uint32_t n, char *out, size_t size)
{
	uint32_t first, last;
	size_t len;
	int put;

	replay_range(&first, &last);
	if (n < first || n > last)
		return -ERANGE;
	put = snprintf(out, size, "seq,ms,kind,value,extra\n");
	for (unsigned i = 0; put >= 0 && i < REPLAY_PAGE; i++, n++) {
		osal_irq_state_t lock;
		struct row row;
		bool there;

		len = (size_t)put;
		if (len >= size)
			return -ENOSPC;
		lock = osal_irq_lock();
		there = n < end && n >= oldest(end);
		row = rows[n % CONFIG_JANUS_MOTION_REPLAY_ROWS];
		osal_irq_unlock(lock);
		if (!there)
			break;
		put = snprintf(out + len, size - len, "%u,%u,%s,%u,%u\n", (unsigned)n,
			       (unsigned)row.ms, names[row.kind], (unsigned)row.value,
			       (unsigned)row.extra);
		put = put < 0 ? put : put + (int)len;
	}
	return put >= 0 && (size_t)put < size ? put : -ENOSPC;
}

void replay_start(void)
{
	outcome_watch(&watcher);
	replay_hw_start();
}
#endif
