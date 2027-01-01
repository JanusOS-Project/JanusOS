/* SPDX-License-Identifier: GPL-3.0-only */
/*
 * Copyright (c) 2026 Troy Mitchell <me@troy-y.org>
 */

/**
 * @file
 * @brief The boot record, version 1: what was installed where, over resets and power cuts.
 *
 * The record is the devicetree's boot_record_partition, two erase blocks of its own. It holds
 * records, one flash page each, appended in order and never rewritten, as a NAND page is
 * written once between erases. A record names a target, one of the two JanusOS slots or the
 * two JBM slots, and what happened to the image in it; the record with the highest
 * sequence number is the latest. A page that a power cut left half written does not check, or
 * does not read, and is skipped: the next record goes into the page after it.
 *
 * Records go into the block whose BLOCK record is the latest: a block takes the record over
 * from the other only once it has one. The first record ever written into an erased record is
 * a BLOCK. When the block is full, the other one is erased and what the record says now, the
 * latest records of each target, is written into it again, then a BLOCK, before new records
 * follow: the full block stays as it is until then, so that a power cut while the other one is
 * being filled leaves the record as it was, and the copy is made again at the next record.
 * Scanning reads both blocks and applies every record that checks, in sequence order; a record
 * copied over says again what it said, as the image it is of is named by its own sequence
 * number (image_seq).
 *
 * The layout below is version 1's, for good: later versions only add record types, and a
 * program that does not know a type skips it. A roll over by such a program keeps, of each type
 * it does not know, the latest record of each target, up to 16 of them, as it is: what a type
 * to come says, it is to say in its latest record. Every number is little-endian.
 *
 *   0   magic "JBR1"                      4
 *   4   version, 1                        2
 *   6   type, enum boot_rec_type          2
 *   8   seq, of this record               4
 *   12  target, enum boot_target          1
 *   13  flags, 0                          1
 *   14  reserved, 0                       2
 *   16  image_seq: the seq of the        4
 *       PREPARED record the image went in after
 *   20  code: length, CRC-32 (IEEE)       8
 *   28  sys: length, CRC-32               8
 *   36  sys target: enum boot_target of    1
 *       the /sys image, BOOT_TARGET_NONE for none
 *   37  reserved, 0                       3
 *   40  version text, NUL-padded, its    32
 *       end cut off where it is longer
 *   72  CRC-32 of bytes 0 to 71           4
 *
 * The rest of the page is erased (0xff).
 */
#ifndef BOOT_RECORD_H
#define BOOT_RECORD_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

/** Version 1's magic, "JBR1" in the flash. */
#define BOOT_REC_MAGIC 0x3152424au
/** The version of the record's layout this code writes and reads. */
#define BOOT_REC_VERSION 1
/** Bytes of a record that are its own; the rest of the page is erased. */
#define BOOT_REC_SIZE 76
/** Bytes of a version text, with its NUL. */
#define BOOT_REC_VERSION_TEXT 32

/** What a record says of its target's image. */
enum boot_rec_type {
	/** The target was erased and an image is coming into it. */
	BOOT_REC_PREPARED = 1,
	/** The image is in, read back and checked: its lengths, CRCs and version. */
	BOOT_REC_IMAGE_OK = 2,
	/** The image ran and said it is good. */
	BOOT_REC_CONFIRMED = 3,
	/** The image failed its trials and is not to be started again. */
	BOOT_REC_ABANDONED = 4,
	/** JanusOS formatted /user, which it keeps from then on; of no target. */
	BOOT_REC_USER_READY = 5,
	/** This block holds the whole record from here on; of no target. */
	BOOT_REC_BLOCK = 6,
};

/** What a record is of. */
enum boot_target {
	BOOT_TARGET_JANUS_A = 0,
	BOOT_TARGET_JANUS_B = 1,
	BOOT_TARGET_JBM_A = 2,
	BOOT_TARGET_JBM_B = 3,
	BOOT_TARGET_COUNT,
	/** No target: a record of the whole record, as USER_READY, or no /sys image. */
	BOOT_TARGET_NONE = 0xff,
};

/** An image's length and CRC-32 (IEEE). */
struct boot_rec_image {
	uint32_t len;
	uint32_t crc;
};

/** What the record says of a target now. */
struct boot_slot {
	/** Its latest PREPARED: the image under way or in it, by that record's seq; 0 for none. */
	uint32_t image_seq;
	/** That image is in and checked (IMAGE_OK after the PREPARED). */
	bool image_ok;
	/** It ran and said it is good. */
	bool confirmed;
	/** It failed its trials. */
	bool abandoned;
	/** Of IMAGE_OK: the images, the /sys image's target and the version. */
	struct boot_rec_image code, sys;
	uint8_t sys_target;
	char version[BOOT_REC_VERSION_TEXT];
};

/** What the whole record says. */
struct boot_rec_state {
	struct boot_slot slot[BOOT_TARGET_COUNT];
	/** JanusOS formatted /user. */
	bool user_ready;
	/** The highest seq read, 0 for an empty record. */
	uint32_t seq;
	/** Records read that check, of a type this version does not know among them. */
	unsigned int records;
	/** Records of a type this version does not know, skipped. */
	unsigned int unknown;
};

/**
 * @brief Read the record.
 *
 * @param st Filled in; every slot empty for an empty record.
 * @retval 0 Read.
 * @retval <0 The flash's error, other than a page that does not read.
 */
int boot_rec_scan(struct boot_rec_state *st);

/**
 * @brief Read the record through @p read, of the partition's bytes from its start, as
 * boot_rec_scan() reads it through the flash map: for JBM's way back in PRE_KERNEL_1, which reads
 * the NAND raw. Not with the record's other calls: one context only.
 *
 * @param read len bytes at off of the partition: 0, -EBADMSG for a page that does not read, or
 *        another error.
 * @param st   Where the record goes.
 *
 * @return As boot_rec_scan().
 */
int boot_rec_scan_raw(int (*read)(uint32_t off, void *buf, size_t len), struct boot_rec_state *st);

/**
 * @brief Append a record, rolling over to the other block when this one is full.
 *
 * Reads the record first, for the next seq and the first free page. Calls of the record's,
 * from any thread, are one at a time.
 *
 * @param type       The record's type, other than BLOCK, which only the record writes.
 * @param target     Its target, BOOT_TARGET_NONE for USER_READY.
 * @param code       For IMAGE_OK: the program, NULL for none; ignored else.
 * @param sys        For IMAGE_OK: /sys, NULL for none; ignored else.
 * @param sys_target For IMAGE_OK: the slot whose /sys it is; ignored else.
 * @param version    For IMAGE_OK: JanusOS's version, NULL for none; ignored else.
 * @param seq_out    The seq written, may be NULL: for PREPARED, the image_seq of what follows.
 *
 * The first record of all erases its block first, whatever another firmware has left there.
 *
 * @retval 0       Written.
 * @retval -EINVAL A target or a type this version does not write.
 * @retval -ENOENT CONFIRMED, ABANDONED or IMAGE_OK of a target with no PREPARED.
 * @retval <0      The flash's error.
 */
int boot_rec_append(enum boot_rec_type type, enum boot_target target,
		    const struct boot_rec_image *code, const struct boot_rec_image *sys,
		    uint8_t sys_target, const char *version, uint32_t *seq_out);

/**
 * @brief Erase the whole record, both blocks: a watch nothing was installed on.
 *
 * @retval 0 Erased.
 * @retval <0 The flash's error.
 */
int boot_rec_erase(void);

#ifdef __cplusplus
}
#endif

#endif /* BOOT_RECORD_H */
