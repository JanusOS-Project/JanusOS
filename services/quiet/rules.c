// SPDX-License-Identifier: GPL-3.0-only
/*
 * Copyright (c) 2026 Troy Mitchell <me@troy-y.org>
 *
 * The rules of Do Not Disturb. All times in here are whole minutes: `utc` counts them since the
 * epoch, `wall` since 1970 by the date and time that a clock in the watch's zone shows. The two
 * are apart by the zone's offset, which summer time changes, so a wall time can be there twice or
 * not at all.
 */
#include "quiet/rules.h"

#include "time/zones.h"

#include <string.h>

#define HOUR_MIN 60
/* Until 9:00, which is today's before 8:00, so that it is more than an hour */
#define MORNING_MIN	 (9 * 60)
#define MORNING_LAST_MIN (8 * 60)
/*
 * No moment is made further ahead than a day, and an hour more if summer time ends in it. One that
 * is was made by a clock that was wrong
 */
#define FAR_MIN (26 * 60)
/*
 * How often the answer can change until it has: the ends of the manual time and of two nights, the
 * beginnings of three, and a change of the offset, which may hide one of them
 */
#define CHANGES_MAX 16

#define NEVER INT64_MAX

static int64_t offset(const struct quiet_time *t, int64_t utc)
{
	int16_t min = 0;

	(void)time_zone_offset(t->zone, utc * 60, &min);
	return min;
}

static int64_t wall_at(const struct quiet_time *t, int64_t utc)
{
	return utc + offset(t, utc);
}

static int64_t utc_now(const struct quiet_time *t)
{
	return t->epoch / 60;
}

static int64_t wall_now(const struct quiet_time *t)
{
	return wall_at(t, utc_now(t));
}

/* The first minute after `from` that has another offset; `to` has another one than `from` */
static int64_t offset_changes(const struct quiet_time *t, int64_t from, int64_t to)
{
	const int64_t before = offset(t, from);

	while (to - from > 1) {
		int64_t middle = from + (to - from) / 2;

		if (offset(t, middle) == before)
			from = middle;
		else
			to = middle;
	}
	return to;
}

/*
 * When what lasts until a wall moment is over for good: once the last minute before it is. One that
 * the end of summer time has twice is the second of the two: a night that is skipped stays so while
 * its last hour is there again. One that the beginning takes away is the moment at which that
 * happens.
 */
static int64_t over_at(const struct quiet_time *t, int64_t wall)
{
	/* A day before and after there is no change of the offset near, as with time_zone_utc() */
	const int64_t before = offset(t, wall - DC_DAY_MIN), after = offset(t, wall + DC_DAY_MIN);

	if (offset(t, wall - after - 1) == after)
		return wall - after;
	if (offset(t, wall - before - 1) == before)
		return wall - before;
	return offset_changes(t, wall - after - 1, wall - before);
}

/* When the manual time ends, a full minute: a clock set by some seconds leaves an hour at one */
static int64_t manual_end(const struct quiet_state *s, const struct quiet_time *t)
{
	if (s->manual == QUIET_MANUAL_GOOD)
		return NEVER;
	if (s->manual == QUIET_MANUAL_WALL)
		return over_at(t, s->until);
	return s->manual == QUIET_MANUAL_LENGTH ? ((int64_t)s->until + 30) / 60 : 0;
}

/* Whether the period does anything */
static bool works(const struct dc_settings_quiet *p, const struct quiet_time *t)
{
	return p->automatic && t->set;
}

/* The wall moment at which the night ends that `wall` is in, or 0 if it is in none */
static int64_t night_end(const struct dc_settings_quiet *p, int64_t wall)
{
	const int64_t minute = wall % DC_DAY_MIN, day = wall - minute;

	if (p->from_min < p->to_min)
		return minute >= p->from_min && minute < p->to_min ? day + p->to_min : 0;
	if (minute >= p->from_min)
		return day + DC_DAY_MIN + p->to_min;
	return minute < p->to_min ? day + p->to_min : 0;
}

/* The end of the night that `wall` is in, or else of the one after it */
static int64_t next_end(const struct dc_settings_quiet *p, int64_t wall)
{
	const int64_t minute = wall % DC_DAY_MIN, day = wall - minute;
	const int64_t end = night_end(p, wall);

	if (end != 0)
		return end;
	/* Over midnight what is no night lies between two on one day: the next begins today */
	if (p->from_min < p->to_min && minute < p->from_min)
		return day + p->to_min;
	return day + DC_DAY_MIN + p->to_min;
}

/* The rule all others serve */
static bool on_at(const struct quiet_state *s, const struct dc_settings_quiet *p,
		  const struct quiet_time *t, int64_t utc)
{
	int64_t end;

	if (utc < manual_end(s, t))
		return true;
	end = works(p, t) ? night_end(p, wall_at(t, utc)) : 0;
	return end != 0 && end != s->skip;
}

/* The minutes from one wall time to the next one that is `minute` of a day, 1 to a day */
static int64_t until_minute(int64_t wall, uint16_t minute)
{
	return (minute - wall % DC_DAY_MIN + DC_DAY_MIN - 1) % DC_DAY_MIN + 1;
}

/* The next minute after `utc` at which on_at() can have another answer, or NEVER */
static int64_t next_change(const struct quiet_state *s, const struct dc_settings_quiet *p,
			   const struct quiet_time *t, int64_t utc)
{
	const int64_t manual = manual_end(s, t);
	int64_t next = manual > utc ? manual : NEVER;
	int64_t wall, at;

	if (!works(p, t))
		return next;
	wall = wall_at(t, utc);
	at = utc + until_minute(wall, p->from_min);
	if (at < next)
		next = at;
	at = utc + until_minute(wall, p->to_min);
	if (at < next)
		next = at;
	/* Up to there the wall's clock runs evenly, or it jumps first */
	if (offset(t, next) != offset(t, utc))
		next = offset_changes(t, utc, next);
	return next;
}

/* The first minute after now at which it is not any more what it is now, or NEVER */
static int64_t turns_at(const struct quiet_state *s, const struct dc_settings_quiet *p,
			const struct quiet_time *t)
{
	const bool on = on_at(s, p, t, utc_now(t));
	int64_t at = utc_now(t);

	if (s->manual == QUIET_MANUAL_GOOD)
		return NEVER;
	for (int i = 0; i < CHANGES_MAX && at != NEVER; i++) {
		at = next_change(s, p, t, at);
		if (at != NEVER && on_at(s, p, t, at) != on)
			return at;
	}
	return NEVER;
}

static struct dc_quiet_moment moment(const struct quiet_time *t, int64_t utc)
{
	struct dc_quiet_moment m;
	int64_t wall, days;

	/* The padding too: whoever compares two compares all of them */
	memset(&m, 0, sizeof(m));
	if (utc == NEVER)
		return m;
	wall = wall_at(t, utc);
	days = wall / DC_DAY_MIN - wall_now(t) / DC_DAY_MIN;
	m.epoch = t->set ? (uint32_t)(utc * 60) : 0;
	m.minute = (uint16_t)(wall % DC_DAY_MIN);
	m.day = days <= 0 ? DC_QUIET_TODAY : days == 1 ? DC_QUIET_TOMORROW : DC_QUIET_AFTER;
	return m;
}

static void no_manual(struct quiet_state *s)
{
	s->manual = QUIET_MANUAL_NONE;
	s->until = 0;
}

static void manual_wall(struct quiet_state *s, int64_t wall)
{
	s->manual = QUIET_MANUAL_WALL;
	s->until = (uint32_t)wall;
}

void quiet_off(struct quiet_state *s, const struct dc_settings_quiet *p, const struct quiet_time *t)
{
	const int64_t end = works(p, t) ? night_end(p, wall_now(t)) : 0;

	no_manual(s);
	if (end != 0)
		s->skip = (uint32_t)end;
}

void quiet_hour(struct quiet_state *s, const struct quiet_time *t)
{
	s->manual = QUIET_MANUAL_LENGTH;
	s->until = (uint32_t)((utc_now(t) + HOUR_MIN) * 60);
}

void quiet_morning(struct quiet_state *s, const struct quiet_time *t)
{
	const int64_t wall = wall_now(t), minute = wall % DC_DAY_MIN;

	manual_wall(s, wall - minute + MORNING_MIN + (minute < MORNING_LAST_MIN ? 0 : DC_DAY_MIN));
}

void quiet_good(struct quiet_state *s)
{
	s->manual = QUIET_MANUAL_GOOD;
	s->until = 0;
}

void quiet_period(struct quiet_state *s, const struct dc_settings_quiet *p,
		  const struct quiet_time *t)
{
	const int64_t wall = wall_now(t);

	/* In a night the period has it on by itself, once nothing keeps it from that */
	if (night_end(p, wall) != 0) {
		no_manual(s);
		s->skip = 0;
	} else {
		manual_wall(s, next_end(p, wall));
	}
}

bool quiet_choice_ok(uint8_t choice, const struct dc_settings_quiet *p, const struct quiet_time *t)
{
	switch (choice) {
	case DC_QUIET_SET_OFF:
	case DC_QUIET_SET_HOUR:
		return true;
	case DC_QUIET_SET_MORNING:
		return !works(p, t) && t->set;
	case DC_QUIET_SET_ON:
		return !works(p, t);
	case DC_QUIET_SET_PERIOD:
		return works(p, t);
	default:
		return false;
	}
}

bool quiet_choose(struct quiet_state *s, uint8_t choice, const struct dc_settings_quiet *p,
		  const struct quiet_time *t)
{
	if (!quiet_choice_ok(choice, p, t))
		return false;
	if (choice == DC_QUIET_SET_OFF)
		quiet_off(s, p, t);
	else if (choice == DC_QUIET_SET_HOUR)
		quiet_hour(s, t);
	else if (choice == DC_QUIET_SET_MORNING)
		quiet_morning(s, t);
	else if (choice == DC_QUIET_SET_ON)
		quiet_good(s);
	else
		quiet_period(s, p, t);
	return true;
}

/*
 * That it was turned on or off needs nothing here: quiet_tidy() gives a manual time for good its
 * end and lets the skip go
 */
void quiet_settings(struct quiet_state *s, const struct dc_settings_quiet *p,
		    const struct dc_settings_quiet *q, const struct quiet_time *t)
{
	const int64_t wall = wall_now(t);

	if (s->skip == 0 || (p->from_min == q->from_min && p->to_min == q->to_min))
		return;
	/* The night that is skipped goes on, or now is not in it any more */
	s->skip = night_end(p, wall) == s->skip ? (uint32_t)night_end(q, wall) : 0;
}

void quiet_clock_set(struct quiet_state *s, int64_t jump_s)
{
	int64_t until = s->until + jump_s;

	if (s->manual != QUIET_MANUAL_LENGTH)
		return;
	if (until < 0 || until > UINT32_MAX)
		no_manual(s);
	else
		s->until = (uint32_t)until;
}

void quiet_stored(struct quiet_state *s, const struct quiet_time *t)
{
	if (s->manual > QUIET_MANUAL_GOOD)
		no_manual(s);
	if (s->manual == QUIET_MANUAL_NONE || s->manual == QUIET_MANUAL_GOOD)
		s->until = 0;
	/* Moments of a clock that has lost its time say nothing to the one that begins anew */
	if (!t->set) {
		if (s->manual != QUIET_MANUAL_GOOD)
			no_manual(s);
		s->skip = 0;
	}
}

/* Whether a moment is neither over nor further ahead than one can be */
static bool ahead(const struct quiet_time *t, int64_t utc)
{
	return utc > utc_now(t) && utc - utc_now(t) <= FAR_MIN;
}

void quiet_tidy(struct quiet_state *s, const struct dc_settings_quiet *p,
		const struct quiet_time *t)
{
	if ((s->manual == QUIET_MANUAL_LENGTH || s->manual == QUIET_MANUAL_WALL) &&
	    !ahead(t, manual_end(s, t)))
		no_manual(s);
	/* There is no night to skip once the period is off, nor one left for when it is on again */
	if (s->skip != 0 && (!p->automatic || !ahead(t, over_at(t, s->skip))))
		s->skip = 0;
	if (s->manual == QUIET_MANUAL_GOOD && works(p, t))
		manual_wall(s, next_end(p, wall_now(t)));
}

void quiet_look(const struct quiet_state *s, const struct dc_settings_quiet *p,
		const struct quiet_time *t, struct dc_quiet_now *now)
{
	const struct dc_quiet_moment turns = moment(t, turns_at(s, p, t));

	memset(now, 0, sizeof(*now));
	now->on = on_at(s, p, t, utc_now(t));
	if (now->on)
		now->look = DC_QUIET_ON;
	else
		now->look = turns.day == DC_QUIET_NEVER ? DC_QUIET_OFF : DC_QUIET_LATER;
	now->day = turns.day;
	now->minute = turns.minute;
}

void quiet_choices(const struct quiet_state *s, const struct dc_settings_quiet *p,
		   const struct quiet_time *t, struct dc_quiet_choices *choices)
{
	/* The order they are shown in */
	static const uint8_t ways[] = { DC_QUIET_SET_HOUR, DC_QUIET_SET_MORNING, DC_QUIET_SET_ON,
					DC_QUIET_SET_PERIOD };

	memset(choices, 0, sizeof(*choices));
	for (size_t i = 0; i < DC_ARRAY_SIZE(ways); i++) {
		struct quiet_state then = *s;
		const bool can = quiet_choose(&then, ways[i], p, t);

		/* None is hidden for want of a clock: until 9:00 shows that it cannot be */
		if (!can && (works(p, t) || ways[i] == DC_QUIET_SET_PERIOD))
			continue;
		choices->list[choices->count].choice = ways[i];
		choices->list[choices->count].can = can;
		/* What cannot be chosen has no end */
		choices->list[choices->count].end = moment(t, can ? turns_at(&then, p, t) : NEVER);
		choices->count++;
	}
}
