// SPDX-License-Identifier: GPL-3.0-only
/*
 * Copyright (c) 2026 Troy Mitchell <me@troy-y.org>
 *
 * A recorded second in few bytes, see pulse_row.h.
 */
#include "health/pulse_row.h"

struct halves {
	uint8_t *out;
	unsigned count;
};

static void put(struct halves *h, uint32_t n)
{
	do {
		uint8_t half = (n & 7) | (n > 7 ? 8 : 0);

		if (h->count % 2 == 0)
			h->out[h->count / 2] = half;
		else
			h->out[h->count / 2] |= half << 4;
		h->count++;
		n >>= 3;
	} while (n != 0);
}

static uint32_t folded(int32_t d)
{
	return d < 0 ? (uint32_t)(-2 * d - 1) : (uint32_t)(2 * d);
}

unsigned pulse_row_pack(const struct pulse_row *row, uint8_t out[PULSE_ROW_MAX])
{
	const struct pulse_second *p = &row->s.pulse;
	struct halves h = { .out = out + 9 };
	int32_t before = 0;

	for (unsigned i = 0; i < 4; i++)
		out[i] = (uint8_t)(row->s.at_ms >> (8 * i));
	out[4] = (uint8_t)(row->held << 1 | (row->s.skin ? 1 : 0));
	out[5] = (uint8_t)row->dark;
	out[6] = (uint8_t)(row->dark >> 8);
	out[7] = (uint8_t)row->lamp;
	out[8] = (uint8_t)(row->lamp >> 8);
	for (unsigned i = 0; i < PULSE_HZ; i++) {
		if (p->light[i] == PULSE_MISSING) {
			put(&h, 0);
			continue;
		}
		put(&h, folded(p->light[i] - before) + 1);
		before = p->light[i];
	}
	for (unsigned axis = 0; axis < 3; axis++) {
		before = 0;
		for (unsigned i = 0; i < PULSE_MOTION_HZ; i++) {
			const struct motion_sample *s = &p->motion[i];
			int32_t mg = axis == 0 ? s->x : axis == 1 ? s->y : s->z;

			put(&h, folded(mg - before));
			before = mg;
		}
	}
	return 9 + (h.count + 1) / 2;
}
