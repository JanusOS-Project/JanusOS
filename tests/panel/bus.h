/* SPDX-License-Identifier: GPL-3.0-only */
/*
 * Copyright (c) 2026 Troy Mitchell <me@troy-y.org>
 *
 * What the simulated bus was sent, for a test that wants more than the picture.
 */
#ifndef TESTS_PANEL_BUS_H
#define TESTS_PANEL_BUS_H

#include <zephyr/device.h>
#include <zephyr/drivers/mspi.h>

#include <stddef.h>
#include <stdint.h>

#define BUS_LOG 128

struct bus_sent {
	uint32_t at; /* k_uptime_get_32() */
	uint16_t device; /* by its reg */
	uint8_t op;
	uint32_t addr;
	uint32_t len;
	uint8_t data[4]; /* the first bytes of a write */
	uint32_t unknown; /* as the display goes on: pixels nobody has written yet */
	struct mspi_dev_cfg settings;
};

/* The first transfers, of all devices, since bus_count was set to 0 */
extern struct bus_sent bus_log[BUS_LOG];
extern size_t bus_count;
/* The transfer that fails, counted from 1; 0 for none */
extern int bus_fail_in;
extern int failures;

/* LVGL's timers for long enough to draw and send a frame */
void run_gui(void);

/* sh8603.c: what its panels answer a read */
uint8_t sh8603_answer(uint16_t device, uint8_t reg);
/* Before the panel's first start, after the tests all panels have, and after LVGL's */
void sh8603_watch(void);
void sh8603_test(const struct device *dev);
void sh8603_test_rounding(void);

#endif
