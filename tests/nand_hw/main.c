// SPDX-License-Identifier: GPL-3.0-only
/*
 * Copyright (c) 2026 Troy Mitchell <me@troy-y.org>
 *
 * The NAND's writes on the watch, loaded from RAM: what the fake NAND's tests check (tests/nand)
 * on the chip itself, in the blocks its devicetree lets the raw NAND change (all but its
 * protected-blocks: blocks 110 to 113, code-b's last 512 KB, which no JanusOS of 3.25 MB or less
 * uses) and nowhere else. Those are the original root file system's too: on a watch JBM has not
 * taken over yet (the backup table running none of its slots), only the refusals are tried.
 *
 *   refusals    a raw erase and write outside the test area, an erase of a read-only partition
 *               and one of a partition the raw NAND may not change: each refused, nothing
 *               swapped nor marked
 *   raw         a block of the test area, the first not bad: as found, erased, every page
 *               written with its spare bytes and read back, marked bad and erased again
 *   flash       a block of the test area through the flash device and sifli_bbm, at the same
 *               offset as long as nothing before it is swapped: erased, written, read back,
 *               erased
 *
 *   reads       the chip's first 4 MB, data and the chip's spare bytes, read twice, the same
 *               both times; their CRC printed, to be compared with that of a run with
 *               CONFIG_JANUS_NAND_SF32LB_MPI_TEST_NOT_KNOWN
 *   early       the early operations (janus/drivers/nand_early.h), as JBM's way back uses them:
 *               the same chip, the partition tables' blocks read as the device reads them, the
 *               main table's block refused; nothing changed
 *
 * The test area is changed only when the host answers "write" (ask_write.h, tools/ramboot/run.sh
 * --write), asked after the reads, the refusals and the survey; any other answer ends the test
 * there. On a chip only read (nand_info's read_only), the chip driven as one not in hal_sifli's
 * table (CONFIG_JANUS_NAND_SF32LB_MPI_TEST_NOT_KNOWN), of the size its parameter page gives, or the
 * node's block-size not the chip's, only the reads, the early operations and the refusals of a
 * chip only read are tried; with no parameter page, that the chip is not used at all. Each step
 * prints what it did; the last line is the failures counted.
 */
#include "ask_write.h"
#include "janus/drivers/nand.h"
#include "janus/drivers/nand_early.h"
#include "boot/ftab.h"

#include <zephyr/device.h>
#include <zephyr/devicetree.h>
#include <zephyr/drivers/flash.h>
#include <zephyr/kernel.h>
#include <zephyr/storage/flash_map.h>
#include <zephyr/sys/crc.h>

#include <errno.h>
#include <stdio.h>
#include <string.h>

/* A page, and the most spare bytes one has: the chip's own are s_spare_size */
#define PAGE	   2048
#define SPARE	   128
#define PAGES	   64
#define TEST_FIRST 110
#define TEST_COUNT 4
/* Spare bytes past the bad block mark, which hal_sifli's HAL_NAND_MARK_BADBLK writes four of */
#define SPARE_TEST 16
/* The blocks the reads go over */
#define READ_BLOCKS 32

static const struct device *const s_nand = DEVICE_DT_GET(DT_NODELABEL(nand));
static const struct device *const s_flash = DEVICE_DT_GET(DT_NODELABEL(nand_flash));

static uint8_t s_page[PAGE], s_back[PAGE], s_spare[SPARE], s_sback[SPARE];
/* 11 KB: not on the stack */
static struct ftab s_ftab;
static int s_failures;
static uint32_t s_spare_size;

#define CHECK(cond)                                                              \
	do {                                                                     \
		if (!(cond)) {                                                   \
			printf("  FAIL %s:%d: %s\n", __FILE__, __LINE__, #cond); \
			s_failures++;                                            \
		}                                                                \
	} while (0)

#define CHECK_EQ(a, b)                                                                            \
	do {                                                                                      \
		long long _a = (long long)(a), _b = (long long)(b);                               \
		if (_a != _b) {                                                                   \
			printf("  FAIL %s:%d: %s == %s (%lld != %lld)\n", __FILE__, __LINE__, #a, \
			       #b, _a, _b);                                                       \
			s_failures++;                                                             \
		}                                                                                 \
	} while (0)

static void pattern(uint8_t *p, size_t len, uint32_t seed)
{
	for (size_t i = 0; i < len; i++)
		p[i] = (uint8_t)(i * 7 + seed * 13 + 1);
}

static bool all(const uint8_t *p, size_t len, uint8_t v)
{
	for (size_t i = 0; i < len; i++) {
		if (p[i] != v)
			return false;
	}
	return true;
}

/* Outside the test area, nothing is changed, the bad block layer's swaps neither */
static void test_refusals(void)
{
	const struct flash_area *fa;
	uint32_t user = DT_REG_ADDR(DT_NODELABEL(user_partition)) / 0x20000;
	uint8_t mark = 0;

	CHECK_EQ(nand_erase(s_nand, 0), -EACCES);
	CHECK_EQ(nand_erase(s_nand, TEST_FIRST - 1), -EACCES);
	CHECK_EQ(nand_erase(s_nand, TEST_FIRST + TEST_COUNT), -EACCES);
	/* The chip's last block, a spare one of sifli_bbm's, whatever the chip's size */
	CHECK_EQ(nand_erase(s_nand, nand_info(s_nand)->blocks - 1), -EACCES);
	CHECK_EQ(nand_write(s_nand, 1, 0, s_page, NULL, 0), -EACCES);
	CHECK_EQ(nand_mark_bad(s_nand, 1), -EACCES);
	/* Read only: the flash device's own refusal */
	CHECK_EQ(flash_area_open(PARTITION_ID(vendor_boot_partition), &fa), 0);
	CHECK_EQ(flash_area_erase(fa, 0, 0x20000), -EACCES);
	flash_area_close(fa);
	/* Writable to the flash device, not to the raw NAND: refused, the block not swapped */
	CHECK_EQ(flash_area_open(PARTITION_ID(user_partition), &fa), 0);
	CHECK_EQ(flash_area_erase(fa, 0, 0x20000), -EACCES);
	flash_area_close(fa);
	/* Nothing marked: the blocks refused are as good as they were */
	CHECK_EQ(nand_is_bad(s_nand, 1), 0);
	CHECK_EQ(nand_is_bad(s_nand, user), 0);
	CHECK(nand_read(s_nand, user, 0, 0, NULL, 0, &mark, 1) >= 0);
	/* Nothing swapped: the block refused again, not one in its place */
	CHECK_EQ(flash_area_open(PARTITION_ID(user_partition), &fa), 0);
	CHECK_EQ(flash_area_erase(fa, 0, 0x20000), -EACCES);
	flash_area_close(fa);
	printf("nand_hw: refusals done, user's first block's mark %02x\n", mark);
}

/*
 * The first READ_BLOCKS blocks, every page with its spare bytes, as the backup reads them: their
 * CRC, the pages corrected and failed counted
 */
static uint32_t read_all(uint32_t *corrected, uint32_t *failed)
{
	uint32_t crc = 0;

	*corrected = *failed = 0;
	for (uint32_t b = 0; b < READ_BLOCKS; b++) {
		for (uint32_t p = 0; p < PAGES; p++) {
			int rc = nand_read(s_nand, b, p, 0, s_back, PAGE, s_sback, s_spare_size);

			if (rc == -EBADMSG)
				(*failed)++;
			else if (rc > 0)
				(*corrected)++;
			else
				CHECK_EQ(rc, 0);
			crc = crc32_ieee_update(crc, s_back, PAGE);
			crc = crc32_ieee_update(crc, s_sback, s_spare_size);
		}
	}
	return crc;
}

/* Read twice, the same both times: a backup of the chip is the chip, whenever it is made */
static void test_reads(void)
{
	uint32_t corrected, failed, crc = read_all(&corrected, &failed);

	printf("nand_hw: reads, blocks 0 to %u, spare %u B: crc %08x, %u pages corrected, %u "
	       "failed\n",
	       READ_BLOCKS - 1, s_spare_size, crc, corrected, failed);
	CHECK_EQ(read_all(&corrected, &failed), crc);
}

/* The early operations on the same chip: read, and what they refuse refused */
static void test_early(void)
{
	const struct nand_info *ni = nand_info(s_nand);
	struct nand_early_geometry g = { 0 };
	/* The table at 0x0, block 0, and the backup's, block 1 */
	const uint32_t pages = 2 * PAGES;

	CHECK_EQ(nand_early_geometry(&g), 0);
	CHECK_EQ(g.page_size, ni->page_size);
	CHECK_EQ(g.pages_per_block, ni->pages_per_block);
	CHECK_EQ(g.blocks, ni->blocks);
	CHECK_EQ(g.read_only, ni->read_only);
	for (uint32_t p = 0; p < pages; p++) {
		int rc = nand_read(s_nand, p / PAGES, p % PAGES, 0, s_page, PAGE, NULL, 0);
		int early = nand_early_read(p, s_back, PAGE);

		/* Bits corrected may differ from one read to the next */
		CHECK_EQ(MIN(early, 0), MIN(rc, 0));
		CHECK(rc < 0 || memcmp(s_back, s_page, PAGE) == 0);
	}
	/* Refused before a command is sent, unlocked or not */
	CHECK_EQ(nand_early_unlock(0), g.read_only ? -EACCES : -EINVAL);
	CHECK_EQ(nand_early_erase(0), -EACCES);
	CHECK_EQ(nand_early_write(0, s_page, PAGE), -EACCES);
	/* The device still reads as before: MPI2 was left as it was found */
	CHECK(nand_read(s_nand, 0, 0, 0, s_page, PAGE, NULL, 0) >= 0);
	CHECK(nand_early_read(0, s_back, PAGE) >= 0);
	CHECK(memcmp(s_back, s_page, PAGE) == 0);
	printf("nand_hw: early, %u pages read as the device reads them\n", pages);
}

/* A chip only read: every change refused, no flash device over it */
static void test_not_known(void)
{
	const struct nand_info *ni = nand_info(s_nand);

	CHECK(ni->read_only);
	CHECK(!nand_may_change(s_nand, TEST_FIRST));
	CHECK_EQ(nand_erase(s_nand, TEST_FIRST), -EACCES);
	CHECK_EQ(nand_write(s_nand, TEST_FIRST, 0, s_page, NULL, 0), -EACCES);
	CHECK_EQ(nand_mark_bad(s_nand, TEST_FIRST), -EACCES);
	CHECK(!device_is_ready(s_flash));
	printf("nand_hw: not known, %u blocks of %u pages of %u B, nothing changed\n", ni->blocks,
	       ni->pages_per_block, ni->page_size);
}

/* The test area as found: each block's bad mark and how many of its pages hold anything */
static uint32_t survey(void)
{
	uint32_t first = UINT32_MAX;

	for (uint32_t b = TEST_FIRST; b < TEST_FIRST + TEST_COUNT; b++) {
		int bad = nand_is_bad(s_nand, b), used = 0;

		for (uint32_t p = 0; p < PAGES; p++) {
			if (nand_read(s_nand, b, p, 0, s_back, PAGE, NULL, 0) < 0 ||
			    !all(s_back, PAGE, 0xff))
				used++;
		}
		printf("nand_hw: block %u: bad %d, %d pages used\n", b, bad, used);
		if (bad == 0 && first == UINT32_MAX)
			first = b;
	}
	return first;
}

static void test_raw(uint32_t b)
{
	int rc;

	printf("nand_hw: raw, block %u\n", b);
	rc = nand_erase(s_nand, b);
	CHECK_EQ(rc, 0);
	if (rc)
		return;
	for (uint32_t p = 0; p < PAGES; p++) {
		CHECK_EQ(nand_read(s_nand, b, p, 0, s_back, PAGE, s_sback, s_spare_size), 0);
		CHECK(all(s_back, PAGE, 0xff));
		CHECK(all(s_sback, s_spare_size, 0xff));
	}
	for (uint32_t p = 0; p < PAGES; p++) {
		pattern(s_page, PAGE, b * PAGES + p);
		memset(s_spare, 0xff, SPARE);
		pattern(&s_spare[SPARE_TEST], 16, p);
		CHECK_EQ(nand_write(s_nand, b, p, s_page, s_spare, SPARE_TEST + 16), 0);
	}
	for (uint32_t p = 0; p < PAGES; p++) {
		pattern(s_page, PAGE, b * PAGES + p);
		pattern(&s_spare[SPARE_TEST], 16, p);
		rc = nand_read(s_nand, b, p, 0, s_back, PAGE, s_sback, s_spare_size);
		CHECK_EQ(rc, 0);
		CHECK(!memcmp(s_back, s_page, PAGE));
		CHECK(!memcmp(&s_sback[SPARE_TEST], &s_spare[SPARE_TEST], 16));
		CHECK_EQ(s_sback[0], 0xff);
	}
	printf("nand_hw: raw, %u pages written and read back\n", PAGES);
	CHECK_EQ(nand_mark_bad(s_nand, b), 0);
	CHECK_EQ(nand_is_bad(s_nand, b), 1);
	CHECK_EQ(nand_erase(s_nand, b), 0);
	CHECK_EQ(nand_is_bad(s_nand, b), 0);
	CHECK_EQ(nand_read(s_nand, b, 0, 0, s_back, PAGE, NULL, 0), 0);
	CHECK(all(s_back, PAGE, 0xff));
	printf("nand_hw: raw, marked bad and erased again\n");
}

/* The test area's third block through sifli_bbm */
static void test_flash(void)
{
	const off_t at = (off_t)(TEST_FIRST + 2) * PAGES * PAGE;
	int rc;

	printf("nand_hw: flash, the test area's block %u\n", TEST_FIRST + 2);
	rc = flash_erase(s_flash, at, PAGES * PAGE);
	CHECK_EQ(rc, 0);
	if (rc)
		return;
	for (uint32_t p = 0; p < PAGES; p++) {
		pattern(s_page, PAGE, 1000 + p);
		CHECK_EQ(flash_write(s_flash, at + p * PAGE, s_page, PAGE), 0);
	}
	for (uint32_t p = 0; p < PAGES; p++) {
		pattern(s_page, PAGE, 1000 + p);
		CHECK_EQ(flash_read(s_flash, at + p * PAGE, s_back, PAGE), 0);
		CHECK(!memcmp(s_back, s_page, PAGE));
	}
	CHECK_EQ(flash_erase(s_flash, at, PAGES * PAGE), 0);
	CHECK_EQ(flash_read(s_flash, at, s_back, PAGE), 0);
	CHECK(all(s_back, PAGE, 0xff));
	printf("nand_hw: flash, written, read back and erased\n");
}

int main(void)
{
	enum ftab_slot slot;
	uint32_t b;

	printf("nand_hw: test area blocks %u to %u\n", TEST_FIRST, TEST_FIRST + TEST_COUNT - 1);
	if (!device_is_ready(s_nand)) {
		/* Only a chip not in the table with no parameter page is not used */
		printf("nand_hw: no raw NAND, the chip's size not known\n");
		CHECK(IS_ENABLED(CONFIG_JANUS_NAND_SF32LB_MPI_TEST_NOT_KNOWN));
		CHECK(!device_is_ready(s_flash));
		printf("nand_hw: %d failure(s)\n", s_failures);
		return 0;
	}
	s_spare_size = nand_info(s_nand)->spare_size;
	/* Its pages read into the test's own buffers: none else */
	if (nand_info(s_nand)->page_size != PAGE || nand_info(s_nand)->pages_per_block != PAGES ||
	    s_spare_size < SPARE_TEST + 16 || s_spare_size > SPARE) {
		printf("nand_hw: pages of %u+%u B, %u a block: not the test's\n",
		       nand_info(s_nand)->page_size, s_spare_size,
		       nand_info(s_nand)->pages_per_block);
		s_failures++;
		printf("nand_hw: %d failure(s)\n", s_failures);
		return 0;
	}
	test_reads();
	test_early();
	if (nand_info(s_nand)->read_only) {
		test_not_known();
		printf("nand_hw: %d failure(s)\n", s_failures);
		return 0;
	}
	CHECK(device_is_ready(s_flash));
	test_refusals();
	if (ftab_read(FTAB_BACKUP, &s_ftab, NULL) != 0 || ftab_running(&s_ftab, &slot) != 0) {
		printf("nand_hw: not taken over, the test area is the vendor's: not written\n");
		printf("nand_hw: %d failure(s)\n", s_failures);
		return 0;
	}
	b = survey();
	if (!ask_write("nand_hw")) {
		printf("nand_hw: the test area not written\n");
		printf("nand_hw: %d failure(s)\n", s_failures);
		return 0;
	}
	if (b == UINT32_MAX)
		printf("nand_hw: no good block in the test area\n");
	else
		test_raw(b);
	test_flash();
	printf("nand_hw: %d failure(s)\n", s_failures);
	return 0;
}
