// SPDX-License-Identifier: GPL-3.0-only
/*
 * Copyright (c) 2026 Troy Mitchell <me@troy-y.org>
 *
 * Covers for the simulator's music. Every block of 8x8 pixels has one colour, so of a block
 * only the first coefficient is written, and with a quantiser of 8 that is the colour itself.
 */
#include "fake_cover.h"

#include "datacenter/topics/phone.h"

#include <stdlib.h>
#include <string.h>

#define EDGE   DC_COVER_EDGE
#define BLOCKS (EDGE / 8)

struct jpeg {
	uint8_t *buf;
	size_t size, len;
	uint32_t bits;
	unsigned int held;
};

/* A picture's colours, 0xRRGGBB: the sky's top and bottom, the sun, the sea near and far */
static const uint32_t s_looks[][5] = {
	{ 0x1b2a5e, 0xf28f5b, 0xffe6a8, 0x0b1c33, 0x35608a },
	{ 0x0f3d4a, 0x9fd8c4, 0xfff6dc, 0x062029, 0x1f7a7a },
	{ 0x2a1244, 0xe0588a, 0xffd0dd, 0x140a26, 0x6b3a8c },
};

static void put(struct jpeg *j, uint8_t byte)
{
	if (j->len < j->size)
		j->buf[j->len] = byte;
	j->len++;
}

static void put_all(struct jpeg *j, const uint8_t *bytes, size_t n)
{
	while (n-- > 0)
		put(j, *bytes++);
}

static void put_bits(struct jpeg *j, uint32_t value, unsigned int n)
{
	j->bits = j->bits << n | (value & ((1u << n) - 1));
	j->held += n;
	while (j->held >= 8) {
		uint8_t byte = (uint8_t)(j->bits >> (j->held -= 8));

		put(j, byte);
		if (byte == 0xff)
			put(j, 0);
	}
}

/* One block of a colour's part: how it differs from the one before, and nothing after it */
static void put_block(struct jpeg *j, int value, int *before)
{
	int diff = value - *before;
	unsigned int n = 0;

	*before = value;
	while (abs(diff) >> n != 0)
		n++;
	put_bits(j, n, 4);
	if (n > 0)
		put_bits(j, (uint32_t)(diff > 0 ? diff : diff - 1), n);
	put_bits(j, 0, 1);
}

static void put_head(struct jpeg *j)
{
	/* The lengths of the colours' codes: nine of 4 bits, 0 to 8. Of the rest: only the end */
	static const uint8_t dc[] = { 0, 0, 0, 9, 0, 0, 0, 0, 0, 0, 0, 0, 0,
				      0, 0, 0, 0, 1, 2, 3, 4, 5, 6, 7, 8 };
	static const uint8_t ac[] = { 1, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0 };
	static const uint8_t quant[] = { 0xff, 0xd8, 0xff, 0xdb, 0, 67, 0 };
	static const uint8_t frame[] = { 0xff, 0xc0, 0, 17, 8,	  0, EDGE, 0,	 EDGE, 3,
					 1,    0x11, 0, 2,  0x11, 0, 3,	   0x11, 0 };
	static const uint8_t scan[] = { 0xff, 0xda, 0, 12, 3, 1, 0, 2, 0x11, 3, 0x11, 0, 63, 0 };
	static const uint8_t tables[] = { 0xff, 0xc4, 0, 2 + 2 * (2 + sizeof(dc) + sizeof(ac)) };

	put_all(j, quant, sizeof(quant));
	for (int i = 0; i < 64; i++)
		put(j, 8);
	put_all(j, frame, sizeof(frame));
	put_all(j, tables, sizeof(tables));
	for (uint8_t id = 0; id < 2; id++) {
		put(j, id);
		put_all(j, dc, sizeof(dc));
		put(j, 0x10 | id);
		put_all(j, ac, sizeof(ac));
	}
	put_all(j, scan, sizeof(scan));
}

static uint32_t mix(uint32_t a, uint32_t b, int part, int whole)
{
	uint32_t out = 0;

	for (int shift = 0; shift < 24; shift += 8) {
		int from = (int)(a >> shift & 0xff), to = (int)(b >> shift & 0xff);

		out |= (uint32_t)(from + (to - from) * part / whole) << shift;
	}
	return out;
}

/* The colour of a block: the sun stands half in the sea, which has its light in the middle */
static uint32_t colour(const uint32_t *look, int x, int y)
{
	const int middle = BLOCKS / 2, shore = 15, sun = 6;
	int dx = x - middle, dy = y - shore;

	if (y < shore)
		return dx * dx + dy * dy <= sun * (sun + 1) ? look[2] :
							      mix(look[0], look[1], y, shore - 1);
	if (abs(dx) <= sun - dy / 2 && (x + y * 3) % 5 < 3 && dy % 2 == 1)
		return mix(look[2], look[4], dy + 1, BLOCKS - shore + 3);
	return mix(look[4], look[3], dy, BLOCKS - 1 - shore);
}

size_t fake_cover_draw(unsigned int look, uint8_t *buf, size_t size)
{
	struct jpeg j = { .buf = buf, .size = size };
	int before[3] = { 0 };

	put_head(&j);
	for (int i = 0; i < BLOCKS * BLOCKS; i++) {
		uint32_t c = colour(s_looks[look % DC_ARRAY_SIZE(s_looks)], i % BLOCKS, i / BLOCKS);
		int r = (int)(c >> 16), g = (int)(c >> 8 & 0xff), b = (int)(c & 0xff);

		/* BT.601 as JFIF has it, less 128, in 1/1024 */
		put_block(&j, (306 * r + 601 * g + 117 * b) / 1024 - 128, &before[0]);
		put_block(&j, (-173 * r - 339 * g + 512 * b) / 1024, &before[1]);
		put_block(&j, (512 * r - 429 * g - 83 * b) / 1024, &before[2]);
	}
	/* The last byte is filled with ones */
	put_bits(&j, 0x7f, 7);
	put(&j, 0xff);
	put(&j, 0xd9);
	return j.len <= size ? j.len : 0;
}
