/* SPDX-License-Identifier: GPL-3.0-only */
/*
 * Copyright (c) 2026 Troy Mitchell <me@troy-y.org>
 *
 * The steps of the last days in quarters of an hour, and what happens to them as the clock is set.
 * Pure computation, without a clock, a lock or a flash of its own: the caller (activity.c) gives it
 * the time. The tests call it directly. docs/architecture/services.md, "Activity history".
 *
 * A bucket is a quarter of an hour of Unix time in which steps were counted. They are kept in the
 * order of their time, the oldest dropped as new ones need the room. Those at the end may be loose:
 * counted while the clock showed a time that nobody had set, and so in the right distance from each
 * other and from now, but not at the right time. history_set() puts them where they belong once the
 * clock is set. Until then they are neither stored nor given out.
 */
#ifndef SERVICES_HEALTH_HISTORY_H
#define SERVICES_HEALTH_HISTORY_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

/* As DC_HEALTH_BUCKET_S; and the most of them, if there was not a quiet one */
#define HISTORY_BUCKET_S 900u
#define HISTORY_MAX	 (CONFIG_JANUS_HEALTH_HISTORY_DAYS * 96)

/* The most steps one bucket holds: no one walks a thousand a second */
#define HISTORY_STEPS_MAX ((1u << 20) - 1)

struct history_bucket {
	/* When it started, a multiple of HISTORY_BUCKET_S */
	uint32_t start;
	uint32_t steps : 20;
	/* Local time minus UTC as the first of them was counted, in minutes */
	int32_t offset_min : 12;
};

/* Zeroed, it is empty and has nothing to store */
struct history {
	struct history_bucket ring[HISTORY_MAX];
	/*
	 * Where the oldest one is, how many there are, and how many of them, the last ones, are
	 * loose
	 */
	uint16_t head, count, loose;
	/* When the last steps were counted */
	uint32_t last_at;
	/* Whether something is to be stored: every bucket that starts at or after changed_from */
	bool changed;
	uint32_t changed_from;
};

/* The start of the bucket a time is in */
static inline uint32_t history_start(uint32_t t)
{
	return t - t % HISTORY_BUCKET_S;
}

/*
 * steps more were counted at now, with that offset. loose if nobody has set the clock. A time
 * before that of the last bucket, of which nobody has told history_set(), counts as that bucket's.
 */
void history_add(struct history *h, uint32_t now, int offset_min, uint32_t steps, bool loose);

/*
 * steps fewer on a day, or all it has: the last ones counted go first, and a bucket left without
 * any goes too.
 */
void history_lower(struct history *h, int32_t day, uint32_t steps);

/*
 * The clock was set and now shows now, with that offset, jump_s more than without. Loose buckets
 * move by the jump to when they were counted, and are loose no more. Buckets that would now be in
 * the future are deleted. If the clock went back by less than a bucket, as when it is only
 * corrected, the steps of the one it was in go to the one it is in now, so that none is lost for
 * that.
 */
void history_set(struct history *h, uint32_t now, int offset_min, int64_t jump_s);

/* The day a bucket belongs to, by the local time it was counted at: days since 1970-01-01 */
int32_t history_day(uint32_t start, int offset_min);

/* The steps of the buckets that belong to a day */
uint32_t history_total(const struct history *h, int32_t day);

/* The latest start of a bucket that is not loose, or 0 */
uint32_t history_last(const struct history *h);

/*
 * The bucket at or after from, not a loose one, and how many follow it, itself included: its place
 * for history_at(), and 0 in *left if there is none.
 */
size_t history_find(const struct history *h, uint32_t from, size_t *left);
const struct history_bucket *history_at(const struct history *h, size_t place);

/*
 * The stored form, one block after the other. A block says what the history is from a moment on, up
 * to the end: whoever reads it drops what blocks before it said of that time. So a bucket stored
 * while it was counting, and one deleted since, are right after the next block.
 */
struct history_block {
	/* Another number than before: the history was lost in between */
	uint32_t id;
	/* The step sensor's own count at that moment, see activity_counter() */
	uint32_t counter;
	/* The clock was one that nobody had set */
	bool unset;
};

/* The longest block of n buckets */
#define HISTORY_BLOCK_SIZE(n) (24 + 8 * (n))

/*
 * Write what has changed into buf, as much as fits, with what b says; the bytes written, 0 if size
 * is below HISTORY_BLOCK_SIZE(1). If nothing has changed, the block has no bucket. What was written
 * counts as stored; if it is not, tell history_export_failed(). changed is still true after it if
 * not everything fitted.
 */
size_t history_export(struct history *h, const struct history_block *b, void *buf, size_t size);

/* The block history_export() wrote last, in buf, was not stored: it changed all the same */
void history_export_failed(struct history *h, const void *buf);

/*
 * Take a stored block: into *b what it says. 0, or -1 for one of another version, or damaged, which
 * changes nothing. The buckets taken do not count as changed.
 */
int history_import(struct history *h, const void *buf, size_t len, struct history_block *b);

#endif /* SERVICES_HEALTH_HISTORY_H */
