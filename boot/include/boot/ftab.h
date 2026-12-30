/* SPDX-License-Identifier: GPL-3.0-only */
/*
 * Copyright (c) 2026 Troy Mitchell <me@troy-y.org>
 */

/**
 * @file
 * @brief The SF32LB52's ftab: the boot ROM's partition table at the NAND's 0x0, and its backup.
 *
 * The table is the SiFli SDK's struct sec_configuration: where each partition is, the image
 * header of each image and which image each core boots. The boot ROM reads the one at 0x0 to
 * start the boot loader. The watch's own update keeps a backup at 0x20000, with the slot
 * it runs on (running_target) 0x3000 after it, and the boot loader goes by the backup whenever
 * the backup and its state read right, else by the one at 0x0 (ftab_read_effective()). It
 * copies the code of the slot running_imgs[HCPU] points at into the PSRAM and runs it, without
 * checking it: a plain image is not verified, and it never falls back to the other slot. It
 * reads the one at 0x0 first in any case, and boots nothing if that does not read: nothing here
 * writes that one, ever, and the raw NAND refuses its block (protected-blocks).
 *
 * The build makes the table of Janus from the devicetree (tools/gen_ftab.py): its code slots A
 * and B, which are JBM's two, jbm_a_partition and jbm_b_partition, or where an older watch has
 * them (boot/layout.h), and where the boot loader is. The boot loader starts JBM, which starts
 * JanusOS from its own slots. What the ROM and the boot loader need of themselves is the
 * device's, as its own table has it. The partitions are the devicetree's ftab_partition and
 * ftab_backup_partition, read through Zephyr's flash map, and the backup alone written: only JBM
 * does, as it takes the watch over, as it switches to its other slot, and where the backup does
 * not read.
 *
 * On every watch JBM installs on, the table at 0x0 runs the watch's own slot A, where JBM's slot A
 * begins, and at least as much of it (ftab_main_known()): JBM's slot A is what the boot loader
 * starts whenever it does not take the backup. So does the one that a JBM from before 0.0.1 wrote
 * there, to run its own slot A.
 */
#ifndef DRIVERS_SIFLI_FTAB_H
#define DRIVERS_SIFLI_FTAB_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

/** The table's magic, "FCES" in the flash; also the backup state's. */
#define FTAB_MAGIC 0x53454346U

/** Where the flash is on MPI2's system bus: every flash address of the table is above it. */
#define FTAB_NAND_BASE 0x62000000U

/**
 * Where the boot loader copies the code of a slot to: the PSRAM on the system bus, which the
 * HCPU runs as 0x10000000.
 */
#define FTAB_CODE_XIP 0x60000000U

/** An entry nothing has written. */
#define FTAB_UNINIT 0xffffffffU

/** Number of partitions. */
#define FTAB_PARTS 16

/** Number of image headers, one per partition from 2 on. */
#define FTAB_IMGS (FTAB_PARTS - 2)

/** Number of cores of running_imgs. */
#define FTAB_CORES 4

/** Where the backup's state is in the backup partition. */
#define FTAB_INFO_OFFSET 0x3000

/** Partition indices of the SDK's (DFU_FLASH_*) that the table uses. */
enum ftab_part_index {
	/** The table itself. */
	FTAB_PART_TABLE = 0,
	/** The boot loader, which the ROM starts. */
	FTAB_PART_BOOT = 3,
	/** Code slot A (the SDK's HCPU). */
	FTAB_PART_CODE_A = 4,
	/** Code slot B (the SDK's HCPU2). */
	FTAB_PART_CODE_B = 8,
	/** Not a partition: the NAND's page and block size (struct flash_config). */
	FTAB_PART_NAND_CONFIG = 10,
};

/** Cores of running_imgs (the SDK's CORE_*). */
enum ftab_core {
	FTAB_CORE_LCPU = 0,
	FTAB_CORE_BL = 1,
	FTAB_CORE_HCPU = 2,
	FTAB_CORE_BOOT = 3,
};

/** A code slot. */
enum ftab_slot {
	FTAB_SLOT_A,
	FTAB_SLOT_B,
};

/** One of the two tables. */
enum ftab_copy {
	/** At the flash's 0x0, the one the ROM and the boot loader read. */
	FTAB_MAIN,
	/** At 0x20000, with the running slot after it, the one the watch's own update reads. */
	FTAB_BACKUP,
};

/** A partition (the SDK's struct flash_table). */
struct ftab_part {
	/** Where it is in the flash, from FTAB_NAND_BASE on. */
	uint32_t base;
	uint32_t size;
	/** Where its image runs from. */
	uint32_t xip_base;
	uint32_t flags;
};

/** An image header (the SDK's struct image_header_enc), 512 bytes. */
struct ftab_img {
	/** The image's length in bytes: what the boot loader copies. */
	uint32_t length;
	uint16_t blksize;
	/** DFU_FLAG_*: 1 encrypted, 2 auto. */
	uint16_t flags;
	uint8_t key[32];
	uint8_t sig[256];
	uint8_t ver[20];
	uint8_t reserved[196];
};

/** The table (the SDK's struct sec_configuration), 11280 bytes. */
struct ftab {
	uint32_t magic;
	struct ftab_part part[FTAB_PARTS];
	uint8_t sig_pub_key[294];
	uint8_t reserved[3542];
	/** The header of partition N's image is imgs[N - 2]. */
	struct ftab_img imgs[FTAB_IMGS];
	/** Flash address of the image header each core boots, by enum ftab_core. */
	uint32_t running_imgs[FTAB_CORES];
};

/**
 * @brief The table of Janus the build made from the devicetree, which boots JBM.
 *
 * Slot A runs, no slot has an image yet (its length is 0), and what is the device's is
 * FTAB_UNINIT: ftab_put_slots() puts its slots into the device's own table.
 *
 * @return The table, read only.
 */
const struct ftab *ftab_template(void);

/**
 * @brief Read one of the tables from the flash.
 *
 * @param which The table.
 * @param t Where to put it.
 * @param running Where to put the slot the backup says runs, or NULL; only for FTAB_BACKUP.
 * @retval 0 Read, and its magic (and the backup's state) is right.
 * @retval -ENOENT There is no such partition, or its flash is not there.
 * @retval -EBADMSG Read, but its magic or the backup's state is not right.
 * @retval <0 The flash's error.
 */
int ftab_read(enum ftab_copy which, struct ftab *t, enum ftab_slot *running);

/**
 * @brief Read the table the boot loader goes by.
 *
 * The backup at 0x20000 if it and its state read right, else the one at 0x0, as the boot loader
 * chooses; a backup the flash cannot read is none.
 * The one at 0x0 must read right in any case: the boot loader reads it first, and without it
 * boots nothing.
 *
 * @param t Where to put it.
 * @param which Where to put which of the two it is, or NULL.
 * @retval 0 Read.
 * @retval -ENOENT There is no such partition, or its flash is not there.
 * @retval -EBADMSG The table at 0x0 does not read right: the watch boots nothing.
 * @retval <0 The flash's error.
 */
int ftab_read_effective(struct ftab *t, enum ftab_copy *which);

/**
 * @brief Set the length of the image in a slot.
 *
 * @param t The table.
 * @param slot The slot.
 * @param length The image's length in bytes, which the boot loader copies.
 */
void ftab_set_image(struct ftab *t, enum ftab_slot slot, uint32_t length);

/**
 * @brief Make a slot the one the boot loader runs.
 *
 * @param t The table.
 * @param slot The slot.
 */
void ftab_set_running(struct ftab *t, enum ftab_slot slot);

/**
 * @brief Which of JBM's slots a table runs.
 *
 * The original table runs its slot A through the same image header as JBM's slot A, and from the
 * same place, so the slot's partition must be JBM's in its size too: a table that runs
 * the original slot, as on a watch JBM has not taken over yet, runs neither. In the old places
 * (layout_is_old()) the table at 0x0 runs JBM's slot A as well.
 *
 * @param t The table.
 * @param slot Where to put the slot.
 * @retval 0 It runs @p slot, at the place of JBM's (layout_offset()) and of its size.
 * @retval -ENOENT It runs something else: the original slot, or nothing.
 */
int ftab_running(const struct ftab *t, enum ftab_slot *slot);

/**
 * @brief Whether a table at 0x0 is as on every watch JBM installs on, and stays as it is for good.
 *
 * It runs partition 4, slot A, at the place of JBM's slot A (layout_offset()), an image the boot
 * loader runs as it is (ftab_image_plain()) and copies at least as much of as that slot
 * holds; and its boot loader is where the devicetree has it. Never where no table said where JBM's
 * slots are (layout_known()).
 *
 * @param main The table at 0x0, as ftab_read() read it.
 *
 * @return true if it is.
 */
bool ftab_main_known(const struct ftab *main);

/**
 * @brief Put JBM's two slots into a table of the watch's own: partitions 4 and 8 and their image
 * headers as ftab_template() has them, in their places (layout_offset()), with no image yet; all
 * else stays.
 *
 * @param t The table.
 */
void ftab_put_slots(struct ftab *t);

/**
 * @brief The flash address of a partition's image header, as running_imgs has it: in the table at
 * 0x0, for the backup too.
 *
 * @param part The partition, FTAB_PART_*.
 *
 * @return The address, as the boot ROM reads it.
 */
uint32_t ftab_img_addr(int part);

/**
 * @brief Page @p off of what goes into the backup's partition for @p t, to run @p running: the
 * table, erased bytes, and the state at FTAB_INFO_OFFSET.
 *
 * As ftab_write() writes the backup, for a writer of its own, JBM's restore of the watch's own
 * firmware and its way back in PRE_KERNEL_1, which write the pages of the table and then the
 * state's.
 *
 * @param page Set to @p size bytes, a page.
 *
 * @param t       The table.
 * @param running The slot the backup is to run.
 * @param off     Where in the partition, a page's multiple.
 * @param size    Bytes of a page.
 */
void ftab_backup_page(const struct ftab *t, enum ftab_slot running, uint32_t off, uint8_t *page,
		      size_t size);

/**
 * @brief Whether an image header of the watch's own firmware is one the boot loader runs as it
 * is, from partition @p p: plain, copied to FTAB_CODE_XIP, of a length that fits.
 *
 * @param img The image header.
 * @param p   Its partition.
 *
 * @return true if it runs as it is.
 */
bool ftab_image_plain(const struct ftab_img *img, const struct ftab_part *p);

/**
 * @brief Whether the first two words of such an image are an Arm vector table's: the initial
 * stack pointer in the HCPU's SRAM, a Thumb reset vector inside the image, as the code's
 * 0x10000000 alias has it.
 *
 * @param img The image header.
 * @param vec The image's first two words.
 *
 * @return true if they are.
 */
bool ftab_image_vectors(const struct ftab_img *img, const uint32_t vec[2]);

/**
 * @brief Check that a table can be written.
 *
 * @param t The table.
 * @retval 0 Its magic is right, running_imgs[HCPU] points at a slot whose image has a length
 *         that fits in it, the other slot's length (0 for no image) fits in that slot, and
 *         the boot loader's entries are there, as only the device's own table has them.
 * @retval -EINVAL It is not.
 */
int ftab_check(const struct ftab *t);

/**
 * @brief Write the backup to the flash, and read it back.
 *
 * Erases the partition's first block and writes the table there, each page read back and compared
 * before the next, then the slot that runs, at FTAB_INFO_OFFSET, in the same way: the boot loader
 * takes the backup by the magics alone, so that the second must not be there with a table that is
 * not whole. Where a page fails, the block is erased again and the boot loader goes by the table
 * at 0x0. The table must pass ftab_check(). Not through the storage thread: the caller is the only
 * one writing the flash at that time. There is no such call for the table at 0x0.
 *
 * @param t The table to write.
 * @param running The slot the backup says runs.
 * @retval 0 Written and read back the same.
 * @retval -EINVAL @p t does not pass ftab_check().
 * @retval -ENOENT There is no such partition, or its flash is not there.
 * @retval -EIO Read back other than written.
 * @retval <0 The flash's error, the first one.
 */
int ftab_write(const struct ftab *t, enum ftab_slot running);

/**
 * @brief Make JBM in a slot the one the watch boots, through the backup.
 *
 * Reads the table at 0x0 and writes it as the backup at 0x20000, which the boot loader goes by,
 * but for its code slots (ftab_put_slots()), @p length as the slot's image and the slot running:
 * all else of it stays, its boot loader checked to be where the devicetree has it. Over a backup of
 * JBM's own, the other slot keeps its image. Until the backup's state, its last page, is in, the
 * watch boots what the table at 0x0 says, JBM's slot A (ftab_main_known()).
 *
 * @param slot The slot JBM is in.
 * @param length JBM's image length in bytes, which the boot loader copies into the
 *        PSRAM.
 * @retval 0 Written and read back the same.
 * @retval -EBADMSG The table at 0x0 is not valid: nothing written.
 * @retval -EINVAL The device's boot loader is not where the devicetree has it, the slots are not
 *         in the places the table at 0x0 is for (layout_choose()), or @p length does not fit the
 *         slot: nothing written.
 * @retval <0 ftab_read()'s or ftab_write()'s error.
 */
int ftab_install(enum ftab_slot slot, uint32_t length);

#endif /* DRIVERS_SIFLI_FTAB_H */
