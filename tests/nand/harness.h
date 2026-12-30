/* SPDX-License-Identifier: GPL-3.0-only */
/*
 * Copyright (c) 2026 Troy Mitchell <me@troy-y.org>
 *
 * What the files of the NAND test share: the checks, and the groups main.c runs.
 */
#ifndef TESTS_NAND_HARNESS_H
#define TESTS_NAND_HARNESS_H

#include <zephyr/device.h>

#include <stdio.h>

#define PAGE  2048
#define SPARE 128
#define PAGES 64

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
		long long _a = (long long)(a), _b = (long long)(b);                               \
		if (_a != _b) {                                                                   \
			printf("  FAIL %s:%d: %s == %s (%lld != %lld)\n", __FILE__, __LINE__, #a, \
			       #b, _a, _b);                                                       \
			test_failures++;                                                          \
		}                                                                                 \
	} while (0)

/* Run fn, and print how it went under name */
void run(const char *name, void (*fn)(void));

/* The early operations, from PRE_KERNEL_1 on (test_early.c) */
void test_early(const struct device *nand);

/* The chips the watch's driver does not know, as the fake NAND plays them (test_unlisted.c) */
void test_unlisted(const struct device *nand);

/* /user to the end of the flash device, whatever the chip's size (test_user.c) */
void test_user(const struct device *nand, const struct device *flash);

/* sifli_bbm's swaps, on a chip erased as the board started (test_bbm.c) */
void test_bbm(const struct device *nand, const struct device *flash);

/* A chip with no table of sifli_bbm's, and none to be made on it (test_no_table.c) */
void test_no_table(const struct device *nand, const struct device *flash);

#endif /* TESTS_NAND_HARNESS_H */
