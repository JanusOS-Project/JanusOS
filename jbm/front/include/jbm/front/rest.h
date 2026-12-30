/* SPDX-License-Identifier: GPL-3.0-only */
/*
 * Copyright (c) 2026 Troy Mitchell <me@troy-y.org>
 */

/**
 * @file
 * @brief When JBM's screen goes dark: it is an OLED, which wears where it shows the same for long,
 * and JBM may wait for the web page, or in its menu, for as long as nobody comes.
 */
#ifndef JBM_FRONT_REST_H
#define JBM_FRONT_REST_H

#include "jbm/session/view.h"

#include <stdbool.h>
#include <stdint.h>

/** What the screen has shown, and since when; all zero to begin with. */
struct rest {
	bool begun, dark;
	uint32_t since_ms;
	enum jbm_screen screen;
	bool linked, started;
	char why[sizeof(((struct jbm_view *)0)->why)];
};

/**
 * @brief Whether the screen is dark now: the same shown for limit_ms with nobody at the watch,
 * until something else is to be shown or somebody is. The battery and a job's progress are nothing
 * else.
 *
 * @param r        What it has shown, kept between the calls.
 * @param v        What it is to show.
 * @param stay     Whether it stays lit all the same: a dark watch looks turned off, and this one
 *                 must not be.
 * @param touched  Whether a key, the crown or the panel was touched since the last call.
 * @param now_ms   The time.
 * @param limit_ms How long it stays lit; 0 for ever.
 *
 * @return true if it is dark.
 */
bool rest_dark(struct rest *r, const struct jbm_view *v, bool stay, bool touched, uint32_t now_ms,
	       uint32_t limit_ms);

#endif /* JBM_FRONT_REST_H */
