// SPDX-License-Identifier: GPL-3.0-only
/*
 * Copyright (c) 2026 Troy Mitchell <me@troy-y.org>
 *
 * gui tests: a JPEG from outside (gui/jpeg.h). Every kind that is taken has the colours it was
 * made of. Every other one, and one that was cut or changed on its way, is refused or decoded, and
 * either way leaves the memory around the picture as it was and nothing behind.
 */
#include "harness.h"
#include "gui/jpeg.h"
#include "jpegs.h"
#include "osal/mem.h"

#include <stdlib.h>
#include <string.h>

/* The pictures, and a larger room than they need */
#define W    40
#define H    24
#define EDGE 48
#define SIZE (EDGE * EDGE * GUI_JPEG_PIXEL)
/* Bytes before and after it that nothing may write */
#define GUARD 64
#define MARK  0xa5

static uint8_t s_room[GUARD + SIZE + GUARD];

static struct gui_jpeg room(uint16_t w, uint16_t h)
{
	memset(s_room, MARK, sizeof(s_room));
	return (struct gui_jpeg){ .pixels = s_room + GUARD, .max_w = w, .max_h = h };
}

/* Bytes outside a picture of so many that are not as they were */
static unsigned int spilled(size_t bytes)
{
	unsigned int n = 0;

	for (size_t i = 0; i < sizeof(s_room); i++)
		n += (i < GUARD || i >= GUARD + bytes) && s_room[i] != MARK;
	return n;
}

/* Two quarters share a block where the colours are stored at half the size, so they mix a little:
 * libjpeg gives 75 for 48 there */
#define OFF 30

static bool near(const struct gui_jpeg *p, int x, int y, int red, int green, int blue)
{
	const uint8_t *px = p->pixels + (y * p->w + x) * GUI_JPEG_PIXEL;

	return abs(px[0] - blue) < OFF && abs(px[1] - green) < OFF && abs(px[2] - red) < OFF;
}

static void kinds(void)
{
	static const struct {
		const uint8_t *data;
		size_t size;
		bool gray;
	} good[] = {
		{ jpeg_444, sizeof(jpeg_444), false },
		{ jpeg_422, sizeof(jpeg_422), false },
		{ jpeg_420, sizeof(jpeg_420), false },
		{ jpeg_gray, sizeof(jpeg_gray), true },
	};
	struct gui_jpeg p;

	for (size_t i = 0; i < sizeof(good) / sizeof(good[0]); i++) {
		int before = test_failures;

		p = room(EDGE, EDGE);
		CHECK_EQ(gui_jpeg_decode(&p, good[i].data, good[i].size), 0);
		CHECK_EQ(p.w, W);
		CHECK_EQ(p.h, H);
		CHECK_EQ(spilled(W * H * GUI_JPEG_PIXEL), 0);
		if (good[i].gray) {
			CHECK(near(&p, 10, 6, 76, 76, 76));
			CHECK(near(&p, 30, 6, 112, 112, 112));
			CHECK(near(&p, 10, 18, 58, 58, 58));
			CHECK(near(&p, W - 1, H - 1, 166, 166, 166));
		} else {
			CHECK(near(&p, 10, 6, 188, 28, 28));
			CHECK(near(&p, 30, 6, 28, 168, 48));
			CHECK(near(&p, 10, 18, 28, 48, 188));
			CHECK(near(&p, W - 1, H - 1, 198, 178, 18));
		}
		/* One pixel less room than it needs, either way */
		p = room(W - 1, H);
		CHECK_EQ(gui_jpeg_decode(&p, good[i].data, good[i].size), -1);
		p = room(W, H - 1);
		CHECK_EQ(gui_jpeg_decode(&p, good[i].data, good[i].size), -1);
		CHECK_EQ(spilled(0), 0);
		p = room(W, H);
		CHECK_EQ(gui_jpeg_decode(&p, good[i].data, good[i].size), 0);
		if (test_failures != before)
			printf("  in kind %u\n", (unsigned int)i);
	}
	p = room(EDGE, EDGE);
	CHECK_EQ(gui_jpeg_decode(&p, jpeg_440, sizeof(jpeg_440)), -1);
	CHECK_EQ(gui_jpeg_decode(&p, jpeg_progressive, sizeof(jpeg_progressive)), -1);
	CHECK_EQ(gui_jpeg_decode(&p, (const uint8_t *)"GIF89a", 6), -1);
	CHECK_EQ(gui_jpeg_decode(&p, jpeg_444, 0), -1);
	CHECK_EQ(spilled(0), 0);
}

/* A file that is good but for the size it names */
static void sizes(void)
{
	static const struct {
		uint16_t w, h;
	} bad[] = { { 0, 0 },	       { 0, H },	   { W, 0 },
		    { EDGE + 1, H },   { W, EDGE + 1 },	   { UINT16_MAX, 1 },
		    { 1, UINT16_MAX }, { 0x8000, 0x8000 }, { UINT16_MAX, UINT16_MAX } };
	static uint8_t bytes[sizeof(jpeg_444)];
	size_t at = 0;
	struct gui_jpeg p;

	/* SOF0: its length and a byte for the depth, the height, the width */
	while (at + 9 < sizeof(bytes) && (jpeg_444[at] != 0xff || jpeg_444[at + 1] != 0xc0))
		at++;
	CHECK_EQ(jpeg_444[at + 6], H);
	CHECK_EQ(jpeg_444[at + 8], W);
	memcpy(bytes, jpeg_444, sizeof(bytes));
	for (size_t i = 0; i < sizeof(bad) / sizeof(bad[0]); i++) {
		bytes[at + 5] = (uint8_t)(bad[i].h >> 8);
		bytes[at + 6] = (uint8_t)bad[i].h;
		bytes[at + 7] = (uint8_t)(bad[i].w >> 8);
		bytes[at + 8] = (uint8_t)bad[i].w;
		p = room(EDGE, EDGE);
		CHECK_EQ(gui_jpeg_decode(&p, bytes, sizeof(bytes)), -1);
		CHECK_EQ(spilled(0), 0);
	}
}

static uint32_t next(uint32_t *state)
{
	*state ^= *state << 13;
	*state ^= *state >> 17;
	*state ^= *state << 5;
	return *state;
}

/* A picture that is decoded, or not, and stays where it belongs */
static bool decode(const uint8_t *data, size_t size)
{
	struct gui_jpeg p = room(EDGE, EDGE);
	int rc = gui_jpeg_decode(&p, data, size);

	CHECK(rc == 0 || rc == -1);
	if (rc == 0)
		CHECK(p.w > 0 && p.w <= EDGE && p.h > 0 && p.h <= EDGE);
	CHECK_EQ(spilled(rc == 0 ? (size_t)p.w * p.h * GUI_JPEG_PIXEL : SIZE), 0);
	return rc == 0;
}

static void hostile(const uint8_t *data, size_t size)
{
	static uint8_t bytes[1024];
	uint32_t state = 20260726;
	unsigned int good = 0;

	CHECK(size <= sizeof(bytes));
	/* Cut: without any of its data it is no picture, only the two bytes that end it may go */
	for (size_t cut = 0; cut < size - 2; cut++)
		CHECK(!decode(data, cut));
	/* Each byte in turn is another one, the ends of its range first */
	for (size_t at = 0; at < size; at++) {
		const uint8_t values[] = { 0x00, 0xff, (uint8_t)(data[at] ^ 0x10),
					   (uint8_t)next(&state) };

		for (size_t i = 0; i < sizeof(values); i++) {
			memcpy(bytes, data, size);
			bytes[at] = values[i];
			good += decode(bytes, size);
		}
	}
	/* And several of them */
	for (int n = 0; n < 2000; n++) {
		memcpy(bytes, data, size);
		for (uint32_t i = 1 + next(&state) % 8; i > 0; i--)
			bytes[next(&state) % size] = (uint8_t)next(&state);
		good += decode(bytes, size);
	}
	/* Both ways have been gone */
	CHECK(good > 100 && good < size * 4 + 2000 - 100);
}

void test_jpeg(void)
{
	size_t heap = osal_heap_used();

	kinds();
	sizes();
	hostile(jpeg_444, sizeof(jpeg_444));
	hostile(jpeg_422, sizeof(jpeg_422));
	hostile(jpeg_420, sizeof(jpeg_420));
	hostile(jpeg_gray, sizeof(jpeg_gray));
	CHECK_EQ(osal_heap_used(), heap);
}
