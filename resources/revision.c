// SPDX-License-Identifier: GPL-3.0-only
/*
 * Copyright (c) 2026 Troy Mitchell <me@troy-y.org>
 *
 * The revision of the resources, one number for all: whatever was made from any of them is made
 * again when it changes.
 */
#include "resources/path.h"

#include <stdatomic.h>

static atomic_uint revision;

unsigned int resource_revision(void)
{
	return atomic_load(&revision);
}

void resource_changed(void)
{
	atomic_fetch_add(&revision, 1);
}
