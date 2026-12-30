/* SPDX-License-Identifier: GPL-3.0-only */
/*
 * Copyright (c) 2026 Troy Mitchell <me@troy-y.org>
 */

/**
 * @file
 * @brief The watch's power as JBM starts and ends (power.c); the rule on it and restarting are the
 * guard's (jbm/guard/battery.h, jbm/guard/restart.h). The charger is the devicetree's charger0;
 * powering off is Zephyr's sys_poweroff(), which the board wakes from by the pins it gives (the
 * crown's, the charger's interrupt), restarting its sys_reboot(), and what turned the watch on
 * Zephyr's hwinfo.
 */
#ifndef JBM_START_POWER_H
#define JBM_START_POWER_H

#include <zephyr/toolchain.h>

#include <stdbool.h>
#include <stdint.h>

/** What turned the watch on, as power_on_check() tells it. */
enum power_start {
	/* The power coming on, or a reset the board does not tell from it */
	POWER_START_POWER,
	/* A restart, or the watchdog's reset */
	POWER_START_RESET,
	/* After a power-off: the crown, held long enough */
	POWER_START_CROWN,
	/* After a power-off: the charger, plugged in */
	POWER_START_CHARGER,
};

/**
 * @brief First thing as JBM starts: what turned the watch on, from hwinfo's cause, read before the
 * log RAM's start clears it. If that is not to keep it on (the crown let go too soon, the charger's
 * interrupt with no charger), power it off again, without returning, if may_power_off() says so;
 * else on all the same, as by the power coming on.
 *
 * @param cause         hwinfo's reset cause.
 * @param may_power_off Whether the watch may be powered off now.
 *
 * @return What turned it on, when it stays on.
 */
enum power_start power_on_check(uint32_t cause, bool (*may_power_off)(void));

/**
 * @brief Power the watch off, the screen dark first and the crown let go, which would turn it on
 * again; the next time it is turned on, JBM starts again. Built with CONFIG_JBM_TEST_NO_POWER_OFF,
 * restart it instead.
 */
FUNC_NORETURN void power_turn_off(void);

/**
 * @brief Run the motor once, for CONFIG_JBM_VIBRATE_MS, without waiting for it: not at all if that
 * is 0, or without a motor. From any thread.
 */
void power_vibrate(void);

#endif /* JBM_START_POWER_H */
