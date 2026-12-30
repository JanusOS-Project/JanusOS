/* SPDX-License-Identifier: GPL-3.0-only */
/*
 * Copyright (c) 2026 Troy Mitchell <me@troy-y.org>
 */

/**
 * @file
 * @brief Taking the watch over. An update of the watch's own firmware put JBM into one of the
 * original code slots, the backup table running that slot; its starts from there write nothing, and
 * its restore of the watch's own firmware only points the backup back (restore.h). The takeover is
 * the menu's "Install JanusOS", once the backup was asked for and with the watch on its charger
 * (power.h), all in one go, without a restart. The table at 0x0 is never written: it runs the
 * original slot A, where JBM's slot A begins, on every watch JBM installs on (ftab_main_known()),
 * and so JBM's slot A whenever the boot loader does not take the backup.
 *
 *   1  everything checked, and nothing written: the model and the table at 0x0, the charger, that
 *      the original slot in effect holds the program running
 *   2  JBM's slot A recorded PREPARED: from here on no way back goes to an original slot
 *   3  the model and the NAND's ID written into the device info block, once (devinfo.h,
 *      takeover_devinfo())
 *   4  JBM in the original slot B copied into JBM's slot A and read back; in the original slot A it
 *      is there already. Recorded IMAGE_OK
 *   5  the backup table written to run JBM's slot A (slots_run()), slot A then recorded CONFIRMED
 *
 * A power cut in 2 to 4 leaves the backup as it was, running the original slot JBM came into; one
 * in 5 the old backup, the new one or none: original slot B, or slot A by either table, the same
 * JBM.
 * The next start sees the takeover begun, slot A PREPARED in the record and not CONFIRMED, and
 * goes straight on with the install: the charger, then the takeover, done again from where it is,
 * then the wait for JanusOS. Only once the backup reads and runs slot A is anything written over
 * the original slot B.
 *
 * Taken over is a watch whose backup table reads and runs one of JBM's slots (slots.h). It is kept
 * so at every boot: where the backup does not read, the boot record has a JBM's slot whole, and
 * this program is that slot's, it is written again to run JBM's newest slot
 * that confirmed itself and reads as received, A unless B is newer; but after the watch has
 * started so more than three boots in a row, counted in the boot state, which a boot by
 * the backup clears, it is left as it is, the JBM that runs with its menu open. While it does not
 * read, no update of JBM comes in (self.h), and no JanusOS.
 *
 * A watch whose slots are in the old places (boot/layout.h) was taken over by a JBM from before
 * 0.0.1, whatever its backup and its record say: there a backup that does not read, or runs none of
 * JBM's slots, is only ever written again, the slot told by this program's own bytes if the record
 * does not have it. No step above is done there, and there is no way back to an original slot.
 *
 * Only on a watch JBM knows, and only the program the slot it boots from holds, by
 * its CRC, not one loaded into RAM (tools/ramboot), which says what it would write and writes
 * nothing.
 */
#ifndef JBM_TAKEOVER_H
#define JBM_TAKEOVER_H

#include <stdbool.h>

/**
 * @brief At power-on, before anything else is written: taken over, the backup kept so; before,
 * nothing written.
 *
 * @param trial This JBM is a new one on trial, started from RAM (self.h): nothing done.
 * @param resume Set if a takeover was begun and cut: the install is to go on with it.
 *
 * @return True when the menu is to open whatever else holds: the backup neither read nor written
 *         again.
 */
bool takeover_boot(bool trial, bool *resume);

/**
 * @brief Take the watch over, steps 1 to 5, from wherever a cut left them; nothing if it is taken
 *        over already, or the board is never to be (test_takeover_allowed()). On the charger only.
 *
 * @return 0, or a negative errno: -EAGAIN off the charger or low, nothing written; -ENODEV a watch
 *         it does not know; another, refused or failed where it was, the watch booting JBM.
 */
int takeover_run(void);

/**
 * @brief Once this JBM is up, not on trial and not one loaded into RAM, with no update coming in:
 * where it is slot B's, by the backup, and slot A holds no JBM that has come up, as an update cut
 * or given up leaves it, slot A gets this one (slots_mend_a()): it is what the watch starts should
 * the backup be lost. Else nothing.
 */
void takeover_mend(void);

/**
 * @brief Whether the watch is taken over: the backup table reads and runs one of JBM's slots.
 * Before, JanusOS's slots are over the watch's own firmware, JBM's to write only from then on.
 *
 * @return true if it is.
 */
bool takeover_done(void);

/**
 * @brief Whether the watch is not one JBM knows by its table at 0x0 (ftab_main_known()): one that a
 * JBM from before 0.0.1 took over and left to run its slot B by that table, for one. What its boot
 * record names may not be where this JBM looks for it, so that nothing of it is started or changed.
 * Nor of one on which no table reads, so that nothing says where the slots are (layout_known()).
 *
 * @return true if the table reads, and is not one JBM knows, or neither it nor the backup reads.
 */
bool takeover_foreign(void);

/**
 * @brief Whether the watch's own firmware can no longer be restored: the backup table runs one of
 * the JBM's slots, or does not read on a watch the boot record has anything begun on; or neither
 * table reads; or the slots are in the old places (layout_is_old()).
 *
 * @return true if it can no longer be restored.
 */
bool takeover_begun(void);

/**
 * @brief takeover_begun() on a flash that is only read, the tables and the record read from the
 * chip itself. For what a watch taken over is refused: true too where the flash does not say.
 *
 * @return true if the watch's own firmware can no longer be restored.
 */
bool takeover_begun_raw(void);

/**
 * @brief Whether JBM took this watch over for certain, which it did only on a watch it knew: for
 * what is done on such a watch alone. Read from the chip itself, as takeover_begun_raw() is, but
 * what does not read is a no: only the slots in the old places (layout_is_old()), a table that
 * reads and is of such a watch (layout_table_old()), a backup table that reads and runs one of
 * JBM's slots, or, where the backup does not read, a boot record that does and has anything begun.
 * region_init() is to have been called: the places of the slots are from it.
 *
 * @return true if the flash says so, false if it does not or cannot be read.
 */
bool takeover_certain_raw(void);

#endif /* JBM_TAKEOVER_H */
