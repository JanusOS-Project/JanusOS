// SPDX-License-Identifier: GPL-3.0-only
/*
 * Copyright (c) 2026 Troy Mitchell <me@troy-y.org>
 *
 * When JBM's screen goes dark, see rest.h.
 */
#include "jbm/front/rest.h"

#include <stdio.h>
#include <string.h>

/* The view shows what it did: not its battery or its progress, which move by themselves */
static bool same(const struct rest *r, const struct jbm_view *v)
{
	return r->screen == v->screen && r->linked == v->linked && r->started == v->started &&
	       strcmp(r->why, v->why) == 0;
}

bool rest_dark(struct rest *r, const struct jbm_view *v, bool stay, bool touched, uint32_t now_ms,
	       uint32_t limit_ms)
{
	if (!r->begun || !same(r, v) || stay || touched) {
		r->begun = true;
		r->screen = v->screen;
		r->linked = v->linked;
		r->started = v->started;
		snprintf(r->why, sizeof(r->why), "%s", v->why);
		r->dark = false;
		r->since_ms = now_ms;
	} else if (limit_ms != 0 && now_ms - r->since_ms >= limit_ms) {
		r->dark = true;
	}
	return r->dark;
}
