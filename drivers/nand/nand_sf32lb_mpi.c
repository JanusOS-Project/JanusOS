// SPDX-License-Identifier: GPL-3.0-only
/*
 * Copyright (c) 2026 Troy Mitchell <me@troy-y.org>
 *
 * The HK10's SPI NAND on the SF32LB525's MPI2 as a raw NAND (janus/drivers/nand.h), in registers:
 * the chip is set up as the boot loader sets it up on every boot, through hal_sifli's
 * HAL_FLASH_Init() (four lines, the chip's own ECC on, its block protection cleared); a page is
 * read into the chip's cache with PAGE READ, and from there through MPI2's memory window, where
 * the controller reads the cache with the chip's quad read. A page is written as hal_sifli's
 * HAL_NAND_WRITE_WITHOOB() writes it, loaded into the cache through MPI2's FIFO, on four lines,
 * then programmed; a block erased with BLOCK ERASE; each waited for, at most some tens of ms,
 * and failed (-EIO) if the chip says so. The blocks of the node's protected-blocks are never
 * changed.
 *
 * The chips are those of hal_sifli's nand_table.c, by their ID (nand_sf32lb_chip.h): what
 * differs between them is their quad read, the bits of their mode register to set, how their ECC
 * status reads, their size, and their pages and blocks. A chip not in the table is read on one
 * line, as every SPI NAND reads, nothing of it set up, of the size its ONFI parameter page says,
 * so that it can be backed up, and nothing of it changed (nand_info's read_only) but the one
 * block that is unlocked (nand_unlock()), loaded on one line, its block protection cleared
 * meanwhile. JBM gives the watch back to its own firmware by the same rule before this driver
 * starts (nand_sf32lb_early.c). A chip with no
 * such page is not used at all, its size not known. So is one of the table, read only,
 * whose blocks are not the node's block-size, which protected-blocks and the board's partitions
 * are in, though read as the table has it. A chip of the table of another size is the board's:
 * the same blocks from its start, the original tables first, only its end elsewhere. MPI2's
 * clock is the clock
 * driver's (sifli,mpi2-clk-src), divided down to the node's clock-frequency at most.
 */

#define DT_DRV_COMPAT sifli_sf32lb_mpi_nand

#include <zephyr/cache.h>
#include <zephyr/device.h>
#include <zephyr/drivers/clock_control/sf32lb.h>
#include <zephyr/drivers/pinctrl.h>
#include <zephyr/kernel.h>
#include <zephyr/logging/log.h>
#include <zephyr/sys/byteorder.h>
#include <zephyr/sys/util.h>

#include <errno.h>
#include <string.h>

#include <register.h>

#include <janus/drivers/nand.h>
#include "nand_sf32lb_chip.h"
#include "nand_sf32lb_mpi.h"

LOG_MODULE_REGISTER(nand, CONFIG_JANUS_NAND_LOG_LEVEL);

BUILD_ASSERT(DT_NUM_INST_STATUS_OKAY(DT_DRV_COMPAT) == 1, "MPI2 has one NAND");

#define MPI_NODE DT_INST_PARENT(0)

/* The largest pages the driver reads, and the most spare bytes one has, as a backup takes them */
#define PAGE_MAX  4096U
#define SPARE_MAX 256U

/*
 * The waits for the chip, in polls of its status a few us each (wait_ready()): a page read,
 * a program and an erase, the longest some 10 ms, 20 ms and 50 ms at least; after the time the
 * chip takes at its quickest, as hal_sifli waits before it polls
 */
#define POLL_US		  5U
#define CMD_POLL_MAX	  20000U
#define PAGE_READ_TRIES	  2000U
#define PROGRAM_SETTLE_US 150U
#define PROGRAM_TRIES	  4000U
#define ERASE_SETTLE_US	  500U
#define ERASE_TRIES	  10000U

struct nand_config {
	uintptr_t base;
	uintptr_t window;
	uint32_t max_hz;
	const struct pinctrl_dev_config *pcfg;
	struct sf32lb_clock_dt_spec clock;
};

struct nand_data {
	struct sf32lb_nand_chip chip;
	struct nand_info info;
	struct k_mutex lock;
	/* Of a chip not known: the one block that may be changed (nand_unlock()), and the block
	 * protection it had */
	uint32_t unlocked;
	uint8_t protect;
	/* A page and its spare bytes, as they are loaded into the chip's cache, whole words */
	uint8_t page[PAGE_MAX + SPARE_MAX] __aligned(4);
};

/* The blocks the driver never changes, as the devicetree has them */
NAND_PROTECTED_BLOCKS_DEFINE(DT_DRV_INST(0), s_protected);

static int cmd(const struct nand_config *config, uint8_t opcode, uint32_t ccr, uint32_t addr)
{
	uint32_t n;

	sys_write32(ccr, config->base + MPI_CCR1);
	sys_write32(addr, config->base + MPI_AR1);
	sys_write32(opcode, config->base + MPI_CMDR1);
	for (n = 0; (sys_read32(config->base + MPI_SR) & MPI_SR_TCF) == 0U; n++) {
		if (n == CMD_POLL_MAX) {
			return -EIO;
		}
		k_busy_wait(1);
	}
	sys_write32(MPI_SCR_TCFC, config->base + MPI_SCR);
	return 0;
}

static int get_feature(const struct nand_config *config, uint8_t reg, uint8_t *value)
{
	int ret;

	sys_write32(0U, config->base + MPI_DLR1);
	ret = cmd(config, CMD_GET_FEATURE, CCR_GET_FEATURE, reg);
	*value = (uint8_t)sys_read32(config->base + MPI_DR);
	return ret;
}

static int set_feature(const struct nand_config *config, uint8_t reg, uint8_t value)
{
	sys_write32(0U, config->base + MPI_DLR1);
	sys_write32(value, config->base + MPI_DR);
	return cmd(config, CMD_SET_FEATURE, CCR_SET_FEATURE, reg);
}

/*
 * Until the chip is no longer busy, seen so twice, as hal_sifli waits for one of its chips
 * (HYF_SPECIAL_SUPPORT): -EIO if it stays busy for tries polls
 */
static int wait_ready(const struct nand_config *config, const struct sf32lb_nand_chip *chip,
		      uint32_t tries)
{
	uint8_t sta;
	int ret, ready = 0;

	for (uint32_t n = 0; n < tries; n++) {
		k_busy_wait(POLL_US);
		ret = get_feature(config, chip->status_reg, &sta);
		if (ret < 0) {
			return ret;
		}
		if ((sta & STATUS_OIP) == 0U && ++ready == 2) {
			return 0;
		}
	}
	return -EIO;
}

static int mpi_nand_unlock(const struct device *dev, uint32_t block)
{
	const struct nand_config *config = dev->config;
	struct nand_data *data = dev->data;
	int ret = 0;

	if (!data->info.read_only || (block != NAND_LOCKED && block >= data->info.blocks)) {
		return -EINVAL;
	}
	if (block != NAND_LOCKED &&
	    nand_protected_span(&s_protected, DT_INST_PROP(0, block_size),
				data->info.page_size * data->info.pages_per_block, block)) {
		LOG_WRN("block %u not unlocked: protected", block);
		return -EACCES;
	}
	k_mutex_lock(&data->lock, K_FOREVER);
	/* The chip's block protection off while a block is unlocked, as it was after */
	if (block != NAND_LOCKED && data->unlocked == NAND_LOCKED) {
		ret = get_feature(config, data->chip.protect_reg, &data->protect);
		if (ret == 0) {
			ret = set_feature(config, data->chip.protect_reg, 0x00);
		}
	} else if (block == NAND_LOCKED && data->unlocked != NAND_LOCKED) {
		ret = set_feature(config, data->chip.protect_reg, data->protect);
	}
	if (ret == 0) {
		data->unlocked = block;
	}
	k_mutex_unlock(&data->lock);
	if (ret < 0) {
		LOG_ERR("block %u: the block protection not set (%d)", block, ret);
	} else if (block == NAND_LOCKED) {
		LOG_INF("locked again");
	} else {
		LOG_INF("block %u unlocked, of a chip the driver does not know (protection 0x%02x)",
			block, data->protect);
	}
	return ret;
}

static const struct nand_info *mpi_nand_info(const struct device *dev)
{
	struct nand_data *data = dev->data;

	return &data->info;
}

static int mpi_nand_read(const struct device *dev, uint32_t block, uint32_t page, uint32_t offset,
			 void *buf, size_t len, void *spare, size_t spare_len)
{
	const struct nand_config *config = dev->config;
	struct nand_data *data = dev->data;
	const struct nand_info *info = &data->info;
	const uint8_t *cache;
	uint8_t sta;
	int ret;

	if (block >= info->blocks || page >= info->pages_per_block || offset > info->page_size ||
	    len > info->page_size - offset || spare_len > info->spare_size ||
	    (len && buf == NULL) || (spare_len && spare == NULL)) {
		return -EINVAL;
	}

	k_mutex_lock(&data->lock, K_FOREVER);
	ret = cmd(config, CMD_PAGE_READ, CCR_PAGE_READ, sf32lb_nand_row(&data->chip, block, page));
	if (ret == 0) {
		k_busy_wait(20);
		ret = wait_ready(config, &data->chip, PAGE_READ_TRIES);
	}
	if (ret == 0) {
		ret = get_feature(config, data->chip.status_reg, &sta);
	}
	if (ret < 0) {
		LOG_ERR("block %u page %u: no answer", block, page);
		goto out;
	}
	ret = sf32lb_nand_ecc_result(data->chip.ecc, sta);

	/* The window is cacheable: what an earlier read left in the cache is not this page */
	sys_cache_data_invd_range((void *)config->window, WINDOW_SIZE);
	cache = (const uint8_t *)config->window + sf32lb_nand_column(&data->chip, block, 0);
	if (len) {
		memcpy(buf, cache + offset, len);
	}
	if (spare_len) {
		memcpy(spare, cache + info->page_size, spare_len);
	}
out:
	k_mutex_unlock(&data->lock);
	return ret;
}

static bool mpi_nand_may_change(const struct device *dev, uint32_t block)
{
	const struct nand_data *data = dev->data;

	return block < data->info.blocks &&
	       (data->info.read_only ? block == data->unlocked :
				       !nand_protected(&s_protected, block));
}

/* A change to block that may not be made, said so: -EACCES, or 0 if it may be */
static int refused(const struct nand_data *data, const char *what, uint32_t block)
{
	if (data->info.read_only && block != data->unlocked) {
		LOG_WRN("%s of block %u refused: the chip is only read", what, block);
		return -EACCES;
	}
	/* Unlocked, its protected-blocks seen to by mpi_nand_unlock() */
	if (data->info.read_only || !nand_protected(&s_protected, block)) {
		return 0;
	}
	LOG_WRN("%s of block %u refused: protected", what, block);
	return -EACCES;
}

/*
 * len bytes of the chip's cache from column on, through MPI2's FIFO, at most FIFO_SIZE a
 * command, each after a WRITE ENABLE as hal_sifli loads them: PROGRAM LOAD first, which sets
 * the rest of the cache to 0xff, then RANDOM PROGRAM LOAD, which leaves what is there. len is
 * a whole number of words.
 */
static int load(const struct nand_config *config, const struct sf32lb_nand_chip *chip,
		uint32_t column, const uint8_t *p, size_t len)
{
	bool x1 = chip->type == SF32LB_NAND_GENERIC;
	uint8_t opcode = x1 ? CMD_PROGRAM_LOAD_X1 : CMD_PROGRAM_LOAD;
	int ret;

	/* Nothing left in the FIFO of a load that did not end */
	sys_write32(MPI_FIFOCR_TXCLR, config->base + MPI_FIFOCR);
	while (len > 0) {
		size_t n = MIN(len, FIFO_SIZE);

		ret = cmd(config, CMD_WRITE_ENABLE, CCR_WRITE_ENABLE, 0U);
		if (ret < 0) {
			return ret;
		}
		for (size_t i = 0; i < n; i += 4) {
			sys_write32(sys_get_le32(p + i), config->base + MPI_DR);
		}
		sys_write32(n - 1U, config->base + MPI_DLR1);
		ret = cmd(config, opcode, x1 ? CCR_PROGRAM_LOAD_X1 : CCR_PROGRAM_LOAD, column);
		if (ret < 0) {
			return ret;
		}
		opcode = x1 ? CMD_PROGRAM_LOAD_RANDOM_X1 : CMD_PROGRAM_LOAD_RANDOM;
		column += n;
		p += n;
		len -= n;
	}
	return 0;
}

/*
 * A command on a row, PROGRAM EXECUTE or BLOCK ERASE, after a WRITE ENABLE; then until the
 * chip is done, at most tries polls, and whether it says it failed, fail of its status: -EIO
 */
static int execute(const struct nand_config *config, const struct sf32lb_nand_chip *chip,
		   uint8_t opcode, uint32_t row, uint32_t settle_us, uint32_t tries, uint8_t fail)
{
	uint8_t sta;
	int ret;

	ret = cmd(config, CMD_WRITE_ENABLE, CCR_WRITE_ENABLE, 0U);
	if (ret == 0) {
		ret = cmd(config, opcode, CCR_ROW, row);
	}
	if (ret == 0) {
		k_busy_wait(settle_us);
		ret = wait_ready(config, chip, tries);
	}
	if (ret == 0) {
		ret = get_feature(config, chip->status_reg, &sta);
	}
	if (ret < 0) {
		return ret;
	}
	return (sta & fail) != 0U ? -EIO : 0;
}

/*
 * A page's data and the first of its spare bytes, or either: loaded into the chip's cache,
 * data from column 0 and spare bytes past it, or spare bytes alone from the page's end, in the
 * block's plane, then programmed. What is not given is left as it is, all 0xff in the cache.
 */
static int program(const struct device *dev, uint32_t block, uint32_t page, const void *buf,
		   const void *spare, size_t spare_len)
{
	const struct nand_config *config = dev->config;
	struct nand_data *data = dev->data;
	const uint32_t page_size = data->info.page_size;
	uint32_t column = sf32lb_nand_column(&data->chip, block, buf != NULL ? 0U : page_size);
	size_t len = 0;
	int ret;

	if (buf != NULL) {
		memcpy(data->page, buf, page_size);
		len = page_size;
	}
	if (spare_len) {
		memcpy(&data->page[len], spare, spare_len);
		/* Up to a whole word: 0xff programs nothing */
		memset(&data->page[len + spare_len], 0xff, ROUND_UP(spare_len, 4) - spare_len);
		len += ROUND_UP(spare_len, 4);
	}
	ret = load(config, &data->chip, column, data->page, len);
	if (ret == 0) {
		ret = execute(config, &data->chip, CMD_PROGRAM_EXECUTE,
			      sf32lb_nand_row(&data->chip, block, page), PROGRAM_SETTLE_US,
			      PROGRAM_TRIES, STATUS_P_FAIL);
	}
	if (ret < 0) {
		LOG_ERR("block %u page %u not written (%d)", block, page, ret);
	}
	return ret;
}

static int mpi_nand_write(const struct device *dev, uint32_t block, uint32_t page, const void *buf,
			  const void *spare, size_t spare_len)
{
	struct nand_data *data = dev->data;
	int ret;

	if (block >= data->info.blocks || page >= data->info.pages_per_block ||
	    spare_len > data->chip.spare_write || (spare == NULL && spare_len) ||
	    (buf == NULL && spare_len == 0)) {
		return -EINVAL;
	}
	ret = refused(data, "write", block);
	if (ret < 0) {
		return ret;
	}
	k_mutex_lock(&data->lock, K_FOREVER);
	ret = program(dev, block, page, buf, spare, spare_len);
	k_mutex_unlock(&data->lock);
	return ret;
}

static int mpi_nand_erase(const struct device *dev, uint32_t block)
{
	const struct nand_config *config = dev->config;
	struct nand_data *data = dev->data;
	int ret;

	if (block >= data->info.blocks) {
		return -EINVAL;
	}
	ret = refused(data, "erase", block);
	if (ret < 0) {
		return ret;
	}
	k_mutex_lock(&data->lock, K_FOREVER);
	ret = execute(config, &data->chip, CMD_BLOCK_ERASE, sf32lb_nand_row(&data->chip, block, 0),
		      ERASE_SETTLE_US, ERASE_TRIES, STATUS_E_FAIL);
	k_mutex_unlock(&data->lock);
	if (ret < 0) {
		LOG_ERR("block %u not erased (%d)", block, ret);
	}
	return ret;
}

/* The bad block mark is the first spare byte of the block's first page: 0xff for a good one */
static int mpi_nand_is_bad(const struct device *dev, uint32_t block)
{
	uint8_t mark;
	int rc;

	rc = mpi_nand_read(dev, block, 0, 0, NULL, 0, &mark, 1);
	if (rc == -EBADMSG) {
		/* What hal_sifli's HAL_NAND_GET_BADBLK says of a block it cannot read */
		return 1;
	} else if (rc < 0) {
		return rc;
	}
	return mark != 0xff;
}

/* As hal_sifli's HAL_NAND_MARK_BADBLK: 00 bd in the first page's first spare bytes */
static int mpi_nand_mark_bad(const struct device *dev, uint32_t block)
{
	static const uint8_t mark[] = { 0x00, 0xbd };
	struct nand_data *data = dev->data;
	int ret;

	if (block >= data->info.blocks) {
		return -EINVAL;
	}
	ret = refused(data, "bad block mark", block);
	if (ret < 0) {
		return ret;
	}
	k_mutex_lock(&data->lock, K_FOREVER);
	ret = program(dev, block, 0, NULL, mark, sizeof(mark));
	k_mutex_unlock(&data->lock);
	return ret;
}

static DEVICE_API(nand, mpi_nand_api) = {
	.info = mpi_nand_info,
	.read = mpi_nand_read,
	.write = mpi_nand_write,
	.erase = mpi_nand_erase,
	.is_bad = mpi_nand_is_bad,
	.mark_bad = mpi_nand_mark_bad,
	.may_change = mpi_nand_may_change,
	.unlock = mpi_nand_unlock,
};

/*
 * The chip, by its READ ID, tried as hal_sifli tries it: straight after the command, after 8
 * dummy cycles, after an address byte of 0; 0, or -ENOENT for one not in the table, whose ID is
 * left as read straight after the command; each reading made in reads, the rest of it zero
 */
static int read_id(const struct nand_config *config, uint8_t id[3], uint8_t reads[3][3],
		   struct sf32lb_nand_chip *chip)
{
	static const uint32_t ccrs[] = {
		CCR(1, 0, 0, 0, 1, false),
		CCR(1, 0, 0, 8, 1, false),
		CCR(1, 1, 0, 0, 1, false),
	};
	uint8_t first[3] = { 0 };

	memset(reads, 0, sizeof(uint8_t[3][3]));
	for (size_t i = 0; i < ARRAY_SIZE(ccrs); i++) {
		uint32_t v;

		sys_write32(2U, config->base + MPI_DLR1);
		if (cmd(config, CMD_READ_ID, ccrs[i], 0U) < 0) {
			return -EIO;
		}
		v = sys_read32(config->base + MPI_DR);
		id[0] = v & 0xffU;
		id[1] = (v >> 8) & 0xffU;
		id[2] = (v >> 16) & 0xffU;
		memcpy(reads[i], id, sizeof(reads[i]));
		if (i == 0) {
			memcpy(first, id, sizeof(first));
		}
		if (!IS_ENABLED(CONFIG_JANUS_NAND_SF32LB_MPI_TEST_NOT_KNOWN) &&
		    sf32lb_nand_chip_find(id, chip) == 0) {
			return 0;
		}
	}
	memcpy(id, first, sizeof(first));
	return -ENOENT;
}

/* The chip reached for its parameter page (sf32lb_nand_onfi_read()), ctx the device */
static int io_get_feature(void *ctx, uint8_t reg, uint8_t *value)
{
	const struct device *dev = ctx;

	return get_feature(dev->config, reg, value);
}

static int io_set_feature(void *ctx, uint8_t reg, uint8_t value)
{
	const struct device *dev = ctx;

	return set_feature(dev->config, reg, value);
}

static int io_ready(void *ctx)
{
	const struct device *dev = ctx;
	const struct nand_data *data = dev->data;

	return wait_ready(dev->config, &data->chip, PAGE_READ_TRIES);
}

static int io_reset(void *ctx)
{
	const struct device *dev = ctx;
	const struct nand_data *data = dev->data;
	int ret = cmd(dev->config, CMD_RESET, CCR_RESET, 0U);

	if (ret == 0) {
		k_busy_wait(200);
		ret = wait_ready(dev->config, &data->chip, ERASE_TRIES);
	}
	return ret;
}

static int io_page_read(void *ctx, uint32_t row)
{
	const struct device *dev = ctx;
	int ret = cmd(dev->config, CMD_PAGE_READ, CCR_PAGE_READ, row);

	if (ret == 0) {
		k_busy_wait(20);
		ret = io_ready(ctx);
	}
	return ret;
}

/* Through the window, which reads the cache of a chip not in the table on one line */
static void io_read_cache(void *ctx, void *buf, size_t len)
{
	const struct device *dev = ctx;
	const struct nand_config *config = dev->config;

	sys_cache_data_invd_range((void *)config->window, WINDOW_SIZE);
	memcpy(buf, (const void *)config->window, len);
}

/*
 * The size of a chip not in the table, from its parameter page (sf32lb_nand_onfi_read()): 0,
 * -ENOENT or -ENOTSUP for one without a size to use it by, -EIO for one that does not answer or
 * whose OTP mode stays on
 */
static int read_onfi(const struct device *dev)
{
	static const struct sf32lb_nand_io io = {
		.get_feature = io_get_feature,
		.set_feature = io_set_feature,
		.ready = io_ready,
		.reset = io_reset,
		.page_read = io_page_read,
		.read_cache = io_read_cache,
	};
	struct nand_data *data = dev->data;
	enum sf32lb_nand_mode mode;
	int ret;

	ret = sf32lb_nand_onfi_read(&io, (void *)dev, &data->chip, data->page, &mode);
	if (mode == SF32LB_NAND_MODE_RESET) {
		LOG_WRN("the NAND's mode register did not go back: the chip was reset");
	} else if (mode == SF32LB_NAND_MODE_STUCK) {
		LOG_ERR("the NAND stays in its OTP mode (%d)", ret);
	}
	return ret;
}

static int mpi_nand_init(const struct device *dev)
{
	const struct nand_config *config = dev->config;
	struct nand_data *data = dev->data;
	const struct sf32lb_nand_chip *chip = &data->chip;
	uint8_t id[3] = { 0 }, cfg;
	uint32_t rate, div;
	int ret;

	k_mutex_init(&data->lock);
	data->unlocked = NAND_LOCKED;
	ret = pinctrl_apply_state(config->pcfg, PINCTRL_STATE_DEFAULT);
	if (ret < 0) {
		return ret;
	}
	if (!sf32lb_clock_is_ready_dt(&config->clock)) {
		return -ENODEV;
	}
	ret = sf32lb_clock_control_on_dt(&config->clock);
	if (ret == 0) {
		ret = sf32lb_clock_control_get_rate_dt(&config->clock, &rate);
	}
	if (ret < 0) {
		return ret;
	}
	div = CLAMP(DIV_ROUND_UP(rate, config->max_hz), 1U, 255U);

	/* As HAL_FLASH_Init(): the rest of MPI2 as the boot ROM and the boot loader left it */
	sys_write32(0xffU, config->base + MPI_TIMR);
	sys_write32(0x50005000U, config->base + MPI_CIR);
	sys_write32(0xffU, config->base + MPI_ABR1);
	sys_write32(0xffU, config->base + MPI_HRABR);
	sys_clear_bits(config->base + MPI_MISCR, MPI_MISCR_RXCLKDLY_Msk | MPI_MISCR_RXCLKINV);
	sys_write32(div, config->base + MPI_PSCLR);
	sys_clear_bits(config->base + MPI_CR, MPI_CR_DFM);
	sys_set_bits(config->base + MPI_CR, MPI_CR_EN);
	sys_set_bits(config->base + MPI_DCR, MPI_DCR_CSHMIN_Msk);

	ret = cmd(config, CMD_RESET, CCR_RESET, 0U);
	if (ret < 0) {
		goto no_answer;
	}
	k_busy_wait(200);

	ret = read_id(config, id, data->info.id_reads, &data->chip);
	if (ret == -EIO) {
		goto no_answer;
	} else if (ret < 0 && sf32lb_nand_no_chip(id)) {
		LOG_ERR("no NAND on MPI2: id %02x %02x %02x", id[0], id[1], id[2]);
		sys_clear_bits(config->base + MPI_CR, MPI_CR_EN);
		return -ENODEV;
	} else if (ret < 0) {
		LOG_WRN("NAND %02x %02x %02x not in hal_sifli's table: read on one line, "
			"of the size its parameter page gives, never changed",
			id[0], id[1], id[2]);
		sf32lb_nand_chip_generic(id, &data->chip);
		data->info.read_only = true;
	} else if (chip->page_size * chip->pages_per_block != DT_INST_PROP(0, block_size)) {
		/* protected-blocks and the board's partitions would be other bytes of it */
		LOG_WRN("NAND %02x %02x %02x: %u blocks of %u B, not the board's: "
			"read, never changed",
			id[0], id[1], id[2], chip->blocks, chip->page_size * chip->pages_per_block);
		data->info.read_only = true;
	}

	/*
	 * Ready; block protection cleared, through 0x02 as hal_sifli writes it for some of its
	 * chips (HYF_SPECIAL_SUPPORT), on a chip to be changed; then on one of the table the bits
	 * of the mode register its type has: four lines, reads from the cache, the chip's ECC. Of
	 * a chip not known, nothing.
	 */
	ret = wait_ready(config, chip, PAGE_READ_TRIES);
	if (ret == 0 && !data->info.read_only) {
		ret = set_feature(config, chip->protect_reg, 0x02);
		if (ret == 0) {
			ret = set_feature(config, chip->protect_reg, 0x00);
		}
	}
	if (ret == 0 && chip->type != SF32LB_NAND_GENERIC) {
		ret = get_feature(config, chip->mode_reg, &cfg);
		if (ret == 0) {
			ret = set_feature(config, chip->mode_reg, cfg | chip->mode_set);
		}
	}
	if (ret < 0) {
		goto no_answer;
	}

	/* The window reads the cache with the chip's read, the column from its offset */
	sys_write32(CCR(chip->read.ins_lines, chip->read.addr_lines, chip->read.addr_size,
			chip->read.dummy, chip->read.data_lines, false),
		    config->base + MPI_HRCCR);
	sys_write32((sys_read32(config->base + MPI_HCMDR) & ~MPI_HCMDR_RCMD_Msk) |
			    FIELD_PREP(MPI_HCMDR_RCMD_Msk, chip->read.opcode),
		    config->base + MPI_HCMDR);

	/* A chip not in the table is as large as it says, or not used */
	if (chip->type == SF32LB_NAND_GENERIC) {
		ret = read_onfi(dev);
		if (ret == -EIO) {
			goto no_answer;
		} else if (ret < 0) {
			LOG_ERR("NAND %02x %02x %02x: its size not known (%d): not used", id[0],
				id[1], id[2], ret);
			sys_clear_bits(config->base + MPI_CR, MPI_CR_EN);
			return -ENODEV;
		}
	}

	data->info.page_size = chip->page_size;
	data->info.spare_size = chip->spare_size;
	data->info.pages_per_block = chip->pages_per_block;
	data->info.blocks = chip->blocks;
	/*
	 * The table does not say: 8 bits in 512 bytes, as the HK10s' chips correct, the
	 * GD5F1GM7's datasheet
	 */
	data->info.ecc_bits = 8;
	data->info.ecc_step = 512;
	memcpy(data->info.id, id, sizeof(data->info.id));
	LOG_INF("NAND %02x %02x %02x, type %d: %u blocks of %u pages of %u+%u B, MPI2 at %u Hz",
		id[0], id[1], id[2], chip->type, chip->blocks, chip->pages_per_block,
		chip->page_size, data->info.spare_size, rate / div);
	return 0;

no_answer:
	LOG_ERR("the NAND on MPI2 does not answer");
	return -EIO;
}

BUILD_ASSERT(DT_INST_PROP(0, clock_frequency) <= MHZ(100),
	     "above 100 MHz MPI2 needs its read clock inverted, which this driver does not do");

PINCTRL_DT_INST_DEFINE(0);

static const struct nand_config s_config = {
	.base = DT_REG_ADDR_BY_NAME(MPI_NODE, ctrl),
	.window = DT_REG_ADDR_BY_NAME(MPI_NODE, nor) + SBUS_OFFSET,
	.max_hz = DT_INST_PROP(0, clock_frequency),
	.pcfg = PINCTRL_DT_INST_DEV_CONFIG_GET(0),
	.clock = SF32LB_CLOCK_DT_INST_SPEC_GET(0),
};

static struct nand_data s_nand;

DEVICE_DT_INST_DEFINE(0, mpi_nand_init, NULL, &s_nand, &s_config, POST_KERNEL,
		      CONFIG_JANUS_NAND_SF32LB_MPI_INIT_PRIORITY, &mpi_nand_api);
