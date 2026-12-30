// SPDX-License-Identifier: GPL-3.0-only
/*
 * Copyright (c) 2026 Troy Mitchell <me@troy-y.org>
 *
 * An LVGL assertion in a test, see lvgl/test_lv_assert.h: LVGL has logged the expression; this
 * says where it is, and ends the run as failed, without the test's own count of failures.
 */
#include "test_lv_assert.h"

#include <stdio.h>
#include <stdlib.h>

void test_lv_assert(const char *file, int line)
{
	printf("  FAIL LVGL assertion at %s:%d\n", file, line);
	printf("ended by an LVGL assertion\n");
	exit(1);
}
