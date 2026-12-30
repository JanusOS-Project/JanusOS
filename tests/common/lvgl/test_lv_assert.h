/* SPDX-License-Identifier: GPL-3.0-only */
/*
 * Copyright (c) 2026 Troy Mitchell <me@troy-y.org>
 *
 * LVGL's custom assertion hook makes failures visible to the test runner.
 */
#ifndef TESTS_COMMON_LVGL_TEST_LV_ASSERT_H
#define TESTS_COMMON_LVGL_TEST_LV_ASSERT_H

void test_lv_assert(const char *file, int line);

/* A statement of its own, semicolon and all: LVGL's macros put it in as it is */
#undef LV_ASSERT_HANDLER
#define LV_ASSERT_HANDLER test_lv_assert(__FILE__, __LINE__);

#endif /* TESTS_COMMON_LVGL_TEST_LV_ASSERT_H */
