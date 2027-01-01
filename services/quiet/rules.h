/* SPDX-License-Identifier: GPL-3.0-only */
/*
 * Copyright (c) 2026 Troy Mitchell <me@troy-y.org>
 *
 * The rules of Do Not Disturb (docs/architecture/quiet.md): what is stored of it, one function for
 * each thing that changes that, and what follows from it at a given minute. Pure computation: no
 * clock, no lock, no topic. The service (quiet.c) says what time it is and keeps the state, and the
 * tests call it directly.
 *
 * It is on while the manual time lasts, or while now is in a night that is not skipped. That
 * is one line of rules.c, and until when it is so is found by asking it at each minute at which the
 * answer can change.
 */
#ifndef SERVICES_QUIET_RULES_H
#define SERVICES_QUIET_RULES_H

#include "datacenter/topics/quiet.h"
#include "datacenter/topics/settings.h"

#include <stdbool.h>
#include <stdint.h>

/* How the manual time ends. The numbers are stored: a new one goes at the end */
enum quiet_manual {
	QUIET_MANUAL_NONE,
	/* An hour after it began, however the clock is set meanwhile */
	QUIET_MANUAL_LENGTH,
	/* At a date and time that a clock on the wall shows */
	QUIET_MANUAL_WALL,
	/* Not by itself */
	QUIET_MANUAL_GOOD,
};

/*
 * What is stored. A moment is one of two kinds. A wall moment is a local date and time, in minutes
 * since 1970-01-01 00:00 as if they were UTC: it stays what it is whatever zone the watch is in.
 */
struct quiet_state {
	/* An enum quiet_manual */
	uint32_t manual;
	/*
	 * Its end: QUIET_MANUAL_LENGTH in seconds since the epoch by the watch's clock,
	 * QUIET_MANUAL_WALL a wall moment, else 0
	 */
	uint32_t until;
	/* The night that is skipped, by the wall moment it ends at; 0 for none */
	uint32_t skip;
};

/* When it is */
struct quiet_time {
	/* The minute's beginning, seconds since the epoch */
	uint32_t epoch;
	/* The watch's zone, one that time_zone_offset() knows (time/zones.h) */
	const char *zone;
	/* Whether anybody has ever set the clock. If not, epoch still goes on by the minute */
	bool set;
};

/*
 * What the user does, each on a state that quiet_tidy() has seen at this minute. What cannot be
 * chosen now, as quiet_choice_ok() has it, must not be asked for.
 */
void quiet_off(struct quiet_state *s, const struct dc_settings_quiet *p,
	       const struct quiet_time *t);
void quiet_hour(struct quiet_state *s, const struct quiet_time *t);
void quiet_morning(struct quiet_state *s, const struct quiet_time *t);
void quiet_good(struct quiet_state *s);
void quiet_period(struct quiet_state *s, const struct dc_settings_quiet *p,
		  const struct quiet_time *t);

/* Whether an enum dc_quiet_choice can be chosen now */
bool quiet_choice_ok(uint8_t choice, const struct dc_settings_quiet *p, const struct quiet_time *t);
/* One of the five above by its number: false, changing nothing, if it cannot be chosen now */
bool quiet_choose(struct quiet_state *s, uint8_t choice, const struct dc_settings_quiet *p,
		  const struct quiet_time *t);

/* The period was p and is now q */
void quiet_settings(struct quiet_state *s, const struct dc_settings_quiet *p,
		    const struct dc_settings_quiet *q, const struct quiet_time *t);

/*
 * The clock was set, jump_s seconds ahead of what it would show by itself, or back if negative. A
 * zone that changes is no jump: the epoch goes on.
 */
void quiet_clock_set(struct quiet_state *s, int64_t jump_s);

/* A state read from storage as the watch starts, whatever it holds. quiet_tidy() is to follow */
void quiet_stored(struct quiet_state *s, const struct quiet_time *t);

/*
 * What time does by itself: a moment that is over goes, and so does one that no clock which was
 * right can have made. And a manual time for good gets the end of a night once there are nights.
 * At every minute and after each of the functions above.
 */
void quiet_tidy(struct quiet_state *s, const struct dc_settings_quiet *p,
		const struct quiet_time *t);

/* What "quiet/now" and "quiet/choices" are, for a tidy state. The padding of the result is 0 */
void quiet_look(const struct quiet_state *s, const struct dc_settings_quiet *p,
		const struct quiet_time *t, struct dc_quiet_now *now);
void quiet_choices(const struct quiet_state *s, const struct dc_settings_quiet *p,
		   const struct quiet_time *t, struct dc_quiet_choices *choices);

#endif /* SERVICES_QUIET_RULES_H */
