/* SPDX-License-Identifier: GPL-3.0-only */
/*
 * Copyright (c) 2026 Troy Mitchell <me@troy-y.org>
 */

/**
 * @file
 * @brief Where JBM's two slots and JanusOS's two are in the flash: in the places of the
 * devicetree, but on a watch that a JBM from before 0.0.1 took over.
 *
 * That JBM had its slots after JanusOS's, not before them, and wrote the table at 0x0 too, to run
 * its slot A there. Nothing writes that table again (boot/ftab.h), and the boot loader goes by it
 * whenever it does not take the backup. So the slots of such a watch stay where they are, for good,
 * and the program goes by them:
 *
 *              the devicetree's   the old ones
 *   0x2c0000   jbm-a, 2 MB        code-a, 3.75 MB
 *   0x4c0000   jbm-b, 2 MB
 *   0x680000                      code-b, 3.75 MB
 *   0x6c0000   code-a, 3.75 MB
 *   0xa40000                      jbm-a, 2 MB
 *   0xa80000   code-b, 3.75 MB
 *   0xc40000                      jbm-b, 2 MB
 *   0xe40000   the boot record, and all else as the devicetree has it
 *
 * The slots are of the same sizes, and take the same part of the flash together. The table at 0x0
 * says which it is, whatever the backup has. Only where that one does not read does the backup say
 * it, as on a start on which the flash fails once: no table of the watch's own has a code slot at
 * the old places of JBM's, nor has one of the devicetree's. Where neither reads nothing says it
 * (layout_known()), and no slot and no table is to be written. A watch is never moved from one to
 * the other.
 */
#ifndef JANUS_BOOT_LAYOUT_H_
#define JANUS_BOOT_LAYOUT_H_

#include "boot/ftab.h"
#include "boot/record.h"

#include <stdbool.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

/* Zephyr's flash map's (zephyr/storage/flash_map.h) */
struct flash_area;

/**
 * @brief Whether a table is one of a watch with the old places.
 *
 * The one at 0x0 is if it runs partition 4, slot A, at the old place of JBM's slot A and of its
 * size, an image the boot loader runs as it is (ftab_image_plain()) and copies all of the slot for.
 * The backup is if it runs partition 4 or 8 at the old place of JBM's slot A or B and of its size.
 *
 * @param which Which of the two it is.
 * @param t     The table, its magic right.
 *
 * @return true if it is; false for any other, the devicetree's places.
 */
bool layout_table_old(enum ftab_copy which, const struct ftab *t);

/**
 * @brief Take the places a table is for, by layout_table_old(): before a slot is looked for, by the
 * program that writes them, JBM, and by boot_jbm_version() (boot/jbm.h), which only reads one.
 *
 * @param which The one at 0x0 if it reads, else the backup if that and its state do.
 * @param t     The table, or NULL where neither reads: the places are not known then, but on a
 *              simulator whose new flash has no table yet (CONFIG_JANUS_BOOT_BLANK_IS_DEV).
 */
void layout_choose(enum ftab_copy which, const struct ftab *t);

/**
 * @brief Whether a table said where the slots are. Until one did they are looked for in the
 * devicetree's places, and none is to be written.
 *
 * @return true if one did.
 */
bool layout_known(void);

/**
 * @brief Whether the slots are in the old places. JBM has then taken the watch over for sure,
 * whatever the backup table and the boot record say: none but JBM ever ran there.
 *
 * @return true if they are.
 */
bool layout_is_old(void);

/**
 * @brief Where a slot is.
 *
 * @param slot One of the four.
 *
 * @return Its offset in the flash, in bytes.
 */
uint32_t layout_offset(enum boot_target slot);

/**
 * @brief Open a slot, as flash_area_open() does a partition.
 *
 * @param slot One of the four.
 * @param fa   Set to the slot, for flash_area_read() and the others of the flash map.
 *
 * @return 0; -EINVAL for none of the four; flash_area_open()'s negative errno.
 */
int layout_open(enum boot_target slot, const struct flash_area **fa);

#ifdef __cplusplus
}
#endif

#endif /* JANUS_BOOT_LAYOUT_H_ */
