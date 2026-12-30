// SPDX-License-Identifier: GPL-3.0-only
/*
 * Copyright (c) 2026 Troy Mitchell <me@troy-y.org>
 *
 * The boot test, on the port's flash: the boot record (test_rec.c), the choice of what to
 * start (test_select.c), where a program goes in the watch's PSRAM (test_place.c), and the word
 * kept across a reset (test_state.c). Each group goes on from the one before.
 */
#include "harness.h"

#include <stdio.h>
#include <stdlib.h>

int failures;

void run(const char *name, void (*fn)(void))
{
	int before = failures;

	fn();
	printf("%s - %s\n", failures == before ? "ok" : "not ok", name);
}

int main(void)
{
	test_rec();
	test_select();
	test_place();
	test_version();
	test_state();
	printf("%d failure(s)\n", failures);
	exit(failures == 0 ? 0 : 1);
}
