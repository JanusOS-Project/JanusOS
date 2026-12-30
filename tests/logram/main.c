// SPDX-License-Identifier: GPL-3.0-only
/*
 * Copyright (c) 2026 Troy Mitchell <me@troy-y.org>
 *
 * The exception frame received by a fatal hook can be a handler-stack copy.
 */
#include "../../logram/frames.h"

#include <stdio.h>
#include <stdlib.h>

static int failures;

static void check(bool value)
{
	if (!value)
		++failures;
}

int main(void)
{
	struct arch_esf copy = { 0 };
	_callee_saved_t saved = { .psp = 0x2040 };
	uint32_t status[4];

	check(crash_thread_frame(&copy) == 0);
	copy.extra_info.exc_return = EXC_RETURN_SPSEL;
	check(crash_thread_frame(&copy) == 0);
	copy.extra_info.callee = &saved;
	check(crash_thread_frame(&copy) == saved.psp);
	copy.extra_info.exc_return = 0;
	check(crash_thread_frame(&copy) == 0);
	copy.extra_info.cfsr = 1;
	copy.extra_info.hfsr = 2;
	copy.extra_info.mmfar = 3;
	copy.extra_info.bfar = 4;
	crash_fault_status(status, &copy);
	for (size_t i = 0; i < ARRAY_SIZE(status); ++i)
		check(status[i] == i + 1);

	check(crash_stack_length(0x2000, 128, saved.psp, 128) == 64);
	check(crash_stack_length(0x2000, 128, 0x2000, 32) == 32);
	check(!crash_stack_length(0x2000, 128, 0x1fff, 32));
	check(!crash_stack_length(0x2000, 128, 0x2080, 32));
	check(!crash_stack_length(UINTPTR_MAX - 32, 64, UINTPTR_MAX - 8, 32));
	printf("%d failure(s)\n", failures);
	exit(failures != 0);
}
