// SPDX-License-Identifier: GPL-3.0-only
/*
 * Copyright (c) 2026 Troy Mitchell <me@troy-y.org>
 *
 * The rules of the reminder to get up.
 */
#include "health/sit.h"

#include <string.h>

#define DAY_MINUTES 1440U
#define MINUTE_MS   60000

/* Minutes from one minute of the day on to another */
static unsigned minutes_since(unsigned from, unsigned minute)
{
	return (minute + DAY_MINUTES - from) % DAY_MINUTES;
}

/* The period may go over midnight. Its last minute is the one before to_min */
static bool in_period(const struct dc_settings_sit *s, unsigned minute)
{
	return minutes_since(s->from_min, minute) < minutes_since(s->from_min, s->to_min);
}

/*
 * The whole minutes since the last look. A look a little early or late is on time, and what it was
 * off by is kept, so that the sum stays right however many there are
 */
static unsigned minutes_passed(struct sit *s, uint32_t ms)
{
	int64_t sum = (int64_t)s->rest_ms + ms;
	int64_t minutes = sum < MINUTE_MS / 2 ? 0 : (sum + MINUTE_MS / 2) / MINUTE_MS;

	/* More than a day is a day: nothing here lasts longer */
	s->rest_ms = (int32_t)(sum - minutes * MINUTE_MS);
	return minutes > DAY_MINUTES ? DAY_MINUTES : (unsigned)minutes;
}

/* Whether the walks of the last minutes are enough to have been up; then they are used up */
static bool was_up(struct sit *s, unsigned minutes, uint32_t walked_ms)
{
	uint32_t sum = 0;

	for (; minutes > 0; minutes--) {
		memmove(&s->walked_ms[1], &s->walked_ms[0],
			sizeof(s->walked_ms) - sizeof(s->walked_ms[0]));
		s->walked_ms[0] = 0;
	}
	s->walked_ms[0] += walked_ms;
	for (unsigned i = 0; i < SIT_WALK_MINUTES; i++)
		sum += s->walked_ms[i];
	if (sum < SIT_WALK_MS)
		return false;
	memset(s->walked_ms, 0, sizeof(s->walked_ms));
	return true;
}

void sit_set(struct sit *s, const struct dc_settings_sit *settings)
{
	s->settings = *settings;
	/* Here and not at the next look, for a switch turned off and on between two */
	if (!settings->on)
		s->counting = false;
}

uint16_t sit_look(struct sit *s, const struct sit_minute *m)
{
	unsigned passed = minutes_passed(s, m->ms);
	bool up = was_up(s, passed, m->walked_ms), began;

	if (!m->still)
		s->still = 0;
	else if (s->still < SIT_STILL_MINUTES)
		s->still += passed;
	if (!s->settings.on || !m->clock_set || m->charging || s->still >= SIT_STILL_MINUTES ||
	    !in_period(&s->settings, m->minute)) {
		s->counting = false;
		return 0;
	}
	/* The period may have ended and begun again since the last look, if that was long ago */
	began = !s->counting || minutes_since(s->settings.from_min, m->minute) < passed;
	if (began || up) {
		s->counting = true;
		s->sat = s->told = 0;
		s->rest_ms = 0;
		return 0;
	}
	s->sat += passed;
	if (s->sat - s->told < s->settings.interval_min)
		return 0;
	s->told = s->sat;
	return s->sat;
}
