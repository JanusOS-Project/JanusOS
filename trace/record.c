// SPDX-License-Identifier: GPL-3.0-only
/*
 * Copyright (c) 2026 Troy Mitchell <me@troy-y.org>
 *
 * Pack what is told into pages, see trace/record.h. Interrupts are locked for one record at a time:
 * a block of 32 samples is a few hundred steps of integers, and beginning a page fills 2 KB.
 */
#ifdef CONFIG_JANUS_RECORD
#include "trace/record.h"
#include "osal/irq.h"
#include "osal/time.h"

#include <string.h>

#define PAGES	  ((uint32_t)CONFIG_JANUS_RECORD_PAGES)
#define PERIOD_MS 20U
#define BODY	  sizeof(((struct record_page *)0)->body)
/* The longest records: the head, the time, a sample, the widths and the differences; and a mark */
#define BLOCK_MAX (1U + 4U + 6U + 2U + (RECORD_BLOCK - 1U) * 6U)
#define MARK_HEAD 6U

_Static_assert(sizeof(struct record_page) == RECORD_PAGE, "a page has no holes");

static struct record_page pages[PAGES];

static struct {
	bool on, ring;
	void (*ready)(void);
	/* The page being filled, by its number, if one is begun; and the oldest there is */
	uint32_t open, oldest;
	bool begun;
	uint32_t lost;
	/* The last sample in the page being filled, for the next block to go on from */
	bool follows;
	int16_t last[3];
	uint32_t last_ms;
	/* The block being collected */
	int16_t mg[RECORD_BLOCK][3];
	unsigned count;
	uint32_t ms;
	enum record_join join;
	/* The finger, by the point told last */
	bool down;
	int32_t x, y;
	enum record_why why;
} rec;

static struct record_page *slot(uint32_t n)
{
	return &pages[n % PAGES];
}

/* All down to record_begin() with interrupts locked */

/* End the page being filled: true if there was one */
static bool finish(void)
{
	if (!rec.begun)
		return false;
	rec.begun = false;
	rec.follows = false;
	rec.open++;
	return true;
}

/* A page with room for size bytes, or NULL; *finished is set if the one before it was ended */
static uint8_t *room(size_t size, uint32_t ms, bool *finished)
{
	struct record_page *p = slot(rec.open);

	if (rec.begun && p->used + size > BODY)
		*finished = finish();
	if (!rec.begun) {
		if (rec.open - rec.oldest == PAGES) {
			if (!rec.ring)
				return NULL;
			rec.oldest++;
		}
		p = slot(rec.open);
		memset(p, 0, offsetof(struct record_page, body));
		p->magic = RECORD_MAGIC;
		p->version = RECORD_VERSION;
		p->ms = ms;
		p->lost = rec.lost;
		memset(p->body, 0xff, sizeof(p->body));
		rec.begun = true;
	}
	return &p->body[p->used];
}

static uint8_t *put(uint8_t *to, uint32_t value, unsigned bytes)
{
	for (; bytes--; value >>= 8)
		*to++ = (uint8_t)value;
	return to;
}

/* The bits that hold value in two's complement, 0 for 0 */
static unsigned width(int16_t value)
{
	unsigned bits = 0;
	unsigned left = (unsigned)(value < 0 ? ~value : value);

	if (!value)
		return 0;
	for (; left; left >>= 1)
		bits++;
	return bits + 1;
}

/* What the differences of the block from sample i on take: the width for each axis */
static void widths(unsigned i, const int16_t *before, unsigned width_of[3])
{
	for (unsigned axis = 0; axis < 3; axis++) {
		int16_t last = before[axis];

		width_of[axis] = 0;
		for (unsigned k = i; k < rec.count; k++) {
			unsigned w = width((int16_t)(rec.mg[k][axis] - last));

			if (w > width_of[axis])
				width_of[axis] = w;
			last = rec.mg[k][axis];
		}
	}
}

/* The block as bytes: how many. As RECORD_NEXT it goes on from the last sample in the page */
static size_t pack(uint8_t *out, enum record_join join)
{
	const int16_t *before = rec.last;
	unsigned first = 0, w[3], bits = 0;
	uint32_t held = 0;
	uint8_t *at = out;

	*at++ = (uint8_t)(0x80U | (unsigned)join << 5 | (rec.count - 1));
	if (join != RECORD_NEXT) {
		at = put(at, rec.ms, 4);
		for (unsigned axis = 0; axis < 3; axis++)
			at = put(at, (uint16_t)rec.mg[0][axis], 2);
		before = rec.mg[0];
		first = 1;
	}
	widths(first, before, w);
	at = put(at, w[0] | w[1] << 5 | w[2] << 10, 2);
	for (unsigned k = first; k < rec.count; k++) {
		for (unsigned axis = 0; axis < 3; axis++) {
			uint32_t d = (uint16_t)(rec.mg[k][axis] - before[axis]);

			held |= (d & ((1U << w[axis]) - 1)) << bits;
			for (bits += w[axis]; bits >= 8; bits -= 8, held >>= 8)
				*at++ = (uint8_t)held;
		}
		before = rec.mg[k];
	}
	if (bits)
		*at++ = (uint8_t)held;
	return (size_t)(at - out);
}

/* Put the block collected into a page; as room() for finished */
static void commit(bool *finished)
{
	uint8_t bytes[BLOCK_MAX], *to;
	enum record_join join = rec.join, join_new;
	size_t size;

	if (!rec.count)
		return;
	join_new = join == RECORD_NEXT ? RECORD_AGAIN : join;
	if (!rec.follows || rec.ms != rec.last_ms + PERIOD_MS)
		join = join_new;
	size = pack(bytes, join);
	if (join != join_new && rec.begun && slot(rec.open)->used + size > BODY) {
		/* In a new page there is no sample to go on from */
		*finished = finish();
		size = pack(bytes, join_new);
	}
	to = room(size, rec.ms, finished);
	if (to) {
		memcpy(to, bytes, size);
		slot(rec.open)->used += (uint16_t)size;
		memcpy(rec.last, rec.mg[rec.count - 1], sizeof(rec.last));
		rec.last_ms = rec.ms + (rec.count - 1) * PERIOD_MS;
	} else {
		rec.lost++;
	}
	rec.follows = to != NULL;
	rec.count = 0;
	rec.join = RECORD_NEXT;
}

/* The pages waiting are to be stored now, not only when the finger is off */
static bool due(void)
{
	return !rec.down || rec.open - rec.oldest >= PAGES / 2;
}

/* With interrupts as they were at lock: tell the storing side if there is news for it */
static void leave(osal_irq_state_t lock, bool news)
{
	void (*ready)(void) = news && rec.open != rec.oldest && due() ? rec.ready : NULL;

	osal_irq_unlock(lock);
	if (ready)
		ready();
}

void record_begin(bool ring, void (*ready)(void))
{
	osal_irq_state_t lock = osal_irq_lock();

	rec.ring = ring;
	rec.ready = ready;
	rec.open = rec.oldest = rec.lost = 0;
	rec.begun = rec.follows = false;
	rec.count = 0;
	rec.join = RECORD_NEXT;
	rec.why = RECORD_WHY_OTHER;
	rec.on = true;
	osal_irq_unlock(lock);
}

static void flush(bool on)
{
	osal_irq_state_t lock = osal_irq_lock();
	bool finished = false;

	if (rec.on)
		commit(&finished);
	finished |= finish();
	rec.on &= on;
	leave(lock, finished);
}

void record_flush(void)
{
	flush(true);
}

void record_end(void)
{
	flush(false);
}

bool record_on(void)
{
	return rec.on;
}

void record_motion(const int16_t *mg, unsigned count, uint32_t first, enum record_join join)
{
	osal_irq_state_t lock = osal_irq_lock();
	bool finished = false;

	for (unsigned i = 0; rec.on && i < count; i++, mg += 3) {
		uint32_t ms = first + i * PERIOD_MS;

		if (rec.count == RECORD_BLOCK ||
		    (!i && rec.count &&
		     (join != RECORD_NEXT || ms != rec.ms + rec.count * PERIOD_MS)))
			commit(&finished);
		if (!rec.count) {
			rec.ms = ms;
			rec.join = i ? RECORD_NEXT : join;
		}
		memcpy(rec.mg[rec.count++], mg, sizeof(rec.mg[0]));
	}
	leave(lock, finished);
}

void record_mark(enum record_mark mark, uint32_t ms, const void *data, size_t size)
{
	osal_irq_state_t lock = osal_irq_lock();
	bool finished = false;
	uint8_t *to;

	if (rec.on && size <= RECORD_MARK_MAX) {
		to = room(MARK_HEAD + size, ms, &finished);
		if (to) {
			*to++ = (uint8_t)mark;
			*to++ = (uint8_t)size;
			to = put(to, ms, 4);
			if (size)
				memcpy(to, data, size);
			slot(rec.open)->used += (uint16_t)(MARK_HEAD + size);
		} else {
			rec.lost++;
		}
	}
	leave(lock, finished);
}

void record_touch(int32_t x, int32_t y, bool pressed)
{
	uint8_t data[5], *to = data;
	osal_irq_state_t lock = osal_irq_lock();
	bool changed = pressed != rec.down || (pressed && (x != rec.x || y != rec.y));

	rec.down = pressed;
	rec.x = x;
	rec.y = y;
	osal_irq_unlock(lock);
	if (!changed)
		return;
	*to++ = pressed;
	to = put(to, (uint32_t)x, 2);
	put(to, (uint32_t)y, 2);
	record_mark(RECORD_TOUCH, osal_time_ms(), data, sizeof(data));
	/* What waited for the finger to leave */
	if (!pressed)
		leave(osal_irq_lock(), true);
}

void record_crown(int steps, int phases)
{
	uint8_t data[4];

	if (!steps && !phases)
		return;
	put(put(data, (uint32_t)steps, 2), (uint32_t)phases, 2);
	record_mark(RECORD_CROWN, osal_time_ms(), data, sizeof(data));
}

void record_key(enum record_key key, bool down)
{
	const uint8_t data[] = { (uint8_t)key, down };

	record_mark(RECORD_KEY, osal_time_ms(), data, sizeof(data));
}

void record_why(enum record_why why)
{
	if (rec.why == RECORD_WHY_OTHER)
		rec.why = why;
}

void record_panel(bool on)
{
	const uint8_t data[] = { on, (uint8_t)rec.why };

	rec.why = RECORD_WHY_OTHER;
	record_mark(RECORD_PANEL, osal_time_ms(), data, sizeof(data));
}

void record_counts(struct record_counts *c)
{
	osal_irq_state_t lock = osal_irq_lock();

	*c = (struct record_counts){ .end = rec.open, .first = rec.oldest, .lost = rec.lost };
	osal_irq_unlock(lock);
}

struct record_page *record_oldest(bool all)
{
	osal_irq_state_t lock = osal_irq_lock();
	bool there = !rec.ring && rec.open != rec.oldest && (all || due());

	osal_irq_unlock(lock);
	/* Nobody writes to a finished page but the one that stores it */
	return there ? slot(rec.oldest) : NULL;
}

void record_stored(void)
{
	osal_irq_state_t lock = osal_irq_lock();

	rec.oldest++;
	osal_irq_unlock(lock);
}

bool record_copy(uint32_t n, struct record_page *page)
{
	osal_irq_state_t lock = osal_irq_lock();
	bool there = n >= rec.oldest && n < rec.open;

	if (there)
		*page = *slot(n);
	osal_irq_unlock(lock);
	return there;
}
#endif
