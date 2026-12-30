/* SPDX-License-Identifier: GPL-3.0-only */
/*
 * Copyright (c) 2026 Troy Mitchell <me@troy-y.org>
 *
 * The recorder's backend, inside services/record only: the raw NAND under the window it writes to,
 * and the checks that come first. Only the recorder's queue and its command call it.
 */
#ifndef SERVICES_RECORD_RECORD_HW_H
#define SERVICES_RECORD_RECORD_HW_H

#include "trace/record.h"

#include <stddef.h>
#include <stdint.h>

/* The window, in blocks of the chip */
#define RECORD_WINDOW ((uint32_t)CONFIG_JANUS_RECORD_BLOCK)
#define RECORD_BLOCKS ((uint32_t)CONFIG_JANUS_RECORD_BLOCKS)
/* Pages a block, as the check makes sure of */
#define RECORD_BLOCK_PAGES 64U

/* Why the flash is left alone */
enum record_refusal {
	RECORD_FINE,
	RECORD_CHIP, /* not the geometry the window was chosen for */
	RECORD_TABLE, /* a block is swapped for a spare one */
	RECORD_PROTECTION, /* the driver would change other blocks than this build is for */
	RECORD_PARTITION, /* the user partition is somewhere else */
	RECORD_MOUNT, /* its file system does not mount or cannot be walked */
	RECORD_USED, /* the file system uses a block of the window */
	RECORD_READ, /* the window cannot be read */
};

/* What the check found, as far as it came; the rest is 0 */
struct record_chip {
	uint8_t id[3];
	uint32_t blocks, pages, page_size, spare_size;
	/* Blocks the driver would change */
	uint32_t open;
	uint32_t swapped;
	uint32_t user_at, user_size;
	/* 0, or a negative errno of the mount or the walk */
	int mount;
	/* Blocks the file system uses; those in the window, and the first of them */
	uint32_t used, used_inside, inside;
};

/*
 * Whether the window is what it should be. Changes nothing: the file system is mounted read only,
 * never formatted, on a mount point of its own, and unmounted again.
 */
enum record_refusal record_hw_check(struct record_chip *chip);

/* Whether the block is marked bad: 1, 0, or a negative errno */
int record_hw_bad(uint32_t block);

/*
 * Read a page: 1 if it holds something, 0 if it is erased, spare bytes too, -EBADMSG if its bits
 * cannot be corrected, as after a power cut, or another negative errno
 */
int record_hw_read(uint32_t block, uint32_t page, struct record_page *to);

#ifdef CONFIG_JANUS_RECORD_WRITES
/* 0; -EIO, the block does not take it any more; or another negative errno, not the block's fault */
int record_hw_write(uint32_t block, uint32_t page, const struct record_page *from);
int record_hw_erase(uint32_t block);

/* A clock for the trial, in microseconds */
uint32_t record_hw_us(void);
#endif

/* Go on with a CRC-32, 0 to begin with */
uint32_t record_hw_crc(uint32_t crc, const void *data, size_t size);

/* As base64 with a NUL: its length, or -ENOSPC */
int record_hw_text(const uint8_t *data, size_t size, char *out, size_t room);

#endif
