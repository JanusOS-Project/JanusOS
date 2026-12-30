/* SPDX-License-Identifier: GPL-3.0-only */
/*
 * Copyright (c) 2026 Troy Mitchell <me@troy-y.org>
 *
 * What the text tests share: the checks, and the subjects templates name, which the tests
 * register and set themselves.
 */
#ifndef TESTS_TEXT_HARNESS_H
#define TESTS_TEXT_HARNESS_H

#include "../common/check.h"
#include "lvgl.h"

/*
 * Values for templates, registered for every page: t.num, t.str, t.wday; and the names the
 * filters and the system's entries use, time/clock.epoch, .hour, .minute, and
 * settings/locale.hour12
 */
extern lv_subject_t *s_num, *s_str, *s_wday, *s_epoch, *s_hour, *s_minute, *s_hour12;

/* src filled in with the data there is now; the buffer is reused by the next call */
const char *render(const char *src);

void test_format(void);
void test_lang(void);
void test_tpl(void);
void test_filters(void);
void test_packs(void);
void test_break(void);
void test_emoji(void);

#endif /* TESTS_TEXT_HARNESS_H */
