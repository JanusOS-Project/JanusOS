// SPDX-License-Identifier: GPL-3.0-only
/*
 * Copyright (c) 2026 Troy Mitchell <me@troy-y.org>
 *
 * The buckets of the activity history, history.h.
 */
#include "health/history.h"

#include <string.h>

#define DAY_S 86400

_Static_assert(HISTORY_MAX <= UINT16_MAX, "the ring's places are uint16_t");
_Static_assert(sizeof(struct history_bucket) == 8, "a bucket in memory");

static struct history_bucket *at(struct history *h, size_t i)
{
	return &h->ring[(h->head + i) % HISTORY_MAX];
}

const struct history_bucket *history_at(const struct history *h, size_t place)
{
	return &h->ring[(h->head + place) % HISTORY_MAX];
}

static void changed(struct history *h, uint32_t start)
{
	if (!h->changed || start < h->changed_from)
		h->changed_from = start;
	h->changed = true;
}

static void more_steps(struct history_bucket *b, uint32_t steps)
{
	uint32_t room = HISTORY_STEPS_MAX - b->steps;

	b->steps += steps < room ? steps : room;
}

/* A bucket after the last one, the oldest dropped if there is no room */
static void append(struct history *h, uint32_t start, int offset_min, uint32_t steps)
{
	struct history_bucket *b;

	if (h->count == HISTORY_MAX) {
		h->head = (h->head + 1) % HISTORY_MAX;
		h->count--;
		if (h->loose > h->count)
			h->loose = h->count;
	}
	b = at(h, h->count++);
	b->start = start;
	b->offset_min = offset_min;
	b->steps = 0;
	more_steps(b, steps);
}

void history_add(struct history *h, uint32_t now, int offset_min, uint32_t steps, bool loose)
{
	uint32_t start = history_start(now);
	/* The first loose one goes behind the others, whatever its time */
	bool first = loose ? h->loose == 0 : h->count == 0;
	struct history_bucket *last = first ? NULL : at(h, h->count - 1);

	if (steps == 0)
		return;
	h->last_at = now;
	if (last != NULL && start <= last->start) {
		more_steps(last, steps);
		start = last->start;
	} else {
		append(h, start, offset_min, steps);
		if (loose)
			h->loose++;
	}
	if (!loose)
		changed(h, start);
}

void history_lower(struct history *h, int32_t day, uint32_t steps)
{
	size_t count = h->count, firm = h->count - h->loose, n = 0;

	for (size_t i = count; i-- > 0 && steps > 0;) {
		struct history_bucket *b = at(h, i);
		uint32_t gone = b->steps < steps ? b->steps : steps;

		if (history_day(b->start, b->offset_min) != day)
			continue;
		b->steps -= gone;
		steps -= gone;
		if (i < firm)
			changed(h, b->start);
	}
	for (size_t i = 0; i < count; i++) {
		if (at(h, i)->steps > 0)
			*at(h, n++) = *at(h, i);
		else if (i >= firm)
			h->loose--;
	}
	h->count = (uint16_t)n;
}

/* Where a loose bucket belongs; a time before 1970 cannot be, and counts as then */
static uint32_t moved(uint32_t t, int64_t jump_s)
{
	int64_t to = (int64_t)t + jump_s;

	return to < 0 ? 0 : history_start((uint32_t)to);
}

void history_set(struct history *h, uint32_t now, int offset_min, int64_t jump_s)
{
	size_t count = h->count, firm = h->count - h->loose, n = 0;
	uint32_t last = history_start(now), carried = 0;
	/* Only corrected: what the clock is before now was counted a moment ago */
	bool corrected = h->loose == 0 && jump_s < 0 && jump_s > -(int64_t)HISTORY_BUCKET_S;

	for (size_t i = 0; i < count; i++) {
		struct history_bucket b = *at(h, i);
		bool loose = i >= firm;

		if (loose) {
			/* The one that is counting by its last steps, the others by their middle */
			b.start =
				moved(i == count - 1 ? h->last_at : b.start + HISTORY_BUCKET_S / 2,
				      jump_s);
			b.offset_min = offset_min;
			if (b.start > last)
				b.start = last;
			changed(h, b.start);
		} else if (b.start > last) {
			/* From here on nothing is left of what is stored */
			changed(h, last + HISTORY_BUCKET_S);
			if (corrected)
				carried += b.steps;
			continue;
		}
		if (n > 0 && at(h, n - 1)->start >= b.start) {
			more_steps(at(h, n - 1), b.steps);
			changed(h, at(h, n - 1)->start);
			continue;
		}
		*at(h, n++) = b;
	}
	h->count = (uint16_t)n;
	h->loose = 0;
	h->last_at = now;
	history_add(h, now, offset_min, carried, false);
}

int32_t history_day(uint32_t start, int offset_min)
{
	int64_t local = (int64_t)start + offset_min * 60;

	/* Rounded down, before 1970 too */
	return (int32_t)(local >= 0 ? local / DAY_S : -((DAY_S - 1 - local) / DAY_S));
}

uint32_t history_total(const struct history *h, int32_t day)
{
	uint32_t total = 0;

	for (size_t i = 0; i < h->count; i++) {
		const struct history_bucket *b = history_at(h, i);

		if (history_day(b->start, b->offset_min) == day)
			total += b->steps;
	}
	return total;
}

uint32_t history_last(const struct history *h)
{
	return h->count > h->loose ? history_at(h, h->count - h->loose - 1u)->start : 0;
}

size_t history_find(const struct history *h, uint32_t from, size_t *left)
{
	size_t lo = 0, hi = h->count - h->loose, end = hi;

	while (lo < hi) {
		size_t mid = (lo + hi) / 2;

		if (history_at(h, mid)->start < from)
			lo = mid + 1;
		else
			hi = mid;
	}
	*left = end - lo;
	return lo;
}

/* ---------------------------------------------------------------- the stored form */

#define BLOCK_VERSION 1
#define BLOCK_UNSET   1u

struct block_head {
	uint16_t version;
	/* Buckets that follow */
	uint16_t count;
	uint32_t id;
	uint32_t counter;
	/* What blocks before this one say of this moment and later does not hold any more */
	uint32_t from;
	uint32_t flags;
	uint32_t zero;
};

/* A bucket: when it started, then its steps in bits 0 to 19 and its offset in the rest */
struct block_bucket {
	uint32_t start;
	uint32_t value;
};

_Static_assert(sizeof(struct block_head) == HISTORY_BLOCK_SIZE(0), "the block's head");
_Static_assert(sizeof(struct block_bucket) == HISTORY_BLOCK_SIZE(1) - HISTORY_BLOCK_SIZE(0),
	       "the block's buckets");

size_t history_export(struct history *h, const struct history_block *b, void *buf, size_t size)
{
	struct block_head head = {
		.version = BLOCK_VERSION,
		.id = b->id,
		.counter = b->counter,
		.from = UINT32_MAX,
		.flags = b->unset ? BLOCK_UNSET : 0,
	};
	uint8_t *out = buf;
	size_t place, left = 0, n = 0;

	if (size < HISTORY_BLOCK_SIZE(1))
		return 0;
	if (h->changed) {
		head.from = h->changed_from;
		place = history_find(h, head.from, &left);
		for (; n < left && HISTORY_BLOCK_SIZE(n + 1) <= size; n++) {
			const struct history_bucket *k = history_at(h, place + n);
			const struct block_bucket to = {
				.start = k->start,
				.value = k->steps | (uint32_t)k->offset_min << 20,
			};

			memcpy(out + HISTORY_BLOCK_SIZE(n), &to, sizeof(to));
		}
		h->changed = n < left;
		if (h->changed)
			h->changed_from = history_at(h, place + n)->start;
	}
	head.count = (uint16_t)n;
	memcpy(out, &head, sizeof(head));
	return HISTORY_BLOCK_SIZE(n);
}

void history_export_failed(struct history *h, const void *buf)
{
	struct block_head head;

	memcpy(&head, buf, sizeof(head));
	if (head.from != UINT32_MAX)
		changed(h, head.from);
}

int history_import(struct history *h, const void *buf, size_t len, struct history_block *b)
{
	const uint8_t *in = buf;
	struct block_head head;
	struct block_bucket k;
	uint32_t before = 0;

	if (len < sizeof(head))
		return -1;
	memcpy(&head, in, sizeof(head));
	if (head.version != BLOCK_VERSION || len != HISTORY_BLOCK_SIZE((size_t)head.count))
		return -1;
	/* All of it first, so that a bad block changes nothing */
	for (size_t i = 0; i < head.count; i++) {
		memcpy(&k, in + HISTORY_BLOCK_SIZE(i), sizeof(k));
		if (k.start % HISTORY_BUCKET_S != 0 || k.start < head.from ||
		    (i > 0 && k.start <= before))
			return -1;
		before = k.start;
	}
	while (h->count > 0 && at(h, h->count - 1)->start >= head.from)
		h->count--;
	for (size_t i = 0; i < head.count; i++) {
		memcpy(&k, in + HISTORY_BLOCK_SIZE(i), sizeof(k));
		/* The offset's sign is the word's */
		append(h, k.start, (int32_t)k.value >> 20, k.value & HISTORY_STEPS_MAX);
	}
	b->id = head.id;
	b->counter = head.counter;
	b->unset = (head.flags & BLOCK_UNSET) != 0;
	return 0;
}
