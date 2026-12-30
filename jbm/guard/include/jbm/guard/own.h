/* SPDX-License-Identifier: GPL-3.0-only */
/*
 * Copyright (c) 2026 Troy Mitchell <me@troy-y.org>
 */

/**
 * @file
 * @brief The JBM that runs, as the CPU sees it, for JBM's layers above the guard, which do not see
 * Zephyr: on the watch where the boot loader copied it, at the bottom of the PSRAM
 * (CONFIG_FLASH_BASE_ADDRESS); on a simulator, where nothing was copied, not there to compare, but
 * with CONFIG_JBM_TEST_WHOLE, whose slot holds the program that runs.
 */
#ifndef JBM_GUARD_OWN_H
#define JBM_GUARD_OWN_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

/**
 * @brief Its length as linked, 0 on a simulator without its bytes in a slot.
 *
 * @return The bytes.
 */
size_t own_size(void);

/**
 * @brief Whether it is the program of the slot at off in the flash. From PRE_KERNEL_1 on.
 *
 * On the watch by its own first len bytes, wherever it was started from. A simulator's bytes are
 * those where its retained memory says the host started it from (jbm/boards/mps2_chain.overlay), so
 * that a copy of them is its slot too, as on the watch; where nothing says it, it is taken for the
 * program of whichever slot is asked about.
 *
 * @param off Where the slot is in the flash.
 * @param len How long the slot's program is.
 * @param crc The CRC-32 of it (bytes.h).
 *
 * @return true if it is.
 */
bool own_is_at(uint32_t off, size_t len, uint32_t crc);

#endif /* JBM_GUARD_OWN_H */
