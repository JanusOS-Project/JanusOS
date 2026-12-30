/* SPDX-License-Identifier: GPL-3.0-only */
/*
 * Copyright (c) 2026 Troy Mitchell <me@troy-y.org>
 */

/**
 * @file
 * @brief Restoring the watch's own firmware: the watch's boot loader is made to run the other
 * original code slot again, the one JBM did not come into, by the watch's own way of switching
 * slots: the backup table at 0x20000. An update of the watch's own firmware put JBM into the slot
 * that was not running and pointed the backup at it; restoring points the backup back at the other
 * one, whichever of A and B that is, as the table that runs now says. The table at 0x0 is never
 * written.
 */
#ifndef JBM_RESTORE_H
#define JBM_RESTORE_H

#include "jbm/watch/model.h"

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

/**
 * @brief Whether the backup table is one not to restore by: it does not read, though the boot
 *        loader may go by it all the same, so that the table that reads does not say which slot JBM
 *        is in; or its slots are not the ones of the table at 0x0. The restore is then JBM's way
 *        back, which tells the slot by JBM's own bytes (jbm/start/early_back.c). Only reads.
 *
 * @return False too for no table at all, or a watch taken over: restore_check() says why.
 */
bool restore_backup_torn(void);

/**
 * @brief Whether the watch's own firmware can be restored: the table the boot loader goes by runs
 *        one of the original code slots, JBM's, and the other one holds an image that looks like
 *        the original, named as the model's if the model is known. Only reads; prints what it
 *        finds.
 *
 * @param m   The model.
 * @param why Set to what does not hold, for the screen.
 *
 * @return 0; -EINVAL, why set; the flash's error.
 */
int restore_check(enum model m, const char **why);

/**
 * @brief Restore it, after restore_check() and region_stop(): the backup's block erased, the table
 *        the boot loader goes by written into it running the other slot and read back, and only
 *        then the backup's state, its last page, saying so, read back too. A cut before the state
 *        is in leaves a backup the boot loader does not take, and where a page fails the block is
 *        erased again: it goes by the table at 0x0 then, which runs the original slot A.
 *
 * @return 0, or a negative errno.
 */
int restore_write(void);

#endif /* JBM_RESTORE_H */
