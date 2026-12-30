/* SPDX-License-Identifier: GPL-3.0-only */
/*
 * Copyright (c) 2026 Troy Mitchell <me@troy-y.org>
 */

/**
 * @file
 * @brief JBM's rule on power: every write to the flash, and a backup too, is begun only on the
 * charger, with the battery at CONFIG_JBM_BATTERY_MIN: installing JanusOS, again too, JBM's own
 * update, JanusOS's update, taking the watch over, restoring the original table and backing the
 * flash up. Once begun it goes on to its end, the charger unplugged or not.
 *
 * The battery is the devicetree's fuel-gauge0, the charger its charger0.
 */
#ifndef JBM_GUARD_BATTERY_H
#define JBM_GUARD_BATTERY_H

#include <stdbool.h>

/**
 * @brief Whether such a task may begin now; *pct and *plugged as read, -1 and false if the battery
 * cannot be read, which is a no.
 *
 * @param pct     Set to the charge in percent, -1 if it cannot be read.
 * @param plugged Set to whether the charger is plugged in.
 *
 * @return true if the task may begin.
 */
bool power_ok(int *pct, bool *plugged);

/**
 * @brief The battery's charge in percent, and whether the charger is plugged in, charging or full,
 * as the charger says, not if it cannot say: 0, or a negative errno.
 *
 * @param pct     Set to the charge in percent.
 * @param plugged Set to whether the charger is plugged in, charging or full.
 *
 * @return 0, or a negative errno.
 */
int power_battery(int *pct, bool *plugged);

/**
 * @brief Whether the charger is there and says it is plugged in.
 *
 * @return true if it is.
 */
bool power_charger_online(void);

/**
 * @brief Set the charger's current, in mA: 0, or a negative errno.
 *
 * @param ma The current, in mA.
 *
 * @return 0, or a negative errno.
 */
int power_charge_ma(unsigned int ma);

#endif /* JBM_GUARD_BATTERY_H */
