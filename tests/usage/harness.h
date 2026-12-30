/* SPDX-License-Identifier: GPL-3.0-only */
/*
 * Copyright (c) 2026 Troy Mitchell <me@troy-y.org>
 *
 * What the power diary's tests share: an empty diary, a clock and threads the test moves, and
 * the report's answers read by column.
 */
#ifndef TESTS_USAGE_HARNESS_H
#define TESTS_USAGE_HARNESS_H

#include "../common/check.h"
#include "osal/thread.h"
#include "trace/power.h"
#include "trace/usage.h"
#include "usage_core.h"

#include <errno.h>

/* 2026-12-23 10:00 UTC */
#define TEN  1798020000U
#define HOUR 3600U

/* Uptime in ms, UTC as the watch started, and the zone it tells */
extern uint64_t up;
extern uint32_t boot_utc;
extern int zone_min;

/* The threads there are; the one called "idle" is the idle thread */
extern struct osal_thread_use threads[64];
extern unsigned thread_count;
void set_thread(unsigned i, const char *name, uint64_t cycles);

/* An empty diary on a watch that starts at boot_utc, its earlier sessions back or not */
void fresh(uint32_t utc, bool restored);
void pass(uint32_t ms);
/* The time service's minute, whatever the second */
void tell_clock(void);
/* That many minutes, each told as it begins */
void minutes(unsigned n);

/* Ask the report; the answer, or "error N" */
extern char answer[8192];
const char *ask(const char *format, ...) __attribute__((format(printf, 1, 2)));
/* Rows of the last answer after its header, and a field of one; -1 and "" without it */
unsigned rows(void);
long long cell(unsigned row, const char *column);
const char *cell_text(unsigned row, const char *column);
/* The value of a key of the last answer to "usage" */
const char *value(const char *key);
/* A name's id, -1 without one; it asks */
int id_of(const char *kind, const char *name);

void test_count(void);
void test_store(void);
void test_report(void);

#endif /* TESTS_USAGE_HARNESS_H */
