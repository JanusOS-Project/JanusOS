/* SPDX-License-Identifier: GPL-3.0-only */
/*
 * Copyright (c) 2026 Troy Mitchell <me@troy-y.org>
 */

/**
 * @file
 * @brief The device info block, device_info_partition: what the watch's own firmware said of the
 * watch (vendor.h) and its NAND's ID, written once as JBM takes the watch over, before it writes
 * anything else of the takeover, and never again: the takeover goes over the original firmware,
 * after which the watch's model is read from here. One record in the block's first page,
 * little-endian:
 *
 *   0    "JDEV"
 *   4    format, 1 (2)
 *   6    the record's length to its CRC, 120 (2)
 *   8    the watch's own name (32, NUL-padded)
 *   40   the watch's own number of the model (4)
 *   44   the watch's own firmware's version (16, NUL-padded)
 *   60   the NAND ID's length (1), the ID (8)
 *   72   the version of JBM that took the watch over (48, NUL-padded)
 *   120  CRC-32 of the 120 bytes before
 *
 * Before the takeover the block is the original, inside its root volume, whatever is there
 * never a record by its magic and CRC.
 */
#ifndef JBM_DEVINFO_H
#define JBM_DEVINFO_H

#include "jbm/watch/vendor.h"

#include <stddef.h>
#include <stdint.h>

/** The bytes of the version of JBM that took the watch over, NUL-padded. */
#define DEVINFO_JBM 48

/** The record, as devinfo_read() gives it and devinfo_encode() takes it. */
struct devinfo {
	char name[VENDOR_NAME];
	uint32_t type_id;
	char version[VENDOR_VERSION];
	uint8_t nand_id[8];
	uint8_t nand_id_len;
	char jbm[DEVINFO_JBM];
};

/**
 * @brief Read the record.
 *
 * @param d Where it goes.
 *
 * @return 0; -ENOENT if the block holds none; a read's error.
 */
int devinfo_read(struct devinfo *d);

/**
 * @brief The record of d as the block's first page has it, *len bytes, the rest of the page erased:
 * for the takeover, which writes it (jbm/jobs/takeover/); valid until the next call here.
 *
 * @param d   The record.
 * @param len Set to its bytes.
 *
 * @return The page, this file's.
 */
const uint8_t *devinfo_encode(const struct devinfo *d, size_t *len);

#endif /* JBM_DEVINFO_H */
