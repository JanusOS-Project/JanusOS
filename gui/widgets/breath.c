// SPDX-License-Identifier: GPL-3.0-only
/*
 * Copyright (c) 2026 Troy Mitchell <me@troy-y.org>
 *
 * The time of a breathing session (gui/breath.h). Fractions are in 1/BREATH_ONE.
 */
#include "gui/breath.h"

/* The flower at rest comes to the middle and closes in this time, and then waits */
#define COME_MS 1200
/* The words of the first breaths only: after them the flower and the pulses say it all */
#define WORDS 3
/* How far the flower turns as it opens: 75 degrees, in 1/2^30 of a radian */
#define TURN_Q30 1405524761LL
/* So close to a turn, or to the end of COME_MS, the flower is calm: with a radius of 92 px it is
 * a pixel away from where it turns */
#define CALM_MS 400

/* 6t^5 - 15t^4 + 10t^3 */
static int32_t smoother(uint32_t at, uint32_t length)
{
	int64_t t = at >= length ? BREATH_ONE : (int64_t)at * BREATH_ONE / length;
	int64_t square = t * t;
	int64_t cube = square * t >> 16;

	return (int32_t)(cube * ((6 * square >> 16) - 15 * t + 10 * BREATH_ONE) >> 32);
}

static int32_t mix(int32_t from, int32_t to, int32_t part)
{
	return from + (int32_t)((int64_t)(to - from) * part >> 16);
}

/* The opacity of a word shown in a stretch of time that has gone on for gone ms and has left ms to
 * go: from after ms on it comes in in ms, and it is away again before ms ahead of the end */
static uint8_t shown(uint32_t gone, uint32_t left, uint32_t after, uint32_t in, uint32_t before,
		     uint32_t out)
{
	uint32_t up = gone <= after ? 0 : gone - after, down = left <= before ? 0 : left - before;

	up = up >= in ? 255 : up * 255 / in;
	down = down >= out ? 255 : down * 255 / out;
	return (uint8_t)(up < down ? up : down);
}

uint32_t breath_begins(uint32_t n)
{
	return BREATH_LEAD_MS + (uint32_t)((uint64_t)n * 60000 / BREATHS_A_MINUTE);
}

void breath_rest(struct breath *b)
{
	*b = (struct breath){
		.left_ms = BREATH_LEAD_MS,
		.open = BREATH_REST_OPEN,
		.rest = BREATH_ONE,
		.calm = true,
	};
}

void breath_at(struct breath *b, uint32_t gone_ms, uint32_t minutes)
{
	uint32_t begins;

	if (gone_ms < BREATH_LEAD_MS) {
		int32_t come = smoother(gone_ms, COME_MS);

		*b = (struct breath){
			.phase = BREATH_BEFORE,
			.gone_ms = gone_ms,
			.left_ms = BREATH_LEAD_MS - gone_ms,
			.open = mix(BREATH_REST_OPEN, 0, come),
			.rest = BREATH_ONE - come,
			.word = shown(gone_ms, BREATH_LEAD_MS - gone_ms, 400, 500, 200, 500),
			.calm = gone_ms >= COME_MS,
		};
		return;
	}
	if (gone_ms >= breath_begins(minutes * BREATHS_A_MINUTE)) {
		*b = (struct breath){
			.phase = BREATH_OVER,
			.done = minutes * BREATHS_A_MINUTE,
			.calm = true,
		};
		return;
	}
	/* The last breath that begins, rounded down to a ms, no later than now */
	*b = (struct breath){
		.done = (uint32_t)(((uint64_t)(gone_ms - BREATH_LEAD_MS) * BREATHS_A_MINUTE +
				    BREATHS_A_MINUTE - 1) /
				   60000),
	};
	begins = breath_begins(b->done);
	b->gone_ms = gone_ms - begins;
	if (b->gone_ms < BREATH_IN_MS) {
		b->phase = BREATH_IN;
		b->left_ms = BREATH_IN_MS - b->gone_ms;
		b->open = smoother(b->gone_ms, BREATH_IN_MS);
	} else {
		b->phase = BREATH_OUT;
		b->gone_ms -= BREATH_IN_MS;
		b->left_ms = breath_begins(b->done + 1) - gone_ms;
		b->open = BREATH_ONE - smoother(b->gone_ms, b->gone_ms + b->left_ms);
	}
	if (b->done < WORDS)
		b->word = shown(b->gone_ms, b->left_ms, 100, 600, 500, 800);
	b->calm = b->gone_ms < CALM_MS || b->left_ms <= CALM_MS;
}

/* The sine and the cosine of the turn of a flower that is so far open, by their series, which for
 * no more than 75 degrees are exact to 1/BREATH_ONE after these terms */
static void turned(int32_t open, int32_t *sine, int32_t *cosine)
{
	const int64_t one = 1LL << 30;
	int64_t x = TURN_Q30 * open >> 16, s = 0, c = 0;
	int64_t square = x * x >> 30;

	for (int n = 10; n > 0; n -= 2) {
		s = (square * (one - s) >> 30) / (n * (n + 1));
		c = (square * (one - c) >> 30) / (n * (n - 1));
	}
	*sine = (int32_t)(x * (one - s) >> 44);
	*cosine = (int32_t)((one - c) >> 14);
}

void breath_flower(struct breath_flower *f, const struct breath *b, const struct breath_size *size)
{
	/* Half and the sine of 60 degrees: from one circle to the next */
	const int64_t half = BREATH_ONE / 2, high = 56756;
	int32_t radius = mix(size->radius * 256, size->rest_radius * 256, b->rest);
	int32_t away = mix(0, radius, b->open), sine, cosine;
	int64_t x, y;

	turned(b->open, &sine, &cosine);
	f->axis_x = sine;
	f->axis_y = -cosine;
	f->y = mix(0, size->rest_y * 256, b->rest);
	f->radius = mix(radius * 2 / 5, radius, b->open);
	f->reach = away + f->radius;
	/* From the axis, so that no rounding adds up around the ring */
	x = f->axis_x;
	y = f->axis_y;
	for (unsigned i = 0; i < BREATH_PETALS; i++) {
		int64_t next = (x * half - y * high) >> 16;

		f->petal[i].x = (int32_t)((away * x + BREATH_ONE / 2) >> 16);
		f->petal[i].y = f->y + (int32_t)((away * y + BREATH_ONE / 2) >> 16);
		y = (x * high + y * half) >> 16;
		x = next;
	}
}
