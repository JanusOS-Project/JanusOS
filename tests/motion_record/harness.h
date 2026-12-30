/* SPDX-License-Identifier: GPL-3.0-only */
/*
 * Copyright (c) 2026 Troy Mitchell <me@troy-y.org>
 *
 * What the files of the recorder's tests share: the chip as a watch in use has it, a sum over all
 * that the recorder must not touch, and pages to write.
 */
#ifndef TESTS_MOTION_RECORD_HARNESS_H
#define TESTS_MOTION_RECORD_HARNESS_H

#include "../common/check.h"
#include "record/window.h"

#include <zephyr/device.h>

#include <stdbool.h>
#include <stdint.h>

/* A page for whoever needs one just now */
extern struct record_page s_page;
extern const struct device *const nand;

void run(const char *name, void (*fn)(void));

/*
 * The chip as another image left it: the user partition formatted and with a few files, the blocks
 * next to the window written to, the window erased. The recorder's protection is up again after it.
 */
void chip_make(void);
/* The user partition without a file system */
void chip_unformat(void);
/* Block of the chip written full with what is no recording */
void chip_fill(uint32_t block);

/* The CRC-32 of every page outside the window, spare bytes too */
uint32_t outside(void);
/* Whether every page of the window is erased */
bool window_is_blank(void);

/* Pages to write, each different, and whether the one written as number n is in the flash */
struct record_page *page_make(uint32_t n);
bool page_there(uint32_t block, uint32_t page, uint32_t n);

/* Say how many failures there were, and end */
FUNC_NORETURN void finish(void);

void test_pack(void);
void test_window(void);
/* Whether the service's tests have not begun, and go on from where the board was reset */
bool service_begins(void);
void test_service(void);

#endif
