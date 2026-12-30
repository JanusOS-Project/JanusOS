/* SPDX-License-Identifier: GPL-3.0-only */
/*
 * Copyright (c) 2026 Troy Mitchell <me@troy-y.org>
 *
 * The one place the watch has for a question to its user, "is the number the same?": a phone's
 * pairing (pairing.c) and a client of the serial service (client.c) take it in turns, and after
 * each the user has a moment to see how it went. From any thread.
 */

#ifndef JANUS_LINK_QUESTION_H
#define JANUS_LINK_QUESTION_H

#include <stdbool.h>
#include <stdint.h>

/* Between two questions, whoever asks: LINK_PAIRING_REST_MS */
#define QUESTION_REST_MS 3000

enum question {
	QUESTION_NONE,
	QUESTION_PAIRING,
	QUESTION_CLIENT,
};

/* Take the place for ms at most, as far as is known now. False if it is not free */
bool question_take(enum question who, uint32_t ms);
/* Give it back, if it is who's */
void question_end(enum question who);
/* Whether somebody has it */
bool question_open(void);
/* The ms until it is free, as far as is known now: 0 if it is, never 0 if it is not */
uint32_t question_wait(void);

#endif
