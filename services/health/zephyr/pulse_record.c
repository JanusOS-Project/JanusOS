// SPDX-License-Identifier: GPL-3.0-only
/*
 * Copyright (c) 2026 Troy Mitchell <me@troy-y.org>
 *
 * The command "pulse": light and movement kept in RAM for some minutes and read out by a connected
 * computer (docs/architecture/heart-rate.md, "The recording"). It asks nothing of the watch's
 * state: a dark screen, the charger and a link that is gone change nothing. None of what it records
 * goes into the log or to the flash.
 */
#ifdef CONFIG_JANUS_PULSE_RECORD
#include "health/heart_hw.h"
#include "health/pulse_record.h"
#include "health/pulse_row.h"
#include "health/zephyr/heart.h"

#include "osal/mem.h"
#include "trace/report.h"

#include <zephyr/kernel.h>
#include <zephyr/sys/base64.h>

#include <errno.h>
#include <stdio.h>
#include <string.h>

/* In minutes: what the memory is meant for, and the least that says anything */
#define MINUTES_MOST 20U
/* Readings of a second that are always missing: the sensor does something else then */
#define ALWAYS_MISSING 2U
/* A number, a colon, a packed second as base64, a line's end and the NUL */
#define LINE_MOST (11U + (PULSE_ROW_MAX + 2U) / 3U * 4U + 2U)

enum state {
	NOTHING,
	RECORDING,
	DONE,
	FAILED
};

static const char *const s_names[] = { "empty", "recording", "done", "failed" };

/* Guards what follows: the heart rate's thread adds a second, the link's thread does the rest */
static K_MUTEX_DEFINE(s_lock);
static enum state s_state;
static struct pulse_row *s_rows;
static uint32_t s_count, s_wanted;
static int s_error;
/* Of all of them: readings and samples that there are none for */
static uint32_t s_missing, s_held;

/* The mean of a second's readings, and how many are missing */
static uint16_t mean(const uint16_t light[PULSE_HZ], unsigned *missing)
{
	uint32_t sum = 0;
	unsigned n = 0;

	for (unsigned i = 0; i < PULSE_HZ; i++) {
		if (light[i] == PULSE_MISSING)
			continue;
		sum += light[i];
		n++;
	}
	*missing = PULSE_HZ - n;
	return n ? sum / n : PULSE_MISSING;
}

/* On the heart rate's own thread */
static void record(const struct heart_second *s, int err, void *user)
{
	bool full = false;

	ARG_UNUSED(user);
	k_mutex_lock(&s_lock, K_FOREVER);
	if (s_state != RECORDING) {
		/* Being stopped */
	} else if (s == NULL) {
		s_state = FAILED;
		s_error = err;
	} else {
		const struct heart_extra *extra = heart_extra();
		unsigned missing;

		s_rows[s_count] = (struct pulse_row){
			.s = *s,
			.dark = extra->dark,
			.lamp = extra->lamp,
			.held = extra->held,
		};
		(void)mean(s->pulse.light, &missing);
		s_missing += missing - MIN(missing, ALWAYS_MISSING);
		s_held += extra->held;
		full = ++s_count == s_wanted;
		if (full)
			s_state = DONE;
	}
	k_mutex_unlock(&s_lock);
	if (full)
		heart_hw_stop();
}

static int start(uint32_t minutes)
{
	struct pulse_row *rows;
	int rc;

	if (minutes == 0 || minutes > MINUTES_MOST)
		return -EINVAL;
	k_mutex_lock(&s_lock, K_FOREVER);
	if (s_state == RECORDING) {
		k_mutex_unlock(&s_lock);
		return -EBUSY;
	}
	/* What was recorded before goes, as there may not be room for both */
	s_state = NOTHING;
	s_count = s_missing = s_held = 0;
	s_error = 0;
	rows = s_rows;
	s_rows = NULL;
	k_mutex_unlock(&s_lock);
	osal_free(rows);
	rows = osal_malloc(minutes * 60 * sizeof(*rows));
	if (rows == NULL)
		return -ENOMEM;
	k_mutex_lock(&s_lock, K_FOREVER);
	s_rows = rows;
	s_wanted = minutes * 60;
	s_state = RECORDING;
	k_mutex_unlock(&s_lock);
	/* Not under the lock: the sink takes it */
	rc = heart_hw_start(record, NULL);
	if (rc) {
		k_mutex_lock(&s_lock, K_FOREVER);
		s_state = NOTHING;
		k_mutex_unlock(&s_lock);
	}
	return rc;
}

static void stop(void)
{
	bool was;

	k_mutex_lock(&s_lock, K_FOREVER);
	was = s_state == RECORDING;
	if (was)
		s_state = DONE;
	k_mutex_unlock(&s_lock);
	/* Somebody else's measurement is not ours to end */
	if (was)
		heart_hw_stop();
}

static int status(char *out, size_t size)
{
	struct pulse_row *last = NULL;
	unsigned missing;
	int n;

	k_mutex_lock(&s_lock, K_FOREVER);
	n = snprintf(out, size, "state=%s format=%u seconds=%u of=%u missing=%u held=%u error=%d",
		     s_names[s_state], PULSE_ROW_FORMAT, s_count, s_wanted, s_missing, s_held,
		     s_error);
	if (s_count != 0 && n > 0 && (size_t)n < size) {
		last = &s_rows[s_count - 1];
		n += snprintf(out + n, size - n, " ago=%u skin=%u light=%u dark=%u lamp=%u",
			      k_uptime_get_32() - s_rows[0].s.at_ms, last->s.skin,
			      mean(last->s.pulse.light, &missing), last->dark, last->lamp);
	}
	k_mutex_unlock(&s_lock);
	if (n < 0 || (size_t)n + 2 > size)
		return -ENOSPC;
	out[n++] = '\n';
	out[n] = '\0';
	return n;
}

/* The seconds from number n on, a line for each, as many as there is room for */
static int rows(uint32_t n, char *out, size_t size)
{
	/* Under the lock, and not on the stack of whoever asks */
	static uint8_t packed[PULSE_ROW_MAX];
	size_t used = 0, len;
	int rc = 0;

	k_mutex_lock(&s_lock, K_FOREVER);
	if (n > s_count)
		rc = -ERANGE;
	else if (size < LINE_MOST)
		rc = -ENOSPC;
	for (; !rc && n < s_count; n++) {
		unsigned bytes = pulse_row_pack(&s_rows[n], packed);

		/* As long as the longest number would be, its colon, the line's end and the NUL */
		if (used + 11 + DIV_ROUND_UP(bytes, 3) * 4 + 2 > size)
			break;
		used += snprintf(out + used, size - used, "%u:", n);
		(void)base64_encode((uint8_t *)out + used, size - used, &len, packed, bytes);
		used += len;
		out[used++] = '\n';
	}
	k_mutex_unlock(&s_lock);
	if (rc)
		return rc;
	out[used] = '\0';
	return used;
}

static int run(const char *line, char *out, size_t size)
{
	unsigned n;
	char end;

	if (size == 0)
		return -ENOSPC;
	out[0] = '\0';
	if (!strcmp(line, "pulse"))
		return status(out, size);
	if (!strcmp(line, "pulse start"))
		return start(MINUTES_MOST);
	if (sscanf(line, "pulse start %u%c", &n, &end) == 1)
		return start(n);
	if (sscanf(line, "pulse rows %u%c", &n, &end) == 1)
		return rows(n, out, size);
	if (strcmp(line, "pulse stop") != 0)
		return -EINVAL;
	stop();
	return 0;
}

static struct trace_command s_command = { .name = "pulse", .run = run };

void pulse_record_start(void)
{
	(void)heart_hw_present();
	trace_command_add(&s_command);
}
#endif
