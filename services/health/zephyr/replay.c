// SPDX-License-Identifier: GPL-3.0-only
/*
 * Copyright (c) 2026 Troy Mitchell <me@troy-y.org>
 *
 * The command "replay": recorded movement loaded into the device that takes the accelerometer's
 * place, played, and its result read (docs/architecture/motion-recording.md). It runs on the thread
 * of the link, or on the gui's in QEMU.
 */
#ifdef CONFIG_JANUS_MOTION_REPLAY
#include "health/motion_hw.h"
#include "health/replay.h"

#include "janus/drivers/sensor/accel_replay.h"
#ifdef CONFIG_SENSOR_SIM_PULSE_SECONDS
#include "janus/drivers/sim_pulse.h"
#endif
#include "trace/report.h"

#include <zephyr/sys/base64.h>
#include <zephyr/sys/util.h>

#include <errno.h>
#include <stdio.h>
#include <string.h>

BUILD_ASSERT(MOTION_SAMPLE_MS == 20, "the device's samples");

/* The samples of the longest line, and its seconds of light */
#define LINE_FRAMES  32
#define LINE_SECONDS 3

/* A decimal number and what follows it, or NULL */
static const char *number(const char *text, uint32_t *n)
{
	const char *at = text;

	for (*n = 0; *at >= '0' && *at <= '9'; at++) {
		uint32_t digit = *at - '0';

		if (*n > (UINT32_MAX - digit) / 10)
			return NULL;
		*n = *n * 10 + digit;
	}
	return at == text ? NULL : at;
}

static int status(char *out, size_t size, bool check)
{
	struct accel_replay_status s;
	uint32_t first, end;
	int n;

	accel_replay_status(&s, check);
	replay_range(&first, &end);
	n = snprintf(out, size,
		     "state=%s samples=%u spans=%u room=%u end=%u at=%u speed=%u rows=%u lost=%u",
		     s.running ? "running" :
		     s.at      ? "done" :
		     s.samples ? "loaded" :
				 "empty",
		     s.samples, s.spans, s.room, s.end, s.at, s.speed, end, first);
	if (check && n >= 0 && (size_t)n < size)
		n += snprintf(out + n, size - n, " crc=%08x", s.crc);
#ifdef CONFIG_SENSOR_SIM_PULSE_SECONDS
	if (n >= 0 && (size_t)n < size) {
		uint32_t crc, light = sim_pulse_recorded(check ? &crc : NULL);

		n += snprintf(out + n, size - n, " light=%u", light);
		if (check && (size_t)n < size)
			n += snprintf(out + n, size - n, " lightcrc=%08x", crc);
	}
#endif
	if (n < 0 || (size_t)n + 1 >= size)
		return -ENOSPC;
	out[n++] = '\n';
	out[n] = '\0';
	return n;
}

/* "AT BASE64" */
static int put(const char *args)
{
	int16_t mg[LINE_FRAMES][3];
	uint32_t at;
	size_t len;

	args = number(args, &at);
	if (!args || *args++ != ' ' ||
	    base64_decode((uint8_t *)mg, sizeof(mg), &len, (const uint8_t *)args, strlen(args)) ||
	    len % sizeof(mg[0]))
		return -EINVAL;
	return accel_replay_put(at, mg, len / sizeof(mg[0]));
}

#ifdef CONFIG_SENSOR_SIM_PULSE_SECONDS
/* "SECOND BASE64" */
static int light(const char *args)
{
	struct sim_pulse_second seconds[LINE_SECONDS];
	uint32_t at;
	size_t len;

	args = number(args, &at);
	if (!args || *args++ != ' ' ||
	    base64_decode((uint8_t *)seconds, sizeof(seconds), &len, (const uint8_t *)args,
			  strlen(args)) ||
	    !len || len % sizeof(seconds[0]))
		return -EINVAL;
	return sim_pulse_put(at, seconds, len / sizeof(seconds[0]));
}
#endif

/* What follows a command's name and one space, "" for nothing; NULL if it is another command */
static const char *after(const char *line, const char *name)
{
	size_t len = strlen(name);

	if (strncmp(line, name, len) || (line[len] && line[len] != ' '))
		return NULL;
	return line + len + (line[len] == ' ');
}

static int run(const char *line, char *out, size_t size)
{
	const char *args = after(line, "replay"), *rest;
	uint32_t n = 1;
	int rc = -EINVAL;

	if (!size)
		return -ENOSPC;
	out[0] = '\0';
	if (!args)
		return -EINVAL;
	if (!*args)
		return status(out, size, false);
	if (!strcmp(args, "check"))
		return status(out, size, true);
	rest = after(args, "rows");
	if (rest) {
		rest = number(rest, &n);
		return rest && !*rest ? replay_rows(n, out, size) : -EINVAL;
	}
	rest = after(args, "put");
	if (rest)
		return put(rest);
#ifdef CONFIG_SENSOR_SIM_PULSE_SECONDS
	rest = after(args, "light");
	if (rest)
		return light(rest);
#endif
	if (!strcmp(args, "clear")) {
		rc = accel_replay_clear();
		if (!rc) {
			replay_forget();
#ifdef CONFIG_SENSOR_SIM_PULSE_SECONDS
			sim_pulse_clear();
#endif
		}
	} else if (!strcmp(args, "stop")) {
		accel_replay_stop();
		rc = 0;
	}
	rest = after(args, "start");
	if (rest) {
		struct accel_replay_status s;

		if (*rest) {
			rest = number(rest, &n);
			if (!rest || *rest)
				return -EINVAL;
		}
		accel_replay_status(&s, false);
		/* The rows go before the first new one can come */
		if (s.running)
			return -EBUSY;
		replay_forget();
		rc = accel_replay_start(n);
	}
	return rc;
}

static struct trace_command command = { .name = "replay", .run = run };

void replay_hw_start(void)
{
	trace_command_add(&command);
}

bool replay_hw_last(uint32_t *at)
{
	return accel_replay_last(at);
}
#endif
