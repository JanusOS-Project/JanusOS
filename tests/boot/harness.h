/* SPDX-License-Identifier: GPL-3.0-only */
/*
 * Copyright (c) 2026 Troy Mitchell <me@troy-y.org>
 *
 * What the files of the boot test share: the checks, and the groups main.c runs.
 */
#ifndef TESTS_BOOT_HARNESS_H
#define TESTS_BOOT_HARNESS_H

#include <stdio.h>

extern int failures;

#define CHECK_EQ(a, b)                                                                            \
	do {                                                                                      \
		long long a_ = (long long)(a), b_ = (long long)(b);                               \
		if (a_ != b_) {                                                                   \
			printf("  FAIL %s:%d: %s == %s (%lld != %lld)\n", __FILE__, __LINE__, #a, \
			       #b, a_, b_);                                                       \
			failures++;                                                               \
		}                                                                                 \
	} while (0)

void run(const char *name, void (*fn)(void));

/*
 * The boot record, version 1 (test_rec.c), the choice of what to start (test_select.c), and
 * where a program goes in the watch's PSRAM (test_place.c)
 */
void test_rec(void);
void test_select(void);
void test_place(void);
/* A program's version as its bytes carry it (test_version.c) */
void test_version(void);
/* The word JBM and JanusOS keep across a reset (test_state.c) */
void test_state(void);

#endif /* TESTS_BOOT_HARNESS_H */
