// SPDX-License-Identifier: GPL-3.0-only
/*
 * Copyright (c) 2026 Troy Mitchell <me@troy-y.org>
 *
 * The protocol in lines, lines.h.
 */
#include "lines.h"

#include "companion/feature/activity.h"
#include "companion/feature/device.h"
#include "companion/feature/media.h"
#include "companion/feature/time.h"

#include <errno.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define LINE 64

struct lines {
	/* The line that is coming in */
	char line[LINE];
	size_t len;
};

static void say(struct companion_session *s, const char *format, ...)
{
	char line[LINE];
	va_list args;
	int len;

	va_start(args, format);
	len = vsnprintf(line, sizeof(line), format, args);
	va_end(args);
	(void)companion_session_send(s, line, (size_t)len);
}

static void on_time(int rc, const struct feature_time_result *result, void *user)
{
	if (rc != 0)
		say(user, "error\n");
	else
		say(user, "time %d %s\n", (int)result->correction_ms,
		    result->zone_known ? "known" : "offset");
}

static void set_time(struct companion_session *s, char *args)
{
	struct feature_time t = { .zone = "" };
	char *end;

	t.unix_ms = strtoll(args, &end, 10);
	t.utc_offset_min = (int)strtol(end, &end, 10);
	if (*end == ' ')
		t.zone = end + 1;
	if (feature_time_set(&t, on_time, s) != 0)
		say(s, "error\n");
}

static void tell_steps(struct companion_session *s)
{
	struct feature_today t;

	if (feature_today(&t) != 0)
		say(s, "error\n");
	else
		say(s, "steps %u %u\n", (unsigned int)t.steps, (unsigned int)t.step_goal);
}

/* A title, or nothing */
static void play(struct companion_session *s, const char *title)
{
	const struct feature_media media = {
		.status = *title != '\0' ? FEATURE_MEDIA_TRACK : FEATURE_MEDIA_NOTHING,
		.playing = true,
		.can_next = true,
		.title = title,
		.artist = "",
		.player = "",
		.line = "",
	};

	say(s, feature_media_set(s, &media) == 0 ? "ok\n" : "error\n");
}

static void on_line(struct companion_session *s, char *line)
{
	static const struct companion_phone phone = { .name = "Lines" };

	/* The first line is all the introduction there is */
	companion_session_phone(s, &phone);
	if (strncmp(line, "time ", 5) == 0)
		set_time(s, line + 5);
	else if (strcmp(line, "battery on") == 0)
		(void)companion_session_watch(s, COMPANION_BATTERY);
	else if (strcmp(line, "battery off") == 0)
		(void)companion_session_watch(s, 0);
	else if (strncmp(line, "play ", 5) == 0)
		play(s, line + 5);
	else if (strcmp(line, "steps") == 0)
		tell_steps(s);
	else
		say(s, "error\n");
}

static int opened(struct companion_session *s)
{
	say(s, "hello\n");
	return 0;
}

static int input(struct companion_session *s, const uint8_t *packet, size_t len)
{
	struct lines *l = companion_session_data(s);

	for (size_t i = 0; i < len; i++) {
		if (packet[i] == '\n') {
			l->line[l->len] = '\0';
			l->len = 0;
			on_line(s, l->line);
		} else if (l->len < LINE - 1) {
			l->line[l->len++] = (char)packet[i];
		} else {
			return -EMSGSIZE;
		}
	}
	return 0;
}

static void changed(struct companion_session *s, unsigned int what)
{
	struct feature_battery b;

	if ((what & COMPANION_BATTERY) && feature_battery(&b) == 0)
		say(s, "battery %u %u\n", b.percent, b.charge);
}

static void wake(struct companion_session *s)
{
	(void)s;
}

static void ending(struct companion_session *s, enum companion_end why)
{
	(void)why;
	say(s, "bye\n");
}

static void closed(struct companion_session *s)
{
	(void)s;
}

const struct companion_protocol companion_lines = {
	.name = "lines",
	.session_size = sizeof(struct lines),
	.queue_packets = 2,
	.opened = opened,
	.input = input,
	.changed = changed,
	.wake = wake,
	.ending = ending,
	.closed = closed,
};
