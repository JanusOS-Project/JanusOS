/* SPDX-License-Identifier: GPL-3.0-only */
/*
 * Copyright (c) 2026 Troy Mitchell <me@troy-y.org>
 */

/**
 * @file
 * @brief JBM's own two slots, and the backup table that runs one of them. The table at 0x0, which
 * nothing writes, runs slot A for good (ftab_main_known()): slot A is what the watch starts
 * whenever the boot loader does not take the backup. So on a watch taken over the backup is
 * written in one place, slots_run(), and never while slot A does not hold a whole JBM, by the boot
 * record and read back.
 */
#ifndef JBM_GUARD_SLOTS_H
#define JBM_GUARD_SLOTS_H

#include "jbm/guard/region.h"

#include "boot/ftab.h"
#include "boot/record.h"

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

/**
 * @brief A slot's region.
 *
 * @param slot The slot.
 *
 * @return REGION_JBM_A or REGION_JBM_B.
 */
enum region slots_region(enum ftab_slot slot);

/**
 * @brief Whether the backup table reads, its state too, whatever it runs. One that does not is none
 * here, though the boot loader, which does not look at the ECC, may still go by it.
 *
 * @return true if it does.
 */
bool slots_backup_reads(void);

/**
 * @brief Whether the watch is taken over: the backup table reads, and runs one of JBM's slots, by
 * its place (boot/layout.h) and its size. The table at 0x0 says nothing about it, but in the old
 * places, where only the backup is then still to be written.
 *
 * @param slot Set to the slot it runs; may be NULL.
 *
 * @return true if it is. Until then only slot A is JBM's to write.
 */
bool slots_taken_over(enum ftab_slot *slot);

/**
 * @brief Whether the flash at off holds the program running, its first len bytes (own.h); a
 * simulator that has none to compare takes anything that is not erased for it.
 *
 * @param off Where in the flash.
 * @param len How long the program is.
 * @param crc Set to the CRC-32 of the flash's bytes.
 *
 * @return true if it does.
 */
bool slots_holds_me(uint32_t off, size_t len, uint32_t *crc);

/**
 * @brief Whether a slot holds a whole JBM: one the boot record has as received, read back against
 * its CRC now. Whether it ever came up is not asked.
 *
 * @param rec  The boot record.
 * @param slot The slot.
 *
 * @return true if it does.
 */
bool slots_whole(const struct boot_rec_state *rec, enum ftab_slot slot);

/**
 * @brief Whether a slot holds the program running, as the boot record has it, whole.
 *
 * @param rec  The boot record.
 * @param slot The slot.
 *
 * @return true if it does. Both slots may, with the same version in each.
 */
bool slots_is_me(const struct boot_rec_state *rec, enum ftab_slot slot);

/**
 * @brief Copy a program within the flash into slot A: the blocks it takes erased, written, and read
 * back against its CRC. Nothing is recorded.
 *
 * @param off Where the program is.
 * @param len How long it is.
 * @param crc Its CRC-32.
 *
 * @return 0; -EIO if it does not read back; the flash's error.
 */
int slots_copy_a(uint32_t off, size_t len, uint32_t crc);

/**
 * @brief Make slot A whole by this program, which is slot B's: recorded PREPARED, copied from slot
 * B, recorded IMAGE_OK and, as it has long come up, CONFIRMED.
 *
 * @param rec The boot record.
 *
 * @return 0; -ENOENT if the program running is not slot B's; slots_copy_a()'s or the record's
 *         error.
 */
int slots_mend_a(const struct boot_rec_state *rec);

/**
 * @brief Write the backup table to run a slot (ftab_install()), once slot A is known to hold a
 * whole JBM; if it does not, it is made whole first (slots_mend_a()), or nothing is written.
 *
 * @param slot The slot.
 *
 * @return 0; -ECANCELED once the restore has begun; the record's, slots_mend_a()'s or
 *         ftab_install()'s error.
 */
int slots_run(enum ftab_slot slot);

#endif /* JBM_GUARD_SLOTS_H */
