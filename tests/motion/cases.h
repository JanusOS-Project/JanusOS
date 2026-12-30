/* SPDX-License-Identifier: GPL-3.0-only */
/*
 * Copyright (c) 2026 Troy Mitchell <me@troy-y.org>
 *
 * The cases of this suite outside main.c.
 */
#ifndef JANUS_TESTS_MOTION_CASES_H
#define JANUS_TESTS_MOTION_CASES_H

/* What counts as a step (test_steps.c) */
void test_steps(void);

/* Turns of the wrist, made up from how an arm moves (test_raise.c) */
void test_raise(void);
/* The same through motion_consume(). They need a running data center */
void test_raise_batches(void);
void test_raise_worn(void);
void test_turn_events(void);
void test_back_events(void);

#endif
