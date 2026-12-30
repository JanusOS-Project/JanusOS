// SPDX-License-Identifier: GPL-3.0-only
/*
 * Copyright (c) 2026 Troy Mitchell <me@troy-y.org>
 *
 * The HK10's SPI NAND before its driver (janus/drivers/nand_early.h), in MPI2's registers as the
 * boot loader left them, having loaded JBM through them: its pins, its clock, the controller on,
 * the chip set up. Nothing of that is changed, nor the chip's mode; every command is sent on one
 * line, as every SPI NAND takes it: READ ID, PAGE READ, then READ FROM CACHE through MPI2's window,
 * which is set to it for the read and put back after; WRITE ENABLE, PROGRAM LOAD through MPI2's
 * FIFO and PROGRAM EXECUTE; BLOCK ERASE. The chip's block protection, if any, is cleared for a
 * change and put back after.
 *
 * The chip is one of hal_sifli's table (nand_sf32lb_chip.h) whose blocks are the node's
 * block-size, as the raw NAND's driver changes it. One that is not in the table is driven only if
 * its ONFI parameter page gives it such blocks too, its mode register put back after the page is
 * read; then it is read on the same one line, and only the block nand_early_unlock() names is
 * changed, by nand_unlock()'s rule. Anything else is not driven: a chip that does not answer or
 * has no such page, a W25M, one whose mode register did not go back at once. A chip of the table
 * is never asked for a parameter page.
 *
 * No timer runs yet: the waits are counted in the CPU's cycles (DWT), as many as at 240 MHz, the
 * most the HCPU is ever clocked at, so that a slower clock only waits longer.
 */

#define DT_DRV_COMPAT sifli_sf32lb_mpi_nand

#include <zephyr/cache.h>
#include <zephyr/devicetree.h>
#include <zephyr/sys/byteorder.h>
#include <zephyr/sys/sys_io.h>
#include <zephyr/sys/util.h>

#include <cmsis_core.h>

#include <errno.h>
#include <stdbool.h>
#include <string.h>

#include <register.h>

#include <janus/drivers/nand.h>
#include <janus/drivers/nand_early.h>
#include "nand_sf32lb_chip.h"
#include "nand_sf32lb_mpi.h"

#define MPI_NODE DT_INST_PARENT(0)
#define BASE	 DT_REG_ADDR_BY_NAME(MPI_NODE, ctrl)
#define WINDOW	 (DT_REG_ADDR_BY_NAME(MPI_NODE, nor) + SBUS_OFFSET)

/* The HCPU's fastest clock, which the waits are counted at */
#define CYCLES_PER_US 240U

/* The longest each wait may be: a command, a page read, a program, an erase */
#define CMD_US	   20000U
#define READ_US	   10000U
#define PROGRAM_US 20000U
#define ERASE_US   50000U
/* After RESET, before the chip is asked whether it is done */
#define RESET_US 200U

/* READ FROM CACHE on one line: the column in two bytes, a dummy byte, the data */
#define CMD_READ_CACHE_X1 0x03U
#define CCR_READ_CACHE_X1 CCR(1, 1, 1, 8, 1, false)

NAND_PROTECTED_BLOCKS_DEFINE(DT_DRV_INST(0), s_protected);

/* The chip, once found: 0 found, -ENODEV not driven, -EIO no answer; 1 not looked for yet */
static int s_found = 1;
static struct sf32lb_nand_chip s_chip;
/* The one block of a chip not in the table that may be changed (nand_early_unlock()) */
static uint32_t s_unlocked = NAND_LOCKED;
/* A page whole, for a write, whole words for the FIFO; and a parameter page as it is looked for */
static uint8_t s_page[WINDOW_SIZE] __aligned(4);
BUILD_ASSERT(sizeof(s_page) >= SF32LB_NAND_ONFI_COPIES * SF32LB_NAND_ONFI_SIZE);

/* The CPU's cycle counter, on from the first wait */
static uint32_t cycles(void)
{
#ifdef DCB
	DCB->DEMCR |= DCB_DEMCR_TRCENA_Msk;
#else
	CoreDebug->DEMCR |= CoreDebug_DEMCR_TRCENA_Msk;
#endif
	DWT->CTRL |= DWT_CTRL_CYCCNTENA_Msk;
	return DWT->CYCCNT;
}

static bool past(uint32_t since, uint32_t us)
{
	return cycles() - since > us * CYCLES_PER_US;
}

/* A command of MPI2's, until the controller says it is sent: 0, or -EIO */
static int cmd(uint8_t opcode, uint32_t ccr, uint32_t addr)
{
	uint32_t since = cycles();

	sys_write32(ccr, BASE + MPI_CCR1);
	sys_write32(addr, BASE + MPI_AR1);
	sys_write32(opcode, BASE + MPI_CMDR1);
	while ((sys_read32(BASE + MPI_SR) & MPI_SR_TCF) == 0U) {
		if (past(since, CMD_US))
			return -EIO;
	}
	sys_write32(MPI_SCR_TCFC, BASE + MPI_SCR);
	return 0;
}

static int get_feature(uint8_t reg, uint8_t *value)
{
	int rc;

	sys_write32(0U, BASE + MPI_DLR1);
	rc = cmd(CMD_GET_FEATURE, CCR_GET_FEATURE, reg);
	*value = (uint8_t)sys_read32(BASE + MPI_DR);
	return rc;
}

static int set_feature(uint8_t reg, uint8_t value)
{
	sys_write32(0U, BASE + MPI_DLR1);
	sys_write32(value, BASE + MPI_DR);
	return cmd(CMD_SET_FEATURE, CCR_SET_FEATURE, reg);
}

/* Until the chip is no longer busy, at most us: its status then, or -EIO */
static int wait_ready(uint32_t us, uint8_t *sta)
{
	uint32_t since = cycles();
	int rc;

	do {
		rc = get_feature(s_chip.status_reg, sta);
		if (rc < 0)
			return rc;
		if ((*sta & STATUS_OIP) == 0U)
			return 0;
	} while (!past(since, us));
	return -EIO;
}

/* PAGE READ of a row, until the chip has it in its cache: its status then in *sta, or -EIO */
static int page_read(uint32_t row, uint8_t *sta)
{
	int rc = cmd(CMD_PAGE_READ, CCR_PAGE_READ, row);

	return rc < 0 ? rc : wait_ready(READ_US, sta);
}

/* len bytes of the chip's cache from column on: the window on one line, then as it was set */
static void read_cache(uint32_t column, void *buf, size_t len)
{
	uint32_t hrccr = sys_read32(BASE + MPI_HRCCR);
	uint32_t hcmdr = sys_read32(BASE + MPI_HCMDR);

	sys_write32(CCR_READ_CACHE_X1, BASE + MPI_HRCCR);
	sys_write32((hcmdr & ~MPI_HCMDR_RCMD_Msk) |
			    FIELD_PREP(MPI_HCMDR_RCMD_Msk, CMD_READ_CACHE_X1),
		    BASE + MPI_HCMDR);
	sys_cache_data_invd_range((void *)WINDOW, WINDOW_SIZE);
	memcpy(buf, (const uint8_t *)WINDOW + column, len);
	sys_write32(hrccr, BASE + MPI_HRCCR);
	sys_write32(hcmdr, BASE + MPI_HCMDR);
	sys_cache_data_invd_range((void *)WINDOW, WINDOW_SIZE);
}

/* The chip reached for its parameter page (sf32lb_nand_onfi_read()), ctx not used */
static int io_get_feature(void *ctx, uint8_t reg, uint8_t *value)
{
	ARG_UNUSED(ctx);
	return get_feature(reg, value);
}

static int io_set_feature(void *ctx, uint8_t reg, uint8_t value)
{
	ARG_UNUSED(ctx);
	return set_feature(reg, value);
}

static int io_ready(void *ctx)
{
	uint8_t sta;

	ARG_UNUSED(ctx);
	return wait_ready(READ_US, &sta);
}

static int io_reset(void *ctx)
{
	uint8_t sta;
	uint32_t since;
	int rc = cmd(CMD_RESET, CCR_RESET, 0U);

	ARG_UNUSED(ctx);
	if (rc < 0)
		return rc;
	since = cycles();
	while (!past(since, RESET_US))
		;
	return wait_ready(ERASE_US, &sta);
}

static int io_page_read(void *ctx, uint32_t row)
{
	uint8_t sta;

	ARG_UNUSED(ctx);
	return page_read(row, &sta);
}

static void io_read_cache(void *ctx, void *buf, size_t len)
{
	ARG_UNUSED(ctx);
	read_cache(0U, buf, len);
}

/* Whether the chip found is one whose blocks and pages are driven: 0, or -ENODEV */
static int fits(void)
{
	return s_chip.page_size * s_chip.pages_per_block == DT_INST_PROP(0, block_size) &&
			       s_chip.page_size <= WINDOW_SIZE ?
		       0 :
		       -ENODEV;
}

/*
 * A chip of READ ID id, not in the table: its size from its parameter page, into s_chip. 0, or
 * -ENODEV for one not driven: whatever is not as it should be
 */
static int find_unlisted(const uint8_t id[3])
{
	static const struct sf32lb_nand_io io = {
		.get_feature = io_get_feature,
		.set_feature = io_set_feature,
		.ready = io_ready,
		.reset = io_reset,
		.page_read = io_page_read,
		.read_cache = io_read_cache,
	};
	enum sf32lb_nand_mode mode;

	if (sf32lb_nand_no_chip(id))
		return -ENODEV;
	sf32lb_nand_chip_generic(id, &s_chip);
	/* A chip still busy may drop what its mode register is set to */
	if (io_ready(NULL) < 0 || sf32lb_nand_onfi_read(&io, NULL, &s_chip, s_page, &mode) < 0 ||
	    mode != SF32LB_NAND_MODE_BACK)
		return -ENODEV;
	return fits();
}

/*
 * The chip, by its READ ID, tried as hal_sifli tries it (as the driver's read_id()): one of the
 * table whose blocks are the board's, or one not in it that says it has such blocks; or none
 */
static int find(void)
{
	static const uint32_t ccrs[] = {
		CCR(1, 0, 0, 0, 1, false),
		CCR(1, 0, 0, 8, 1, false),
		CCR(1, 1, 0, 0, 1, false),
	};
	/* Straight after the command: the ID of a chip not in the table */
	uint8_t first[3] = { 0 };

	for (size_t i = 0; i < ARRAY_SIZE(ccrs); i++) {
		uint8_t id[3];
		uint32_t v;

		sys_write32(2U, BASE + MPI_DLR1);
		if (cmd(CMD_READ_ID, ccrs[i], 0U) < 0)
			return -EIO;
		v = sys_read32(BASE + MPI_DR);
		id[0] = v & 0xffU;
		id[1] = (v >> 8) & 0xffU;
		id[2] = (v >> 16) & 0xffU;
		if (i == 0)
			memcpy(first, id, sizeof(first));
		if (!IS_ENABLED(CONFIG_JANUS_NAND_SF32LB_MPI_TEST_NOT_KNOWN) &&
		    sf32lb_nand_chip_find(id, &s_chip) == 0)
			return fits();
	}
	return find_unlisted(first);
}

static int chip(void)
{
	if (s_found == 1)
		s_found = find();
	return s_found;
}

/* Whether the chip found is not in the table: only read, but for the block unlocked */
static bool unlisted(void)
{
	return s_chip.type == SF32LB_NAND_GENERIC;
}

int nand_early_geometry(struct nand_early_geometry *g)
{
	int rc = chip();

	if (rc < 0)
		return rc;
	g->page_size = s_chip.page_size;
	g->pages_per_block = s_chip.pages_per_block;
	g->blocks = s_chip.blocks;
	g->read_only = unlisted();
	return 0;
}

int nand_early_unlock(uint32_t block)
{
	int rc = chip();

	if (rc < 0)
		return rc;
	if (!unlisted() || (block != NAND_LOCKED && block >= s_chip.blocks))
		return -EINVAL;
	/* The chip's blocks are the node's: find() drives no other */
	if (block != NAND_LOCKED && nand_protected(&s_protected, block))
		return -EACCES;
	s_unlocked = block;
	return 0;
}

int nand_early_read(uint32_t page, void *buf, size_t len)
{
	uint32_t block;
	uint8_t sta;
	int rc = chip();

	if (rc < 0)
		return rc;
	block = page / s_chip.pages_per_block;
	if (block >= s_chip.blocks || len > s_chip.page_size || (len && buf == NULL))
		return -EINVAL;
	rc = page_read(page, &sta);
	if (rc < 0)
		return rc;
	rc = sf32lb_nand_ecc_result(s_chip.ecc, sta);
	if (rc < 0 || len == 0)
		return rc;
	read_cache(sf32lb_nand_column(&s_chip, block, 0), buf, len);
	return rc;
}

/*
 * The block protection cleared for a change of block, which is not one of the protected, and of a
 * chip not in the table the one unlocked: what it was in *was, for unprotect_end(); 0, -EACCES or
 * -EIO
 */
static int unprotect(uint32_t block, uint8_t *was)
{
	int rc = chip();

	if (rc < 0)
		return rc;
	if (block >= s_chip.blocks)
		return -EINVAL;
	if (nand_protected(&s_protected, block) || (unlisted() && block != s_unlocked))
		return -EACCES;
	rc = get_feature(s_chip.protect_reg, was);
	if (rc == 0 && *was != 0U)
		rc = set_feature(s_chip.protect_reg, 0x00);
	return rc;
}

static void unprotect_end(uint8_t was)
{
	if (was != 0U)
		(void)set_feature(s_chip.protect_reg, was);
}

/* WRITE ENABLE, then a command on a row; until the chip is done, failed if its status has fail */
static int execute(uint8_t opcode, uint32_t row, uint32_t us, uint8_t fail)
{
	uint8_t sta;
	int rc = cmd(CMD_WRITE_ENABLE, CCR_WRITE_ENABLE, 0U);

	if (rc == 0)
		rc = cmd(opcode, CCR_ROW, row);
	if (rc == 0)
		rc = wait_ready(us, &sta);
	if (rc < 0)
		return rc;
	return (sta & fail) != 0U ? -EIO : 0;
}

/* The page loaded into the chip's cache on one line, a FIFO's worth a command (as load()) */
static int load(uint32_t column, const uint8_t *p, size_t len)
{
	uint8_t opcode = CMD_PROGRAM_LOAD_X1;
	int rc;

	sys_write32(MPI_FIFOCR_TXCLR, BASE + MPI_FIFOCR);
	while (len > 0) {
		size_t n = MIN(len, FIFO_SIZE);

		rc = cmd(CMD_WRITE_ENABLE, CCR_WRITE_ENABLE, 0U);
		if (rc < 0)
			return rc;
		for (size_t i = 0; i < n; i += 4)
			sys_write32(sys_get_le32(p + i), BASE + MPI_DR);
		sys_write32(n - 1U, BASE + MPI_DLR1);
		rc = cmd(opcode, CCR_PROGRAM_LOAD_X1, column);
		if (rc < 0)
			return rc;
		opcode = CMD_PROGRAM_LOAD_RANDOM_X1;
		column += n;
		p += n;
		len -= n;
	}
	return 0;
}

int nand_early_write(uint32_t page, const void *buf, size_t len)
{
	uint32_t block;
	uint8_t was;
	int rc = chip();

	if (rc < 0)
		return rc;
	block = page / s_chip.pages_per_block;
	if (len > s_chip.page_size || (len && buf == NULL))
		return -EINVAL;
	rc = unprotect(block, &was);
	if (rc < 0)
		return rc;
	memset(s_page, 0xff, s_chip.page_size);
	if (len)
		memcpy(s_page, buf, len);
	rc = load(sf32lb_nand_column(&s_chip, block, 0), s_page, s_chip.page_size);
	if (rc == 0)
		rc = execute(CMD_PROGRAM_EXECUTE, page, PROGRAM_US, STATUS_P_FAIL);
	unprotect_end(was);
	return rc;
}

int nand_early_erase(uint32_t block)
{
	uint8_t was;
	int rc = unprotect(block, &was);

	if (rc < 0)
		return rc;
	rc = execute(CMD_BLOCK_ERASE, block * s_chip.pages_per_block, ERASE_US, STATUS_E_FAIL);
	unprotect_end(was);
	return rc;
}
