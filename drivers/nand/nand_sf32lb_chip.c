// SPDX-License-Identifier: GPL-3.0-only
/*
 * Copyright (c) 2026 Troy Mitchell <me@troy-y.org>
 *
 * The chips of hal_sifli's nand_table.c as the MPI2 driver drives them, see
 * nand_sf32lb_chip.h. A chip's row in the table, found as hal_sifli's HAL_FLASH_Init()
 * finds it, gives its size and its flags (FLASH_RDID_TYPE_T); its command type, the index of
 * the row's list, gives the commands and the feature registers' bits (SPI_FLASH_FACT_CFG_T), as
 * hal_sifli's HAL_NAND_*() functions use them: the cache read through MPI2's window with the
 * type's 4READ, four lines set where the type has a bit for it, reads from the cache where it
 * has one for that, and the ECC on.
 */
#include "nand_sf32lb_chip.h"

#include <zephyr/sys/util.h>

/*
 * On SiFli's chips the MPI headers flash_table.h includes want the HAL's types first; after
 * Zephyr's, whose IS_ALIGNED() it keeps
 */
#ifdef CONFIG_SOC_FAMILY_SF32
#include <bf0_hal.h>
#endif
#include <flash_table.h>

#include <string.h>

/* The feature registers every type of the table has */
#define STATUS_REG  0xc0U
#define PROTECT_REG 0xa0U
#define MODE_REG    0xb0U

/*
 * The chips hal_sifli's table leaves out, of those the watches have. Their list is the one of
 * type 1 (BUF, QE, EB with 2 dummy), which is the HYF1GQ4 family's.
 */
static FT_CONST struct {
	FLASH_RDID_TYPE_T row;
	uint8_t type;
} s_more[] = {
	{ { 0xc8, 0xa1, 0x48, 0x00, 128U * 1024U * 1024U }, 1 },
	{ { 0xc8, 0xb1, 0x48, 0x00, 128U * 1024U * 1024U }, 1 },
};

static const FLASH_RDID_TYPE_T *more_row(const uint8_t id[3], uint8_t *type)
{
	for (size_t i = 0; i < ARRAY_SIZE(s_more); i++) {
		if (s_more[i].row.manufacture_id == id[0] && s_more[i].row.memory_type == id[1] &&
		    s_more[i].row.memory_density == id[2]) {
			*type = s_more[i].type;
			return &s_more[i].row;
		}
	}
	return NULL;
}

static struct sf32lb_nand_cmd cmd_of(const FLASH_CMD_CFG_T *c)
{
	return (struct sf32lb_nand_cmd){
		.opcode = c->cmd,
		.ins_lines = c->ins_mode,
		.addr_lines = c->addr_mode,
		.addr_size = c->addr_size,
		.dummy = c->dummy_cycle,
		.data_lines = c->data_mode,
	};
}

int sf32lb_nand_chip_find(const uint8_t id[3], struct sf32lb_nand_chip *chip)
{
	FT_CONST FLASH_RDID_TYPE_T *row;
	const SPI_FLASH_FACT_CFG_T *t;
	uint8_t type = 0;

	/* As HAL_FLASH_Init() asks: the maker, the density (the third byte), the type (second) */
	row = spi_nand_get_rdid(id[0], id[2], id[1], &type);
	if (row == NULL)
		row = more_row(id, &type);
	if (row == NULL)
		return -ENOENT;
	t = &nand_cmd_table_list[type];
	memset(chip, 0, sizeof(*chip));
	memcpy(chip->id, id, sizeof(chip->id));
	chip->type = (int8_t)type;
	chip->read = cmd_of(&t->cmd_cfg[SPI_FLASH_CMD_4READ]);
	chip->status_reg = t->status_reg;
	chip->protect_reg = t->protect_reg;
	chip->mode_reg = t->mode_reg;
	chip->mode_set = t->qe_mod_mask | t->buf_mod_mask | t->ecc_en_mask;
	chip->ecc = (enum sf32lb_nand_ecc)((row->ext_flags & NAND_ECC_FULL_RESERVED) >>
					   NAND_ECC_START_POS);
	chip->page_size = (row->ext_flags & BIG_PAGE_FLAG) ? 4096U : 2048U;
	chip->pages_per_block = (row->ext_flags & BIG_BLK_FLAG) ? 128U : 64U;
	chip->blocks = row->mem_size / (chip->page_size * chip->pages_per_block);
	/*
	 * hal_sifli selects the plane by bit 17 of the address, the block's lowest bit only where
	 * a block is 128 KB: the table has the flag on no other chip
	 */
	chip->plane_select = (row->ext_flags & PLANE_SELEC_FLAG) != 0 &&
			     chip->page_size * chip->pages_per_block == SPI_NAND_BLK_SIZE;
	/* The spare bytes the type's chips have, all theirs to write */
	chip->spare_size = t->oob_size;
	chip->spare_write = t->oob_size;
	return 0;
}

void sf32lb_nand_chip_generic(const uint8_t id[3], struct sf32lb_nand_chip *chip)
{
	memset(chip, 0, sizeof(*chip));
	memcpy(chip->id, id, sizeof(chip->id));
	chip->type = SF32LB_NAND_GENERIC;
	/* Type 0's READ, 03h, the column in two bytes, then a dummy byte, all on one line */
	chip->read = cmd_of(&nand_cmd_table_list[0].cmd_cfg[SPI_FLASH_CMD_READ]);
	chip->status_reg = STATUS_REG;
	chip->protect_reg = PROTECT_REG;
	chip->mode_reg = MODE_REG;
	chip->ecc = SF32LB_NAND_ECC_2_T1;
}

/* ONFI's CRC-16 of a parameter page: x^16 + x^15 + x^2 + 1, from 0x4f4e, MSB first */
static uint16_t onfi_crc(const uint8_t *p, size_t len)
{
	uint16_t crc = 0x4f4eU;

	while (len--) {
		crc ^= (uint16_t)(*p++ << 8);
		for (int i = 0; i < 8; i++) {
			crc = (uint16_t)((crc << 1) ^ ((crc & 0x8000U) ? 0x8005U : 0U));
		}
	}
	return crc;
}

static uint32_t le32(const uint8_t *p)
{
	return p[0] | ((uint32_t)p[1] << 8) | ((uint32_t)p[2] << 16) | ((uint32_t)p[3] << 24);
}

int sf32lb_nand_chip_onfi(const uint8_t *page, size_t len, struct sf32lb_nand_chip *chip)
{
	for (size_t at = 0; at + SF32LB_NAND_ONFI_SIZE <= len &&
			    at < SF32LB_NAND_ONFI_COPIES * SF32LB_NAND_ONFI_SIZE;
	     at += SF32LB_NAND_ONFI_SIZE) {
		const uint8_t *p = page + at;
		uint32_t data, ppb, blocks;
		uint16_t spare;

		if (memcmp(p, "ONFI", 4) != 0 ||
		    onfi_crc(p, 254) != (uint16_t)(p[254] | (p[255] << 8))) {
			continue;
		}
		/*
		 * Bytes 80 on: the data and spare bytes of a page, the pages of a block, the blocks
		 */
		data = le32(&p[80]);
		spare = (uint16_t)(p[84] | (p[85] << 8));
		ppb = le32(&p[92]);
		blocks = le32(&p[96]);
		/* One die (byte 100) and one plane (113, the bits that address planes) */
		if (p[100] != 1U || p[113] != 0U || (data != 2048U && data != 4096U) ||
		    spare == 0U || spare > 256U || ppb < 32U || ppb > 256U ||
		    (ppb & (ppb - 1U)) != 0U || blocks == 0U ||
		    (uint64_t)blocks * ppb > (1U << 24)) {
			return -ENOTSUP;
		}
		chip->page_size = data;
		chip->spare_size = spare;
		chip->pages_per_block = ppb;
		chip->blocks = blocks;
		return 0;
	}
	return -ENOENT;
}

/* Winbond's W25M: two W25N dies under one ID (nand_sf32lb_chip.h) */
static bool stacked(const uint8_t id[3])
{
	return id[0] == 0xefU && id[1] == 0xabU;
}

/*
 * The chip's mode register as it was before its parameter page was read, OTP_EN off again: put
 * back once the chip is no longer busy and read back; if it still is not, as a chip that stayed
 * busy may have dropped the write, the chip reset, which leaves its OTP mode. An error if OTP_EN
 * is still set after all, which must never be left so.
 */
static int put_back(const struct sf32lb_nand_io *io, void *ctx, const struct sf32lb_nand_chip *chip,
		    uint8_t cfg, enum sf32lb_nand_mode *mode)
{
	uint8_t now = 0;
	int ret;

	ret = io->ready(ctx);
	if (ret == 0) {
		ret = io->set_feature(ctx, chip->mode_reg, cfg);
	}
	if (ret == 0) {
		ret = io->get_feature(ctx, chip->mode_reg, &now);
	}
	if (ret == 0 && now == cfg) {
		*mode = SF32LB_NAND_MODE_BACK;
		return 0;
	}
	ret = io->reset(ctx);
	if (ret == 0) {
		ret = io->get_feature(ctx, chip->mode_reg, &now);
	}
	if (ret == 0 && (now & SF32LB_NAND_ONFI_OTP_EN) != 0U) {
		ret = -EIO;
	}
	*mode = ret == 0 ? SF32LB_NAND_MODE_RESET : SF32LB_NAND_MODE_STUCK;
	return ret;
}

int sf32lb_nand_onfi_read(const struct sf32lb_nand_io *io, void *ctx, struct sf32lb_nand_chip *chip,
			  uint8_t *buf, enum sf32lb_nand_mode *mode)
{
	const size_t len = SF32LB_NAND_ONFI_COPIES * SF32LB_NAND_ONFI_SIZE;
	uint8_t cfg, now = 0;
	int ret, back;

	*mode = SF32LB_NAND_MODE_BACK;
	if (stacked(chip->id)) {
		return -ENOTSUP;
	}
	ret = io->get_feature(ctx, chip->mode_reg, &cfg);
	if (ret < 0) {
		return ret;
	}
	ret = io->set_feature(ctx, chip->mode_reg, cfg | SF32LB_NAND_ONFI_OTP_EN);
	if (ret == 0) {
		ret = io->get_feature(ctx, chip->mode_reg, &now);
	}
	if (ret == 0 && (now & SF32LB_NAND_ONFI_OTP_EN) == 0U) {
		ret = -ENOENT;
	}
	if (ret == 0) {
		ret = io->page_read(ctx, SF32LB_NAND_ONFI_ROW);
	}
	if (ret == 0) {
		io->read_cache(ctx, buf, len);
	}
	back = put_back(io, ctx, chip, cfg, mode);
	if (back < 0) {
		return back;
	}
	if (ret < 0) {
		return ret;
	}
	return sf32lb_nand_chip_onfi(buf, len, chip);
}
