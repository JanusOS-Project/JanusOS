/* SPDX-License-Identifier: GPL-3.0-only */
/*
 * Copyright (c) 2026 Troy Mitchell <me@troy-y.org>
 */

/**
 * @file
 * @brief JBM updating itself, between its two slots A and B: a package of the JBM's own program
 * (DFU_IMG_JBM), taken from the web page while the menu is up, goes into JBM's slot not running,
 * recorded PREPARED before it is erased and IMAGE_OK once it is in and read back (boot/record.h);
 * then, from the menu, the new JBM is started from RAM on trial, in this one's place. Come up, with
 * its regions and the boot record read, its screen, the model and the link, it records itself
 * CONFIRMED and goes on as JBM; one that does not, as after a crash and a reset, is given up,
 * ABANDONED, by JBM the watch boots next. So is one that finds itself on a watch for another build
 * (model_unserved()), which restarts the watch at once. No table is written before it has confirmed
 * itself, so that one that dies at once is gone with the reset. On a watch to be taken over, none
 * comes in before the takeover: JBM's slots are over the original ones; after it, the confirmed
 * one is switched to through the backup table, 0x0 running A whatever comes (takeover.h): an update
 * into A that was cut or given up is made good there by B's JBM at its next start
 * (takeover_mend()). Each carries the model in its version text, as the takeover recorded it
 * (model.h). A new one that hangs is reset by the watchdog, and is given up as one that crashed.
 * Nothing more is counted in the boot state.
 *
 * The receiver's callbacks run on the link's thread; self_started(), self_boot() and
 * self_trial() on the install's.
 */
#ifndef JBM_SELF_H
#define JBM_SELF_H

#include "jbm/guard/region.h"

#include "dfu/dfu.h"

#include "boot/record.h"

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

/**
 * @brief Whether a package is JBM's own: one image, DFU_IMG_JBM.
 *
 * @param imgs The package's images.
 * @param n    How many.
 *
 * @return true if it is JBM's own.
 */
bool self_package(const struct dfu_image *imgs, size_t n);

/**
 * @brief The receiver's prepare(), as struct dfu_sink's: the package taken for JBM's slot not
 *        running, recorded PREPARED. With self_begin(), self_write(), self_read() and self_end()
 *        the receiver's callbacks for it; self_end() 0 once it is all in.
 *
 * @param imgs The package's images.
 * @param n    How many.
 *
 * @return 0, or the DFU_ERR_* code the sender is told: DFU_ERR_FW_INVALID for a package not JBM's,
 *         or before the takeover; DFU_ERR_SPACE_NOT_ENOUGH for one too long; DFU_ERR_FLASH if the
 *         backup table does not read, or the record does not write.
 */
int self_prepare(const struct dfu_image *imgs, size_t n);
/**
 * @brief The receiver's begin(): erases the first size bytes of the slot, whole blocks, watched by
 *        w (region_erase_blocks()), before the first self_write().
 *
 * @param size JBM's bytes.
 * @param w    How the erase is watched.
 *
 * @return 0; -EINVAL without self_prepare(), or for 0 bytes; region_erase_blocks()'s error.
 */
int self_begin(uint32_t size, const struct region_watch *w);
/**
 * @brief The receiver's write(): JBM's bytes in, in order, a page at a time; its first page checked
 *        to be a JBM that runs where it goes.
 *
 * @param off Where in JBM.
 * @param buf The bytes.
 * @param len How many.
 *
 * @return 0; -EINVAL for bytes not next; the check's or region_write()'s error.
 */
int self_write(uint32_t off, const void *buf, size_t len);
/**
 * @brief The receiver's read(): JBM read back from its slot.
 *
 * @param off Where in JBM.
 * @param buf Where the bytes go.
 * @param len How many.
 *
 * @return 0; -EINVAL past it, or before self_begin(); region_read()'s error.
 */
int self_read(uint32_t off, void *buf, size_t len);
/**
 * @brief The receiver's end(): once JBM is all in, recorded IMAGE_OK.
 *
 * @param status The transfer's end, as struct dfu_sink's end() is given it.
 *
 * @return 0 once recorded; status, -EIO if nothing began, or the record's error.
 */
int self_end(int status);

/* Start JBM that came in, on trial: does not come back but on a failure */
/**
 * @brief Whether a new JBM is in, received whole: self_trial() starts it then.
 *
 * @return true once self_end() has recorded it.
 */
bool self_received(void);

/**
 * @brief Start the new JBM from RAM on trial, in this one's place; it returns only if it cannot.
 *
 * @return -EINVAL if none came in; -ECANCELED once the flash's changes are stopped (region_hold());
 *         boot_trial_start()'s error.
 */
int self_trial(void);

/**
 * @brief At power-on, with the record read: the slot this JBM was started as on trial, by the
 * handoff and its own program being that slot's, or BOOT_TARGET_NONE; told once.
 *
 * @param rec    The boot record.
 * @param loaded Set to whether another JBM started this one out of its RAM, as no slot's (ram.h).
 *
 * @return BOOT_TARGET_JBM_A or BOOT_TARGET_JBM_B, or BOOT_TARGET_NONE.
 */
uint8_t self_started(const struct boot_rec_state *rec, bool *loaded);

/**
 * @brief Then, the takeover done with (takeover.h): another's trial than slot's that did not come
 * up, or never started, is given up. Not the JBM that runs, which a takeover that was cut leaves
 * not CONFIRMED.
 *
 * @param rec  The boot record.
 * @param slot What self_started() said.
 */
void self_boot(const struct boot_rec_state *rec, uint8_t slot);

/**
 * @brief Once this JBM, started as slot on trial, is up, wake() through, which stops on a link that
 * does not start: CONFIRMED; and, the watch taken over, the backup table switched to it.
 *
 * @param slot What self_started() said.
 */
void self_confirm(uint8_t slot);

#endif /* JBM_SELF_H */
