// SPDX-License-Identifier: GPL-3.0-only
/*
 * Copyright (c) 2026 Troy Mitchell <me@troy-y.org>
 *
 * Track admission, measured handoff overhead and short retained waits.
 */

#ifdef CONFIG_JANUS_POWER_STATS
#include "idle.h"
#include "usage_core.h"
#include "trace/idle.h"
#include "osal/irq.h"
#include <errno.h>
#include <stdio.h>

struct decisions {
	uint32_t count[PMON_REASONS];
	uint32_t deadline, budget, minimum, predictions, short_waits;
	uint32_t observed, aborted, last;
	uint64_t handoff, rejected, total_wait;
	uint8_t penalty;
	enum pmon_reason reason;
};

static struct decisions all;

void pmon_choice(enum pmon_reason reason, uint32_t deadline_us, uint32_t budget_us,
		 uint32_t minimum_us, uint8_t penalty)
{
	osal_irq_state_t key;

	if ((unsigned)reason >= PMON_REASONS)
		return;
	key = osal_irq_lock();
	all.count[reason]++;
	all.reason = reason;
	all.deadline = deadline_us;
	all.budget = budget_us;
	all.minimum = minimum_us;
	all.penalty = penalty;
	all.predictions += budget_us < deadline_us;
	usage_choice(reason);
	osal_irq_unlock(key);
}

void pmon_outcome(bool deep, uint32_t handoff_us, uint32_t slept_us)
{
	osal_irq_state_t key = osal_irq_lock();

	all.observed++;
	all.last = slept_us;
	if (all.reason == PMON_RETAIN) {
		if (deep) {
			all.handoff += handoff_us;
			all.total_wait += slept_us;
			all.short_waits += slept_us < all.minimum;
		} else {
			all.rejected += handoff_us;
			all.aborted++;
		}
	}
	osal_irq_unlock(key);
}

int pmon_policy_report(char *out, size_t size)
{
	osal_irq_state_t key = osal_irq_lock();
	struct decisions s = all;
	int n;

	osal_irq_unlock(key);
	n = snprintf(out, size,
		     "clock=%u deadline=%u timer_only=%u floor=%u constraint=%u radio=%u "
		     "cost=%u forecast=%u request=%u predicted=%u "
		     "limit_us=%u budget_us=%u min_us=%u penalty=%u "
		     "returns=%u last_us=%u aborted=%u short=%u "
		     "handoff_us=%llu rejected_us=%llu retained_us=%llu\n",
		     s.count[PMON_UNCALIBRATED], s.count[PMON_WINDOW], s.count[PMON_NO_RETENTION],
		     s.count[PMON_FLOOR], s.count[PMON_CONSTRAINT], s.count[PMON_RADIO_ACTIVE],
		     s.count[PMON_TRANSITION_COST], s.count[PMON_PREDICTED], s.count[PMON_RETAIN],
		     s.predictions, s.deadline, s.budget, s.minimum, s.penalty, s.observed, s.last,
		     s.aborted, s.short_waits, (unsigned long long)s.handoff,
		     (unsigned long long)s.rejected, (unsigned long long)s.total_wait);
	return n < 0 || (size_t)n >= size ? -ENOSPC : n;
}
#endif
