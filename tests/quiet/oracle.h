/* SPDX-License-Identifier: GPL-3.0-only */
/*
 * Copyright (c) 2026 Troy Mitchell <me@troy-y.org>
 *
 * Do Not Disturb once more, as naively as it can be written, to compare the rules with. It knows
 * one rule: it is on while the manual time lasts, or while now is in a night that is not skipped.
 * Whatever it is asked it finds by going from minute to minute, and it shares no function with
 * rules.c but the zones' offsets.
 */
#ifndef TESTS_QUIET_ORACLE_H
#define TESTS_QUIET_ORACLE_H

#include "datacenter/topics/quiet.h"
#include "datacenter/topics/settings.h"

#include <stdbool.h>
#include <stdint.h>

struct oracle {
	struct dc_settings_quiet period;
	const char *zone;
	/* What the clock shows, in seconds, and whether anybody set it */
	int64_t clock_s;
	bool set;
	enum {
		NO_MANUAL,
		FOR_HOUR,
		UNTIL_WALL,
		FOR_GOOD
	} manual;
	/* What is left of the hour, by no clock */
	int64_t left_s;
	/* Local minutes since 1970: where the manual time ends and where the skipped night does */
	int64_t manual_wall;
	int64_t skip_wall;
};

/* Time goes on, with the watch running or off */
void oracle_wait(struct oracle *o, int64_t seconds);
/* Somebody sets the clock, or the zone */
void oracle_set(struct oracle *o, int64_t clock_s);
void oracle_zone(struct oracle *o, const char *zone);
/* The watch starts with a clock that shows something else than it would, or with none */
void oracle_other_clock(struct oracle *o, int64_t clock_s);
void oracle_lost_clock(struct oracle *o, int64_t clock_s);
void oracle_period(struct oracle *o, const struct dc_settings_quiet *period);
/* false if it cannot be chosen */
bool oracle_choose(struct oracle *o, uint8_t choice);

bool oracle_on(const struct oracle *o);
void oracle_look(const struct oracle *o, struct dc_quiet_now *now);
void oracle_choices(const struct oracle *o, struct dc_quiet_choices *choices);

#endif /* TESTS_QUIET_ORACLE_H */
