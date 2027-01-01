// SPDX-License-Identifier: GPL-3.0-only
/*
 * Copyright (c) 2026 Troy Mitchell <me@troy-y.org>
 *
 * Do Not Disturb minute by minute.
 */
#include "oracle.h"

#include "time/zones.h"

#include <string.h>

#define DAY 1440
/* Further ahead no moment can be */
#define FAR (26 * 60)

/* The local minutes since 1970 at a minute since the epoch. Offsets change at full hours only */
static int64_t wall(const char *zone, int64_t minute)
{
	static struct {
		const char *zone;
		int64_t hour;
		int16_t offset;
	} known[128];
	const int64_t hour = minute / 60;
	const int i = (int)(hour % 128);

	if (known[i].zone != zone || known[i].hour != hour) {
		known[i].zone = zone;
		known[i].hour = hour;
		known[i].offset = 0;
		(void)time_zone_offset(zone, hour * 3600, &known[i].offset);
	}
	return minute + known[i].offset;
}

static bool works(const struct oracle *o)
{
	return o->period.automatic && o->set;
}

/* Whether a local minute is in the period, by its hands on the clock */
static bool in_night(const struct oracle *o, int64_t local)
{
	const int64_t length = (o->period.to_min - o->period.from_min + DAY) % DAY;

	return (local - o->period.from_min) % DAY < length;
}

static bool in_skipped(const struct oracle *o, int64_t local)
{
	const int64_t length = (o->period.to_min - o->period.from_min + DAY) % DAY;

	return o->skip_wall != 0 && local < o->skip_wall && local >= o->skip_wall - length;
}

/* The local minute at which the next night ends, or the one it is in, turning the hands on */
static int64_t end_of_night(const struct oracle *o, int64_t local)
{
	while (!in_night(o, local))
		local++;
	while (in_night(o, local))
		local++;
	return local;
}

/* The last minute from now on at which the clock comes to show `local`: 0 if there is none */
static int64_t shows(const struct oracle *o, int64_t local)
{
	const int64_t now = o->clock_s / 60;
	int64_t last = 0;

	for (int64_t m = now + 1; m <= now + FAR + 120; m++)
		if (wall(o->zone, m - 1) < local && wall(o->zone, m) >= local)
			last = m;
	return last <= now + FAR ? last : 0;
}

/* The minute the manual time ends at, 0 if it has */
static int64_t manual_ends(const struct oracle *o)
{
	const int64_t now = o->clock_s / 60;
	int64_t end = 0;

	if (o->manual == FOR_GOOD)
		return INT64_MAX;
	if (o->manual == UNTIL_WALL)
		end = shows(o, o->manual_wall);
	if (o->manual == FOR_HOUR)
		end = (o->clock_s + o->left_s + 30) / 60;
	return end > now && end <= now + FAR ? end : 0;
}

/* What is over is forgotten, and a time for good has an end where there are nights */
static void forget(struct oracle *o)
{
	if (o->manual != NO_MANUAL && manual_ends(o) == 0)
		o->manual = NO_MANUAL;
	if (o->skip_wall != 0 && (!o->period.automatic || shows(o, o->skip_wall) == 0))
		o->skip_wall = 0;
	if (o->manual == FOR_GOOD && works(o)) {
		o->manual = UNTIL_WALL;
		o->manual_wall = end_of_night(o, wall(o->zone, o->clock_s / 60));
	}
}

void oracle_wait(struct oracle *o, int64_t seconds)
{
	o->clock_s += seconds;
	o->left_s -= seconds;
	forget(o);
}

void oracle_set(struct oracle *o, int64_t clock_s)
{
	o->clock_s = clock_s;
	o->set = true;
	forget(o);
}

void oracle_zone(struct oracle *o, const char *zone)
{
	o->zone = zone;
	forget(o);
}

void oracle_other_clock(struct oracle *o, int64_t clock_s)
{
	/* Nobody knows how long the watch was off: the hour ends where the clock says it does */
	o->left_s -= clock_s - o->clock_s;
	oracle_set(o, clock_s);
}

void oracle_lost_clock(struct oracle *o, int64_t clock_s)
{
	o->clock_s = clock_s;
	o->set = false;
	o->skip_wall = 0;
	if (o->manual != FOR_GOOD)
		o->manual = NO_MANUAL;
}

void oracle_period(struct oracle *o, const struct dc_settings_quiet *period)
{
	const int64_t local = wall(o->zone, o->clock_s / 60);
	const bool was = in_skipped(o, local);
	const bool same = period->from_min == o->period.from_min &&
			  period->to_min == o->period.to_min;

	o->period = *period;
	if (o->skip_wall != 0 && !same)
		o->skip_wall = was && in_night(o, local) ? end_of_night(o, local) : 0;
	forget(o);
}

bool oracle_choose(struct oracle *o, uint8_t choice)
{
	int64_t local = wall(o->zone, o->clock_s / 60);

	switch (choice) {
	case DC_QUIET_SET_OFF:
		o->manual = NO_MANUAL;
		if (works(o) && in_night(o, local))
			o->skip_wall = end_of_night(o, local);
		return true;
	case DC_QUIET_SET_HOUR:
		o->manual = FOR_HOUR;
		o->left_s = 3600 - o->clock_s % 60;
		return true;
	case DC_QUIET_SET_MORNING:
		if (works(o) || !o->set)
			return false;
		/* The first 9:00 that is more than an hour away */
		for (local += 61; local % DAY != 9 * 60;)
			local++;
		o->manual = UNTIL_WALL;
		o->manual_wall = local;
		return true;
	case DC_QUIET_SET_ON:
		if (works(o))
			return false;
		o->manual = FOR_GOOD;
		return true;
	case DC_QUIET_SET_PERIOD:
		if (!works(o))
			return false;
		o->manual = NO_MANUAL;
		if (in_night(o, local)) {
			o->skip_wall = 0;
		} else {
			o->manual = UNTIL_WALL;
			o->manual_wall = end_of_night(o, local);
		}
		return true;
	default:
		return false;
	}
}

static bool on_at(const struct oracle *o, int64_t minute, int64_t manual_end)
{
	const int64_t local = wall(o->zone, minute);

	return minute < manual_end || (works(o) && in_night(o, local) && !in_skipped(o, local));
}

bool oracle_on(const struct oracle *o)
{
	return on_at(o, o->clock_s / 60, manual_ends(o));
}

/* Until when it is what it is now, found by waiting for it */
static struct dc_quiet_moment until(const struct oracle *o)
{
	const int64_t now = o->clock_s / 60, manual_end = manual_ends(o);
	const bool on = on_at(o, now, manual_end);
	/* Without a period nothing comes after the manual time */
	const int64_t patience = works(o) ? 4 * DAY : FAR + 1;
	struct dc_quiet_moment moment;
	int64_t minute = now + 1;

	memset(&moment, 0, sizeof(moment));
	while (minute <= now + patience && on_at(o, minute, manual_end) == on)
		minute++;
	if (minute > now + patience)
		return moment;
	moment.epoch = o->set ? (uint32_t)(minute * 60) : 0;
	moment.minute = (uint16_t)(wall(o->zone, minute) % DAY);
	moment.day = DC_QUIET_TODAY;
	/* Each midnight on the way is a day more, up to the last that has a name */
	for (int64_t day = wall(o->zone, now) / DAY; day < wall(o->zone, minute) / DAY; day++)
		if (moment.day < DC_QUIET_AFTER)
			moment.day++;
	return moment;
}

void oracle_look(const struct oracle *o, struct dc_quiet_now *now)
{
	const struct dc_quiet_moment moment = until(o);

	memset(now, 0, sizeof(*now));
	now->on = oracle_on(o);
	now->look = DC_QUIET_OFF;
	if (now->on)
		now->look = DC_QUIET_ON;
	else if (works(o))
		now->look = DC_QUIET_LATER;
	now->day = moment.day;
	now->minute = moment.minute;
}

void oracle_choices(const struct oracle *o, struct dc_quiet_choices *choices)
{
	static const uint8_t without[] = { DC_QUIET_SET_HOUR, DC_QUIET_SET_MORNING,
					   DC_QUIET_SET_ON };
	static const uint8_t with[] = { DC_QUIET_SET_HOUR, DC_QUIET_SET_PERIOD };

	memset(choices, 0, sizeof(*choices));
	choices->count = works(o) ? DC_ARRAY_SIZE(with) : DC_ARRAY_SIZE(without);
	for (uint8_t i = 0; i < choices->count; i++) {
		struct oracle then = *o;

		choices->list[i].choice = works(o) ? with[i] : without[i];
		choices->list[i].can = oracle_choose(&then, choices->list[i].choice);
		if (choices->list[i].can)
			choices->list[i].end = until(&then);
	}
}
