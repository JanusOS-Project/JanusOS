// SPDX-License-Identifier: GPL-3.0-only
/*
 * Copyright (c) 2026 Troy Mitchell <me@troy-y.org>
 *
 * One CPU. Writers never allocate, format, signal or schedule work. A reader
 * copies at most one record with interrupts masked and formats it afterwards.
 */
#ifdef CONFIG_JANUS_POWER_MONITOR
#include "trace/power.h"
#include "trace/usage.h"
#include "clock.h"
#include "idle.h"
#include "link.h"
#include "motion.h"
#include "usage_core.h"
#include "osal/irq.h"
#include "osal/time.h"
#include "osal/wdog.h"

#include <errno.h>
#include <stdio.h>
#include <string.h>

struct residency {
	uint64_t us;
	uint32_t entries;
};

struct totals {
	struct residency mode[PMON_MODES];
	uint32_t began, session, reset;
	uint32_t blanks, since, dark_ms, pressed, latency, worst, wakes[PMON_SOURCES];
	uint32_t blocked[PMON_BLOCKS], reads, errors;
	uint32_t samples, events;
	struct pmon_reading battery;
	uint32_t rate_mhz, crystal, expired, early, pins[2], longest_us;
	uint32_t verified, corrupt, fallback, d1, d0;
	uint32_t hz, changes, clock_errors, overhead_us, peak_us;
	uint32_t observed, lp_active, hp_request, lp_request, radio_wakes;
	bool ready, reset_valid, dark;
	enum pmon_key key;
};

static struct totals data;
#ifdef CONFIG_JANUS_POWER_STATS
/* Cortex-M exception numbers 0 through 511, including system exceptions. */
static uint32_t vectors[512];
static uint32_t declined[6];
static uint32_t requests[PMON_TASKS];

void pmon_task(enum pmon_task source)
{
	osal_irq_state_t state = osal_irq_lock();

	if ((unsigned int)source < PMON_TASKS)
		requests[source]++;
	osal_irq_unlock(state);
}

struct radio_boot {
	unsigned revision;
	int advance, extended;
	bool crystal, valid, applied, observed;
};

static struct radio_boot profile;
#endif

static uint32_t dark_time(uint32_t now)
{
	return data.dark_ms + (data.dark ? now - data.since : 0);
}

#ifdef CONFIG_JANUS_POWER_TRACE
struct sample {
	uint32_t ms, dark_ms, wakes;
	struct residency mode[PMON_MODES];
	struct pmon_reading battery;
};

struct event {
	uint32_t ms, value;
	const char *name;
};

static struct sample samples[CONFIG_JANUS_POWER_SAMPLE_COUNT];
static struct event events[CONFIG_JANUS_POWER_EVENT_COUNT];

static void record(uint32_t now, const char *name, uint32_t value)
{
	events[data.events++ % CONFIG_JANUS_POWER_EVENT_COUNT] = (struct event){ now, value, name };
}

void pmon_trigger(enum pmon_key source)
{
	osal_irq_state_t state;

	if (source != PMON_CROWN && source != PMON_LOWER && source != PMON_WRIST)
		return;
	state = osal_irq_lock();
	if (data.ready && data.dark && !data.key)
		record(osal_time_ms(), source == PMON_WRIST ? "motion" : "edge", source);
	osal_irq_unlock(state);
}

void pmon_button(enum pmon_key source, bool pressed)
{
	osal_irq_state_t state;

	if (source != PMON_CROWN && source != PMON_LOWER)
		return;
	state = osal_irq_lock();
	if (data.ready)
		record(osal_time_ms(), pressed ? "press" : "release", source);
	osal_irq_unlock(state);
}

void pmon_gesture(enum pmon_gesture gesture, uint32_t sample_ms)
{
	const char *name;
	osal_irq_state_t state;

	switch (gesture) {
	case PMON_RAISED:
		name = "raise";
		break;
	case PMON_LOWERED:
		name = "lower";
		break;
	case PMON_CANCELLED:
		name = "cancel";
		break;
	default:
		return;
	}
	if (gesture == PMON_RAISED)
		usage_add(USAGE_RAISES, 1);
	state = osal_irq_lock();
	if (data.ready)
		record(osal_time_ms(), name, sample_ms);
	osal_irq_unlock(state);
}
#else
#define record(now, name, value) ((void)0)

#ifdef CONFIG_JANUS_USAGE
void pmon_gesture(enum pmon_gesture gesture, uint32_t sample_ms)
{
	(void)sample_ms;
	if (gesture == PMON_RAISED)
		usage_add(USAGE_RAISES, 1);
}
#endif
#endif

void pmon_begin(uint32_t session, uint32_t reset, bool valid)
{
	osal_irq_state_t state = osal_irq_lock();

	if (!data.ready) {
		data.session = session;
		data.reset = reset;
		data.reset_valid = valid;
		data.began = osal_time_ms();
		data.ready = true;
		record(data.began, "start", session);
		usage_begin(session, valid ? reset : 0);
	}
	osal_irq_unlock(state);
}

#ifdef CONFIG_JANUS_POWER_STATS
void pmon_controller(unsigned revision, bool crystal, bool valid, bool applied, int advance,
		     int extended)
{
	osal_irq_state_t state = osal_irq_lock();

	profile = (struct radio_boot){ revision, advance, extended, crystal, valid, applied, true };
	osal_irq_unlock(state);
}

void pmon_radio(bool active, bool to_radio, bool to_host, bool radio_wake)
{
	osal_irq_state_t state = osal_irq_lock();

	data.observed++;
	data.lp_active += active;
	data.hp_request += to_radio;
	data.lp_request += to_host;
	data.radio_wakes += radio_wake;
	osal_irq_unlock(state);
}

void pmon_rate(uint32_t hz, bool ok)
{
	osal_irq_state_t state = osal_irq_lock();

	pmon_clock_change(hz);
	data.hz = hz;
	data.changes += ok;
	data.clock_errors += !ok;
	record(osal_time_ms(), "hz", hz);
	usage_rate(hz);
	osal_irq_unlock(state);
}

void pmon_declined(unsigned reason)
{
	osal_irq_state_t state = osal_irq_lock();

	declined[reason < 6 ? reason : 0]++;
	osal_irq_unlock(state);
}

void pmon_transition(uint32_t us, uint32_t average_us)
{
	osal_irq_state_t state = osal_irq_lock();

	data.overhead_us = average_us;
	if (us > data.peak_us)
		data.peak_us = us;
	osal_irq_unlock(state);
}

void pmon_retention(bool deep, bool valid, enum pmon_supply supply)
{
	osal_irq_state_t state = osal_irq_lock();

	if (deep && supply == PMON_SUPPLY_D1)
		data.d1++;
	if (deep && supply == PMON_SUPPLY_D0)
		data.d0++;
	if (!deep)
		data.fallback++;
	else if (!valid)
		data.corrupt++;
	else
		data.verified++;
	osal_irq_unlock(state);
}

void pmon_timer(uint32_t rate_mhz, bool crystal, bool expired, uint8_t keys, uint32_t us)
{
	osal_irq_state_t state = osal_irq_lock();

	data.rate_mhz = rate_mhz;
	data.crystal = crystal;
	data.expired += expired;
	data.early += !expired;
	data.pins[0] += keys & 1;
	data.pins[1] += (keys >> 1) & 1;
	if (us > data.longest_us)
		data.longest_us = us;
	osal_irq_unlock(state);
}

void pmon_residency(enum pmon_mode mode, uint64_t us, uint32_t vector)
{
	osal_irq_state_t state;

	if ((unsigned int)mode >= PMON_MODES)
		return;
	state = osal_irq_lock();
	usage_idle(mode == PMON_DEEP, us);
	if (data.ready) {
		data.mode[mode].us += us;
		data.mode[mode].entries++;
		pmon_link_wait(mode == PMON_DEEP, us);
		vectors[vector < 512 ? vector : 0]++;
	}
	osal_irq_unlock(state);
}
#endif

void pmon_blocked(enum pmon_block reason)
{
	osal_irq_state_t state;

	if ((unsigned int)reason >= PMON_BLOCKS)
		return;
	state = osal_irq_lock();
	/* Repeated short deadlines must not displace display history. */
	if (data.blocked[reason]++ == 0 || reason <= PMON_REVEAL_FAILED)
		record(osal_time_ms(), "blocked", reason);
	osal_irq_unlock(state);
}

void pmon_dark(void)
{
	osal_irq_state_t state = osal_irq_lock();

	if (!data.dark) {
		data.dark = true;
		data.since = osal_time_ms();
		data.blanks++;
		record(data.since, "off", data.blanks);
		usage_set(USAGE_PANEL, 0);
	}
	osal_irq_unlock(state);
}

void pmon_press(enum pmon_key key)
{
	osal_irq_state_t state = osal_irq_lock();

	if (data.dark && !data.key && key >= PMON_CROWN && key < PMON_SOURCES) {
		data.key = key;
		data.pressed = osal_time_ms();
		record(data.pressed, "key", key);
		usage_wake(key);
	}
	osal_irq_unlock(state);
}

void pmon_visible(void)
{
	osal_irq_state_t state = osal_irq_lock();

	if (data.dark) {
		uint32_t now = osal_time_ms();

		data.dark_ms = dark_time(now);
		data.dark = false;
		data.latency = data.key ? now - data.pressed : 0;
		if (data.latency > data.worst)
			data.worst = data.latency;
		data.wakes[data.key]++;
		data.key = 0;
		record(now, "visible", data.latency);
	}
	osal_irq_unlock(state);
}

void pmon_sample(const struct pmon_reading *reading)
{
	osal_irq_state_t state = osal_irq_lock();

	data.reads++;
	if (reading) {
		data.battery = *reading;
		if (reading->quality & PMON_VOLTAGE)
			usage_battery(reading->mv, reading->pct);
	} else {
		data.battery = (struct pmon_reading){ 0 };
		data.errors++;
	}
#ifdef CONFIG_JANUS_POWER_TRACE
	{
		uint32_t now = osal_time_ms();
		struct sample *s;

#if CONFIG_JANUS_POWER_HISTORY_INTERVAL_S > 0
		if (data.samples) {
			s = &samples[(data.samples - 1) % CONFIG_JANUS_POWER_SAMPLE_COUNT];
			if (now - s->ms < CONFIG_JANUS_POWER_HISTORY_INTERVAL_S * 1000U &&
			    data.battery.quality == s->battery.quality &&
			    data.battery.charge == s->battery.charge) {
				osal_irq_unlock(state);
				return;
			}
		}
#endif
		s = &samples[data.samples++ % CONFIG_JANUS_POWER_SAMPLE_COUNT];
		s->ms = now;
		s->dark_ms = dark_time(s->ms);
		s->wakes = 0;
		for (unsigned i = 0; i < PMON_SOURCES; ++i)
			s->wakes += data.wakes[i];
		memcpy(s->mode, data.mode, sizeof(s->mode));
		s->battery = data.battery;
	}
#endif
	osal_irq_unlock(state);
}

static int summary(char *out, size_t size)
{
	struct totals t;
	osal_irq_state_t state = osal_irq_lock();
	uint32_t now = osal_time_ms();
	int n;

	t = data;
	t.dark_ms = dark_time(now);
	osal_irq_unlock(state);
	n = snprintf(out, size,
		     "session=%u reset=%u valid=%u start_ms=%u ms=%u dark=%u dark_ms=%u blanks=%u "
		     "crown=%u lower=%u unknown=%u last_ms=%u max_ms=%u "
		     "idle_us=%llu idle_n=%u deep_us=%llu deep_n=%u "
		     "blocked=%u,%u,%u,%u,%u reads=%u errors=%u mv=%u raw=%u pct=%u charge=%u "
		     "quality=%u samples=%u events=%u rate_mHz=%u lxt=%u expired=%u early=%u "
		     "pins=%u,%u longest_us=%u verified=%u corrupt=%u fallback=%u d1=%u d0=%u "
		     "hz=%u changes=%u clock_errors=%u overhead_us=%u peak_us=%u "
		     "touch=%u wrist=%u radio=%u,%u,%u,%u,%u\n",
		     t.session, t.reset, t.reset_valid, t.began, now, t.dark, t.dark_ms, t.blanks,
		     t.wakes[PMON_CROWN], t.wakes[PMON_LOWER], t.wakes[0], t.latency, t.worst,
		     (unsigned long long)t.mode[PMON_IDLE].us, t.mode[PMON_IDLE].entries,
		     (unsigned long long)t.mode[PMON_DEEP].us, t.mode[PMON_DEEP].entries,
		     t.blocked[0], t.blocked[1], t.blocked[2], t.blocked[3], t.blocked[4], t.reads,
		     t.errors, t.battery.mv, t.battery.raw_pct, t.battery.pct, t.battery.charge,
		     t.battery.quality, t.samples, t.events, t.rate_mhz, t.crystal, t.expired,
		     t.early, t.pins[0], t.pins[1], t.longest_us, t.verified, t.corrupt, t.fallback,
		     t.d1, t.d0, t.hz, t.changes, t.clock_errors, t.overhead_us, t.peak_us,
		     t.wakes[PMON_TOUCH], t.wakes[PMON_WRIST], t.observed, t.lp_active,
		     t.hp_request, t.lp_request, t.radio_wakes);
	return n >= 0 && (size_t)n < size ? n : -ENOSPC;
}

#ifdef CONFIG_JANUS_POWER_TRACE
/* Absolute sequence numbers let a reader detect records evicted between pages. */
static int history(bool battery, uint32_t pos, char *out, size_t size)
{
	uint32_t cap = battery ? CONFIG_JANUS_POWER_SAMPLE_COUNT : CONFIG_JANUS_POWER_EVENT_COUNT;
	osal_irq_state_t lock = osal_irq_lock();
	uint32_t end = battery ? data.samples : data.events;
	int used = 0;

	osal_irq_unlock(lock);
	if (pos > end)
		return -ERANGE;
	while (pos < end) {
		struct sample s;
		struct event e;
		osal_irq_state_t state = osal_irq_lock();
		uint32_t total = battery ? data.samples : data.events;
		int n;

		if (total - pos > cap) {
			osal_irq_unlock(state);
			return -ERANGE;
		}
		if (battery)
			s = samples[pos % cap];
		else
			e = events[pos % cap];
		osal_irq_unlock(state);
		if (battery) {
			n = snprintf(out + used, size - used,
				     "%u,%u,%u,%u,%u,%u,%u,%u,%u,%llu,%u,%llu,%u\n", pos, s.ms,
				     s.battery.mv, s.battery.raw_pct, s.battery.pct,
				     s.battery.charge, s.battery.quality, s.dark_ms, s.wakes,
				     (unsigned long long)s.mode[PMON_IDLE].us,
				     s.mode[PMON_IDLE].entries,
				     (unsigned long long)s.mode[PMON_DEEP].us,
				     s.mode[PMON_DEEP].entries);
		} else {
			n = snprintf(out + used, size - used, "%u,%u,%s,%u\n", pos, e.ms, e.name,
				     e.value);
		}
		if (n < 0 || (size_t)n >= size - used) {
			out[used] = 0;
			return used ? used : -ENOSPC;
		}
		used += n;
		pos++;
	}
	return used;
}
#endif

int pmon_report(const char *line, char *out, size_t size)
{
	if (!line || !out || !size)
		return -EINVAL;
	out[0] = 0;
	if (!strcmp(line, "power"))
		return summary(out, size);
#ifdef CONFIG_JANUS_POWER_STATS
#ifdef CONFIG_JANUS_WDT_STATS
	if (!strcmp(line, "power supervisor")) {
		struct osal_wdog_stats w;
		int n;

		osal_wdog_stats(&w);
		n = snprintf(out, size,
			     "checks=%u signals=%u max_ms=%u idle=%u "
			     "restored=%u errors=%u timeout_ms=%u\n",
			     w.checks, w.signalled, w.longest_ms, w.idle_entries, w.restores,
			     w.errors, w.timeout_ms);
		return n < 0 || (size_t)n >= size ? -ENOSPC : n;
	}
#endif
	if (!strcmp(line, "power schedule")) {
		uint32_t counts[PMON_TASKS];
		osal_irq_state_t state = osal_irq_lock();
		int n;

		memcpy(counts, requests, sizeof(counts));
		osal_irq_unlock(state);
		n = snprintf(out, size, "rtc=%u early=%u failed=%u poll=%u aligned=%u charger=%u\n",
			     counts[PMON_RTC], counts[PMON_RTC_EARLY], counts[PMON_RTC_ERROR],
			     counts[PMON_POLL], counts[PMON_ALIGNED], counts[PMON_CHARGER]);
		return n < 0 || (size_t)n >= size ? -ENOSPC : n;
	}
	if (!strcmp(line, "power policy"))
		return pmon_policy_report(out, size);
	if (!strcmp(line, "power rates"))
		return pmon_rates_report(out, size);
	if (!strcmp(line, "power clocks"))
		return pmon_clock_report(out, size);
	if (!strcmp(line, "power motion"))
		return pmon_motion_report(out, size);
	if (!strcmp(line, "power link"))
		return pmon_link_report(out, size);
	if (!strcmp(line, "power radio")) {
		osal_irq_state_t state = osal_irq_lock();
		struct radio_boot b = profile;
		int n;

		osal_irq_unlock(state);
		n = snprintf(out, size,
			     "seen=%u rev=%u xtal=%u valid=%u profile=%u advance=%d extended=%d\n",
			     b.observed, b.revision, b.crystal, b.valid, b.applied, b.advance,
			     b.extended);
		return n < 0 || (size_t)n >= size ? -ENOSPC : n;
	}
	if (!strcmp(line, "power handoff")) {
		uint32_t counts[6];
		osal_irq_state_t state = osal_irq_lock();
		int n;

		memcpy(counts, declined, sizeof(counts));
		osal_irq_unlock(state);
		n = snprintf(out, size,
			     "other=%u unavailable=%u radio=%u irq=%u cache=%u short=%u\n",
			     counts[0], counts[1], counts[2], counts[3], counts[4], counts[5]);
		return n < 0 || (size_t)n >= size ? -ENOSPC : n;
	}
	if (!strcmp(line, "power vectors")) {
		int used = 0;

		for (unsigned int i = 0; i < 512; i++) {
			osal_irq_state_t state = osal_irq_lock();
			uint32_t count = vectors[i];
			int n;

			osal_irq_unlock(state);
			if (!count)
				continue;
			n = snprintf(out + used, size - used, "%u,%u\n", i, count);
			if (n < 0 || (size_t)n >= size - used)
				return -ENOSPC;
			used += n;
		}
		return used;
	}
#endif
#ifdef CONFIG_JANUS_POWER_TRACE
	if (!strncmp(line, "power samples ", 14) || !strncmp(line, "power events ", 13)) {
		bool battery = line[6] == 's';
		const char *p = line + (battery ? 14 : 13);
		uint32_t seq = 0;

		if (!*p)
			return -EINVAL;
		for (; *p; p++) {
			unsigned int digit = *p - '0';

			if (digit > 9 || seq > (UINT32_MAX - digit) / 10)
				return -EINVAL;
			seq = seq * 10 + digit;
		}
		return history(battery, seq, out, size);
	}
#endif
	return -EINVAL;
}
#endif
