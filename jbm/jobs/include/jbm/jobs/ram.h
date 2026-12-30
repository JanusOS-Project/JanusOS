/* SPDX-License-Identifier: GPL-3.0-only */
/*
 * Copyright (c) 2026 Troy Mitchell <me@troy-y.org>
 */

/**
 * @file
 * @brief A program loaded into RAM from the web page and started there, for developers
 * (CONFIG_JBM_RAM_LOAD, on in every JBM given out): a package of one image, DFU_IMG_RAM, taken
 * while the menu is up, into the stage (boot/boot.h), never into the flash, then started from the
 * menu where it is linked to run, JanusOS at the top of the PSRAM or a program linked at its bottom
 * over JBM (boot_ram_run()), as every JBM is. It is taken on any watch, one JBM does not know or
 * whose flash is only read too, whatever its battery and off the charger, as JBM writes nothing to
 * the flash for it, and records nothing; the count of JBM's starts is cleared as it leaves
 * (jbm/start/fallback.h). Only a client that the watch's user has allowed gets this far
 * (link/client.h). The watchdog runs on, for the program to feed. In a build without the option,
 * such a package is refused.
 *
 * The receiver's callbacks run on the link's thread; ram_start() on the install's.
 */
#ifndef JBM_RAM_H
#define JBM_RAM_H

#include "dfu/dfu.h"

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

/**
 * @brief Whether a package is a program to load into RAM: one image, DFU_IMG_RAM.
 *
 * @param imgs The package's images.
 * @param n    How many.
 *
 * @return true if it is one.
 */
bool ram_package(const struct dfu_image *imgs, size_t n);

/**
 * @brief The receiver's prepare(), as struct dfu_sink's: the program taken if this build loads one
 *        and it fits the stage. With ram_begin(), ram_write(), ram_read() and ram_end() the
 *        receiver's callbacks for it; ram_end() 0 once it is all in.
 *
 * @param imgs The package's images.
 * @param n    How many.
 *
 * @return 0, or the DFU_ERR_* code the sender is told: DFU_ERR_FW_INVALID for a package of another
 *         kind, or in a build that loads none; DFU_ERR_SPACE_NOT_ENOUGH for one that does not fit.
 */
int ram_prepare(const struct dfu_image *imgs, size_t n);
/**
 * @brief The receiver's begin(): the program is about to come, into the stage.
 *
 * @param size The program's bytes.
 *
 * @return 0, or -EINVAL for a size the stage does not take.
 */
int ram_begin(uint32_t size);
/**
 * @brief The receiver's write(): the program's bytes in, in order; once its vector table is in, a
 *        program linked to run nowhere it can go is refused.
 *
 * @param off Where in the program.
 * @param buf The bytes.
 * @param len How many.
 *
 * @return 0; -EINVAL for bytes not next; boot_image_where()'s error.
 */
int ram_write(uint32_t off, const void *buf, size_t len);
/**
 * @brief The receiver's read(): the program read back from the stage.
 *
 * @param off Where in the program.
 * @param buf Where the bytes go.
 * @param len How many.
 *
 * @return 0, or -EINVAL past it, or before ram_begin().
 */
int ram_read(uint32_t off, void *buf, size_t len);
/**
 * @brief The receiver's end(): the program checked whole in the stage.
 *
 * @param status The transfer's end, as struct dfu_sink's end() is given it.
 *
 * @return 0 once it is in; status, -EIO if it did not all come, or -EBADMSG if the stage does not
 *         hold it as it came.
 */
int ram_end(int status);

/**
 * @brief Start the program that came in: does not come back but on a failure.
 *
 * @return -EINVAL if none came in, or boot_ram_run()'s error.
 */
int ram_start(void);

#endif /* JBM_RAM_H */
