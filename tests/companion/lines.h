/* SPDX-License-Identifier: GPL-3.0-only */
/*
 * Copyright (c) 2026 Troy Mitchell <me@troy-y.org>
 *
 * A second protocol, for the tests only: it shows that one is a table of functions on the host and
 * the features, and nothing else. Text in lines, one packet a line or part of one:
 *
 *	time MS OFFSET [ZONE]	-> time CORRECTION_MS known|offset, or error
 *	battery on|off		-> battery PERCENT CHARGE, at once and at every change
 *	steps			-> steps STEPS GOAL
 *
 * It has no version, no credit and no ring. The last line of the watch is "bye".
 */
#ifndef TESTS_COMPANION_LINES_H
#define TESTS_COMPANION_LINES_H

#include "companion/protocol.h"

extern const struct companion_protocol companion_lines;

#endif /* TESTS_COMPANION_LINES_H */
