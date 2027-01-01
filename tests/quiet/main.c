// SPDX-License-Identifier: GPL-3.0-only
/*
 * Copyright (c) 2026 Troy Mitchell <me@troy-y.org>
 *
 * Do Not Disturb's rules: a table of stories whose end is known, and random ones that a second
 * implementation has to tell the same way.
 */
#include "replay.h"

#include <stdio.h>
#include <stdlib.h>

int test_failures;

int main(void)
{
	test_table();
	test_random();
	printf("%d failure(s)\n", test_failures);
	exit(test_failures == 0 ? 0 : 1);
}
