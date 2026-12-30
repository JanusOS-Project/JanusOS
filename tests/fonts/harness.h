/* SPDX-License-Identifier: GPL-3.0-only */
/*
 * Copyright (c) 2026 Troy Mitchell <me@troy-y.org>
 *
 * What the font catalog tests share: the checks, a counting allocator that can fail on purpose,
 * and the checks of a resolved list.
 */
#ifndef TESTS_FONTS_HARNESS_H
#define TESTS_FONTS_HARNESS_H

#include "../common/check.h"
#include "fonts/fonts.h"

/*
 * The allocator every catalog is built with: it counts blocks, and with test_fail_at >= 0 fails
 * the call of that number (from 0) after test_alloc_reset().
 */
extern const struct fonts_memory test_mem;
extern int test_fail_at;
void test_alloc_reset(void);
/* Blocks allocated and not freed, and allocation calls, since test_alloc_reset() */
int test_alloc_live(void);
int test_alloc_calls(void);

/*
 * Whether result is the list of the paths given, each at size, in order; a mismatch prints the
 * list with where it was checked.
 */
#define CHECK_LIST(result, size, ...) \
	check_list(__FILE__, __LINE__, (result), (size), (const char *const[]){ __VA_ARGS__, NULL })
void check_list(const char *file, int line, const struct fonts_result *r, unsigned int size,
		const char *const *paths);

void test_catalog(void);
void test_reader(void);
void test_system(void);

#endif /* TESTS_FONTS_HARNESS_H */
