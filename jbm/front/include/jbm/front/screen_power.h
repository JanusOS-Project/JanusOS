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
 * @brief Make the lock that the calls below set the current under, before the first of them, while
 * there is one thread only. Without the memory for it they go on without a lock.
 */
void screen_power_init(void);

/**
 * @brief The charger's current for the screen: 8 mA while it is on, 96 mA while it is off or did
 * not come up. From any thread; it waits for the bus.
 *
 * @param on Whether the screen is on.
 */
void power_screen(bool on);

/**
 * @brief The charger's current set again for the screen as power_screen() was last told of it:
 * after the charger's setup, which leaves 8 mA. From any thread, while another calls
 * power_screen() too: whichever comes last, the current fits the screen. It waits for the bus.
 */
void power_screen_again(void);

/**
 * @brief Whether the screen came up, as power_screen() was last told. It does not wait for the bus.
 *
 * @return true if it did.
 */
bool screen_power_on(void);

#endif /* JBM_FRONT_SCREEN_POWER_H */
