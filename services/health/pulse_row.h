/* SPDX-License-Identifier: GPL-3.0-only */
/*
 * Copyright (c) 2026 Troy Mitchell <me@troy-y.org>
 *
 * A recorded second of light and movement in few bytes, for its way to a computer
 * (docs/architecture/heart-rate.md, "The recording"). Pure; tools/webota/src/pulse-record.js reads
 * it.
 *
 * All is little-endian:
 *
 *   4  at_ms
 *   1  bit 0: on skin. The bits above it: samples of the movement that there were none for
 *   2  counts without light, 0xffff for none
 *   2  counts with the second lamp alone, the same
 *   .. half bytes, the lower half of each byte first, and a 0 at the end if their number is odd
 *
 * A number is written in half bytes of three bits, the lowest first, with the fourth set if more
 * follow. There is one for each of the 25 readings, and then one for each of the 50 samples of x,
 * of y and of z. Each is a difference to the one before it, and to 0 at first: 2 d, or -2 d - 1 for
 * a negative one. For a reading it is 1 more than that, and 0 is a missing one, over which the
 * differences go on.
 */
#ifndef JANUS_HEALTH_PULSE_ROW_H
#define JANUS_HEALTH_PULSE_ROW_H

#include "health/heart_hw.h"

#include <stdint.h>

#define PULSE_ROW_FORMAT 1U
/* 9, and 6 half bytes at most for a number of 18 bits */
#define PULSE_ROW_MAX (9U + (PULSE_HZ + 3U * PULSE_MOTION_HZ) * 3U)

struct pulse_row {
	struct heart_second s;
	/* As struct heart_extra has them */
	uint16_t dark, lamp, held;
};

/* Returns the bytes */
unsigned pulse_row_pack(const struct pulse_row *row, uint8_t out[PULSE_ROW_MAX]);

#endif
