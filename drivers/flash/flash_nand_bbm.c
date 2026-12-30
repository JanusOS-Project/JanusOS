// SPDX-License-Identifier: GPL-3.0-only
/*
 * Copyright (c) 2026 Troy Mitchell <me@troy-y.org>
 *
 * A NAND chip as a Zephyr flash device, its bad blocks managed by hal_sifli's sifli_bbm, the
 * same manager, and the same table on the chip, as the watch's ROM and bootloader use.
 *
 * Underneath is a raw NAND (janus/drivers/nand.h): the simulator's fake one, later the watch's MPI
 * one. sifli_bbm asks for five functions, port_read_page(), port_write_page(),
 * port_erase_block(), bbm_get_bb() and bbm_mark_bb(), which are here, on top of it. Above,
 * the flash device has the chip's blocks less the last 1/32, sifli_bbm's spare blocks: a block
 * that goes bad, as an erase or a write of it fails, is swapped for a spare one and its pages
 * written so far copied over, so the device itself has no bad blocks, and littlefs is mounted
 * on it as on any flash. Block 0 is never swapped: the ROM reads the ftab from it.
 *
 * sifli_bbm keeps one table, in globals, and takes no lock, so there is one such device and
 * every call into it holds the device's mutex: /sys and /user, two file systems, use it from
 * the gui and the storage threads.
 *
 * The flash's partitions marked read-only are kept so, an erase or a write that touches one
 * refused, -EACCES, until nand_bbm_unlock() (janus/drivers/nand_bbm.h). One marked janus,to-end
 * is given the rest of the device as it starts (flash_map_to_end.h).
 */
#define DT_DRV_COMPAT janus_nand_bbm

#include "janus/drivers/nand.h"
#include "janus/drivers/nand_bbm.h"

#include <zephyr/device.h>
#include <zephyr/pm/policy.h>
#include <zephyr/drivers/flash.h>
#include <zephyr/kernel.h>
#include <zephyr/logging/log.h>

/*
 * On SiFli's chips the MPI headers flash_table.h includes want the HAL's types first; after
 * Zephyr's, whose IS_ALIGNED() it keeps, and ahead of bbm_assert.h, whose HAL_ASSERT() replaces
 * its own
 */
#ifdef CONFIG_SOC_FAMILY_SF32
#include <bf0_hal.h>
#endif
#include "bbm_assert.h"
#include <flash_table.h>
#include <sifli_bbm.h>

#include "flash_map_to_end.h"
#include "trace/usage.h"

#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

LOG_MODULE_REGISTER(nand_bbm, CONFIG_FLASH_LOG_LEVEL);

BUILD_ASSERT(DT_NUM_INST_STATUS_OKAY(DT_DRV_COMPAT) == 1,
	     "sifli_bbm keeps the table of one chip only");

#define FLASH_NODE DT_INST_CHILD(0, flash_0)
#define PAGE_SIZE  DT_PROP(FLASH_NODE, write_block_size)
#define BLOCK_SIZE DT_PROP(FLASH_NODE, erase_block_size)

/*
 * Not in hal_sifli's headers: the physical block a logical one is at now, -1 past the logical
 * ones (sifli_bbm.c)
 */
int bbm_get_phy_blk(uint16_t log_blk);

/* The one chip's, set as it starts; sifli_bbm's port functions have no device to be given */
static const struct device *s_nand;
static uint32_t s_blocks;
static struct k_mutex s_lock;
/* What the raw NAND said to the last page read, under s_lock: why sifli_bbm's read failed */
static int s_read_rc;
/*
 * Why a write or an erase the raw NAND refused since the flash call began, under s_lock: a page
 * written twice (-EINVAL), a block not to be changed (-EACCES); 0 if none was
 */
static int s_refused;
/*
 * Whether sifli_bbm may swap a block that goes bad: only when the raw NAND lets it change all
 * its own blocks, the spare ones and its tables. Otherwise a swap would be refused half way,
 * after sifli_bbm took it for done in RAM: a block that fails then fails the flash call, -EIO,
 * and stays where it is.
 */
static bool s_can_swap;
/*
 * sifli_bbm's own buffer: it reads and writes its tables through it, a page at a time, and
 * copies a swapped block's pages through it. The spare bytes after the page are room the
 * bootloader's port gives it as well, though only the page is ever used.
 */
static uint8_t s_cache[PAGE_SIZE + 128] __aligned(4);

/*
 * While sifli_bbm starts on a chip whose table it is not to make: it erases then only to make one,
 * so that an erase says that it found none, and nothing of what it makes goes to the chip
 */
static bool s_keep, s_no_table;

/* The version of sifli_bbm's table last said, under s_lock */
static uint32_t s_version;

/* The table's version and its bad blocks, said as the chip is taken and each time they change */
static void say_table(void)
{
	const Sifli_NandBBM *t = bbm_get_context(0);

	if (t->version == s_version)
		return;
	if (s_version == 0)
		LOG_INF("table v%u, %u bad blocks", t->version, t->bbk_num);
	else
		LOG_WRN("table v%u, %u bad blocks", t->version, t->bbk_num);
	s_version = t->version;
}

/* The flash's read-only partitions, and whether each has been unlocked, under s_lock */
struct locked {
	uint32_t off;
	uint32_t size;
};

#define PARTS_NODE DT_CHILD(FLASH_NODE, partitions)
#define LOCKED_PART(node) \
	IF_ENABLED(DT_PROP(node, read_only), ({ DT_REG_ADDR(node), DT_REG_SIZE(node) }, ))

static const struct locked s_locked[] = {
#if DT_NODE_EXISTS(PARTS_NODE)
	DT_FOREACH_CHILD_STATUS_OKAY(PARTS_NODE, LOCKED_PART)
#endif
		{ 0, 0 },
};
static bool s_unlocked[ARRAY_SIZE(s_locked)];

/* Whether [off, off + len) touches a read-only partition still locked; says which */
static bool locked(off_t off, size_t len, const char *what)
{
	for (size_t i = 0; s_locked[i].size != 0; i++) {
		const struct locked *l = &s_locked[i];

		if (!s_unlocked[i] && (uint64_t)off < (uint64_t)l->off + l->size &&
		    (uint64_t)off + len > l->off) {
			LOG_WRN("%s of 0x%x bytes at 0x%x refused: read-only at 0x%x", what,
				(unsigned int)len, (unsigned int)off, (unsigned int)l->off);
			return true;
		}
	}
	return false;
}

int nand_bbm_unlock(const struct device *dev, off_t off, size_t len)
{
	int n = 0;

	ARG_UNUSED(dev);
	k_mutex_lock(&s_lock, K_FOREVER);
	for (size_t i = 0; s_locked[i].size != 0; i++) {
		const struct locked *l = &s_locked[i];

		if (off >= 0 && l->off >= (uint64_t)off &&
		    (uint64_t)l->off + l->size <= (uint64_t)off + len) {
			if (!s_unlocked[i])
				LOG_WRN("0x%x bytes at 0x%x unlocked", l->size, l->off);
			s_unlocked[i] = true;
			n++;
		}
	}
	k_mutex_unlock(&s_lock);
	return n > 0 ? n : -EINVAL;
}

unsigned int nand_bbm_swapped(const struct device *dev)
{
	const Sifli_NandBBM *t;
	unsigned int n;

	ARG_UNUSED(dev);
	k_mutex_lock(&s_lock, K_FOREVER);
	t = bbm_get_context(0);
	n = t->bbk_num;
	k_mutex_unlock(&s_lock);
	return n;
}

static const struct flash_parameters s_params = {
	.write_block_size = PAGE_SIZE,
	.erase_value = 0xff,
};

void nand_bbm_assert(const char *file, int line)
{
	LOG_ERR("sifli_bbm gave up at %s:%d", file, line);
	k_panic();
}

/* sifli_bbm's messages, a line each at the debug level, without the newline each ends in */
static void bbm_log(const char *fmt, ...)
{
	char line[160];
	va_list ap;
	int n;

	va_start(ap, fmt);
	n = vsnprintf(line, sizeof(line), fmt, ap);
	va_end(ap);
	if (n <= 0)
		return;
	n = MIN(n, (int)sizeof(line) - 1);
	if (line[n - 1] == '\n')
		n--;
	LOG_DBG("sifli_bbm: %.*s", n, line);
}

/* ---------------------------------------------------------------- sifli_bbm's port */

/*
 * The port functions answer as sifli_bbm expects: a read the bytes read, or 0 when it failed,
 * never a negative, as some of its callers only test for non-zero; a write the page size, or
 * RET_P_FAIL when the block has gone bad, for it to swap the block; an erase 0, or RET_E_FAIL.
 */

int port_read_page(int blk, int page, int offset, uint8_t *buff, uint32_t size, uint8_t *spare,
		   uint32_t spare_len)
{
	int rc = nand_read(s_nand, blk, page, offset, buff, size, spare, spare_len);

	s_read_rc = rc;
	if (rc < 0) {
		LOG_WRN("block %d page %d not read: %d", blk, page, rc);
		return 0;
	}
	if (rc > 0)
		LOG_DBG("block %d page %d: %d bits corrected", blk, page, rc);
	usage_add(USAGE_FLASH_READ, 1);
	return size;
}

static bool erased(const uint8_t *p, size_t len)
{
	for (size_t i = 0; i < len; i++) {
		if (p[i] != 0xff)
			return false;
	}
	return true;
}

int port_write_page(int blk, int page, uint8_t *data, uint8_t *spare, uint32_t spare_len)
{
	int rc;

	if (s_no_table)
		return PAGE_SIZE;
	/*
	 * A page that would be written all 0xff is left erased, as it reads the same: sifli_bbm,
	 * swapping a block, copies every page before the one that failed, written or not, and a
	 * page written all 0xff could not be written again until the block is erased
	 */
	if (spare == NULL && erased(data, PAGE_SIZE))
		return PAGE_SIZE;
	rc = nand_write(s_nand, blk, page, data, spare, spare_len);
	if (rc == -EIO && s_can_swap)
		return RET_P_FAIL;
	/*
	 * Not the block's fault: sifli_bbm would swap the block for any write that fails, so it
	 * is told the page was written, and the flash call it came from fails with the reason
	 */
	if (rc < 0) {
		LOG_ERR("block %d page %d not written: %d", blk, page, rc);
		s_refused = rc;
	} else {
		usage_add(USAGE_FLASH_WRITTEN, 1);
	}
	return PAGE_SIZE;
}

/*
 * CONFIG_FLASH_NAND_BBM_TEST_FAIL_ERASES's blocks, read as the chip is taken: those past block 0,
 * which is never swapped, and before the spare ones, which sifli_bbm swaps blocks for and
 * writes its tables to, the first TEST_FAILS of them
 */
#define TEST_FAILS 8
static uint16_t s_test_fail[TEST_FAILS];
static size_t s_test_fails;

static void test_fail_start(void)
{
	const char *p = CONFIG_FLASH_NAND_BBM_TEST_FAIL_ERASES;
	char *end;

	for (;; p = end) {
		unsigned long b = strtoul(p, &end, 0);

		if (end == p)
			break;
		if (b == 0 || b >= s_blocks || s_test_fails == TEST_FAILS) {
			LOG_ERR("block %lu cannot fail its erases for the test", b);
			continue;
		}
		s_test_fail[s_test_fails++] = b;
		LOG_WRN("block %lu: its erases fail, for the test", b);
	}
	while (*p == ' ')
		p++;
	if (*p != '\0')
		LOG_ERR("blocks to fail for the test not read: \"%s\"", p);
	if (s_test_fails > 0 && !s_can_swap)
		LOG_WRN("no block is swapped: the test's blocks erase as any");
}

static bool fails_for_test(int blk)
{
	for (size_t i = 0; i < s_test_fails; i++) {
		if (s_test_fail[i] == blk)
			return true;
	}
	return false;
}

int port_erase_block(int blk)
{
	int rc;

	if (s_keep) {
		s_no_table = true;
		return 0;
	}
	rc = nand_is_bad(s_nand, blk);
	/*
	 * A block marked bad is not erased: marked as the upper layers asked, it is to be swapped
	 */
	if (rc != 0 && s_can_swap)
		return RET_E_FAIL;
	if (rc != 0) {
		LOG_ERR("block %d is bad, and cannot be swapped", blk);
		s_refused = -EIO;
		return 0;
	}
	if (s_can_swap && fails_for_test(blk)) {
		LOG_WRN("block %d: its erase failed, for the test", blk);
		return RET_E_FAIL;
	}
	rc = nand_erase(s_nand, blk);
	if (rc == -EIO && s_can_swap)
		return RET_E_FAIL;
	/* As in port_write_page(): an erase refused is no bad block, nor one to swap */
	if (rc < 0) {
		LOG_ERR("block %d not erased: %d", blk, rc);
		s_refused = rc;
	} else {
		usage_add(USAGE_FLASH_ERASED, 1);
	}
	return 0;
}

int bbm_get_bb(int blk)
{
	return nand_is_bad(s_nand, blk) != 0;
}

int bbm_mark_bb(int blk)
{
	LOG_WRN("block %d marked bad", blk);
	return nand_mark_bad(s_nand, blk);
}

/* ---------------------------------------------------------------- the flash device */

/* Whether [off, off + len) is inside the device and a whole number of align bytes there */
static bool in_device(off_t off, size_t len, size_t align)
{
	uint64_t size = (uint64_t)s_blocks * BLOCK_SIZE;

	return off >= 0 && (uint64_t)off <= size && len <= size - off && off % align == 0 &&
	       len % align == 0;
}

static int nand_bbm_read(const struct device *dev, off_t off, void *data, size_t len)
{
	uint8_t *p = data;
	int rc = 0;

	if (!in_device(off, len, 1))
		return -EINVAL;
	k_mutex_lock(&s_lock, K_FOREVER);
	pm_policy_device_power_lock_get(dev);
	while (len > 0) {
		uint32_t blk = off / BLOCK_SIZE;
		uint32_t page = off % BLOCK_SIZE / PAGE_SIZE;
		uint32_t at = off % PAGE_SIZE;
		size_t n = MIN(len, PAGE_SIZE - at);

		/*
		 * Never data the ECC could not correct, as if it were right. That is -EFAULT,
		 * which littlefs takes for data gone bad as a checksum that does not match: a
		 * page a power cut stopped halfway then ends what littlefs reads of its block,
		 * rather than failing the mount, as an -EIO would
		 */
		if (bbm_read_page(blk, page, at, p, n, NULL, 0) != (int)n) {
			rc = s_read_rc == -EBADMSG ? -EFAULT : -EIO;
			break;
		}
		p += n;
		off += n;
		len -= n;
	}
	pm_policy_device_power_lock_put(dev);
	k_mutex_unlock(&s_lock);
	return rc;
}

static int nand_bbm_write(const struct device *dev, off_t off, const void *data, size_t len)
{
	const uint8_t *p = data;
	int rc = 0;

	if (!in_device(off, len, PAGE_SIZE))
		return -EINVAL;
	k_mutex_lock(&s_lock, K_FOREVER);
	pm_policy_device_power_lock_get(dev);
	if (locked(off, len, "write")) {
		pm_policy_device_power_lock_put(dev);
		k_mutex_unlock(&s_lock);
		return -EACCES;
	}
	s_refused = 0;
	for (; len > 0; p += PAGE_SIZE, off += PAGE_SIZE, len -= PAGE_SIZE) {
		/* sifli_bbm only passes the data on, to port_write_page() and to the chip */
		if (bbm_write_page(off / BLOCK_SIZE, off % BLOCK_SIZE / PAGE_SIZE, (uint8_t *)p,
				   NULL, 0) <= 0) {
			rc = -EIO;
			break;
		}
		if (s_refused) {
			rc = s_refused;
			break;
		}
	}
	say_table();
	pm_policy_device_power_lock_put(dev);
	k_mutex_unlock(&s_lock);
	return rc;
}

static int nand_bbm_erase(const struct device *dev, off_t off, size_t len)
{
	int rc = 0;

	if (!in_device(off, len, BLOCK_SIZE))
		return -EINVAL;
	k_mutex_lock(&s_lock, K_FOREVER);
	pm_policy_device_power_lock_get(dev);
	if (locked(off, len, "erase")) {
		pm_policy_device_power_lock_put(dev);
		k_mutex_unlock(&s_lock);
		return -EACCES;
	}
	s_refused = 0;
	for (; len > 0; off += BLOCK_SIZE, len -= BLOCK_SIZE) {
		/*
		 * A block that does not erase is swapped in there, and the spare one erased; an
		 * erase the raw NAND refused is the caller's to hear of, a page written twice of
		 * the table sifli_bbm writes then its own fault, not the caller's
		 */
		if (bbm_erase_block(off / BLOCK_SIZE) != 0) {
			rc = -EIO;
			break;
		}
		if (s_refused) {
			rc = s_refused == -EINVAL ? -EIO : s_refused;
			break;
		}
	}
	say_table();
	pm_policy_device_power_lock_put(dev);
	k_mutex_unlock(&s_lock);
	return rc;
}

static const struct flash_parameters *nand_bbm_get_parameters(const struct device *dev)
{
	ARG_UNUSED(dev);
	return &s_params;
}

static int nand_bbm_get_size(const struct device *dev, uint64_t *size)
{
	ARG_UNUSED(dev);
	*size = (uint64_t)s_blocks * BLOCK_SIZE;
	return 0;
}

#if defined(CONFIG_FLASH_PAGE_LAYOUT)
static struct flash_pages_layout s_layout = {
	.pages_size = BLOCK_SIZE,
};

static void nand_bbm_page_layout(const struct device *dev, const struct flash_pages_layout **layout,
				 size_t *layout_size)
{
	ARG_UNUSED(dev);
	*layout = &s_layout;
	*layout_size = 1;
}
#endif

#if defined(CONFIG_FLASH_EX_OP_ENABLED)
/*
 * The device's blocks are good ones: a bad one has been swapped. Asking is asking about the
 * physical block a logical one is at, which may have gone bad since. Marking one bad marks
 * that physical block and swaps it for a spare one, erased: what the block held is gone, as
 * the caller gives the block up. Block 0 cannot be swapped, and is not marked.
 */
static int nand_bbm_ex_op(const struct device *dev, uint16_t code, const uintptr_t in, void *out)
{
	off_t off;
	int phys, rc;

	ARG_UNUSED(dev);
	if (code != FLASH_EX_OP_IS_BAD_BLOCK && code != FLASH_EX_OP_MARK_BAD_BLOCK)
		return -ENOTSUP;
	off = *(const off_t *)in;
	if (!in_device(off, BLOCK_SIZE, BLOCK_SIZE))
		return -EINVAL;
	if (code == FLASH_EX_OP_MARK_BAD_BLOCK && off == 0)
		return -EINVAL;
	k_mutex_lock(&s_lock, K_FOREVER);
	if (code == FLASH_EX_OP_MARK_BAD_BLOCK &&
	    (locked(off, BLOCK_SIZE, "bad block mark") || !s_can_swap)) {
		k_mutex_unlock(&s_lock);
		return -EACCES;
	}
	s_refused = 0;
	phys = bbm_get_phy_blk(off / BLOCK_SIZE);
	if (code == FLASH_EX_OP_IS_BAD_BLOCK) {
		rc = nand_is_bad(s_nand, phys);
		if (rc >= 0) {
			*(enum flash_block_status *)out = rc ? FLASH_BLOCK_BAD : FLASH_BLOCK_GOOD;
			rc = 0;
		}
	} else {
		rc = nand_mark_bad(s_nand, phys);
		/* Not erased, as port_erase_block() says: sifli_bbm swaps it */
		if (rc == 0 && (bbm_erase_block(off / BLOCK_SIZE) != 0 || s_refused))
			rc = -EIO;
		say_table();
	}
	k_mutex_unlock(&s_lock);
	return rc;
}
#endif

static DEVICE_API(flash, nand_bbm_api) = {
	.read = nand_bbm_read,
	.write = nand_bbm_write,
	.erase = nand_bbm_erase,
	.get_parameters = nand_bbm_get_parameters,
	.get_size = nand_bbm_get_size,
#if defined(CONFIG_FLASH_PAGE_LAYOUT)
	.page_layout = nand_bbm_page_layout,
#endif
#if defined(CONFIG_FLASH_EX_OP_ENABLED)
	.ex_op = nand_bbm_ex_op,
#endif
};

/* The blocks sifli_bbm looks for its table in, the first good ones of its spare blocks */
#define TABLE_BLOCKS 4

/*
 * Whether the chip has sifli_bbm's table, by the same look at it as sifli_bbm's own
 * (bbm_det_bbm_blk()), which makes a new one, the last 1/32 of the chip erased for it, unless one
 * of those blocks has the first of its two copies and another the second. Only reads.
 */
static bool has_table(uint32_t blocks)
{
	const Sifli_NandBBM *t = (const Sifli_NandBBM *)s_cache;
	unsigned int seen = 0, copies[2] = { 0, 0 };

	for (uint32_t b = s_blocks; b < blocks && seen < TABLE_BLOCKS; b++) {
		if (bbm_get_bb(b) != 0 ||
		    port_read_page(b, 0, 0, s_cache, PAGE_SIZE, NULL, 0) != PAGE_SIZE)
			continue;
		seen++;
		if (t->magic == BBM_MAGIC_NUM)
			copies[t->tbl_idx]++;
	}
	return seen == TABLE_BLOCKS && copies[0] > 0 && copies[1] > 0;
}

/*
 * The chip is checked against the devicetree's page and block sizes, and must be one its driver
 * changes, as a driver does only a chip it knows; then sifli_bbm reads its table from the last
 * 1/32 of the chip, or, on a chip that has none, makes one, or none is made and there is no flash
 * device over it (CONFIG_FLASH_NAND_BBM_MAKE_TABLE); and the partitions to the end of the device
 * given what this chip makes of it.
 */
static int nand_bbm_init(const struct device *dev)
{
	const struct nand_info *info;
	uint32_t total;

	s_nand = DEVICE_DT_GET(DT_INST_PHANDLE(0, nand));
	if (!device_is_ready(s_nand)) {
		LOG_ERR("%s is not ready", s_nand->name);
		return -ENODEV;
	}
	info = nand_info(s_nand);
	/* sifli_bbm would make its table on a chip that has none: a chip only read, none over it */
	if (info->read_only) {
		LOG_ERR("%s only reads its chip", s_nand->name);
		return -ENODEV;
	}
	total = info->blocks * info->pages_per_block * info->page_size;
	if (info->page_size != PAGE_SIZE || info->page_size * info->pages_per_block != BLOCK_SIZE ||
	    info->spare_size > sizeof(s_cache) - PAGE_SIZE) {
		LOG_ERR("NAND pages of %u bytes, %u a block, are not the devicetree's",
			info->page_size, info->pages_per_block);
		return -EINVAL;
	}
	/* sifli_bbm's own split: the last 1/32 of the blocks are its spare ones */
	s_blocks = info->blocks - info->blocks / 32;
	/* A larger chip leaves its end unused; a smaller one, some partitions past the flash */
	if ((uint64_t)s_blocks * BLOCK_SIZE < DT_REG_SIZE(FLASH_NODE))
		LOG_WRN("%u blocks, the partitions' %u: those past them fail", s_blocks,
			(uint32_t)(DT_REG_SIZE(FLASH_NODE) / BLOCK_SIZE));
	s_can_swap = true;
	for (uint32_t b = s_blocks; b < info->blocks; b++)
		s_can_swap = s_can_swap && nand_may_change(s_nand, b);
	if (!s_can_swap)
		LOG_INF("the spare blocks may not be changed: no block is swapped");
#if defined(CONFIG_FLASH_PAGE_LAYOUT)
	s_layout.pages_count = s_blocks;
#endif
	test_fail_start();
	k_mutex_init(&s_lock);
	if (CONFIG_FLASH_LOG_LEVEL >= LOG_LEVEL_DBG)
		bbm_register_log(bbm_log);
	bbm_set_page_size(PAGE_SIZE);
	bbm_set_blk_size(BLOCK_SIZE);
	s_keep = !IS_ENABLED(CONFIG_FLASH_NAND_BBM_MAKE_TABLE);
	s_no_table = s_keep && !has_table(info->blocks);
	if (!s_no_table && sif_bbm_init(total, s_cache) != 0)
		return -EIO;
	s_keep = false;
	if (s_no_table) {
		LOG_ERR("%s has no table of bad blocks, and none is made", s_nand->name);
		return -ENODEV;
	}
	/* What the power diary hears of from here on, even while there is none of it */
	usage_add(USAGE_FLASH_READ, 0);
	usage_add(USAGE_FLASH_WRITTEN, 0);
	usage_add(USAGE_FLASH_ERASED, 0);
	say_table();
#if defined(CONFIG_FLASH_NAND_BBM_MAP_TO_END)
	flash_map_to_end(dev, (uint64_t)s_blocks * BLOCK_SIZE);
#endif
	return 0;
}

DEVICE_DT_INST_DEFINE(0, nand_bbm_init, NULL, NULL, NULL, POST_KERNEL,
		      CONFIG_FLASH_NAND_BBM_INIT_PRIORITY, &nand_bbm_api);
