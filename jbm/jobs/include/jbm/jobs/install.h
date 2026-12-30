/* SPDX-License-Identifier: GPL-3.0-only */
/*
 * Copyright (c) 2026 Troy Mitchell <me@troy-y.org>
 */

/**
 * @file
 * @brief JanusOS's package taken in: its program (DFU_IMG_HCPU) into a JanusOS slot, A or B, and
 * its /sys, whole (DFU_IMG_RES) or in pages (DFU_IMG_SYS_SPARSE, sparse.h), into the /sys
 * partition; read back once in, and recorded IMAGE_OK (boot/record.h). A package of the program
 * alone goes with the /sys already there, of the slot that brought it, if the partition still holds
 * it.
 *
 * The receiver's callbacks (install_check() to install_read()) run on the link's thread, the rest
 * on the session's; none while the other side runs: the session sets the next package up before
 * it takes one, and reads what came in once it ended. The screen, the link and which package is
 * whose are the session's.
 */
#ifndef JBM_JOBS_INSTALL_H
#define JBM_JOBS_INSTALL_H

#include "jbm/guard/region.h"

#include "boot/record.h"
#include "dfu/dfu.h"

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

/**
 * @brief A JanusOS slot's letter, for the logs.
 *
 * @param slot BOOT_TARGET_JANUS_A or BOOT_TARGET_JANUS_B.
 *
 * @return 'A' or 'B'.
 */
char install_slot_name(uint8_t slot);
/**
 * @brief A JanusOS slot's region.
 *
 * @param slot BOOT_TARGET_JANUS_A or BOOT_TARGET_JANUS_B.
 *
 * @return REGION_CODE_A or REGION_CODE_B.
 */
enum region install_slot_region(uint8_t slot);

/**
 * @brief The slot an install goes into, as rec has it: one with an install under way, its PREPARED
 * the latest and no image in yet, is gone on with; else the other one than the slot kept, the
 * latest confirmed one not given up, or with none the one the boot would start, so that a new
 * JanusOS on trial never takes the place of the last one known to work.
 *
 * @param rec The boot record.
 *
 * @return BOOT_TARGET_JANUS_A or BOOT_TARGET_JANUS_B.
 */
uint8_t install_target(const struct boot_rec_state *rec);

/**
 * @brief Where the next package goes: the program into slot, at most max bytes of it, /sys into its
 * partition. sys_owner is the slot whose /sys the partition holds (boot_sys_owner()), which a
 * package of the program alone goes with; BOOT_TARGET_NONE for none, and it is refused.
 *
 * @param slot      The slot the program goes into.
 * @param max       The program's bytes at most.
 * @param sys_owner The slot whose /sys the partition holds, or BOOT_TARGET_NONE.
 */
void install_receive_into(uint8_t slot, uint32_t max, uint8_t sys_owner);

/**
 * @brief Whether an image of the link's is one of JanusOS's that the install takes.
 *
 * @param id The image id, DFU_IMG_*.
 *
 * @return true if the install takes it.
 */
bool install_image(uint8_t id);

/**
 * @brief A package checked: 0 if it is JanusOS's program, with its /sys or not, each image fitting;
 * else the link's error, DFU_ERR_*, and why in *why, for the screen.
 *
 * @param imgs The package's images.
 * @param n    How many.
 * @param why  Set to why not, for the screen, when it is refused.
 *
 * @return 0, or a DFU_ERR_* code.
 */
int install_check(const struct dfu_image *imgs, size_t n, const char **why);

/** @brief The package checked taken: none of its images begun yet. */
void install_take(void);

/**
 * @brief The receiver's begin(), as struct dfu_sink's: erases where the image goes first, watched
 *        by w (region_erase_blocks()): /sys in pages, its whole partition. Only on a watch taken
 *        over (slots_taken_over()).
 *
 * @param id   The image id.
 * @param size Its bytes, as the link sends them.
 * @param w    How the erase is watched.
 *
 * @return 0; -EINVAL for an image the install does not take; -EFBIG for one too big; -EPERM on a
 *         watch not taken over; an erase's negative errno, -EINTR if w stopped it.
 */
int install_begin(uint8_t id, uint32_t size, const struct region_watch *w);
/**
 * @brief The receiver's write(), as struct dfu_sink's: the image's bytes in, at off, in order.
 *
 * @param id  The image id.
 * @param off Where in the image.
 * @param buf The bytes.
 * @param len How many.
 *
 * @return 0; -EINVAL for bytes not next in an image begun; a write's negative errno.
 */
int install_write(uint8_t id, uint32_t off, const void *buf, size_t len);
/**
 * @brief The receiver's read(), as struct dfu_sink's: the image read back as it came in (of /sys in
 *        pages, its form made again from the flash).
 *
 * @param id  The image id.
 * @param off Where in the image.
 * @param buf Where the bytes go.
 * @param len How many.
 *
 * @return 0; -EINVAL past the image, or for one not begun; a read's negative errno.
 */
int install_read(uint8_t id, uint32_t off, void *buf, size_t len);

/**
 * @brief Once the package ended well: what came in read back from the flash, its program alone also
 *        only if the partition still holds its /sys, as rec has it.
 *
 * @param rec The boot record.
 *
 * @return 0, or -EBADMSG.
 */
int install_verify(const struct boot_rec_state *rec);

/**
 * @brief Then: record IMAGE_OK in the slot it came into, with JanusOS's version, the program's
 *        length and /sys's.
 *
 * @param rec      The boot record.
 * @param slot     The slot.
 * @param code_len Set to the program's length.
 * @param sys_len  Set to /sys's length.
 *
 * @return 0, or record_append()'s error.
 */
int install_record(const struct boot_rec_state *rec, uint8_t slot, uint32_t *code_len,
		   uint32_t *sys_len);

/**
 * @brief Whether rec has a JanusOS in, checked, in either slot.
 *
 * @param rec The boot record.
 *
 * @return true if either slot has one.
 */
bool install_any(const struct boot_rec_state *rec);

/**
 * @brief Whether a slot's JanusOS, as rec has it, is still in the flash as it came in. Takes as
 *        long as reading all of it.
 *
 * @param rec  The boot record.
 * @param slot The slot.
 *
 * @return true if it reads back as it came in.
 */
bool install_intact(const struct boot_rec_state *rec, uint8_t slot);

/** An image read back from the flash: where it is, what it was, and how far the reading is. */
struct install_reading {
	enum region region;
	uint32_t len, crc;
	uint32_t off, got;
};

/** A slot's JanusOS read back a piece at a time: its program, then its /sys. */
struct install_look {
	struct install_reading part[2];
	unsigned int at;
};

/**
 * @brief The same as install_intact(), a piece at a time, for a thread with other things to do
 *        meanwhile: nothing read yet.
 *
 * @param l    The look, the caller's.
 * @param rec  The boot record.
 * @param slot The slot.
 */
void install_look_begin(struct install_look *l, const struct boot_rec_state *rec, uint8_t slot);

/**
 * @brief The next piece read, some milliseconds of the flash. The caller lets the threads below its
 *        own run between two.
 *
 * @param l The look.
 *
 * @return 1 if there is more to read; 0 once all of it reads as it came in; -EBADMSG if it does
 *         not.
 */
int install_look_more(struct install_look *l);

#endif /* JBM_JOBS_INSTALL_H */
