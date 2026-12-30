// SPDX-License-Identifier: GPL-3.0-only
/*
 * Copyright (c) 2026 Troy Mitchell <me@troy-y.org>
 *
 * Two applications that are unavailable, spare0 and spare1: the launcher shows them dimmed, one
 * by a symbol and one by its letter, and nothing opens them. With them its grid is too large to be
 * seen whole and can be panned, which that of the firmware's own few icons cannot.
 */
#include "apps/apps.h"

#include <stddef.h>

/* Never called */
static void run(void *arg)
{
	(void)arg;
}

#define SPARE(n, glyph)                                      \
	static const struct apps_page spare##n##_pages[] = { \
		{ "main", "S:apps/spare" #n "/main.xml" },   \
	};                                                   \
	const struct apps_desc spare##n##_desc = {           \
		.name = "spare" #n,                          \
		.title = "Spare " #n,                        \
		.icon = glyph,                               \
		.flags = APP_NO_ROOT | APP_UNAVAILABLE,      \
		.pages = spare##n##_pages,                   \
		.npages = DC_ARRAY_SIZE(spare##n##_pages),   \
		.entry = run,                                \
	}

SPARE(0, "music");
SPARE(1, NULL);
