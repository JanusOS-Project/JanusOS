/* SPDX-License-Identifier: GPL-3.0-only */
/*
 * Copyright (c) 2026 Troy Mitchell <me@troy-y.org>
 *
 * What the files of the face tests share: the checks, and one function per group.
 */
#ifndef TESTS_FACE_HARNESS_H
#define TESTS_FACE_HARNESS_H

#include "osal/osal.h"

#include <stdio.h>
#include <string.h>

#define RUNNER_PRIO 16
#define STACK_SIZE  (16 * 1024)

extern int test_failures;

#define CHECK(cond)                                                              \
	do {                                                                     \
		if (!(cond)) {                                                   \
			printf("  FAIL %s:%d: %s\n", __FILE__, __LINE__, #cond); \
			test_failures++;                                         \
		}                                                                \
	} while (0)

#define CHECK_EQ(a, b)                                                                            \
	do {                                                                                      \
		long long a_ = (long long)(a), b_ = (long long)(b);                               \
		if (a_ != b_) {                                                                   \
			printf("  FAIL %s:%d: %s == %s (%lld != %lld)\n", __FILE__, __LINE__, #a, \
			       #b, a_, b_);                                                       \
			test_failures++;                                                          \
		}                                                                                 \
	} while (0)

#define CHECK_STR(a, b)                                                                            \
	do {                                                                                       \
		const char *a_ = (a), *b_ = (b);                                                   \
		if (strcmp(a_, b_) != 0) {                                                         \
			printf("  FAIL %s:%d: %s is \"%s\", not \"%s\"\n", __FILE__, __LINE__, #a, \
			       a_, b_);                                                            \
			test_failures++;                                                           \
		}                                                                                  \
	} while (0)

void test_face(void);
void test_stored(void);

#endif /* TESTS_FACE_HARNESS_H */
