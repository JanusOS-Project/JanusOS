/* SPDX-License-Identifier: GPL-3.0-only */
/*
 * Copyright (c) 2026 Troy Mitchell <me@troy-y.org>
 */

/**
 * @file
 * @brief The parts of the flash JBM reads and writes, by name, and the one place it writes
 * them.
 *
 * Every erase and write of JBM goes through region_erase() and region_write(), which refuse
 * what JBM must never touch. The one exception is the backup table, which slots_run() writes
 * (slots.h), and restoring the watch's own firmware, once all else has stopped.
 */
#ifndef JBM_REGION_H
#define JBM_REGION_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

/**
 * The parts of the flash, each a partition of the devicetree's, the four slots where the watch has
 * them (boot/layout.h).
 */
enum region {
	/*
	 * The two tables the boot ROM and the bootloader read. The one at 0x0 is never written, by
	 * anything; the backup only as above
	 */
	REGION_FTAB,
	REGION_FTAB_BACKUP,
	/*
	 * Over the original sys volume, its settings and some of its payment data, until JanusOS
	 * is confirmed and erases them: never written here
	 */
	REGION_CRASH,
	REGION_LOG,
	/* Where JanusOS goes, its two slots, over the original slot B and past it */
	REGION_CODE_A,
	REGION_CODE_B,
	/* JanusOS's /sys */
	REGION_SYS,
	/*
	 * JBM's own two slots, over the original slot A: slot A where that begins, which the table
	 * at 0x0 runs; the backup table runs either
	 */
	REGION_JBM_A,
	REGION_JBM_B,
	/* What the watch's firmware said of it, written once at the takeover (devinfo.h) */
	REGION_DEVINFO,
	/* /user, JanusOS's once the record has USER_READY, the original before: never written */
	REGION_USER,
	REGION_COUNT,
};

/**
 * The start of the part of the flash that stays the original for good: its tables, its boot
 * loader, its payment data and its sys volume. Nothing JBM does writes there but the backup table;
 * over the original two code slots after it are JBM's slots and JanusOS's.
 */
#define REGION_KEEP_START 0x0u
/** The end of the part of the flash that stays the original, see #REGION_KEEP_START. */
#define REGION_KEEP_END 0x2C0000u

/**
 * @brief Open every region, the slots in the places the watch's tables are for (layout_choose()).
 *
 * Once: called again, as by the fallback first and the install after, it opens them again
 * only.
 *
 * @return 0, or a negative errno if one is not in the devicetree's flash.
 */
int region_init(void);

/**
 * @brief A region's name, for the log.
 *
 * @param r The region.
 *
 * @return Its partition's name.
 */
const char *region_name(enum region r);

/**
 * @brief Where a region starts in the flash.
 *
 * @param r The region.
 *
 * @return Its offset in bytes.
 */
uint32_t region_offset(enum region r);

/**
 * @brief A region's size.
 *
 * @param r The region.
 *
 * @return Its bytes.
 */
uint32_t region_size(enum region r);

/**
 * @brief The flash's erase block, the same for every region.
 *
 * @return Its bytes.
 */
uint32_t region_block(void);

/** The flash's page, the same for every region: what a write is a multiple of. */
#define REGION_PAGE 2048u

/**
 * @brief Where the boot record is in the flash: janus_boot's to write (boot/record.h), in no
 * region, for what is not to be written over it.
 *
 * @return Its offset in bytes.
 */
uint32_t region_record_offset(void);

/**
 * @brief The boot record's size in the flash, see region_record_offset().
 *
 * @return Its bytes.
 */
uint32_t region_record_size(void);

/**
 * @brief Read from a region.
 *
 * @param r   The region.
 * @param off Where in it.
 * @param buf Where the bytes go.
 * @param len How many.
 *
 * @return 0; -ENODEV if the region is not open; the flash's negative errno.
 */
int region_read(enum region r, uint32_t off, void *buf, size_t len);

/**
 * @brief Read len bytes of the flash at off, in no region: the watch's own firmware, read only.
 *
 * @param off Where in the flash.
 * @param buf Where the bytes go.
 * @param len How many.
 *
 * @return 0; -ENODEV if the flash is not open; the flash's negative errno.
 */
int region_flash_read(uint32_t off, void *buf, size_t len);

/**
 * @brief The flash's size, as the chip it is on has it (the NAND's blocks less the bad-block
 * manager's spare ones), whatever the partition table is for.
 *
 * @return Its bytes, 0 if there is no flash.
 */
uint64_t region_flash_size(void);

/**
 * @brief Erase len bytes of a region from off, both whole blocks, as the flash takes them.
 *
 * @param r   The region.
 * @param off Where in it.
 * @param len How many bytes.
 *
 * @return 0; -EPERM, and nothing changed, past the region, for anything in
 *         #REGION_KEEP_START..#REGION_KEEP_END, for the tables, and for a slot where no table says
 *         where it is (layout_known()); -ECANCELED after
 *         region_stop(); another negative errno if the flash fails.
 */
int region_erase(enum region r, uint32_t off, size_t len);

/**
 * @brief Write len bytes of a region at off, a page's multiple, as the flash takes them.
 *
 * @param r   The region.
 * @param off Where in it.
 * @param buf The bytes.
 * @param len How many.
 *
 * @return As region_erase().
 */
int region_write(enum region r, uint32_t off, const void *buf, size_t len);

/**
 * How a long erase is watched (region_erase_blocks()): before each block, whether to stop there;
 * after each, how many of all are erased, for a screen, and 0 of 0 once it ends. Either may be
 * NULL.
 */
struct region_watch {
	bool (*stop)(void);
	void (*erased)(uint32_t done, uint32_t total);
};

/**
 * @brief Erase len bytes of r from its start, rounded up to whole blocks, a block at a time, as
 * region_erase() does each: the watchdog fed and the threads below the caller's let run between
 * two, w told of each.
 *
 * @param r   The region.
 * @param len How many bytes.
 * @param w   How it is watched.
 *
 * @return 0, -EINTR once w asked to stop, or region_erase()'s error.
 */
int region_erase_blocks(enum region r, uint32_t len, const struct region_watch *w);

/**
 * @brief Start a change to the flash made elsewhere than here, janus_boot's boot record (in a
 * partition of its own, which no region is); region_release() ends it.
 *
 * @return 0, or -ECANCELED, not held, once region_stop() has been called.
 */
int region_hold(void);

/** @brief End a change region_hold() started. */
void region_release(void);

/**
 * @brief Stop JBM's changes to the flash: waits for the one under way, and from then on
 * region_erase(), region_write() and region_hold() return -ECANCELED.
 *
 * For good: the watch restarts after, but where the restore it was for failed before anything
 * else began.
 */
void region_stop(void);

/** @brief After region_stop(), for a restore that failed before JBM began: writing again. */
void region_go_on(void);

/**
 * @brief Erase the backup table, ftab-backup, as region_erase() does, but only after
 * region_stop(): the restore of the watch's own firmware, and nothing else.
 *
 * @param off Where in the table.
 * @param len How many bytes.
 *
 * @return 0; -EPERM before region_stop(); -EINVAL past the table; another negative errno if
 *         the flash fails.
 */
int region_restore_erase(uint32_t off, size_t len);

/**
 * @brief Write the backup table, ftab-backup, as region_write() does, but only after
 * region_stop().
 *
 * @param off Where in the table.
 * @param buf The bytes.
 * @param len How many.
 *
 * @return As region_restore_erase().
 */
int region_restore_write(uint32_t off, const void *buf, size_t len);

#endif /* JBM_REGION_H */
