// SPDX-License-Identifier: GPL-3.0-only
/*
 * Copyright (c) 2026 Troy Mitchell <me@troy-y.org>
 *
 * The recorder's pages read back, see decode.h.
 */
#include "decode.h"

#include <zephyr/sys/byteorder.h>
#include <zephyr/sys/crc.h>

#include <string.h>

bool page_right(const struct record_page *page)
{
	uint32_t crc = crc32_ieee((const uint8_t *)page, offsetof(struct record_page, crc));

	return page->magic == RECORD_MAGIC && page->version == RECORD_VERSION &&
	       page->used <= sizeof(page->body) &&
	       page->crc == crc32_ieee_update(crc, page->body, sizeof(page->body));
}

/* So many bits from bit number at on, the lowest first */
static uint32_t bits_at(const uint8_t *data, uint32_t at, unsigned n)
{
	uint32_t value = 0;

	for (unsigned i = 0; i < n; i++, at++)
		value |= (uint32_t)(data[at / 8] >> (at % 8) & 1) << i;
	return value;
}

static const uint8_t *block(const uint8_t *at, const uint8_t *end, const struct decoder *d,
			    int16_t last[3], uint32_t *next)
{
	enum record_join join = *at >> 5 & 3;
	unsigned count = (*at & 31) + 1, i = 0, w[3];
	uint32_t bit = 0, widths;

	at++;
	if (join != RECORD_NEXT) {
		if (end - at < 10)
			return NULL;
		*next = sys_get_le32(at);
		for (unsigned axis = 0; axis < 3; axis++)
			last[axis] = (int16_t)sys_get_le16(at + 4 + 2 * axis);
		at += 10;
		d->sample(*next, last, join);
		*next += 20;
		i = 1;
	}
	if (end - at < 2)
		return NULL;
	widths = sys_get_le16(at);
	at += 2;
	for (unsigned axis = 0; axis < 3; axis++) {
		w[axis] = widths >> (5 * axis) & 31;
		if (w[axis] > 16)
			return NULL;
	}
	if ((uint32_t)(end - at) * 8 < (count - i) * (w[0] + w[1] + w[2]))
		return NULL;
	for (; i < count; i++) {
		for (unsigned axis = 0; axis < 3; axis++) {
			uint32_t v = bits_at(at, bit, w[axis]);

			bit += w[axis];
			if (w[axis] && v >> (w[axis] - 1))
				v |= ~0U << w[axis] % 32;
			last[axis] = (int16_t)(uint16_t)((uint16_t)last[axis] + v);
		}
		d->sample(*next, last, RECORD_NEXT);
		*next += 20;
	}
	return at + (bit + 7) / 8;
}

bool page_read(const struct record_page *page, const struct decoder *d)
{
	const uint8_t *at = page->body, *end = at + page->used;
	int16_t last[3] = { 0 };
	uint32_t next = 0;
	bool samples = false;

	while (at < end) {
		if (*at & 0x80) {
			/* The first of a page stands by itself */
			if (!samples && (*at >> 5 & 3) == RECORD_NEXT)
				return false;
			samples = true;
			at = block(at, end, d, last, &next);
			if (!at)
				return false;
			continue;
		}
		if (end - at < 6 || end - at - 6 < at[1])
			return false;
		d->mark(at[0], sys_get_le32(at + 2), at + 6, at[1]);
		at += 6 + at[1];
	}
	return true;
}
