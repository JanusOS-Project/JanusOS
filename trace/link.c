// SPDX-License-Identifier: GPL-3.0-only
/*
 * Copyright (c) 2026 Troy Mitchell <me@troy-y.org>
 *
 * Record negotiated parameters, GATT acceptance and measured connected CPU waits.
 */

#ifdef CONFIG_JANUS_POWER_STATS
#include "trace/power.h"
#include "trace/usage.h"
#include "link.h"
#include "osal/irq.h"

#include <errno.h>
#include <stdio.h>

struct link_totals {
	uint64_t deep_us, shallow_us;
	uint32_t deep, shallow, unsafe;
	uint32_t connections, grants, slow, fast, rejected;
	uint32_t interval_us, last_slow_us, tx, rx, failed;
	uint16_t latency, timeout;
	bool connected, permitted;
};
static struct link_totals stats;

/* An interval below this is a fast one, as one that is not known yet is taken for */
#define IDLE_INTERVAL_US 60000

/* Tell the diary what the connection costs now */
static void tell_connection(void)
{
	unsigned level = 0;

	if (stats.connected)
		level = stats.interval_us >= IDLE_INTERVAL_US ? 1 : 2;
	usage_set(USAGE_CONNECTION, level);
}

void pmon_link(bool connected, bool permitted)
{
	osal_irq_state_t irq = osal_irq_lock();

	if (connected && !stats.connected) {
		stats.connections++;
		stats.interval_us = stats.latency = stats.timeout = 0;
	}
	stats.grants += permitted && !stats.permitted;
	stats.connected = connected;
	stats.permitted = permitted;
	tell_connection();
	osal_irq_unlock(irq);
}

void pmon_interval(uint32_t us, uint16_t latency, uint16_t timeout)
{
	osal_irq_state_t irq = osal_irq_lock();

	stats.interval_us = us;
	stats.latency = latency;
	stats.timeout = timeout;
	tell_connection();
	osal_irq_unlock(irq);
}

void pmon_packet(bool tx, bool accepted)
{
	osal_irq_state_t irq = osal_irq_lock();

	stats.tx += tx && accepted;
	stats.rx += !tx && accepted;
	stats.failed += !accepted;
	if (accepted)
		usage_add(tx ? USAGE_SENT : USAGE_RECEIVED, 1);
	osal_irq_unlock(irq);
}

void pmon_request(bool slow, bool failed)
{
	osal_irq_state_t irq = osal_irq_lock();

	stats.slow += slow;
	stats.fast += !slow;
	stats.rejected += failed;
	osal_irq_unlock(irq);
}

void pmon_rejected(void)
{
	osal_irq_state_t irq = osal_irq_lock();

	stats.rejected++;
	osal_irq_unlock(irq);
}

void pmon_link_wait(bool deep, uint64_t us)
{
	if (!stats.connected)
		return;
	if (deep) {
		stats.deep++;
		stats.deep_us += us;
		stats.unsafe += !stats.permitted;
		stats.last_slow_us = stats.interval_us;
	} else {
		stats.shallow++;
		stats.shallow_us += us;
	}
}

int pmon_link_report(char *out, size_t size)
{
	osal_irq_state_t irq = osal_irq_lock();
	struct link_totals s = stats;
	int n;

	osal_irq_unlock(irq);
	n = snprintf(
		out, size,
		"peers=%u up=%u allowed=%u grants=%u slow=%u fast=%u rejected=%u\n"
		"interval_us=%u latency=%u timeout=%u retained_interval_us=%u\n"
		"tx=%u rx=%u failed=%u deep_n=%u deep_us=%llu idle_n=%u idle_us=%llu unsafe=%u\n",
		s.connections, s.connected, s.permitted, s.grants, s.slow, s.fast, s.rejected,
		s.interval_us, s.latency, s.timeout, s.last_slow_us, s.tx, s.rx, s.failed, s.deep,
		(unsigned long long)s.deep_us, s.shallow, (unsigned long long)s.shallow_us,
		s.unsafe);
	return n < 0 || (size_t)n >= size ? -ENOSPC : n;
}
#endif
