// SPDX-License-Identifier: GPL-3.0-only
/*
 * Copyright (c) 2026 Troy Mitchell <me@troy-y.org>
 *
 * The applications given out with the firmware, in launcher order: none yet. A test firmware has
 * tests/apps/builtin.c in place of this file (tests/Kconfig, JANUS_TEST_APPS).
 */
#include "apps/apps.h"

/* NULL after the last one: C has no empty array */
const struct apps_desc *const apps_builtin[] = {
	NULL,
};

const size_t apps_builtin_count = DC_ARRAY_SIZE(apps_builtin) - 1;
