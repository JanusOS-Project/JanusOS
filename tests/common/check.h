/* SPDX-License-Identifier: GPL-3.0-only */
/*
 * Copyright (c) 2026 Troy Mitchell <me@troy-y.org>
 *
 * The checks of a test suite, which go on after a failure and count it. A suite adds check.c to
 * its sources and defines test_failures.
 */
#ifndef TESTS_COMMON_CHECK_H
#define TESTS_COMMON_CHECK_H

#include <stdio.h>
#include <string.h>

extern int test_failures;

/*
 * s for the console, which twister reads as ASCII and fails on any other byte: each byte
 * outside printable ASCII as \xHH. In one of four buffers in turn, cut at 200 bytes.
 */
const char *test_ascii(const char *s);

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

/* a and b equal, neither of them NULL: a NULL on either side fails, printed as "(null)" */
#define CHECK_STR(a, b)                                                                         \
	do {                                                                                    \
		const char *a_ = (a), *b_ = (b);                                                \
		if (!a_ || !b_ || strcmp(a_, b_) != 0) {                                        \
			printf("  FAIL %s:%d: %s == \"%s\" (\"%s\")\n", __FILE__, __LINE__, #a, \
			       b_ ? test_ascii(b_) : "(null)", a_ ? test_ascii(a_) : "(null)"); \
			test_failures++;                                                        \
		}                                                                               \
	} while (0)

#endif /* TESTS_COMMON_CHECK_H */
