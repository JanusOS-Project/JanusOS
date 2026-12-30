/* SPDX-License-Identifier: GPL-3.0-only */
/*
 * Copyright (c) 2026 Troy Mitchell <me@troy-y.org>
 */

/**
 * @file
 * @brief What a destination needs of the connected phone: whether it has to wait for it, and the
 *        page that tells the user why (docs/architecture/phone-features.md).
 *
 * It follows "phone/features" and nothing else. Who is in front and what is in a page's box is
 * navigation's. On the gui thread.
 */
#ifndef WM_NEED_H
#define WM_NEED_H

#include "apps/apps.h"
#include "lvgl.h"

#include <stdbool.h>

/** The page in the box of a destination that waits. */
#define NEED_XML "S:system/need.xml"

/** @brief Follow the topic; once, before the first destination is opened. */
void need_start(void);

/**
 * @brief Tell whether a destination has to wait for the phone.
 *
 * @param app     The destination.
 * @param running It runs: a phone that is gone for less than 10 s does not count then.
 * @return False if it needs nothing, or if what it needs is ready.
 */
bool need_waits(const struct apps_desc *app, bool running);

/**
 * @brief Give the page the destination's title and its line.
 *
 * @param view What was built from #NEED_XML.
 * @param app  The destination that waits.
 * @retval 0  Done. need_show() keeps the line up to date.
 * @retval -1 The page does not have what is needed for it, or out of memory.
 */
int need_fill(lv_obj_t *view, const struct apps_desc *app);

/**
 * @brief Show the line for the phone as it is now.
 *
 * @param view What need_fill() has filled in.
 * @param app  The same destination.
 */
void need_show(lv_obj_t *view, const struct apps_desc *app);

#endif /* WM_NEED_H */
