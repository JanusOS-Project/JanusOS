// SPDX-License-Identifier: GPL-3.0-only
/*
 * Copyright (c) 2026 Troy Mitchell <me@troy-y.org>
 *
 * The applications of a test firmware, in launcher order, in place of apps/builtin.c.
 */
#include "apps/apps.h"

extern const struct apps_desc hello0_desc, hello1_desc, hello2_desc, hello3_desc;
extern const struct apps_desc spare0_desc, spare1_desc;

const struct apps_desc *const apps_builtin[] = {
	&hello0_desc, &hello1_desc, &hello2_desc, &hello3_desc, &spare0_desc, &spare1_desc,
};

const size_t apps_builtin_count = DC_ARRAY_SIZE(apps_builtin);
