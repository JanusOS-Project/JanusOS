/* SPDX-License-Identifier: GPL-3.0-only */
/*
 * Copyright (c) 2026 Troy Mitchell <me@troy-y.org>
 */

/**
 * @file
 * @brief What the watch's own firmware says of the watch, read from its image in a code slot: its
 * device info and its partition table. Both are in every image of the original seen (the HK10 Pro
 * Max's 3.03, the Pro Max+'s 3.02 and the ULTRA3's 2.03), laid out alike:
 *
 * The device info is what its firmware stores in its /sys's key-value store at every start: the
 * keys "device_name", "device_type_id" and "sw_verno", the watch's name, the original number of
 * the model (6248 the Pro Max, 6529 the Pro Max+, 5657 the ULTRA3; the original app and server
 * tell the models apart by it) and the firmware's version. The function that stores them loads the
 * name's key from its literal pool with an LDR from the PC, the number with a MOVW stored by a STRH
 * just after; the pool holds the key, then the name, then the two other keys, then the version:
 *
 *   ldr  rX, [pc, #n]          @ -> pool: &"device_name"
 *   ...
 *   movw rY, #6248
 *   ...
 *   strh rY, [...]
 *   ...
 *   pool: &"device_name", "HK10 PRO MAX \0" (to 4 bytes), &"device_type_id", &"sw_verno",
 *         "3.03\0"
 *
 * The addresses in the pool are the code's, the image as the HCPU runs it at 0x10000000. The
 * keys are found first, their addresses then in the pool, the LDR and the MOVW in the code
 * before it.
 *
 * The partition table is RT-Thread's FAL's, which the watch's own firmware mounts its volumes by:
 * entries of 0x74 bytes in a row, each "01PE", its name (24), its flash's name, its offset in
 * that flash at 0x68 and its size at 0x6c. Only those with an offset and a size are partitions
 * of the NAND; the others are parts of one, placed as the firmware runs.
 */
#ifndef JBM_VENDOR_H
#define JBM_VENDOR_H

#include <stddef.h>
#include <stdint.h>

/** The bytes of the name text, with its NUL. */
#define VENDOR_NAME 32
/** The bytes of the version text, with its NUL. */
#define VENDOR_VERSION 16
/** The bytes of a partition's name, with its NUL. */
#define VENDOR_PART_NAME 24
/** The partitions kept of the table. */
#define VENDOR_PARTS 16

/** A partition of the NAND, as the watch's own firmware's partition table has it. */
struct vendor_part {
	char name[VENDOR_PART_NAME];
	/* Offset in the NAND and size, in bytes */
	uint32_t base;
	uint32_t size;
};

/** What the watch's own firmware says of the watch: its device info and its partition table. */
struct vendor_info {
	/* As the firmware has it, spaces and all ("HK10 PRO MAX "); "" if not found */
	char name[VENDOR_NAME];
	/* The original number of the model; 0 if not found */
	uint32_t type_id;
	char version[VENDOR_VERSION];
	/* Entries of part[], 0 if the image has no partition table */
	uint8_t parts;
	struct vendor_part part[VENDOR_PARTS];
};

/** Reads len bytes at off of the image into buf: 0, or a negative errno. */
typedef int (*vendor_read_fn)(uint32_t off, void *buf, size_t len, void *user);

/**
 * @brief Read the device info and the partition table of an image of len bytes, through read. 0
 * with the device info in *vi, the table too if it has one; -ENOENT if it has no device info (the
 * table, if any, still in *vi); a read's error.
 *
 * @param read Reads the image.
 * @param user read's own.
 * @param len  The image's bytes.
 * @param vi   Where what is found goes.
 *
 * @return 0, -ENOENT, or a read's error, as above.
 */
int vendor_info_scan(vendor_read_fn read, void *user, uint32_t len, struct vendor_info *vi);

/**
 * @brief vendor_info_scan() of the image at off of the flash, len bytes of it.
 *
 * @param off Where the image is in the flash.
 * @param len Its bytes.
 * @param vi  Where what is found goes.
 *
 * @return As vendor_info_scan().
 */
int vendor_info_at(uint32_t off, uint32_t len, struct vendor_info *vi);

#endif /* JBM_VENDOR_H */
