// SPDX-License-Identifier: GPL-3.0-only
/*
 * Copyright (c) 2026 Troy Mitchell <me@troy-y.org>
 *
 * What the watch has before JBM's start is counted and this simulator only later or never, for a
 * JBM that ends as soon as it is (CONFIG_JBM_TEST_EARLY_FAULT, CONFIG_JBM_TEST_EARLY_SPIN):
 *
 * The watchdog, which the watch starts first of all (CONFIG_WDT_SF32LB_START_AT_BOOT), and whose
 * driver here starts it from a device's init, which such a start does not get to. Its time runs out
 * twice until the board is reset, the first brings an NMI: 2 s of the board's for the watch's 8.
 * The driver takes it over in a start that gets that far.
 *
 * And osal's handler of a fatal error, which the watch has for its log RAM (logram/crash.c).
 * Zephyr's own, in its place without one, still logs before it resets, and waits for ever for a
 * UART that is not up yet.
 */
#include "osal/zephyr.h"

#include <zephyr/arch/cpu.h>
#include <zephyr/devicetree.h>
#include <zephyr/init.h>
#include <zephyr/sys/util.h>

#define WDOG	    DT_NODELABEL(wdog0)
#define WDOG_LOAD   (DT_REG_ADDR(WDOG) + 0x0)
#define WDOG_CTRL   (DT_REG_ADDR(WDOG) + 0x8)
#define WDOG_INTCLR (DT_REG_ADDR(WDOG) + 0xc)
#define WDOG_LOCK   (DT_REG_ADDR(WDOG) + 0xc00)

#define UNLOCK 0x1acce551u
/* The interrupt, which has it count at all, and the reset */
#define ENABLE (BIT(0) | BIT(1))

static int early(void)
{
	sys_write32(UNLOCK, WDOG_LOCK);
	sys_write32(1, WDOG_INTCLR);
	/* A second */
	sys_write32(DT_PROP_BY_PHANDLE(WDOG, clocks, clock_frequency), WDOG_LOAD);
	sys_write32(ENABLE, WDOG_CTRL);
	osal_zephyr_on_fatal(NULL);
	return 0;
}

SYS_INIT(early, EARLY, 0);
