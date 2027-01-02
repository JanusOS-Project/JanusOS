// SPDX-License-Identifier: GPL-3.0-only
/*
 * Copyright (c) 2026 Troy Mitchell <me@troy-y.org>
 *
 * The buckets of the activity history, history.h.
 */
#include "health/history.h"

#include <string.h>

#define DAY_S  86400
#define HOUR_S 3600

/* Awake is who has walked within so long; and of so many quarters a fifth says something */
#define AWAKE_S	      (2 * HOUR_S)
#define RESTING_LEAST 10u

_Static_assert(HISTORY_MAX <= UINT16_MAX, "the ring's places are uint16_t");
_Static_assert(sizeof(struct history_bucket) == 8, "a bucket in memory");
_Static_assert(sizeof(struct history_rate_bucket) == 12, "and one of heart rates");

/* One of any kind */
union any {
	struct history_bucket b;
	struct history_rate_bucket rates;
};

static struct history_bucket *at(const struct history *h, size_t i)
{
	return (void *)&h->ring[(h->head + i) % HISTORY_MAX * h->kind->size];
}

const struct history_bucket *history_at(const struct history *h, size_t place)
{
	return at(h, place);
}

void history_begin(struct history *h, const struct history_kind *kind, void *ring)
{
	*h = (struct history){ .kind = kind, .ring = ring };
}

static void changed(struct history *h, uint32_t start)
{
	if (!h->changed || start < h->changed_from)
		h->changed_from = start;
	h->changed = true;
}

/* ---------------------------------------------------------------- what a bucket has */

static void merge_steps(void *to, const void *from)
{
	struct history_bucket *b = to;
	uint32_t steps = ((const struct history_bucket *)from)->value;
	uint32_t room = HISTORY_STEPS_MAX - b->value;

	b->value += steps < room ? steps : room;
}

const struct history_kind history_of_steps = {
	.size = sizeof(struct history_bucket),
	.merge = merge_steps,
};

/*
 * What is in a bucket of heart rates, from bit 0 of value on and then in more: the lowest and the
 * highest, 8 bits each; how many, and how many at rest, 5 each; and their sums, 13 each
 */
struct history_rates history_rates(const struct history_bucket *b)
{
	const struct history_rate_bucket *k = (const void *)b;
	uint64_t bits = k->b.value | (uint64_t)k->more << 20;

	return (struct history_rates){
		.low = bits & 0xff,
		.high = bits >> 8 & 0xff,
		.count = bits >> 16 & 0x1f,
		.rest_count = bits >> 21 & 0x1f,
		.sum = bits >> 26 & 0x1fff,
		.rest_sum = bits >> 39 & 0x1fff,
	};
}

static void set_rates(struct history_rate_bucket *b, const struct history_rates *r)
{
	uint64_t bits = r->low | (uint64_t)r->high << 8 | (uint64_t)r->count << 16 |
			(uint64_t)r->rest_count << 21 | (uint64_t)r->sum << 26 |
			(uint64_t)r->rest_sum << 39;

	b->b.value = bits & 0xfffff;
	b->more = (uint32_t)(bits >> 20);
}

_Static_assert(HISTORY_RATES_MAX == 0x1f && HISTORY_RATES_MAX * UINT8_MAX <= 0x1fff,
	       "the bits of heart rates");

/* So many more with that sum; if there is no room for all, fewer with the same mean */
static void join(uint8_t *count, uint16_t *sum, uint32_t more, uint32_t more_sum)
{
	more += *count;
	more_sum += *sum;
	if (more > HISTORY_RATES_MAX) {
		more_sum = (more_sum * HISTORY_RATES_MAX + more / 2) / more;
		more = HISTORY_RATES_MAX;
	}
	*count = (uint8_t)more;
	*sum = (uint16_t)more_sum;
}

static void merge_rates(void *to, const void *from)
{
	struct history_rates r = history_rates(to), f = history_rates(from);

	r.low = f.low < r.low ? f.low : r.low;
	r.high = f.high > r.high ? f.high : r.high;
	join(&r.count, &r.sum, f.count, f.sum);
	join(&r.rest_count, &r.rest_sum, f.rest_count, f.rest_sum);
	set_rates(to, &r);
}

const struct history_kind history_of_rates = {
	.size = sizeof(struct history_rate_bucket),
	.merge = merge_rates,
};

/* ---------------------------------------------------------------- what is counted */

/* A bucket after the last one, the oldest dropped if there is no room */
static void append(struct history *h, const void *bucket)
{
	if (h->count == HISTORY_MAX) {
		h->head = (h->head + 1) % HISTORY_MAX;
		h->count--;
		if (h->loose > h->count)
			h->loose = h->count;
	}
	memcpy(at(h, h->count++), bucket, h->kind->size);
}

/* What was counted at now, in a bucket of its own, of which start is still to be set */
static void add(struct history *h, uint32_t now, struct history_bucket *bucket, bool loose)
{
	/* The first loose one goes behind the others, whatever its time */
	bool first = loose ? h->loose == 0 : h->count == 0;
	struct history_bucket *last = first ? NULL : at(h, h->count - 1);
	uint32_t start = history_start(now);

	h->last_at = now;
	if (last != NULL && start <= last->start) {
		h->kind->merge(last, bucket);
		start = last->start;
	} else {
		bucket->start = start;
		append(h, bucket);
		if (loose)
			h->loose++;
	}
	if (!loose)
		changed(h, start);
}

void history_add(struct history *h, uint32_t now, int offset_min, uint32_t steps, bool loose)
{
	struct history_bucket b = {
		.value = steps < HISTORY_STEPS_MAX ? steps : HISTORY_STEPS_MAX,
		.offset_min = offset_min,
	};

	if (steps != 0)
		add(h, now, &b, loose);
}

void history_add_rate(struct history *h, uint32_t now, int offset_min, uint8_t bpm, bool rest,
		      bool loose)
{
	const struct history_rates one = {
		.low = bpm,
		.high = bpm,
		.count = 1,
		.rest_count = rest,
		.sum = bpm,
		.rest_sum = rest ? bpm : 0,
	};
	union any k = { .b.offset_min = offset_min };

	set_rates(&k.rates, &one);
	add(h, now, &k.b, loose);
}

void history_lower(struct history *h, int32_t day, uint32_t steps)
{
	size_t count = h->count, firm = h->count - h->loose, n = 0;

	for (size_t i = count; i-- > 0 && steps > 0;) {
		struct history_bucket *b = at(h, i);
		uint32_t gone = b->value < steps ? b->value : steps;

		if (history_day(b->start, b->offset_min) != day)
			continue;
		b->value -= gone;
		steps -= gone;
		if (i < firm)
			changed(h, b->start);
	}
	for (size_t i = 0; i < count; i++) {
		if (at(h, i)->value > 0)
			*at(h, n++) = *at(h, i);
		else if (i >= firm)
			h->loose--;
	}
	h->count = (uint16_t)n;
}

/* ---------------------------------------------------------------- a clock that is set */

/* Where a loose bucket belongs; a time before 1970 cannot be, and counts as then */
static uint32_t moved(uint32_t t, int64_t jump_s)
{
	int64_t to = (int64_t)t + jump_s;

	return to < 0 ? 0 : history_start((uint32_t)to);
}

void history_set(struct history *h, uint32_t now, int offset_min, int64_t jump_s)
{
	size_t count = h->count, firm = h->count - h->loose, size = h->kind->size, n = 0;
	uint32_t last = history_start(now);
	/* Only corrected: what the clock is before now was counted a moment ago */
	bool corrected = h->loose == 0 && jump_s < 0 && jump_s > -(int64_t)HISTORY_BUCKET_S;
	union any carried = { 0 };
	bool carries = false;

	for (size_t i = 0; i < count; i++) {
		bool loose = i >= firm;
		union any k;

		memcpy(&k, at(h, i), size);
		if (loose) {
			/* The one that is counting by what it counted last, the others by their
			 * middle */
			k.b.start = moved(i == count - 1 ? h->last_at :
							   k.b.start + HISTORY_BUCKET_S / 2,
					  jump_s);
			k.b.offset_min = offset_min;
			if (k.b.start > last)
				k.b.start = last;
			changed(h, k.b.start);
		} else if (k.b.start > last) {
			/* From here on nothing is left of what is stored */
			changed(h, last + HISTORY_BUCKET_S);
			if (carries)
				h->kind->merge(&carried, &k);
			else
				carried = k;
			carries = corrected;
			continue;
		}
		if (n > 0 && at(h, n - 1)->start >= k.b.start) {
			h->kind->merge(at(h, n - 1), &k);
			changed(h, at(h, n - 1)->start);
			continue;
		}
		memcpy(at(h, n++), &k, size);
	}
	h->count = (uint16_t)n;
	h->loose = 0;
	h->last_at = now;
	if (carries) {
		carried.b.offset_min = offset_min;
		add(h, now, &carried.b, false);
	}
}

/* ---------------------------------------------------------------- what there is */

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
		const struct history_bucket *b = at(h, i);

		if (history_day(b->start, b->offset_min) == day)
			total += b->value;
	}
	return total;
}

void history_range(const struct history *h, int32_t day, uint8_t *low, uint8_t *high)
{
	*low = *high = 0;
	for (size_t i = 0; i < h->count; i++) {
		const struct history_bucket *b = at(h, i);
		struct history_rates r;

		if (history_day(b->start, b->offset_min) != day)
			continue;
		r = history_rates(b);
		if (*low == 0 || r.low < *low)
			*low = r.low;
		if (r.high > *high)
			*high = r.high;
	}
}

static bool is_awake(const struct history *steps, uint32_t start)
{
	size_t left, place = history_find(steps, start > AWAKE_S ? start - AWAKE_S : 0, &left);

	return left > 0 && at(steps, place)->start < start;
}

uint8_t history_resting(const struct history *rates, const struct history *steps, int32_t day)
{
	/* How many quarters have each rate: a local day has 200 at most, whoever flies where */
	uint8_t quarters[UINT8_MAX + 1] = { 0 };
	/* No day begins earlier or ends later than that, wherever on earth */
	int64_t begin = (int64_t)day * DAY_S - 14 * HOUR_S;
	int64_t end = ((int64_t)day + 1) * DAY_S + 12 * HOUR_S;
	size_t left, place = history_find(rates, begin > 0 ? (uint32_t)begin : 0, &left);
	uint32_t count = 0, sum = 0, n;

	for (; left > 0 && at(rates, place)->start < end; left--, place++) {
		const struct history_bucket *b = at(rates, place);
		struct history_rates r = history_rates(b);

		if (r.rest_count == 0 || history_day(b->start, b->offset_min) != day ||
		    !is_awake(steps, b->start))
			continue;
		quarters[(r.rest_sum + r.rest_count / 2) / r.rest_count]++;
		count++;
	}
	if (count < RESTING_LEAST)
		return 0;
	n = count / 5;
	for (uint32_t bpm = 0, taken = 0; taken < n; bpm++) {
		uint32_t of = quarters[bpm] < n - taken ? quarters[bpm] : n - taken;

		sum += of * bpm;
		taken += of;
	}
	return (uint8_t)((sum + n / 2) / n);
}

uint32_t history_last(const struct history *h)
{
	return h->count > h->loose ? at(h, h->count - h->loose - 1u)->start : 0;
}

size_t history_find(const struct history *h, uint32_t from, size_t *left)
{
	size_t lo = 0, hi = h->count - h->loose, end = hi;

	while (lo < hi) {
		size_t mid = (lo + hi) / 2;

		if (at(h, mid)->start < from)
			lo = mid + 1;
		else
			hi = mid;
	}
	*left = end - lo;
	return lo;
}

/* ---------------------------------------------------------------- the stored form */

/* Steps alone, which is all there was once and is all that a watch without the sensor writes */
#define BLOCK_STEPS 1
/* With heart rates behind them */
#define BLOCK_RATES 2
#define BLOCK_UNSET 1u

struct block_head {
	uint16_t version;
	/* Buckets of steps that follow */
	uint16_t count;
	uint32_t id;
	uint32_t counter;
	/* What blocks before this one say of this moment and later does not hold any more */
	uint32_t from;
	uint32_t flags;
	uint32_t zero;
};

/* Behind the steps, and then the buckets of heart rates */
struct rates_head {
	/* As of the steps */
	uint32_t from;
	uint16_t count;
	uint16_t zero;
};

/*
 * A bucket: when it started, then its value in bits 0 to 19 and its offset in the rest, and for
 * heart rates the other part
 */
union stored {
	struct {
		uint32_t start;
		uint32_t value;
		uint32_t more;
	};
	uint8_t bytes[12];
};

_Static_assert(sizeof(struct block_head) == HISTORY_BLOCK_SIZE(0), "the block's head");
_Static_assert(sizeof(struct rates_head) == HISTORY_BLOCK_SIZE_RATES(0, 0) - HISTORY_BLOCK_SIZE(0),
	       "the heart rates' head");

static size_t left_of(const struct history *h)
{
	size_t left = 0;

	if (h->changed)
		history_find(h, h->changed_from, &left);
	return left;
}

size_t history_export_size(const struct history *steps, const struct history *rates)
{
	size_t size = HISTORY_BLOCK_SIZE(left_of(steps));

	if (rates != NULL && rates->changed)
		size += HISTORY_BLOCK_SIZE_RATES(0, left_of(rates)) - HISTORY_BLOCK_SIZE(0);
	return size;
}

/*
 * The buckets that have changed, as many as fit into room bytes at out: how many, and from when on
 * they are all there is in *from
 */
static uint16_t give(struct history *h, uint8_t *out, size_t room, uint32_t *from)
{
	size_t place, left, n = 0, size = h->kind->size;

	*from = UINT32_MAX;
	if (!h->changed)
		return 0;
	*from = h->changed_from;
	place = history_find(h, h->changed_from, &left);
	for (; n < left && (n + 1) * size <= room; n++) {
		const struct history_bucket *b = at(h, place + n);
		union stored to = {
			.start = b->start,
			.value = b->value | (uint32_t)b->offset_min << 20,
		};

		if (h->kind == &history_of_rates)
			to.more = ((const struct history_rate_bucket *)b)->more;
		memcpy(out + n * size, to.bytes, size);
	}
	h->changed = n < left;
	if (h->changed)
		h->changed_from = at(h, place + n)->start;
	return (uint16_t)n;
}

size_t history_export(struct history *steps, struct history *rates, const struct history_block *b,
		      void *buf, size_t size)
{
	struct block_head head = {
		.version = BLOCK_STEPS,
		.id = b->id,
		.counter = b->counter,
		.flags = b->unset ? BLOCK_UNSET : 0,
	};
	struct rates_head more = { 0 };
	uint8_t *out = buf;
	size_t len;

	if (size < HISTORY_BLOCK_SIZE(1))
		return 0;
	head.count = give(steps, out + sizeof(head), size - sizeof(head), &head.from);
	len = HISTORY_BLOCK_SIZE(head.count);
	/* Another block if there is no room for one of them */
	if (rates != NULL && rates->changed &&
	    size - len >= HISTORY_BLOCK_SIZE_RATES(0, 1) - HISTORY_BLOCK_SIZE(0)) {
		head.version = BLOCK_RATES;
		more.count = give(rates, out + len + sizeof(more), size - len - sizeof(more),
				  &more.from);
		memcpy(out + len, &more, sizeof(more));
		len = HISTORY_BLOCK_SIZE_RATES(head.count, more.count);
	}
	memcpy(out, &head, sizeof(head));
	return len;
}

void history_export_failed(struct history *steps, struct history *rates, const void *buf)
{
	const uint8_t *in = buf;
	struct rates_head more;
	struct block_head head;

	memcpy(&head, in, sizeof(head));
	if (head.from != UINT32_MAX)
		changed(steps, head.from);
	if (head.version != BLOCK_RATES)
		return;
	memcpy(&more, in + HISTORY_BLOCK_SIZE(head.count), sizeof(more));
	changed(rates, more.from);
}

/* A stored bucket of that kind */
static union any bucket_of(const struct history_kind *kind, const uint8_t *in)
{
	union stored from = { 0 };
	union any k;

	memcpy(from.bytes, in, kind->size);
	k.rates = (struct history_rate_bucket){
		.b = { .start = from.start,
		       .value = from.value & HISTORY_STEPS_MAX,
		       /* The offset's sign is the word's */
		       .offset_min = (int32_t)from.value >> 20 },
		.more = from.more,
	};
	return k;
}

/* Whether count buckets at in may be the history from a moment on */
static bool is_sound(const struct history_kind *kind, const uint8_t *in, size_t count,
		     uint32_t from)
{
	uint32_t before = 0;

	for (size_t i = 0; i < count; i++) {
		union any k = bucket_of(kind, in + i * kind->size);

		if (k.b.start % HISTORY_BUCKET_S != 0 || k.b.start < from ||
		    (i > 0 && k.b.start <= before))
			return false;
		if (kind == &history_of_rates) {
			struct history_rates r = history_rates(&k.b);

			/* Its means are between the two, and so is nothing that it gives */
			if (r.count == 0 || r.low == 0 || r.rest_count > r.count ||
			    r.sum < r.count * r.low || r.sum > r.count * r.high ||
			    r.rest_sum < r.rest_count * r.low || r.rest_sum > r.rest_count * r.high)
				return false;
		}
		before = k.b.start;
	}
	return true;
}

static void take(struct history *h, const uint8_t *in, size_t count, uint32_t from)
{
	while (h->count > 0 && at(h, h->count - 1)->start >= from)
		h->count--;
	for (size_t i = 0; i < count; i++) {
		union any k = bucket_of(h->kind, in + i * h->kind->size);

		append(h, &k);
	}
}

int history_import(struct history *steps, struct history *rates, const void *buf, size_t len,
		   struct history_block *b)
{
	struct rates_head more = { .from = UINT32_MAX };
	const uint8_t *in = buf, *in_rates;
	struct block_head head;
	size_t size;

	if (len < sizeof(head))
		return -1;
	memcpy(&head, in, sizeof(head));
	size = HISTORY_BLOCK_SIZE((size_t)head.count);
	in_rates = in + size + sizeof(more);
	if (head.version == BLOCK_RATES && len >= size + sizeof(more)) {
		memcpy(&more, in + size, sizeof(more));
		size = HISTORY_BLOCK_SIZE_RATES((size_t)head.count, (size_t)more.count);
	} else if (head.version != BLOCK_STEPS) {
		return -1;
	}
	/* All of it first, so that a bad block changes nothing */
	if (len != size || !is_sound(&history_of_steps, in + sizeof(head), head.count, head.from) ||
	    !is_sound(&history_of_rates, in_rates, more.count, more.from))
		return -1;
	take(steps, in + sizeof(head), head.count, head.from);
	if (rates != NULL)
		take(rates, in_rates, more.count, more.from);
	b->id = head.id;
	b->counter = head.counter;
	b->unset = (head.flags & BLOCK_UNSET) != 0;
	return 0;
}
