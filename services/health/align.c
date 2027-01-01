// SPDX-License-Identifier: GPL-3.0-only
/*
 * Copyright (c) 2026 Troy Mitchell <me@troy-y.org>
 *
 * The movement of a second of light, see align.h.
 */
#include "health/align.h"

/* Half the time between two samples: of an unbroken row the nearest one is no further away */
#define NEAR_MS (MOTION_SAMPLE_MS / 2)
/* Further than where a single one is missing, or where the collector sets its stamps right
 * (zephyr/motion.c): there is none for that moment */
#define FAR_MS (MOTION_SAMPLE_MS + NEAR_MS / 2)

/* Times wrap after 49 days */
static int32_t since(uint32_t a, uint32_t b)
{
	return (int32_t)(a - b);
}

static uint32_t distance(uint32_t a, uint32_t b)
{
	int32_t d = since(a, b);

	return d < 0 ? 0U - (uint32_t)d : (uint32_t)d;
}

/* Where the nth of those there are is, the oldest first */
static unsigned place(const struct align *a, unsigned n)
{
	return (a->next + ALIGN_KEPT - a->count + n) % ALIGN_KEPT;
}

void align_begin(struct align *a)
{
	*a = (struct align){ 0 };
}

void align_motion(struct align *a, const struct motion_sample *samples, unsigned count,
		  uint32_t first)
{
	/* In order, whatever was said before: a batch that was late had its samples later than they
	 * were */
	while (a->count != 0 && since(a->at[place(a, a->count - 1)], first) >= 0) {
		a->next = (a->next + ALIGN_KEPT - 1) % ALIGN_KEPT;
		a->count--;
	}
	for (unsigned i = 0; i < count; i++) {
		a->kept[a->next] = samples[i];
		a->at[a->next] = first + i * MOTION_SAMPLE_MS;
		a->next = (a->next + 1) % ALIGN_KEPT;
		if (a->count < ALIGN_KEPT)
			a->count++;
	}
	if (count != 0)
		a->silent = false;
}

bool align_waits(const struct align *a, uint32_t at_ms, uint32_t waited_ms)
{
	uint32_t last = at_ms + (PULSE_MOTION_HZ - 1) * MOTION_SAMPLE_MS;

	if (a->silent || waited_ms >= ALIGN_WAIT_MS)
		return false;
	/* One that is later than this is nearer to the last moment than any that may come */
	return a->count == 0 || since(a->at[place(a, a->count - 1)], last) < -(int32_t)NEAR_MS;
}

unsigned align_second(struct align *a, uint32_t at_ms, struct motion_sample out[PULSE_MOTION_HZ])
{
	unsigned n = 0, held = 0;

	for (unsigned i = 0; i < PULSE_MOTION_HZ; i++) {
		uint32_t moment = at_ms + i * MOTION_SAMPLE_MS;

		/* On as long as the next one is nearer */
		while (n + 1 < a->count && distance(a->at[place(a, n + 1)], moment) <
						   distance(a->at[place(a, n)], moment))
			n++;
		if (a->count == 0) {
			held++;
		} else if (distance(a->at[place(a, n)], moment) <= FAR_MS) {
			a->pose = a->kept[place(a, n)];
			a->posed = true;
		} else {
			held++;
			/* The last one before it; or the first one there is, for the time before */
			if (since(a->at[place(a, n)], moment) < 0)
				a->pose = a->kept[place(a, n)];
			else if (n != 0)
				a->pose = a->kept[place(a, n - 1)];
			else if (!a->posed)
				a->pose = a->kept[place(a, 0)];
			a->posed = true;
		}
		out[i] = a->pose;
	}
	if (held == PULSE_MOTION_HZ && align_waits(a, at_ms, 0))
		a->silent = true;
	return held;
}
