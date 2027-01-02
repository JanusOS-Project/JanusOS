/* SPDX-License-Identifier: GPL-3.0-only */
/*
 * Copyright (c) 2026 Troy Mitchell <me@troy-y.org>
 *
 * The cases of the pulse module, for main.c on QEMU and tests/scripts/test_pulse.py on the host.
 */
#ifndef TESTS_PULSE_TEST_H
#define TESTS_PULSE_TEST_H

/* All of them. Whoever calls it has test_failures (tests/common/check.h) */
void test_pulse(void);

#endif
