/* SPDX-License-Identifier: GPL-3.0-only */
/*
 * Copyright (c) 2026 Troy Mitchell <me@troy-y.org>
 *
 * When to remind the wearer to get up, from what each minute was like: the rules alone, without a
 * clock, a sensor or a topic. docs/architecture/alerts.md, "The reminder to get up".
 */
#ifndef JANUS_HEALTH_SIT_H
#define JANUS_HEALTH_SIT_H

#include "datacenter/topics/settings.h"

#include <stdbool.h>
#include <stdint.h>

/* Walking for so long, altogether within so many minutes, counts as having been up */
#define SIT_WALK_MS	 60000U
#define SIT_WALK_MINUTES 3U
/* Minutes without a movement after which nobody wears the watch */
#define SIT_STILL_MINUTES 10U

/* What it was like since the look before */
struct sit_minute {
	/* How long that is by the uptime, and for how much of it there was a walk */
	uint32_t ms, walked_ms;
	/* The local minute of the day now */
	uint16_t minute;
	/* The clock shows a time that somebody has set */
	bool clock_set;
	/* The watch lay as it did at the look before */
	bool still;
	/* It is on a charger */
	bool charging;
};

/* What is remembered from look to look. Start with zeroed storage */
struct sit {
	struct dc_settings_sit settings;
	/* What the minutes counted are too long by, or too short */
	int32_t rest_ms;
	/* The walks of the last minutes, the newest first */
	uint32_t walked_ms[SIT_WALK_MINUTES];
	/* Minutes the watch has been still */
	uint16_t still;
	/* Minutes without a walk, and as many as there were at the last reminder */
	uint16_t sat, told;
	bool counting;
};

/* The settings, at the start and at each change */
void sit_set(struct sit *s, const struct dc_settings_sit *settings);

/*
 * Once a minute, or whenever there is a time/clock: sooner, later and twice all do no harm.
 * Returns the minutes without a walk if the wearer is to be told of them now, or 0.
 */
uint16_t sit_look(struct sit *s, const struct sit_minute *m);

#endif
