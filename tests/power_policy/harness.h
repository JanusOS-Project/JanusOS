/* SPDX-License-Identifier: GPL-3.0-only */
/*
 * Copyright (c) 2026 Troy Mitchell <me@troy-y.org>
 *
 * Share test results without exposing kernel headers to policy code.
 */

#ifndef TESTS_POWER_POLICY_HARNESS_H
#define TESTS_POWER_POLICY_HARNESS_H

#include <stdbool.h>

void power_check(bool ok, const char *file, int line);
void test_power_rules(void);

#define CHECK(x) power_check((x), __FILE__, __LINE__)

#endif
