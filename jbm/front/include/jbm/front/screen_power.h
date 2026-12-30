/* SPDX-License-Identifier: GPL-3.0-only */
/*
 * Copyright (c) 2026 Troy Mitchell <me@troy-y.org>
 */

/**
 * @file
 * @brief The charger's current as the screen goes on and off: little while it is on, which warms
 * the watch too.
 */
#ifndef JBM_FRONT_SCREEN_POWER_H
#define JBM_FRONT_SCREEN_POWER_H

#include <stdbool.h>

/**
 * @brief The charger's current for the screen: 8 mA while it is on, 96 mA while it is off or did
 * not come up.
 *
 * @param on Whether the screen is on.
 */
void power_screen(bool on);

/**
 * @brief Whether the screen came up, as power_screen() was last told.
 *
 * @return true if it did.
 */
bool screen_power_on(void);

#endif /* JBM_FRONT_SCREEN_POWER_H */
