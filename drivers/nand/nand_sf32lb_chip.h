/* SPDX-License-Identifier: GPL-3.0-only */
/*
 * Copyright (c) 2026 Troy Mitchell <me@troy-y.org>
 *
 * The SPI NAND chips the SF32LB52's MPI2 driver knows (drivers/nand/nand_sf32lb_mpi.c): those of
 * hal_sifli's nand_table.c, the table SiFli's boot ROM and boot loader go by, a chip found by its
 * READ ID, then told by its command type and its flags there. A chip not in the table is read as
 * every SPI NAND reads, on one line, of the size its ONFI parameter page gives, and changed only in
 * the one block that is unlocked (nand_unlock(), nand_early_unlock()).
 * Without hal_sifli's headers, which are kept out of the driver's way: nand_sf32lb_chip.c alone
 * includes them.
 */
#ifndef NAND_SF32LB_CHIP_H
#define NAND_SF32LB_CHIP_H

#include <errno.h>
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

/** The type of a chip not in the table */
#define SF32LB_NAND_GENERIC (-1)

/*
 * An ONFI parameter page, as SPI NANDs that have one show it: page 1 of the chip while OTP_EN
 * is set in its mode register, three copies of 256 bytes from column 0
 */
#define SF32LB_NAND_ONFI_ROW	1U
#define SF32LB_NAND_ONFI_OTP_EN 0x40U
#define SF32LB_NAND_ONFI_SIZE	256U
#define SF32LB_NAND_ONFI_COPIES 3U

/**
 * A command as MPI2 sends it, as hal_sifli's FLASH_CMD_CFG_T has it: its phases' lines, 0 for
 * none, 1, 2, or 3 for four; the address's bytes less one; the dummy cycles.
 */
struct sf32lb_nand_cmd {
	uint8_t opcode;
	uint8_t ins_lines;
	uint8_t addr_lines;
	uint8_t addr_size;
	uint8_t dummy;
	uint8_t data_lines;
};

/** How the chip's status register says what its ECC did: hal_sifli's NAND_ECC_MODE_T */
enum sf32lb_nand_ecc {
	/* Bits 4-5: 0 none, 1 corrected, else too many */
	SF32LB_NAND_ECC_2_T1,
	/* Bits 4-5: 0 none, 1 or 3 corrected, 2 too many */
	SF32LB_NAND_ECC_2_T2,
	/* Bits 4-6: 0 none, 1, 3 or 5 corrected, else too many */
	SF32LB_NAND_ECC_3_T1,
	/* Bits 4-6: 0 none, 7 too many, else corrected */
	SF32LB_NAND_ECC_3_T2,
	/*
	 * Bits 4-7: low two 0 none, 1 corrected (4 more than the high two), 3 corrected (8), 2 too
	 * many
	 */
	SF32LB_NAND_ECC_4_T1,
	/* Bits 4-7: the bits corrected, more than 8 too many */
	SF32LB_NAND_ECC_4_T2,
	/* Bits 4-5: 0 none, 1 corrected (2 at most), 2 corrected (6 at most), 3 too many */
	SF32LB_NAND_ECC_2_T3,
};

/** A chip, as the driver drives it */
struct sf32lb_nand_chip {
	/** Its READ ID: maker, then the two bytes of the device */
	uint8_t id[3];
	/** hal_sifli's command type of the chip, 0 to 5, or SF32LB_NAND_GENERIC */
	int8_t type;
	/** The read of the chip's cache, through MPI2's window */
	struct sf32lb_nand_cmd read;
	/** The feature registers: status, block protection, and the mode of mode_set */
	uint8_t status_reg;
	uint8_t protect_reg;
	uint8_t mode_reg;
	/** The bits of mode_reg to set: four lines, reads from the cache, the ECC */
	uint8_t mode_set;
	enum sf32lb_nand_ecc ecc;
	/** Whether an odd block's cache is its plane's, bit 12 of a column */
	bool plane_select;
	uint32_t page_size;
	uint32_t pages_per_block;
	uint32_t blocks;
	/** The spare bytes of a page: past them the cache reads what the chip makes of it */
	uint16_t spare_size;
	/** The spare bytes a write may give */
	uint16_t spare_write;
};

/**
 * @brief The chip of a READ ID, from hal_sifli's table.
 *
 * @retval 0       Found, @p chip filled in.
 * @retval -ENOENT Not in the table.
 */
int sf32lb_nand_chip_find(const uint8_t id[3], struct sf32lb_nand_chip *chip);

/**
 * @brief A chip not in the table, of READ ID @p id: read with hal_sifli's single line READ FROM
 * CACHE, with nothing of the chip set up, its ECC status read from the bits 4 and 5 every chip of
 * the table has it in; changed never, spare_write 0. Its size is not known: none, until
 * sf32lb_nand_chip_onfi() gives it.
 */
void sf32lb_nand_chip_generic(const uint8_t id[3], struct sf32lb_nand_chip *chip);

/**
 * @brief The size of a chip not in the table, as its ONFI parameter page says it: the first of
 * its copies whose signature and CRC check gives @p chip its pages, their spare bytes, its
 * blocks of pages and its blocks; nothing else of @p chip changes.
 *
 * @param page The parameter page as read, @p len bytes, up to SF32LB_NAND_ONFI_COPIES copies.
 *
 * @retval 0        @p chip's size filled in.
 * @retval -ENOENT  No copy checks: no parameter page.
 * @retval -ENOTSUP A page that checks, of a chip the driver cannot read as one: more than one
 *                  die or plane, pages not of 2 or 4 KB, no spare bytes or more than 256, blocks
 *                  not of 32 to 256 pages, more rows than three bytes address.
 */
int sf32lb_nand_chip_onfi(const uint8_t *page, size_t len, struct sf32lb_nand_chip *chip);

/** Whether an ID is what a bus with no chip on it reads: all low, or all high */
static inline bool sf32lb_nand_no_chip(const uint8_t id[3])
{
	return (id[0] | id[1] | id[2]) == 0U || (id[0] & id[1] & id[2]) == 0xffU;
}

/**
 * How sf32lb_nand_onfi_read() reaches the chip: as the driver does, or as its early operations do,
 * each with its own registers' accesses and its own waits, all bounded. Each returns 0, or a
 * negative errno for a chip or a controller that does not answer in time.
 */
struct sf32lb_nand_io {
	int (*get_feature)(void *ctx, uint8_t reg, uint8_t *value);
	int (*set_feature)(void *ctx, uint8_t reg, uint8_t value);
	/** Until the chip is no longer busy, as long as a page read takes at most */
	int (*ready)(void *ctx);
	/** RESET, and until the chip is no longer busy */
	int (*reset)(void *ctx);
	/** PAGE READ of a row, and until it is in the chip's cache */
	int (*page_read)(void *ctx, uint32_t row);
	/** The first @p len bytes of the chip's cache, on one line */
	void (*read_cache)(void *ctx, void *buf, size_t len);
};

/** How sf32lb_nand_onfi_read() left the chip's mode register */
enum sf32lb_nand_mode {
	/** As it was, read back so, or never changed */
	SF32LB_NAND_MODE_BACK,
	/** It did not go back: the chip was reset, which leaves its OTP mode and its settings */
	SF32LB_NAND_MODE_RESET,
	/** The chip may still be in its OTP mode: not to be used */
	SF32LB_NAND_MODE_STUCK,
};

/**
 * @brief The size of a chip not in the table (sf32lb_nand_chip_generic()), read from its parameter
 * page: page 1 as OTP_EN in the mode register shows it. No other bit of the register is changed;
 * OTP_EN is read back set before the page is read, so that it is never page 1 of the chip itself;
 * and the register is put back whatever the read came to, and read back.
 *
 * Winbond's W25M is not asked: two dies under one ID, each with a parameter page of one die, the
 * second behind a die select nothing here sends, and which the page does not tell of.
 *
 * @param io   How the chip is reached.
 * @param ctx  For @p io's functions.
 * @param chip The chip; its size filled in with 0 only.
 * @param buf  Room for the page, SF32LB_NAND_ONFI_COPIES * SF32LB_NAND_ONFI_SIZE bytes.
 * @param mode How the mode register was left.
 *
 * @retval 0        @p chip's size filled in.
 * @retval -ENOENT  No page that checks, or no OTP mode to show one in.
 * @retval -ENOTSUP A chip that cannot be read as one (sf32lb_nand_chip_onfi()), or a W25M.
 * @retval <0       The chip does not answer; or its OTP mode stays on, SF32LB_NAND_MODE_STUCK.
 */
int sf32lb_nand_onfi_read(const struct sf32lb_nand_io *io, void *ctx, struct sf32lb_nand_chip *chip,
			  uint8_t *buf, enum sf32lb_nand_mode *mode);

/** The row of a page, as PAGE READ, PROGRAM EXECUTE and BLOCK ERASE take it */
static inline uint32_t sf32lb_nand_row(const struct sf32lb_nand_chip *chip, uint32_t block,
				       uint32_t page)
{
	return block * chip->pages_per_block + page;
}

/** The column of byte @p offset of a page of @p block in the chip's cache */
static inline uint32_t sf32lb_nand_column(const struct sf32lb_nand_chip *chip, uint32_t block,
					  uint32_t offset)
{
	return offset | (chip->plane_select && (block & 1U) ? (1U << 12) : 0U);
}

/**
 * @brief What the chip's status register says of the page just read, as nand_read() returns
 * it, as hal_sifli's HAL_NAND_CHECK_ECC() tells it.
 *
 * @return 0 for nothing corrected, the bits corrected, at least 1, or -EBADMSG for too many.
 */
static inline int sf32lb_nand_ecc_result(enum sf32lb_nand_ecc ecc, uint8_t status)
{
	unsigned int v;

	switch (ecc) {
	case SF32LB_NAND_ECC_3_T1:
		v = (status & 0x70U) >> 4;
		return v == 0 ? 0 : (v == 1 || v == 3 || v == 5) ? 1 : -EBADMSG;
	case SF32LB_NAND_ECC_3_T2:
		v = (status & 0x70U) >> 4;
		return v == 0 ? 0 : v == 7 ? -EBADMSG : 1;
	case SF32LB_NAND_ECC_4_T1:
		v = (status & 0xf0U) >> 4;
		switch (v & 3U) {
		case 0:
			return 0;
		case 1:
			return (int)(v >> 2) + 4;
		case 3:
			return 8;
		default:
			return -EBADMSG;
		}
	case SF32LB_NAND_ECC_4_T2:
		v = (status & 0xf0U) >> 4;
		return v <= 8 ? (int)v : -EBADMSG;
	case SF32LB_NAND_ECC_2_T2:
		v = (status & 0x30U) >> 4;
		return v == 0 ? 0 : v == 2 ? -EBADMSG : 1;
	case SF32LB_NAND_ECC_2_T3:
		v = (status & 0x30U) >> 4;
		return v == 0 ? 0 : v == 1 ? 2 : v == 2 ? 6 : -EBADMSG;
	case SF32LB_NAND_ECC_2_T1:
	default:
		v = (status & 0x30U) >> 4;
		return v == 0 ? 0 : v == 1 ? 1 : -EBADMSG;
	}
}

#endif /* NAND_SF32LB_CHIP_H */
