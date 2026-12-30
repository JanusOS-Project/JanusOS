// SPDX-License-Identifier: GPL-3.0-only
/*
 * Copyright (c) 2026 Troy Mitchell <me@troy-y.org>
 *
 * Account for existing motion reads and autonomous IRQ waits without a timer.
 */

#ifdef CONFIG_JANUS_POWER_STATS
#include "motion.h"
#include "trace/power.h"
#include "trace/usage.h"
#include "osal/irq.h"
#include "osal/time.h"
#include <errno.h>
#include <stdio.h>

struct motion_totals {
	uint32_t frames, steps, interrupts, timeouts, errors;
	uint32_t batch_ms, changes, parks, resumes, since;
	uint64_t parked_ms;
	bool armed;
};

static struct motion_totals stats;

void pmon_motion_batch(int count, bool timeout, unsigned batch_ms)
{
	osal_irq_state_t key = osal_irq_lock();

	stats.interrupts += !timeout;
	stats.timeouts += timeout;
	stats.errors += count < 0 || (!count && timeout);
	if (count > 0)
		stats.frames += count;
	stats.changes += stats.batch_ms && stats.batch_ms != batch_ms;
	stats.batch_ms = batch_ms;
	/* It streams when samples come, and raises can be told; without any it is off */
	if (count > 0) {
		usage_set(USAGE_MOTION, 1);
		usage_add(USAGE_RAISES, 0);
	} else if (count < 0 || timeout) {
		usage_set(USAGE_MOTION, 0);
	}
	osal_irq_unlock(key);
}

void pmon_motion_armed(bool armed)
{
	osal_irq_state_t key = osal_irq_lock();
	uint32_t now = osal_time_ms();

	if (armed && !stats.armed) {
		stats.parks++;
		stats.since = now;
	} else if (!armed && stats.armed) {
		stats.resumes++;
		stats.parked_ms += now - stats.since;
	}
	stats.armed = armed;
	usage_set(USAGE_MOTION, !armed);
	osal_irq_unlock(key);
}

void pmon_steps(uint32_t steps)
{
	osal_irq_state_t key = osal_irq_lock();

	stats.steps = steps;
	osal_irq_unlock(key);
}

int pmon_motion_report(char *out, size_t size)
{
	osal_irq_state_t key = osal_irq_lock();
	struct motion_totals s = stats;
	int n;

	if (s.armed)
		s.parked_ms += osal_time_ms() - s.since;
	osal_irq_unlock(key);
	n = snprintf(out, size,
		     "steps=%u frames=%u irq=%u timeout=%u errors=%u batch_ms=%u changes=%u\n"
		     "armed=%u parks=%u resumes=%u parked_ms=%llu\n",
		     s.steps, s.frames, s.interrupts, s.timeouts, s.errors, s.batch_ms, s.changes,
		     s.armed, s.parks, s.resumes, (unsigned long long)s.parked_ms);
	return n < 0 || (size_t)n >= size ? -ENOSPC : n;
}
#endif
