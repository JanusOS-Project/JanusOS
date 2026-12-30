/* SPDX-License-Identifier: GPL-3.0-only */
/*
 * Copyright (c) 2026 Troy Mitchell <me@troy-y.org>
 *
 * What a replay of recorded movement gives, as rows of text: inside services/health only, and in
 * the host's build of it (docs/architecture/motion-recording.md).
 */
#ifndef JANUS_HEALTH_REPLAY_H
#define JANUS_HEALTH_REPLAY_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

/* Rows an answer has at most: all of them fit one of the link's */
#define REPLAY_PAGE 64U

/* Called once, before the collector starts. The commands are there from then on. */
void replay_start(void);

/* Forget the rows */
void replay_forget(void);

/* The number of the oldest row left, and the one after the newest */
void replay_range(uint32_t *first, uint32_t *end);

/*
 * The rows from number n on as CSV, as many as an answer has, below the names of the columns.
 * Returns the bytes without the NUL; -ERANGE for a row that is gone or a number past the end,
 * -ENOSPC for a buffer without room.
 */
int replay_rows(uint32_t n, char *out, size_t size);

/* ---- the backend, zephyr/replay.c or the host's */

/* Add the commands */
void replay_hw_start(void);

/* Whether the last sample the collector read is of a recording, and its position there */
bool replay_hw_last(uint32_t *at);

#endif
