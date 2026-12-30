// SPDX-License-Identifier: GPL-3.0-only
/*
 * Copyright (c) 2026 Troy Mitchell <me@troy-y.org>
 *
 * A recording read as an accelerometer's samples, see accel_player.h.
 */
#include "accel_player.h"

#include <errno.h>
#include <string.h>

/* The driver of the chip arms the interrupt with these (sc7a20h.c, route()) */
#define REST_STEP   4U /* 50 Hz streaming, 12.5 Hz parked */
#define MOVED_MG    64
#define MOVED_COUNT 2U /* longer than one conversion */
/* A corner of 1/500 of the rate: 2 pi / 500 of the difference with each conversion */
#define GRAVITY_FILTER 80

void accel_player_init(struct accel_player *p, struct accel_frame *frames, uint32_t frame_room,
		       struct accel_span *spans, uint32_t span_room)
{
	*p = (struct accel_player){
		.frames = frames,
		.spans = spans,
		.frame_room = frame_room,
		.span_room = span_room,
		.batch = ACCEL_PLAYER_BATCH,
		/* On a table, the dial up */
		.pose = { { 0, 0, 1000 } },
	};
}

static bool playing(const struct accel_player *p)
{
	return p->state != ACCEL_REST;
}

int accel_player_clear(struct accel_player *p)
{
	if (playing(p))
		return -EBUSY;
	p->frame_count = p->span_count = p->read = 0;
	return 0;
}

/* The samples of span i */
static uint32_t length(const struct accel_player *p, uint32_t i)
{
	uint32_t end = i + 1 < p->span_count ? p->spans[i + 1].first : p->frame_count;

	return end - p->spans[i].first;
}

uint32_t accel_player_end(const struct accel_player *p)
{
	uint32_t last = p->span_count - 1;

	return p->span_count ? p->spans[last].at + length(p, last) : 0;
}

/* Whether these samples are there already, at this position and in one span */
static bool known(const struct accel_player *p, uint32_t at, const struct accel_frame *frames,
		  uint32_t n)
{
	for (uint32_t i = p->span_count; i-- > 0;) {
		const struct accel_span *span = &p->spans[i];

		if (span->at > at)
			continue;
		return at - span->at <= length(p, i) && n <= length(p, i) - (at - span->at) &&
		       !memcmp(&p->frames[span->first + at - span->at], frames,
			       n * sizeof(*frames));
	}
	return false;
}

int accel_player_put(struct accel_player *p, uint32_t at, const struct accel_frame *frames,
		     uint32_t n)
{
	uint32_t end = accel_player_end(p);

	if (playing(p))
		return -EBUSY;
	if (!n || at > UINT32_MAX - n)
		return -EINVAL;
	if (p->span_count && at < end)
		return known(p, at, frames, n) ? 0 : -EEXIST;
	if (n > p->frame_room - p->frame_count)
		return -ENOSPC;
	if (!p->span_count || at > end) {
		if (p->span_count == p->span_room)
			return -ENOSPC;
		p->spans[p->span_count++] = (struct accel_span){ at, p->frame_count };
	}
	memcpy(&p->frames[p->frame_count], frames, n * sizeof(*frames));
	p->frame_count += n;
	return 0;
}

int accel_player_start(struct accel_player *p)
{
	if (playing(p))
		return -EBUSY;
	if (!p->span_count)
		return -ENODATA;
	p->state = ACCEL_ASKED;
	p->read = 0;
	return 0;
}

void accel_player_stop(struct accel_player *p)
{
	if (p->state == ACCEL_ASKED)
		p->state = ACCEL_REST;
	else if (p->state == ACCEL_PLAYING)
		p->state = ACCEL_ENDING;
}

/* One conversion, at a position no earlier than the last: true if it is off gravity */
static bool convert(struct accel_player *p, uint32_t at, struct accel_frame *frame)
{
	const struct accel_span *span;
	uint32_t in, len;
	bool off = false;

	while (p->span + 1 < p->span_count && p->spans[p->span + 1].at <= at)
		p->span++;
	span = &p->spans[p->span];
	len = length(p, p->span);
	in = at - span->at;
	/* In a gap the last pose and no movement: the watch was parked, or it had samples */
	*frame = p->frames[span->first + (in < len ? in : len - 1)];
	for (int i = 0; i < 3; i++) {
		int32_t high = frame->mg[i] * 256 - p->gravity[i];

		p->gravity[i] += high / GRAVITY_FILTER;
		off |= high > MOVED_MG * 256 || high < -MOVED_MG * 256;
	}
	return off && in < len;
}

void accel_player_stream(struct accel_player *p, bool on)
{
	p->running = on;
	p->parked = false;
	p->batch = ACCEL_PLAYER_BATCH;
	p->level = 0;
	p->drained = false;
	p->recorded = false;
	if (!on)
		return;
	p->now = p->span = 0;
	if (p->state != ACCEL_ASKED)
		return;
	p->state = ACCEL_PLAYING;
	p->now = p->spans[0].at;
	/* The filter has settled on the pose the recording begins with */
	for (int i = 0; i < 3; i++)
		p->gravity[i] = p->frames[0].mg[i] * 256;
}

/* Go to the sample behind the next movement, or to the end */
static void rest(struct accel_player *p)
{
	uint32_t end = accel_player_end(p);
	unsigned off = 0;

	for (uint32_t at = p->now + REST_STEP - 1; at < end; at += REST_STEP) {
		uint32_t span = p->span;
		struct accel_frame frame;

		off = convert(p, at, &frame) ? off + 1 : 0;
		if (p->span != span) {
			/* The watch moved here, or there would be no samples again */
			p->now = p->spans[p->span].at;
			return;
		}
		if (off >= MOVED_COUNT) {
			p->now = at + 1;
			return;
		}
	}
	p->now = end;
	p->state = ACCEL_ENDING;
}

void accel_player_park(struct accel_player *p, bool parked)
{
	if (p->parked == parked)
		return;
	p->parked = parked;
	p->batch = ACCEL_PLAYER_BATCH;
	p->level = 0;
	p->drained = false;
	if (parked && p->state == ACCEL_PLAYING)
		rest(p);
}

void accel_player_batch(struct accel_player *p, unsigned batch)
{
	p->batch = batch;
}

bool accel_player_due(const struct accel_player *p, int64_t *at)
{
	bool stream = !p->parked && (p->state == ACCEL_REST || p->state == ACCEL_PLAYING);

	if (!p->running || (p->parked && p->state == ACCEL_REST))
		return false;
	/* What a movement, a start or an end waits for is the sample before the next */
	*at = (int64_t)p->now + (stream ? p->batch : 0) - 1;
	return true;
}

int accel_player_fetch(struct accel_player *p, bool due, struct accel_frame *frame)
{
	if (!p->running || p->parked)
		return -EACCES;
	if (!p->level) {
		if (p->drained) {
			p->drained = false;
			return -EAGAIN;
		}
		if (p->state == ACCEL_ENDING)
			p->state = ACCEL_REST;
		else if (p->state != ACCEL_ASKED && !due)
			return -EAGAIN;
		else if (p->state != ACCEL_ASKED)
			p->level = p->batch;
		if (!p->level) {
			/* Nothing is read any more until the stream starts again */
			p->running = false;
			return -EIO;
		}
	}
	/* Stopped, it gives what the FIFO has left of the recording */
	p->recorded = p->state == ACCEL_PLAYING || p->state == ACCEL_ENDING;
	if (p->recorded) {
		p->read = p->now + 1;
		convert(p, p->now, frame);
		p->pose = *frame;
	} else {
		*frame = p->pose;
	}
	p->now++;
	p->level--;
	if (p->recorded && p->now == accel_player_end(p)) {
		p->state = ACCEL_ENDING;
		p->level = 0;
	}
	p->drained = !p->level;
	return 0;
}
