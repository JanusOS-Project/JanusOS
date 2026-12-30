/* SPDX-License-Identifier: GPL-3.0-only */
/*
 * Copyright (c) 2026 Troy Mitchell <me@troy-y.org>
 *
 * The confirmation's backend, in zephyr/confirm_hw.c: the board's partitions and devicetree.
 */
#ifndef SERVICES_CONFIRM_CONFIRM_HW_H
#define SERVICES_CONFIRM_CONFIRM_HW_H

#include <stdbool.h>
#include <stddef.h>

/*
 * Whether the first len bytes of the table at 0x0 are erased, every byte 0xff: no table ever
 * written
 */
bool confirm_hw_table_erased(size_t len);

/* Erase the crash record and the log whole: 0, or a negative errno */
int confirm_hw_sys_erase(void);

/* Whether the board has a boot state (the devicetree's boot_state): -ENODEV then is a fault */
bool confirm_hw_has_boot_state(void);

#endif /* SERVICES_CONFIRM_CONFIRM_HW_H */
