/* SPDX-License-Identifier: GPL-3.0-only */
/*
 * Copyright (c) 2026 Troy Mitchell <me@troy-y.org>
 *
 * The time of a score, the arguments of haptics/score (datacenter/topics/haptics.h): whether they
 * can be played, and which pulse comes next. Arithmetic only: no clock, no timer and no motor,
 * which are haptics.c's.
 *
 * The pulses of all rounds are numbered through from 0, count of them to a round. A time is the
 * uptime modulo 2^32, and a score begins up to 2^31 ms before or after now.
 */
#ifndef SERVICES_HAPTICS_SCORE_H
#define SERVICES_HAPTICS_SCORE_H

#include "datacenter/topics/haptics.h"

#include <stdbool.h>
#include <stdint.h>

/* How late a pulse may still begin, in ms: later than this it would be felt as a wrong one */
#define SCORE_LATE_MS 40

/* A pulse that is due now or later */
struct score_pulse {
	/* Its number: what is asked for next comes after it */
	uint32_t number;
	/* How long until it is due, in ms: 0 if it is now, or was up to SCORE_LATE_MS ago */
	uint32_t wait_ms;
	/* How long the motor runs, in ms */
	uint32_t on_ms;
};

/*
 * Whether s, which has pulses, keeps to its ranges, its pulses in order, none beginning before the
 * one ahead of it is over and none reaching past the round; a pulse lasts at most most_on_ms.
 */
bool score_valid(const struct dc_haptics_score *s, uint32_t most_on_ms);

/*
 * The first pulse of a valid s from number first on that is not too late at now: false if there is
 * none, and the score is over. The time this takes does not grow with the rounds that are past.
 */
bool score_next(const struct dc_haptics_score *s, uint32_t first, uint32_t now,
		struct score_pulse *p);

#endif /* SERVICES_HAPTICS_SCORE_H */
