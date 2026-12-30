// SPDX-License-Identifier: GPL-3.0-only
/*
 * Copyright (c) 2026 Troy Mitchell <me@troy-y.org>
 *
 * The early operations of the watch's NAND, its own source, over the fake MPI2.
 */
#include "sources.h"
#include "under_test.h"

#include "nand_sf32lb_early.c"

void early_start(void)
{
	s_found = 1;
	s_unlocked = NAND_LOCKED;
	memset(&s_chip, 0, sizeof(s_chip));
	memset(s_page, 0, sizeof(s_page));
}
