/* SPDX-License-Identifier: GPL-3.0-only */
/*
 * Copyright (c) 2026 Troy Mitchell <me@troy-y.org>
 *
 * What the test's small files in /sys hold, generated from tests/sys/sys/ by the build.
 */
#ifndef TESTS_SYS_EXPECTED_H
#define TESTS_SYS_EXPECTED_H

#include <stddef.h>
#include <stdint.h>

struct expected_file {
	const char *path;
	const uint8_t *data;
	size_t len;
};

extern const struct expected_file expected_files[];
extern const size_t expected_count;

#endif /* TESTS_SYS_EXPECTED_H */
