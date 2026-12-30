/* SPDX-License-Identifier: GPL-3.0-only */
/*
 * Copyright (c) 2026 Troy Mitchell <me@troy-y.org>
 */

/**
 * @file
 * @brief The simulator's fake NAND as a file of the host: what the firmware's driver
 * (nand_sim.c) reads and writes as it runs, and what the host's tools (ports/host/sysflash.c)
 * put the /sys image into before it starts. Plain C, for both.
 *
 * The chip is the Pro Max's, an HSESYHDSW1G (ID 3c d1 d1): 1024 blocks of 64 pages of 2048 bytes,
 * 128 MB, and 128 spare bytes a page. The file holds, one after the other:
 *   - the pages' data, page n (block * 64 + page) at n * 2048: the 128 MB of the chip in order;
 *   - the pages' spare bytes, page n's at 128 MB + n * 128;
 *   - struct sim_nand_meta: which pages are written, which blocks have worn out, which pages
 *     read with bits wrong, and a power cut the host armed.
 * A page not written since its block was last erased reads as 0xff whatever the file has there:
 * an erase only clears the page's bits in the meta, and the file's holes take no disk. All
 * numbers are little endian, as on the bridge host.
 *
 * A file of another chip, of its own geometry (struct sim_nand_geometry), is laid out the same
 * way by it: its data, its spare bytes, then the meta, whose bitmaps are of its blocks and
 * pages, worn[blocks / 8] right after the head's 64 bytes, then written[pages / 8], then odd[].
 * The watch's chip so laid out is struct sim_nand_meta byte for byte. The firmware is given the
 * geometry through devicetree, as are the host's tools (tools/simnand.py --geometry); the head
 * says it too, and a file whose head does not is refused.
 */
#ifndef DRIVERS_SIM_NAND_FILE_H
#define DRIVERS_SIM_NAND_FILE_H

#include <stddef.h>
#include <stdint.h>

/** The watch's chip: bytes of data a page. */
#define SIM_NAND_PAGE_SIZE 2048u
/** The watch's chip: spare bytes a page. */
#define SIM_NAND_SPARE_SIZE 128u
/** The watch's chip: pages a block. */
#define SIM_NAND_PAGES_PER_BLOCK 64u
/** The watch's chip: its blocks. */
#define SIM_NAND_BLOCKS 1024u
/** The watch's chip: its pages. */
#define SIM_NAND_PAGES (SIM_NAND_BLOCKS * SIM_NAND_PAGES_PER_BLOCK)
/** The watch's chip: bytes of data, its spare bytes not counted. */
#define SIM_NAND_SIZE (SIM_NAND_PAGES * SIM_NAND_PAGE_SIZE)

/** The ECC: bits it corrects in each step. */
#define SIM_NAND_ECC_BITS 8u
/** The ECC: bytes of a step. */
#define SIM_NAND_ECC_STEP 512u
/** The ECC: steps a page. */
#define SIM_NAND_ECC_STEPS (SIM_NAND_PAGE_SIZE / SIM_NAND_ECC_STEP)

/** Pages at most that read with bits wrong, or were cut off as they were written, at a time. */
#define SIM_NAND_ODD_PAGES 128u

/** What struct sim_nand_meta's magic holds. */
#define SIM_NAND_MAGIC "JanusOS fakeNAND"
/** The version of the file's layout, struct sim_nand_meta's version. */
#define SIM_NAND_VERSION 1u

/** Where in the file the watch's chip's data starts. */
#define SIM_NAND_DATA_OFF 0ull
/** Where in the file the watch's chip's spare bytes start. */
#define SIM_NAND_SPARE_OFF ((unsigned long long)SIM_NAND_SIZE)
/** Where in the file the watch's chip's meta starts. */
#define SIM_NAND_META_OFF \
	(SIM_NAND_SPARE_OFF + (unsigned long long)SIM_NAND_PAGES * SIM_NAND_SPARE_SIZE)

/**
 * The chip the fake NAND plays: what its driver makes of it, not what the file holds, which is laid
 * out the same. For the tests of what is done with a chip the watch's driver does not know.
 */
enum sim_nand_chip {
	/** One the driver knows, the watch's */
	SIM_NAND_CHIP_KNOWN = 0,
	/** Not in the driver's table: only read, but for the block that is unlocked */
	SIM_NAND_CHIP_UNLISTED = 1,
	/** Not in the table, its blocks twice the board's: only read, no early operations */
	SIM_NAND_CHIP_UNLISTED_LARGE = 2,
	/** Not in the table, and not telling its size: no device, no early operations */
	SIM_NAND_CHIP_NO_SIZE = 3,
};

/** Which writes and erases a power cut, or a count, takes in. */
enum sim_nand_kind {
	SIM_NAND_ANY = 0,
	SIM_NAND_WRITES = 1,
	SIM_NAND_ERASES = 2,
};

/**
 * Writes or erases of pages first to first + pages, physical pages counted through the chip
 * (block * 64 + page); pages 0 for the whole chip. An erase is in it if its block has a page in
 * it.
 */
struct sim_nand_filter {
	uint8_t kind;
	uint8_t pad[3];
	uint32_t first;
	uint32_t pages;
};

/**
 * struct sim_nand_cut's stop for no cut but a write that goes in wrong, the chip saying it is
 * done: the bits of its byte wrong_at turned, read so without an error, as a chip whose ECC is off,
 * as one not known may have it, gives it back; an erase so armed is made as ever.
 */
#define SIM_NAND_CUT_WRONG 2

/**
 * struct sim_nand_cut's stop for no cut but a write or an erase that fails: its block is worn out
 * from it on, as sim_nand_wear_out() has it.
 */
#define SIM_NAND_CUT_FAIL 3

/**
 * A power cut armed: in the middle of the nth write or erase of filter from now, n 0 for none;
 * then the board starts over, or with stop the simulator stops (see #SIM_NAND_CUT_WRONG and
 * #SIM_NAND_CUT_FAIL for the other stops).
 */
struct sim_nand_cut {
	uint32_t n;
	struct sim_nand_filter filter;
	uint8_t stop;
	uint8_t pad;
	/* Of #SIM_NAND_CUT_WRONG, the byte of the page */
	uint16_t wrong_at;
};

/** A page that does not read back as written. */
struct sim_nand_odd {
	/* block * 64 + page */
	uint32_t page;
	/* Bits wrong in each ECC step: up to SIM_NAND_ECC_BITS the ECC corrects them */
	uint8_t flips[SIM_NAND_ECC_STEPS];
	/* Cut off as it was written, by a power cut or a write that failed: never reads right */
	uint8_t torn;
	uint8_t pad[3];
};

/** The watch's chip's meta, after its data and spare bytes in the file. */
struct sim_nand_meta {
	char magic[16];
	uint32_t version;
	uint32_t page_size;
	uint32_t spare_size;
	uint32_t pages_per_block;
	uint32_t blocks;
	/* Entries of odd[] in use, the first ones */
	uint32_t odd_count;
	/*
	 * A power cut armed by the host before the board started (tools/simnand.py), taken by the
	 * board as it starts and cleared from the file then: once
	 */
	struct sim_nand_cut armed;
	/* The chip it plays, enum sim_nand_chip */
	uint8_t chip;
	uint8_t pad[3];
	/* Blocks worn out, bit b of byte b / 8: their erases and writes fail */
	uint8_t worn[SIM_NAND_BLOCKS / 8];
	/* Pages written since their block was last erased, bit n of byte n / 8 */
	uint8_t written[SIM_NAND_PAGES / 8];
	struct sim_nand_odd odd[SIM_NAND_ODD_PAGES];
};

/** The size of a file of the watch's chip. */
#define SIM_NAND_FILE_SIZE (SIM_NAND_META_OFF + sizeof(struct sim_nand_meta))

/** A chip's shape, the file's layout by it. */
struct sim_nand_geometry {
	uint32_t page_size;
	uint32_t spare_size;
	uint32_t pages_per_block;
	uint32_t blocks;
};

/** The watch's chip's geometry, as an initializer of struct sim_nand_geometry. */
#define SIM_NAND_GEOMETRY_WATCH \
	{ SIM_NAND_PAGE_SIZE, SIM_NAND_SPARE_SIZE, SIM_NAND_PAGES_PER_BLOCK, SIM_NAND_BLOCKS }

/** The head of the meta: its first 64 bytes, as struct sim_nand_meta has them. */
#define SIM_NAND_HEAD_SIZE 64u

/**
 * @brief A chip's pages.
 *
 * @param g The chip's geometry.
 *
 * @return Its blocks times its pages a block.
 */
static inline uint64_t sim_nand_pages(const struct sim_nand_geometry *g)
{
	return (uint64_t)g->blocks * g->pages_per_block;
}

/**
 * @brief Where in a chip's file its spare bytes start.
 *
 * @param g The chip's geometry.
 *
 * @return The offset in the file, right after the data of every page.
 */
static inline uint64_t sim_nand_spare_off(const struct sim_nand_geometry *g)
{
	return sim_nand_pages(g) * g->page_size;
}

/**
 * @brief Where in a chip's file its meta starts.
 *
 * @param g The chip's geometry.
 *
 * @return The offset in the file, right after the spare bytes of every page.
 */
static inline uint64_t sim_nand_meta_off(const struct sim_nand_geometry *g)
{
	return sim_nand_spare_off(g) + sim_nand_pages(g) * g->spare_size;
}

/**
 * @brief Where in a chip's meta its bitmap of worn blocks is.
 *
 * @param g The chip's geometry.
 *
 * @return The offset from the meta's start: right after the head.
 */
static inline uint64_t sim_nand_worn_at(const struct sim_nand_geometry *g)
{
	(void)g;
	return SIM_NAND_HEAD_SIZE;
}

/**
 * @brief Where in a chip's meta its bitmap of written pages is.
 *
 * @param g The chip's geometry.
 *
 * @return The offset from the meta's start: right after the worn blocks' bitmap.
 */
static inline uint64_t sim_nand_written_at(const struct sim_nand_geometry *g)
{
	return SIM_NAND_HEAD_SIZE + g->blocks / 8;
}

/**
 * @brief Where in a chip's meta its odd pages are.
 *
 * @param g The chip's geometry.
 *
 * @return The offset from the meta's start: right after the written pages' bitmap.
 */
static inline uint64_t sim_nand_odd_at(const struct sim_nand_geometry *g)
{
	return sim_nand_written_at(g) + sim_nand_pages(g) / 8;
}

_Static_assert(offsetof(struct sim_nand_meta, written) ==
			       SIM_NAND_HEAD_SIZE + SIM_NAND_BLOCKS / 8 &&
		       offsetof(struct sim_nand_meta, odd) ==
			       SIM_NAND_HEAD_SIZE + SIM_NAND_BLOCKS / 8 + SIM_NAND_PAGES / 8,
	       "the watch's meta laid out as any chip's");

/* The layout of before the armed power cut and the chip played, the same: what was its pad is 0 */
_Static_assert(offsetof(struct sim_nand_meta, worn) == 64, "the meta's layout");

#endif /* DRIVERS_SIM_NAND_FILE_H */
