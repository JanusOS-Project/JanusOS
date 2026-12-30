// SPDX-License-Identifier: GPL-3.0-only
/*
 * Copyright (c) 2026 Troy Mitchell <me@troy-y.org>
 *
 * Time spent requesting each CPU state, including sleep within that interval.
 */

#ifdef CONFIG_JANUS_POWER_STATS
#include "clock.h"
#include "trace/power.h"
#include "osal/irq.h"
#include "osal/time.h"
#include <errno.h>
#include <stdio.h>

#define RATE_SLOTS 8

struct clock_slot {
	uint32_t hz;
	uint64_t ms;
};

struct clock_stats {
	struct clock_slot rates[RATE_SLOTS];
	uint32_t samples, boosts;
	int load;
	bool overflow;
	uint32_t nominal, current, since;
	uint64_t nominal_ms, background_ms;
	int32_t latency;
	uint32_t changes;
	uint16_t trims;
	uint8_t step;
	bool enabled;
};

static struct clock_stats clock_data = { .latency = -1 };

void pmon_clock_begin(uint32_t hz, uint16_t trims, uint8_t step, bool enabled)
{
	osal_irq_state_t lock = osal_irq_lock();

	clock_data.nominal = hz;
	clock_data.current = hz;
	clock_data.since = osal_time_ms();
	clock_data.trims = trims;
	clock_data.step = step;
	clock_data.enabled = enabled;
	osal_irq_unlock(lock);
}

void pmon_load(int load, bool boosted)
{
	osal_irq_state_t lock = osal_irq_lock();

	clock_data.samples++;
	clock_data.boosts += boosted;
	clock_data.load = load;
	osal_irq_unlock(lock);
}

void pmon_latency(int32_t us)
{
	osal_irq_state_t lock = osal_irq_lock();

	clock_data.latency = us;
	clock_data.changes++;
	osal_irq_unlock(lock);
}

static void advance(struct clock_stats *s, uint32_t now)
{
	uint32_t elapsed = now - s->since;

	if (s->current && s->nominal) {
		unsigned i;

		for (i = 0; i < RATE_SLOTS; i++) {
			struct clock_slot *slot = &s->rates[i];

			if (!slot->hz || slot->hz == s->current) {
				slot->hz = s->current;
				slot->ms += elapsed;
				break;
			}
		}
		s->overflow |= i == RATE_SLOTS;
		if (s->current == s->nominal)
			s->nominal_ms += elapsed;
		else
			s->background_ms += elapsed;
	}
	s->since = now;
}

/* Called with the recorder lock held. */
void pmon_clock_change(uint32_t hz)
{
	advance(&clock_data, osal_time_ms());
	clock_data.current = hz;
}

int pmon_rates_report(char *out, size_t size)
{
	osal_irq_state_t lock = osal_irq_lock();
	struct clock_stats s = clock_data;
	uint32_t now = osal_time_ms();
	int n;
	size_t used;

	osal_irq_unlock(lock);
	advance(&s, now);
	n = snprintf(out, size, "load=%d samples=%u boosts=%u overflow=%u\n", s.load, s.samples,
		     s.boosts, s.overflow);
	if (n < 0 || (size_t)n >= size)
		return -ENOSPC;
	used = n;
	for (unsigned i = 0; i < RATE_SLOTS && s.rates[i].hz; i++) {
		n = snprintf(out + used, size - used, "hz=%u ms=%llu\n", s.rates[i].hz,
			     (unsigned long long)s.rates[i].ms);
		if (n < 0 || (size_t)n >= size - used)
			return -ENOSPC;
		used += n;
	}
	return used;
}

int pmon_clock_report(char *out, size_t size)
{
	osal_irq_state_t lock = osal_irq_lock();
	struct clock_stats s = clock_data;
	uint32_t now = osal_time_ms();
	int n;

	osal_irq_unlock(lock);
	advance(&s, now);
	n = snprintf(out, size,
		     "hz=%u nominal_ms=%llu background_ms=%llu latency_us=%d requests=%u "
		     "s0=%u s1=%u step=%u requested=%u\n",
		     s.current, (unsigned long long)s.nominal_ms,
		     (unsigned long long)s.background_ms, s.latency, s.changes, s.trims & 0xff,
		     s.trims >> 8, s.step, s.enabled);
	return n < 0 || (size_t)n >= size ? -ENOSPC : n;
}
#endif
