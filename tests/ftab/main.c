// SPDX-License-Identifier: GPL-3.0-only
/*
 * Copyright (c) 2026 Troy Mitchell <me@troy-y.org>
 *
 * ftab test, on the flash of the firmware: the port's devicetree. The table the build made
 * (tools/gen_ftab.py) has the devicetree's partitions; its slots in the original table pass
 * the checks, and what is written to the flash, as the backup at 0x20000, reads
 * back as it was, field by field. Tables that must not be written are turned down and leave
 * the flash as it was. The table at 0x0 is the original's for good: the fake NAND is opened for the
 * test to put one there, and refuses its block otherwise, unlocked in the flash device or not.
 * And the slots' places, the devicetree's or the old ones, by the table at 0x0 (boot/layout.h),
 * and the version of the JBM the table in effect runs, from its slot there (boot/jbm.h).
 */

#include "boot/ftab.h"
#include "boot/jbm.h"
#include "boot/layout.h"
#include "janus/drivers/nand.h"
#include "janus/drivers/nand_bbm.h"
#include "janus/drivers/sim_nand.h"

#include <zephyr/device.h>
#include <zephyr/devicetree.h>
#include <zephyr/drivers/flash.h>
#include <zephyr/storage/flash_map.h>
#include <zephyr/sys/util.h>

#include <errno.h>
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define PART(label) DT_NODELABEL(label)
#define BASE(label) (FTAB_NAND_BASE + DT_REG_ADDR(PART(label)))
#define SIZE(label) DT_REG_SIZE(PART(label))
/* running_imgs[] points at the image header of partition N in the table at 0x0 */
#define IMG(n) (BASE(ftab_partition) + 0x1000 + ((n) - 2) * 512)
/* What the boot loader is made of here: 64 KB, run from the SRAM at 0x20020000 */
#define VENDOR_BL_LEN 0x10000
#define VENDOR_BL_XIP 0x20020000
#define IMAGE_LEN     0x123400
/* Where a JBM from before 0.0.1 had the slots (boot/layout.h) */
#define OLD_CODE_A 0x2c0000
#define OLD_CODE_B 0x680000
#define OLD_JBM_A  0xa40000
#define OLD_JBM_B  0xc40000

static int s_failures;

#define CHECK(cond)                                                              \
	do {                                                                     \
		if (!(cond)) {                                                   \
			printf("  FAIL %s:%d: %s\n", __FILE__, __LINE__, #cond); \
			s_failures++;                                            \
		}                                                                \
	} while (0)

#define CHECK_EQ(a, b)                                                                            \
	do {                                                                                      \
		long long a_ = (long long)(a), b_ = (long long)(b);                               \
		if (a_ != b_) {                                                                   \
			printf("  FAIL %s:%d: %s == %s (%lld != %lld)\n", __FILE__, __LINE__, #a, \
			       #b, a_, b_);                                                       \
			s_failures++;                                                             \
		}                                                                                 \
	} while (0)

static const struct device *const s_nand = DEVICE_DT_GET(DT_NODELABEL(nand));
static struct ftab s_vendor, s_tab, s_back;
static uint8_t s_buf[2048];

static void run(const char *name, void (*fn)(void))
{
	int before = s_failures;

	fn();
	printf("%s - %s\n", s_failures == before ? "ok" : "not ok", name);
}

/* An original table as the device would have it: its boot loader in vendor-boot, and the key */
static void make_vendor(struct ftab *v)
{
	memset(v, 0, sizeof(*v));
	v->magic = FTAB_MAGIC;
	v->part[FTAB_PART_BOOT] = (struct ftab_part){
		.base = BASE(vendor_boot_partition),
		.size = SIZE(vendor_boot_partition),
		.xip_base = VENDOR_BL_XIP,
	};
	v->imgs[FTAB_PART_BOOT - 2].length = VENDOR_BL_LEN;
	v->imgs[FTAB_PART_BOOT - 2].blksize = 512;
	v->running_imgs[FTAB_CORE_BL] = IMG(FTAB_PART_BOOT);
	for (size_t i = 0; i < sizeof(v->sig_pub_key); i++)
		v->sig_pub_key[i] = (uint8_t)(i * 7 + 1);
	/* The NAND's geometry (struct flash_config): page and block size */
	v->part[FTAB_PART_NAND_CONFIG] = (struct ftab_part){ .base = 2048, .size = 0x20000 };
	/* The original slot A, running, where ours begins, its image's length the slot's */
	v->part[FTAB_PART_CODE_A] = (struct ftab_part){ 0x622c0000, 0x389000, FTAB_CODE_XIP, 0 };
	v->imgs[FTAB_PART_CODE_A - 2].length = 0x389000;
	v->imgs[FTAB_PART_CODE_A - 2].flags = 2;
	v->running_imgs[FTAB_CORE_HCPU] = IMG(FTAB_PART_CODE_A);
	/* Original partitions nothing here knows of, as its partitions 1, 5, 7 and 9 */
	v->part[5] = (struct ftab_part){ 0x12000000, 0x10000, 0x20010000, 0 };
	v->part[7] = v->part[FTAB_PART_BOOT];
}

/* An ULTRA3's: its slots smaller, B at 0x620000, its boot loader in the middle of vendor-boot */
static void make_ultra3(struct ftab *v)
{
	make_vendor(v);
	v->part[FTAB_PART_BOOT].base = FTAB_NAND_BASE + 0x60000;
	v->part[FTAB_PART_BOOT].size = VENDOR_BL_LEN;
	v->part[7] = v->part[FTAB_PART_BOOT];
	v->part[FTAB_PART_CODE_A].size = 0x360000;
	v->imgs[FTAB_PART_CODE_A - 2].length = 0x360000;
	v->part[FTAB_PART_CODE_B] = (struct ftab_part){ 0x62620000, 0x360000, FTAB_CODE_XIP, 0 };
	v->imgs[FTAB_PART_CODE_B - 2] = v->imgs[FTAB_PART_CODE_A - 2];
}

/* The table at 0x0 as a JBM from before 0.0.1 wrote it, to run its slot A */
static void make_old(struct ftab *t)
{
	make_vendor(t);
	t->part[FTAB_PART_CODE_A] = (struct ftab_part){ FTAB_NAND_BASE + OLD_JBM_A,
							SIZE(jbm_a_partition), FTAB_CODE_XIP, 0 };
	t->part[FTAB_PART_CODE_B] = (struct ftab_part){ FTAB_NAND_BASE + OLD_JBM_B,
							SIZE(jbm_b_partition), FTAB_CODE_XIP, 0 };
	t->imgs[FTAB_PART_CODE_A - 2].length = SIZE(jbm_a_partition);
	t->imgs[FTAB_PART_CODE_B - 2].length = 0;
	t->imgs[FTAB_PART_CODE_B - 2].flags = 2;
}

/* The table at 0x0 of another watch, or none for NULL: past what protects its block */
static void put_main(const struct ftab *t)
{
	const struct flash_area *fa;

	CHECK_EQ(flash_area_open(PARTITION_ID(ftab_partition), &fa), 0);
	CHECK(nand_bbm_unlock(fa->fa_dev, fa->fa_off, fa->fa_size) > 0);
	sim_nand_open(s_nand, true);
	CHECK_EQ(flash_area_erase(fa, 0, fa->fa_size), 0);
	for (size_t off = 0; t != NULL && off < sizeof(*t); off += sizeof(s_buf)) {
		memset(s_buf, 0xff, sizeof(s_buf));
		memcpy(s_buf, (const uint8_t *)t + off, MIN(sizeof(s_buf), sizeof(*t) - off));
		CHECK_EQ(flash_area_write(fa, off, s_buf, sizeof(s_buf)), 0);
	}
	sim_nand_open(s_nand, false);
	flash_area_close(fa);
}

static void check_slot(const struct ftab *t, int part, uint32_t base, uint32_t size)
{
	CHECK_EQ(t->part[part].base, base);
	CHECK_EQ(t->part[part].size, size);
	CHECK_EQ(t->part[part].xip_base, FTAB_CODE_XIP);
}

/* The build's table holds the devicetree's partitions, slot A running, nothing of the device */
static void test_template(void)
{
	const struct ftab *t = ftab_template();
	enum ftab_slot slot;

	CHECK_EQ(t->magic, FTAB_MAGIC);
	CHECK_EQ(t->part[FTAB_PART_TABLE].base, BASE(ftab_partition));
	CHECK_EQ(t->part[FTAB_PART_TABLE].size, SIZE(ftab_partition));
	CHECK_EQ(t->part[FTAB_PART_BOOT].base, BASE(vendor_boot_partition));
	CHECK_EQ(t->part[FTAB_PART_BOOT].size, SIZE(vendor_boot_partition));
	CHECK_EQ(t->part[FTAB_PART_BOOT].xip_base, FTAB_UNINIT);
	check_slot(t, FTAB_PART_CODE_A, BASE(jbm_a_partition), SIZE(jbm_a_partition));
	check_slot(t, FTAB_PART_CODE_B, BASE(jbm_b_partition), SIZE(jbm_b_partition));
	CHECK_EQ(t->imgs[FTAB_PART_CODE_A - 2].length, 0);
	CHECK_EQ(t->imgs[FTAB_PART_CODE_B - 2].length, 0);
	CHECK_EQ(t->imgs[FTAB_PART_CODE_A - 2].flags, 2);
	CHECK_EQ(t->running_imgs[FTAB_CORE_HCPU], IMG(FTAB_PART_CODE_A));
	CHECK_EQ(t->running_imgs[FTAB_CORE_BL], FTAB_UNINIT);
	CHECK_EQ(t->running_imgs[FTAB_CORE_LCPU], FTAB_UNINIT);
	/* Only those are used: every other partition is 0, as the SDK's tables have it */
	for (int i = 0; i < FTAB_PARTS; i++) {
		if (i == FTAB_PART_TABLE || i == FTAB_PART_BOOT || i == FTAB_PART_CODE_A ||
		    i == FTAB_PART_CODE_B)
			continue;
		CHECK_EQ(t->part[i].base, 0);
		CHECK_EQ(t->part[i].size, 0);
	}
	CHECK_EQ(ftab_running(t, &slot), 0);
	CHECK_EQ(slot, FTAB_SLOT_A);
	/* No boot loader and no image yet: it cannot be written as it is */
	CHECK_EQ(ftab_check(t), -EINVAL);
	/*
	 * The layout once taken over: JBM's slot A where the original one begins, 0x2c0000, which
	 * the table at 0x0 runs for good, then JBM's B and JanusOS's slots A and B, one after the
	 * other; JBM's A inside the smallest original slot A, the ULTRA3's
	 */
	CHECK_EQ(DT_REG_ADDR(PART(jbm_a_partition)), 0x2c0000);
	CHECK(SIZE(jbm_a_partition) <= 0x360000);
	CHECK_EQ(DT_REG_ADDR(PART(jbm_b_partition)),
		 DT_REG_ADDR(PART(jbm_a_partition)) + SIZE(jbm_a_partition));
	CHECK_EQ(DT_REG_ADDR(PART(code_a_partition)),
		 DT_REG_ADDR(PART(jbm_b_partition)) + SIZE(jbm_b_partition));
	CHECK_EQ(DT_REG_ADDR(PART(code_b_partition)),
		 DT_REG_ADDR(PART(code_a_partition)) + SIZE(code_a_partition));
}

/* Only its code slots change in the original table: its boot loader, its key and all else stay */
static void test_put_slots(void)
{
	make_vendor(&s_vendor);
	s_tab = s_vendor;
	ftab_put_slots(&s_tab);
	check_slot(&s_tab, FTAB_PART_CODE_A, BASE(jbm_a_partition), SIZE(jbm_a_partition));
	check_slot(&s_tab, FTAB_PART_CODE_B, BASE(jbm_b_partition), SIZE(jbm_b_partition));
	CHECK_EQ(s_tab.imgs[FTAB_PART_CODE_A - 2].length, 0);
	CHECK_EQ(s_tab.imgs[FTAB_PART_CODE_B - 2].length, 0);
	/* Those back, and it is the original again */
	s_back = s_tab;
	for (int part = FTAB_PART_CODE_A; part <= FTAB_PART_CODE_B; part += 4) {
		s_back.part[part] = s_vendor.part[part];
		s_back.imgs[part - 2] = s_vendor.imgs[part - 2];
	}
	CHECK(memcmp(&s_back, &s_vendor, sizeof(s_back)) == 0);
}

/* The table at 0x0 of the watches JBM installs on, and each way another one is not */
static void test_main_known(void)
{
	struct ftab_part *a = &s_vendor.part[FTAB_PART_CODE_A];
	struct ftab_img *img = &s_vendor.imgs[FTAB_PART_CODE_A - 2];

	make_vendor(&s_vendor);
	CHECK(ftab_main_known(&s_vendor));
	/* As long as JBM's slot, and no shorter: the boot loader copies no more than that */
	img->length = SIZE(jbm_a_partition);
	CHECK(ftab_main_known(&s_vendor));
	img->length = SIZE(jbm_a_partition) - 1;
	CHECK(!ftab_main_known(&s_vendor));
	/* Longer than its slot, or none */
	img->length = a->size + 1;
	CHECK(!ftab_main_known(&s_vendor));
	img->length = FTAB_UNINIT;
	CHECK(!ftab_main_known(&s_vendor));
	/* Encrypted, or copied elsewhere */
	make_vendor(&s_vendor);
	img->flags |= 1;
	CHECK(!ftab_main_known(&s_vendor));
	make_vendor(&s_vendor);
	a->xip_base = 0x10000000;
	CHECK(!ftab_main_known(&s_vendor));
	/* Its slot A elsewhere, also where an older JBM had its own, as long as the original is */
	make_vendor(&s_vendor);
	a->base = BASE(jbm_b_partition);
	CHECK(!ftab_main_known(&s_vendor));
	a->base = FTAB_NAND_BASE + OLD_JBM_A;
	layout_choose(FTAB_MAIN, &s_vendor);
	CHECK(!ftab_main_known(&s_vendor));
	/* Running its slot B, or nothing */
	make_vendor(&s_vendor);
	s_vendor.part[FTAB_PART_CODE_B] = *a;
	s_vendor.imgs[FTAB_PART_CODE_B - 2] = *img;
	s_vendor.running_imgs[FTAB_CORE_HCPU] = IMG(FTAB_PART_CODE_B);
	CHECK(!ftab_main_known(&s_vendor));
	s_vendor.running_imgs[FTAB_CORE_HCPU] = FTAB_UNINIT;
	CHECK(!ftab_main_known(&s_vendor));
	/* Its boot loader where the devicetree has none, longer than its partition, or another's */
	make_vendor(&s_vendor);
	s_vendor.part[FTAB_PART_BOOT].base = BASE(secure_partition);
	CHECK(!ftab_main_known(&s_vendor));
	make_vendor(&s_vendor);
	s_vendor.part[FTAB_PART_BOOT].size = SIZE(vendor_boot_partition) * 2;
	CHECK(!ftab_main_known(&s_vendor));
	make_vendor(&s_vendor);
	s_vendor.running_imgs[FTAB_CORE_BL] = IMG(7);
	CHECK(!ftab_main_known(&s_vendor));
	/* The ULTRA3's; and running its slot B, as its backup does after an update of its own */
	make_ultra3(&s_vendor);
	CHECK(ftab_main_known(&s_vendor));
	s_vendor.running_imgs[FTAB_CORE_HCPU] = IMG(FTAB_PART_CODE_B);
	CHECK(!ftab_main_known(&s_vendor));
}

static void test_check(void)
{
	/* The table of test_put_slots(), without an image in slot A yet */
	CHECK_EQ(ftab_check(&s_tab), -EINVAL);
	ftab_set_image(&s_tab, FTAB_SLOT_A, SIZE(jbm_a_partition) + 1);
	CHECK_EQ(ftab_check(&s_tab), -EINVAL);
	ftab_set_image(&s_tab, FTAB_SLOT_A, IMAGE_LEN);
	CHECK_EQ(ftab_check(&s_tab), 0);
	/* B runs but has no image */
	ftab_set_running(&s_tab, FTAB_SLOT_B);
	CHECK_EQ(ftab_check(&s_tab), -EINVAL);
	ftab_set_running(&s_tab, FTAB_SLOT_A);
	CHECK_EQ(ftab_check(&s_tab), 0);
	/* A length no image has in the slot that does not run: the boot loader may run it later */
	ftab_set_image(&s_tab, FTAB_SLOT_B, FTAB_UNINIT);
	CHECK_EQ(ftab_check(&s_tab), -EINVAL);
	ftab_set_image(&s_tab, FTAB_SLOT_B, 0);
	CHECK_EQ(ftab_check(&s_tab), 0);
}

/* What is in the backup's partition: the table, erased bytes, the state, erased bytes */
static void check_raw(const struct ftab *t, uint8_t running_target)
{
	const struct flash_area *fa;
	size_t len = (0x3000 + 8 + sizeof(s_buf) - 1) / sizeof(s_buf) * sizeof(s_buf);
	size_t bad = 0;

	CHECK_EQ(flash_area_open(PARTITION_ID(ftab_backup_partition), &fa), 0);
	for (size_t off = 0; off < len; off += sizeof(s_buf)) {
		CHECK_EQ(flash_area_read(fa, off, s_buf, sizeof(s_buf)), 0);
		for (size_t i = 0; i < sizeof(s_buf); i++) {
			size_t at = off + i;
			uint8_t want = 0xff;

			if (at < sizeof(*t))
				want = ((const uint8_t *)t)[at];
			else if (at >= 0x3000 && at < 0x3004)
				want = (uint8_t)(FTAB_MAGIC >> (8 * (at - 0x3000)));
			else if (at == 0x3004)
				want = running_target;
			if (s_buf[i] != want)
				bad++;
		}
	}
	CHECK_EQ(bad, 0);
	flash_area_close(fa);
}

static void test_write(void)
{
	enum ftab_slot running = FTAB_SLOT_A, slot;

	ftab_set_image(&s_tab, FTAB_SLOT_B, IMAGE_LEN / 2);
	ftab_set_running(&s_tab, FTAB_SLOT_B);
	CHECK_EQ(ftab_write(&s_tab, FTAB_SLOT_B), 0);
	memset(&s_back, 0, sizeof(s_back));
	CHECK_EQ(ftab_read(FTAB_BACKUP, &s_back, &running), 0);
	CHECK(memcmp(&s_back, &s_tab, sizeof(s_tab)) == 0);
	CHECK_EQ(running, FTAB_SLOT_B);
	CHECK_EQ(ftab_running(&s_back, &slot), 0);
	CHECK_EQ(slot, FTAB_SLOT_B);
	check_raw(&s_tab, 2);
	/* Written again over itself: the block is erased first */
	ftab_set_running(&s_tab, FTAB_SLOT_A);
	CHECK_EQ(ftab_write(&s_tab, FTAB_SLOT_A), 0);
	CHECK_EQ(ftab_read(FTAB_BACKUP, &s_back, &running), 0);
	CHECK(memcmp(&s_back, &s_tab, sizeof(s_tab)) == 0);
	CHECK_EQ(running, FTAB_SLOT_A);
	check_raw(&s_tab, 1);
}

/*
 * A page goes in wrong and the chip does not say so, one of the table's or the state's: found
 * before the next is written, so that the state, which has the boot loader take the backup, never
 * follows a table that is not whole; and nothing of the backup is left
 */
static void test_write_wrong(void)
{
	const uint32_t block = DT_REG_ADDR(PART(ftab_backup_partition)) / SIM_NAND_PAGE_SIZE;
	const uint32_t state = FTAB_INFO_OFFSET / SIM_NAND_PAGE_SIZE;
	const struct flash_area *fa;
	struct sim_nand_stats a, b;

	make_vendor(&s_vendor);
	put_main(&s_vendor);
	CHECK_EQ(flash_area_open(PARTITION_ID(ftab_backup_partition), &fa), 0);
	for (uint32_t page = 0; page <= state; page++) {
		const struct sim_nand_cut wrong = {
			.n = 1,
			.filter = { .kind = SIM_NAND_WRITES, .first = block + page, .pages = 1 },
			.stop = SIM_NAND_CUT_WRONG,
			.wrong_at = 4,
		};
		int left = 0;

		CHECK_EQ(ftab_write(&s_tab, FTAB_SLOT_A), 0);
		sim_nand_stats(s_nand, &a);
		sim_nand_cut_at(s_nand, &wrong);
		CHECK_EQ(ftab_write(&s_tab, FTAB_SLOT_A), -EIO);
		sim_nand_stats(s_nand, &b);
		CHECK_EQ(b.writes - a.writes, page + 1);
		CHECK_EQ(b.erases - a.erases, 2);
		for (uint32_t p = 0; p <= state; p++) {
			CHECK_EQ(flash_area_read(fa, p * sizeof(s_buf), s_buf, sizeof(s_buf)), 0);
			for (size_t i = 0; i < sizeof(s_buf); i++)
				left += s_buf[i] != 0xff;
		}
		CHECK_EQ(left, 0);
		CHECK_EQ(ftab_read_effective(&s_back, NULL), 0);
		CHECK(memcmp(&s_back, &s_vendor, sizeof(s_vendor)) == 0);
	}
	flash_area_close(fa);
	/* And the next one goes in */
	CHECK_EQ(ftab_write(&s_tab, FTAB_SLOT_A), 0);
	check_raw(&s_tab, 1);
}

/* A table that does not pass the checks is not written: the flash keeps the last one */
static void test_refused(void)
{
	s_back = s_tab;
	ftab_set_image(&s_back, FTAB_SLOT_A, 0);
	CHECK_EQ(ftab_write(&s_back, FTAB_SLOT_A), -EINVAL);
	CHECK_EQ(ftab_write(ftab_template(), FTAB_SLOT_A), -EINVAL);
	/* The original one, which runs from where JBM's slot A begins: not JBM's */
	make_vendor(&s_vendor);
	CHECK_EQ(ftab_write(&s_vendor, FTAB_SLOT_A), -EINVAL);
	CHECK_EQ(ftab_read(FTAB_BACKUP, &s_back, NULL), 0);
	CHECK(memcmp(&s_back, &s_tab, sizeof(s_tab)) == 0);
}

/*
 * Block 0, the table at 0x0: refused by the raw NAND to whoever unlocks it in the flash device,
 * the block not swapped for a spare one either; what is there stays
 */
static void test_main_protected(void)
{
	const struct flash_area *fa;
	struct sim_nand_stats a, b;
	off_t at = 0;

	make_vendor(&s_vendor);
	put_main(&s_vendor);
	CHECK_EQ(flash_area_open(PARTITION_ID(ftab_partition), &fa), 0);
	CHECK(nand_bbm_unlock(fa->fa_dev, fa->fa_off, fa->fa_size) > 0);
	sim_nand_stats(s_nand, &a);
	CHECK(!nand_may_change(s_nand, 0));
	CHECK(nand_may_change(s_nand, 1));
	CHECK(flash_area_erase(fa, 0, fa->fa_size) < 0);
	memset(s_buf, 0, sizeof(s_buf));
	CHECK(flash_area_write(fa, sizeof(s_vendor) / sizeof(s_buf) * sizeof(s_buf) + sizeof(s_buf),
			       s_buf, sizeof(s_buf)) < 0);
	CHECK(flash_ex_op(fa->fa_dev, FLASH_EX_OP_MARK_BAD_BLOCK, (uintptr_t)&at, NULL) < 0);
	sim_nand_stats(s_nand, &b);
	CHECK_EQ(a.erases, b.erases);
	CHECK_EQ(a.writes, b.writes);
	CHECK_EQ(a.marked, b.marked);
	CHECK_EQ(nand_bbm_swapped(fa->fa_dev), 0);
	flash_area_close(fa);
	CHECK_EQ(ftab_read(FTAB_MAIN, &s_back, NULL), 0);
	CHECK(memcmp(&s_back, &s_vendor, sizeof(s_vendor)) == 0);
}

/* An erased backup, as on a watch never updated, is no table */
static void test_erased_backup(void)
{
	const struct flash_area *fa;

	CHECK_EQ(flash_area_open(PARTITION_ID(ftab_backup_partition), &fa), 0);
	CHECK_EQ(flash_area_erase(fa, 0, fa->fa_size), 0);
	flash_area_close(fa);
	CHECK_EQ(ftab_read(FTAB_BACKUP, &s_back, NULL), -EBADMSG);
}

/*
 * The original table runs its slot A through the same image header as ours and from the same place,
 * as the backup does once an update of the original has put JBM there: not ours, by its size
 */
static void test_running_vendor(void)
{
	enum ftab_slot slot;

	make_vendor(&s_vendor);
	CHECK_EQ(s_vendor.part[FTAB_PART_CODE_A].base, BASE(jbm_a_partition));
	CHECK_EQ(ftab_running(&s_vendor, &slot), -ENOENT);
	s_vendor.part[FTAB_PART_CODE_A].size = SIZE(jbm_a_partition);
	CHECK_EQ(ftab_running(&s_vendor, &slot), 0);
	s_vendor.part[FTAB_PART_CODE_A].size = 0x389000;
	s_vendor.running_imgs[FTAB_CORE_HCPU] = FTAB_UNINIT;
	CHECK_EQ(ftab_running(&s_vendor, &slot), -ENOENT);
}

/*
 * Over the original table: JBM in A through the backup, all else of the original
 * table kept, the table at 0x0 left the original
 */
static void test_install(void)
{
	enum ftab_slot slot, running;
	enum ftab_copy which;

	make_vendor(&s_vendor);
	put_main(&s_vendor);
	CHECK_EQ(ftab_install(FTAB_SLOT_A, IMAGE_LEN), 0);
	CHECK_EQ(ftab_read(FTAB_MAIN, &s_back, NULL), 0);
	CHECK(memcmp(&s_back, &s_vendor, sizeof(s_vendor)) == 0);
	CHECK_EQ(ftab_read(FTAB_BACKUP, &s_tab, &running), 0);
	CHECK_EQ(running, FTAB_SLOT_A);
	CHECK_EQ(ftab_running(&s_tab, &slot), 0);
	CHECK_EQ(slot, FTAB_SLOT_A);
	CHECK_EQ(s_tab.imgs[FTAB_PART_CODE_A - 2].length, IMAGE_LEN);
	CHECK_EQ(s_tab.imgs[FTAB_PART_CODE_B - 2].length, 0);
	CHECK_EQ(s_tab.part[FTAB_PART_BOOT].xip_base, VENDOR_BL_XIP);
	CHECK(memcmp(s_tab.sig_pub_key, s_vendor.sig_pub_key, sizeof(s_tab.sig_pub_key)) == 0);
	check_slot(&s_tab, FTAB_PART_CODE_A, BASE(jbm_a_partition), SIZE(jbm_a_partition));
	check_slot(&s_tab, FTAB_PART_CODE_B, BASE(jbm_b_partition), SIZE(jbm_b_partition));
	CHECK(memcmp(&s_tab.part[5], &s_vendor.part[5], sizeof(s_tab.part[5])) == 0);
	CHECK(memcmp(&s_tab.part[7], &s_vendor.part[7], sizeof(s_tab.part[7])) == 0);
	CHECK(memcmp(s_tab.reserved, s_vendor.reserved, sizeof(s_tab.reserved)) == 0);
	/* The boot loader goes by the backup */
	CHECK_EQ(ftab_read_effective(&s_back, &which), 0);
	CHECK_EQ(which, FTAB_BACKUP);
	CHECK(memcmp(&s_back, &s_tab, sizeof(s_tab)) == 0);

	/* Then into B, over a table of ours: A keeps its image */
	CHECK_EQ(ftab_install(FTAB_SLOT_B, IMAGE_LEN / 2), 0);
	CHECK_EQ(ftab_read(FTAB_BACKUP, &s_tab, &running), 0);
	CHECK_EQ(running, FTAB_SLOT_B);
	CHECK_EQ(ftab_running(&s_tab, &slot), 0);
	CHECK_EQ(slot, FTAB_SLOT_B);
	CHECK_EQ(s_tab.imgs[FTAB_PART_CODE_A - 2].length, IMAGE_LEN);
	CHECK_EQ(s_tab.imgs[FTAB_PART_CODE_B - 2].length, IMAGE_LEN / 2);
	CHECK_EQ(s_tab.part[FTAB_PART_BOOT].xip_base, VENDOR_BL_XIP);
	CHECK_EQ(ftab_read(FTAB_MAIN, &s_back, NULL), 0);
	CHECK(memcmp(&s_back, &s_vendor, sizeof(s_vendor)) == 0);
}

/* Which table the boot loader goes by: the backup only with its state, never without 0x0 */
static void test_effective(void)
{
	const struct flash_area *fa;
	enum ftab_copy which;

	/*
	 * test_install()'s backup as a cut leaves it while the table is written: its first pages,
	 * the magic in, no state: the one at 0x0
	 */
	CHECK_EQ(flash_area_open(PARTITION_ID(ftab_backup_partition), &fa), 0);
	CHECK_EQ(flash_area_erase(fa, 0, fa->fa_size), 0);
	CHECK_EQ(flash_area_write(fa, 0, &s_tab, sizeof(s_tab) / sizeof(s_buf) * sizeof(s_buf)), 0);
	flash_area_close(fa);
	CHECK_EQ(ftab_read_effective(&s_back, &which), 0);
	CHECK_EQ(which, FTAB_MAIN);
	CHECK(memcmp(&s_back, &s_vendor, sizeof(s_vendor)) == 0);
	/* Without a table at 0x0 the boot loader boots nothing, whatever the backup says */
	CHECK_EQ(ftab_install(FTAB_SLOT_A, IMAGE_LEN), 0);
	put_main(NULL);
	CHECK_EQ(ftab_read_effective(&s_back, &which), -EBADMSG);
	put_main(&s_vendor);
	CHECK_EQ(ftab_read(FTAB_BACKUP, &s_tab, NULL), 0);
}

/* What install turns down writes nothing, the backup included */
static void test_install_refused(void)
{
	/* An image larger than the slot */
	CHECK_EQ(ftab_install(FTAB_SLOT_A, SIZE(jbm_a_partition) + 1), -EINVAL);
	/* The boot loader where the devicetree has none */
	make_vendor(&s_vendor);
	s_vendor.part[FTAB_PART_BOOT].base = BASE(secure_partition);
	put_main(&s_vendor);
	CHECK_EQ(ftab_install(FTAB_SLOT_A, IMAGE_LEN), -EINVAL);
	/* No table at 0x0 */
	put_main(NULL);
	CHECK_EQ(ftab_install(FTAB_SLOT_A, IMAGE_LEN), -EBADMSG);
	/* The backup is still test_install()'s */
	CHECK_EQ(ftab_read(FTAB_BACKUP, &s_back, NULL), 0);
	CHECK(memcmp(&s_back, &s_tab, sizeof(s_tab)) == 0);
}

/* The four slots where they are to be, by what they are opened as too, all else of them the same */
static void check_places(bool old)
{
	static const struct {
		uint8_t id;
		uint32_t off;
		uint32_t old;
	} want[] = {
		[BOOT_TARGET_JANUS_A] = { PARTITION_ID(code_a_partition), 0x6c0000, OLD_CODE_A },
		[BOOT_TARGET_JANUS_B] = { PARTITION_ID(code_b_partition), 0xa80000, OLD_CODE_B },
		[BOOT_TARGET_JBM_A] = { PARTITION_ID(jbm_a_partition), 0x2c0000, OLD_JBM_A },
		[BOOT_TARGET_JBM_B] = { PARTITION_ID(jbm_b_partition), 0x4c0000, OLD_JBM_B },
	};
	const struct flash_area *part, *fa;

	CHECK_EQ(layout_is_old(), old);
	CHECK(!old || layout_known());
	for (enum boot_target t = BOOT_TARGET_JANUS_A; t < BOOT_TARGET_COUNT; t++) {
		uint32_t off = old ? want[t].old : want[t].off;

		CHECK_EQ(layout_offset(t), off);
		CHECK_EQ(flash_area_open(want[t].id, &part), 0);
		CHECK_EQ(layout_open(t, &fa), 0);
		CHECK_EQ(fa->fa_off, off);
		CHECK_EQ(fa->fa_size, part->fa_size);
		CHECK(fa->fa_dev == part->fa_dev);
		flash_area_close(fa);
		flash_area_close(part);
	}
	CHECK_EQ(layout_open(BOOT_TARGET_COUNT, &fa), -EINVAL);
	CHECK_EQ(layout_open(BOOT_TARGET_NONE, &fa), -EINVAL);
}

/* The places t is for, as one at 0x0 or a backup: the old ones only for those of an older JBM */
static void check_choice(enum ftab_copy which, const struct ftab *t, bool old)
{
	/* From the other ones, so that it is seen to choose */
	struct ftab *other = &s_back;

	if (old)
		make_vendor(other);
	else
		make_old(other);
	layout_choose(FTAB_MAIN, other);
	CHECK_EQ(layout_is_old(), !old);
	CHECK_EQ(layout_table_old(which, t), old);
	layout_choose(which, t);
	CHECK(layout_known());
	check_places(old);
}

static void test_layout(void)
{
	struct ftab_part *a = &s_vendor.part[FTAB_PART_CODE_A];
	struct ftab_img *img = &s_vendor.imgs[FTAB_PART_CODE_A - 2];

	/* Before any table was read: no watch is known */
	CHECK(!layout_known());
	check_places(false);
	make_vendor(&s_vendor);
	CHECK(!ftab_main_known(&s_vendor));
	make_old(&s_vendor);
	check_choice(FTAB_MAIN, &s_vendor, true);
	CHECK(ftab_main_known(&s_vendor));
	/* The watch's own, and JBM's of now: the devicetree's */
	make_vendor(&s_vendor);
	check_choice(FTAB_MAIN, &s_vendor, false);
	CHECK(ftab_main_known(&s_vendor));
	*a = ftab_template()->part[FTAB_PART_CODE_A];
	img->length = a->size;
	check_choice(FTAB_MAIN, &s_vendor, false);
	/* An erased block's, and one of zeros */
	memset(&s_vendor, 0xff, sizeof(s_vendor));
	check_choice(FTAB_MAIN, &s_vendor, false);
	memset(&s_vendor, 0, sizeof(s_vendor));
	check_choice(FTAB_MAIN, &s_vendor, false);

	/* Each condition not met alone, the watch not known: running B, by its header alone */
	make_old(&s_vendor);
	s_vendor.imgs[FTAB_PART_CODE_B - 2].length = SIZE(jbm_b_partition);
	s_vendor.running_imgs[FTAB_CORE_HCPU] = IMG(FTAB_PART_CODE_B);
	check_choice(FTAB_MAIN, &s_vendor, false);
	CHECK(!ftab_main_known(&s_vendor));
	s_vendor.running_imgs[FTAB_CORE_HCPU] = FTAB_UNINIT;
	check_choice(FTAB_MAIN, &s_vendor, false);
	CHECK(!ftab_main_known(&s_vendor));
	/* Slot A a block further, or at the old B */
	make_old(&s_vendor);
	a->base += 0x20000;
	check_choice(FTAB_MAIN, &s_vendor, false);
	CHECK(!ftab_main_known(&s_vendor));
	a->base = FTAB_NAND_BASE + OLD_JBM_B;
	check_choice(FTAB_MAIN, &s_vendor, false);
	CHECK(!ftab_main_known(&s_vendor));
	/* Of another size, its image as long as that */
	make_old(&s_vendor);
	a->size += 0x20000;
	img->length = a->size;
	check_choice(FTAB_MAIN, &s_vendor, false);
	CHECK(!ftab_main_known(&s_vendor));
	a->size = SIZE(jbm_a_partition) - 0x20000;
	img->length = a->size;
	check_choice(FTAB_MAIN, &s_vendor, false);
	CHECK(!ftab_main_known(&s_vendor));
	/* Less copied than the slot, none, and more than there is */
	make_old(&s_vendor);
	img->length = a->size - 1;
	check_choice(FTAB_MAIN, &s_vendor, false);
	CHECK(!ftab_main_known(&s_vendor));
	img->length = 0;
	check_choice(FTAB_MAIN, &s_vendor, false);
	img->length = a->size + 1;
	check_choice(FTAB_MAIN, &s_vendor, false);
	CHECK(!ftab_main_known(&s_vendor));
	/* Encrypted, or copied elsewhere */
	make_old(&s_vendor);
	img->flags |= 1;
	check_choice(FTAB_MAIN, &s_vendor, false);
	CHECK(!ftab_main_known(&s_vendor));
	make_old(&s_vendor);
	a->xip_base = 0x10000000;
	check_choice(FTAB_MAIN, &s_vendor, false);
	CHECK(!ftab_main_known(&s_vendor));
	/* Not a condition: slot B, and the boot loader, without which it is still not known */
	make_old(&s_vendor);
	s_vendor.part[FTAB_PART_CODE_B].base += 0x20000;
	check_choice(FTAB_MAIN, &s_vendor, true);
	CHECK(ftab_main_known(&s_vendor));
	make_old(&s_vendor);
	s_vendor.part[FTAB_PART_BOOT].base = BASE(secure_partition);
	check_choice(FTAB_MAIN, &s_vendor, true);
	CHECK(!ftab_main_known(&s_vendor));
}

/*
 * Without the table at 0x0: by a backup that runs either slot of JBM's at its old place and of its
 * size, however long the images are; and by neither table nothing is known
 */
static void test_layout_backup(void)
{
	struct ftab_part *a = &s_vendor.part[FTAB_PART_CODE_A];
	struct ftab_part *b = &s_vendor.part[FTAB_PART_CODE_B];

	make_old(&s_vendor);
	check_choice(FTAB_BACKUP, &s_vendor, true);
	s_vendor.imgs[FTAB_PART_CODE_A - 2].length = IMAGE_LEN;
	check_choice(FTAB_BACKUP, &s_vendor, true);
	/* Its slot that runs a block further, or of another size: the other one's does not count */
	a->base += 0x20000;
	check_choice(FTAB_BACKUP, &s_vendor, false);
	a->base = b->base;
	check_choice(FTAB_BACKUP, &s_vendor, false);
	make_old(&s_vendor);
	a->size += 0x20000;
	check_choice(FTAB_BACKUP, &s_vendor, false);
	/* The same of slot B, which the one at 0x0 is not old for */
	make_old(&s_vendor);
	s_vendor.running_imgs[FTAB_CORE_HCPU] = IMG(FTAB_PART_CODE_B);
	check_choice(FTAB_BACKUP, &s_vendor, true);
	check_choice(FTAB_MAIN, &s_vendor, false);
	b->size -= 0x20000;
	check_choice(FTAB_BACKUP, &s_vendor, false);
	make_old(&s_vendor);
	s_vendor.running_imgs[FTAB_CORE_HCPU] = IMG(FTAB_PART_CODE_B);
	b->base = a->base;
	check_choice(FTAB_BACKUP, &s_vendor, false);
	/* Running none, the watch's own firmware's, and JBM's in the devicetree's places */
	make_old(&s_vendor);
	s_vendor.running_imgs[FTAB_CORE_HCPU] = FTAB_UNINIT;
	check_choice(FTAB_BACKUP, &s_vendor, false);
	make_vendor(&s_vendor);
	check_choice(FTAB_BACKUP, &s_vendor, false);
	*a = ftab_template()->part[FTAB_PART_CODE_A];
	check_choice(FTAB_BACKUP, &s_vendor, false);
	/* Neither: not known, whatever was chosen before, and so no table is written or known */
	make_old(&s_vendor);
	put_main(&s_vendor);
	layout_choose(FTAB_MAIN, &s_vendor);
	CHECK_EQ(ftab_install(FTAB_SLOT_A, IMAGE_LEN), 0);
	CHECK_EQ(ftab_read(FTAB_BACKUP, &s_tab, NULL), 0);
	layout_choose(FTAB_MAIN, NULL);
	CHECK(!layout_known());
	check_places(false);
	CHECK(!ftab_main_known(&s_vendor));
	CHECK_EQ(ftab_install(FTAB_SLOT_A, IMAGE_LEN), -EINVAL);
	/* Nor one for other places than those of the table at 0x0, once that reads again */
	make_vendor(&s_back);
	layout_choose(FTAB_BACKUP, &s_back);
	CHECK_EQ(ftab_install(FTAB_SLOT_A, IMAGE_LEN), -EINVAL);
	CHECK_EQ(ftab_read(FTAB_BACKUP, &s_back, NULL), 0);
	CHECK(memcmp(&s_back, &s_tab, sizeof(s_tab)) == 0);
	make_vendor(&s_vendor);
	layout_choose(FTAB_MAIN, &s_vendor);
}

/* The backup of a watch in the old places: its slots there, all else of it 0x0's */
static void test_install_old(void)
{
	enum ftab_slot slot, running;

	make_old(&s_vendor);
	put_main(&s_vendor);
	layout_choose(FTAB_MAIN, &s_vendor);
	CHECK_EQ(ftab_running(&s_vendor, &slot), 0);
	CHECK_EQ(slot, FTAB_SLOT_A);
	/* No backup: slot A's image length, which 0x0 has, goes into it with slot B's */
	test_erased_backup();
	CHECK_EQ(ftab_install(FTAB_SLOT_B, SIZE(jbm_b_partition)), 0);
	CHECK_EQ(ftab_read(FTAB_BACKUP, &s_tab, &running), 0);
	CHECK_EQ(running, FTAB_SLOT_B);
	CHECK_EQ(ftab_running(&s_tab, &slot), 0);
	CHECK_EQ(slot, FTAB_SLOT_B);
	/* 0x0's but for which slot runs and slot B's length: what a JBM from before reads it by */
	s_back = s_vendor;
	s_back.running_imgs[FTAB_CORE_HCPU] = IMG(FTAB_PART_CODE_B);
	s_back.imgs[FTAB_PART_CODE_B - 2].length = SIZE(jbm_b_partition);
	CHECK_EQ(s_back.imgs[FTAB_PART_CODE_A - 2].length, SIZE(jbm_a_partition));
	CHECK(memcmp(&s_tab, &s_back, offsetof(struct ftab, imgs)) == 0);
	CHECK(memcmp(s_tab.running_imgs, s_back.running_imgs, sizeof(s_tab.running_imgs)) == 0);
	CHECK_EQ(s_tab.imgs[FTAB_PART_CODE_A - 2].length, SIZE(jbm_a_partition));
	CHECK_EQ(s_tab.imgs[FTAB_PART_CODE_B - 2].length, SIZE(jbm_b_partition));
	CHECK_EQ(ftab_read(FTAB_MAIN, &s_back, NULL), 0);
	CHECK(memcmp(&s_back, &s_vendor, sizeof(s_vendor)) == 0);
	/* It is none in the devicetree's places, nor one of those here: neither can be written */
	make_vendor(&s_back);
	layout_choose(FTAB_MAIN, &s_back);
	CHECK_EQ(ftab_running(&s_tab, &slot), -ENOENT);
	CHECK_EQ(ftab_check(&s_tab), -EINVAL);
	ftab_put_slots(&s_back);
	ftab_set_image(&s_back, FTAB_SLOT_A, IMAGE_LEN);
	CHECK_EQ(ftab_check(&s_back), 0);
	layout_choose(FTAB_MAIN, &s_vendor);
	CHECK_EQ(ftab_check(&s_tab), 0);
	CHECK_EQ(ftab_check(&s_back), -EINVAL);
	make_vendor(&s_vendor);
	layout_choose(FTAB_MAIN, &s_vendor);
	put_main(&s_vendor);
}

/*
 * Over an ULTRA3's tables, its backup running its slot B as its own update left it: JBM's slots
 * where every watch has them, with no image in B, and its boot loader where its own table has it
 */
static void test_install_ultra3(void)
{
	const struct flash_area *fa;
	enum ftab_slot slot;

	make_ultra3(&s_vendor);
	put_main(&s_vendor);
	check_choice(FTAB_MAIN, &s_vendor, false);
	s_tab = s_vendor;
	s_tab.running_imgs[FTAB_CORE_HCPU] = IMG(FTAB_PART_CODE_B);
	CHECK_EQ(ftab_running(&s_tab, &slot), -ENOENT);
	test_erased_backup();
	CHECK_EQ(flash_area_open(PARTITION_ID(ftab_backup_partition), &fa), 0);
	for (size_t off = 0; off <= FTAB_INFO_OFFSET; off += sizeof(s_buf)) {
		ftab_backup_page(&s_tab, FTAB_SLOT_B, off, s_buf, sizeof(s_buf));
		CHECK_EQ(flash_area_write(fa, off, s_buf, sizeof(s_buf)), 0);
	}
	flash_area_close(fa);
	CHECK_EQ(ftab_install(FTAB_SLOT_A, IMAGE_LEN), 0);
	CHECK_EQ(ftab_read(FTAB_BACKUP, &s_tab, NULL), 0);
	CHECK_EQ(ftab_running(&s_tab, &slot), 0);
	CHECK_EQ(slot, FTAB_SLOT_A);
	check_slot(&s_tab, FTAB_PART_CODE_A, BASE(jbm_a_partition), SIZE(jbm_a_partition));
	check_slot(&s_tab, FTAB_PART_CODE_B, BASE(jbm_b_partition), SIZE(jbm_b_partition));
	CHECK_EQ(s_tab.imgs[FTAB_PART_CODE_A - 2].length, IMAGE_LEN);
	CHECK_EQ(s_tab.imgs[FTAB_PART_CODE_B - 2].length, 0);
	CHECK_EQ(s_tab.part[FTAB_PART_BOOT].base, FTAB_NAND_BASE + 0x60000);
	CHECK_EQ(s_tab.part[FTAB_PART_BOOT].size, VENDOR_BL_LEN);
	CHECK_EQ(ftab_read(FTAB_MAIN, &s_back, NULL), 0);
	CHECK(memcmp(&s_back, &s_vendor, sizeof(s_vendor)) == 0);
}

/*
 * A JBM as the reader sees one, some pages long with an end inside the last, and what lies past it
 * in the slot: here so small that a slot takes two blocks
 */
#define JBM_PAGES 6
#define JBM_LEN	  (JBM_PAGES * sizeof(s_buf) - 100)
#define JBM_ROOM  (2 * SIM_NAND_PAGE_SIZE * SIM_NAND_PAGES_PER_BLOCK)
#define NAME	  "Janus Boot Manager "
/* Over the end of a page, as text falls anywhere in a program */
#define TEXT_AT (3 * sizeof(s_buf) - 10)

static uint8_t s_jbm[JBM_PAGES * SIM_NAND_PAGE_SIZE];

/* The program: bytes that are no text, then text at TEXT_AT, and erased bytes past its end */
static void make_jbm(const char *text, size_t text_len)
{
	memset(s_jbm, 0xff, sizeof(s_jbm));
	for (size_t i = 0; i < JBM_LEN; i++)
		s_jbm[i] = (uint8_t)(i * 7 + 1);
	memcpy(s_jbm + TEXT_AT, text, text_len);
}

/* s_jbm at page of the slot at off, whose first two blocks are erased for its page 0 */
static void put_program(uint32_t off, uint32_t page)
{
	const struct flash_area *fa;

	CHECK_EQ(flash_area_open(PARTITION_ID(jbm_a_partition), &fa), 0);
	if (page == 0)
		CHECK_EQ(flash_erase(fa->fa_dev, off, JBM_ROOM), 0);
	CHECK_EQ(flash_write(fa->fa_dev, off + page * sizeof(s_buf), s_jbm, sizeof(s_jbm)), 0);
	flash_area_close(fa);
}

/* A JBM of this version in the slot at off, or the slot empty for NULL */
static void put_jbm(uint32_t off, const char *version)
{
	const struct flash_area *fa;
	char text[64];

	if (version == NULL) {
		CHECK_EQ(flash_area_open(PARTITION_ID(jbm_a_partition), &fa), 0);
		CHECK_EQ(flash_erase(fa->fa_dev, off, JBM_ROOM), 0);
		flash_area_close(fa);
		return;
	}
	snprintf(text, sizeof(text), NAME "%s", version);
	make_jbm(text, strlen(text) + 1);
	put_program(off, 0);
}

/* A watch of the new places or the old ones, the backup running slot, or none for a slot of -1 */
static void put_tables(bool old, int slot)
{
	if (old)
		make_old(&s_vendor);
	else
		make_vendor(&s_vendor);
	put_main(&s_vendor);
	layout_choose(FTAB_MAIN, &s_vendor);
	test_erased_backup();
	if (slot >= 0)
		CHECK_EQ(ftab_install((enum ftab_slot)slot, SIZE(jbm_a_partition)), 0);
}

/* What the reader says, whichever places were looked at before: the version, or "" and why */
static void check_version(bool old, int rc, const char *want)
{
	char version[BOOT_VERSION_LEN + 1];

	make_old(&s_tab);
	layout_choose(FTAB_MAIN, old ? NULL : &s_tab);
	CHECK_EQ(layout_is_old(), !old);
	memset(version, 'x', sizeof(version));
	CHECK_EQ(boot_jbm_version(&s_back, version), rc);
	version[sizeof(version) - 1] = '\0';
	if (strcmp(version, want) != 0) {
		printf("  FAIL %s:%d: \"%s\", not \"%s\"\n", __FILE__, __LINE__, version, want);
		s_failures++;
	}
}

/* The slot that the table in effect runs, A or B, in the devicetree's places */
static void test_jbm_version(void)
{
	struct sim_nand_stats a, b;

	put_jbm(0x2c0000, "0.0.2");
	put_jbm(0x4c0000, "0.0.1-1a2b3c4+debug");
	put_tables(false, FTAB_SLOT_A);
	check_version(false, 0, "0.0.2");
	put_tables(false, FTAB_SLOT_B);
	check_version(false, 0, "0.0.1-1a2b3c4+debug");
	/* As long as one gets, and not with its end cut off */
	put_jbm(0x4c0000, "10.10.10-1a2b3c4-dirty+trace");
	sim_nand_stats(s_nand, &a);
	check_version(false, 0, "10.10.10-1a2b3c4-dirty+trace");
	/* It only reads */
	sim_nand_stats(s_nand, &b);
	CHECK_EQ(a.writes, b.writes);
	CHECK_EQ(a.erases, b.erases);
}

/* On a watch of the old places, where the devicetree's have a program too, no JBM any more */
static void test_jbm_version_old(void)
{
	const uint32_t backup = DT_REG_ADDR(PART(ftab_backup_partition)) /
				(SIM_NAND_PAGE_SIZE * SIM_NAND_PAGES_PER_BLOCK);

	put_jbm(0x2c0000, "7.7.7");
	put_jbm(0x4c0000, "8.8.8");
	put_jbm(OLD_JBM_A, "0.0.2");
	put_jbm(OLD_JBM_B, "0.0.3");
	put_tables(true, FTAB_SLOT_A);
	check_version(true, 0, "0.0.2");
	put_tables(true, FTAB_SLOT_B);
	check_version(true, 0, "0.0.3");
	/*
	 * That backup torn, in the table or in its state: the boot loader may go by it all the
	 * same, or by the one at 0x0, which runs slot A. Neither slot's is said
	 */
	CHECK_EQ(sim_nand_flip(s_nand, backup, 1, 0, 9), 0);
	check_version(true, -EFAULT, "");
	put_tables(true, FTAB_SLOT_B);
	CHECK_EQ(sim_nand_flip(s_nand, backup, FTAB_INFO_OFFSET / SIM_NAND_PAGE_SIZE, 0, 9), 0);
	check_version(true, -EFAULT, "");
	/* None there, which reads: the one at 0x0 it is */
	put_tables(true, -1);
	check_version(true, 0, "0.0.2");
}

/* No table, or one that runs none of JBM's slots, whatever is in them */
static void test_jbm_version_no_table(void)
{
	put_jbm(0x2c0000, "0.0.2");
	put_jbm(0x4c0000, "0.0.3");
	/* The watch's own firmware's, in the place of JBM's slot A */
	put_tables(false, -1);
	check_version(false, -ENOENT, "");
	/* A backup, and none at 0x0: the watch starts nothing by it */
	put_tables(false, FTAB_SLOT_A);
	check_version(false, 0, "0.0.2");
	put_main(NULL);
	check_version(false, -EBADMSG, "");
	test_erased_backup();
	check_version(false, -EBADMSG, "");
}

/* A slot without a whole JBM's version in it: nothing, and not the other slot's */
static void test_jbm_version_none(void)
{
	const uint32_t slot_b = 0x4c0000 / (SIM_NAND_PAGE_SIZE * SIM_NAND_PAGES_PER_BLOCK);
	static const char endless[] = NAME "0.0.4";

	put_jbm(0x2c0000, "0.0.2");
	put_tables(false, FTAB_SLOT_B);
	/* Empty */
	put_jbm(0x4c0000, NULL);
	check_version(false, -ENOEXEC, "");
	/* A page that does not read, before the version or with it */
	for (uint32_t page = 0; page <= TEXT_AT / sizeof(s_buf) + 1; page++) {
		put_jbm(0x4c0000, "0.0.3");
		check_version(false, 0, "0.0.3");
		CHECK_EQ(sim_nand_flip(s_nand, slot_b, page, 2, 9), 0);
		check_version(false, -EFAULT, "");
	}
	/* A program of another name, and the name alone */
	make_jbm("JanusOS 0.0.3", sizeof("JanusOS 0.0.3"));
	put_program(0x4c0000, 0);
	check_version(false, -ENODATA, "");
	make_jbm(NAME "%s", sizeof(NAME "%s"));
	put_program(0x4c0000, 0);
	check_version(false, -ENODATA, "");
	/* Text without its end: where the program goes on, and where it is over */
	make_jbm(endless, sizeof(endless) - 1);
	s_jbm[TEXT_AT + sizeof(endless) - 1] = 0xff;
	put_program(0x4c0000, 0);
	check_version(false, -ENODATA, "");
	make_jbm(endless, sizeof(endless) - 1);
	memset(s_jbm + TEXT_AT + sizeof(endless) - 1, 0xff,
	       sizeof(s_jbm) - TEXT_AT - sizeof(endless) + 1);
	put_program(0x4c0000, 0);
	check_version(false, -ENODATA, "");
	/* Longer than a version gets */
	put_jbm(0x4c0000, "10.10.10-1a2b3c4-dirty+traces");
	check_version(false, -ENODATA, "");
	/* What an earlier, longer program left past the end of the one there is not its version */
	make_jbm("", 1);
	put_program(0x4c0000, 0);
	make_jbm(NAME "0.0.3", sizeof(NAME "0.0.3"));
	put_program(0x4c0000, SIM_NAND_PAGES_PER_BLOCK);
	check_version(false, -ENODATA, "");
}

int main(void)
{
	run("layout", test_layout);
	run("layout by the backup", test_layout_backup);
	run("template", test_template);
	run("put slots", test_put_slots);
	run("check", test_check);
	run("write", test_write);
	run("write wrong", test_write_wrong);
	run("refused", test_refused);
	run("main known", test_main_known);
	run("main protected", test_main_protected);
	run("erased backup", test_erased_backup);
	run("running vendor", test_running_vendor);
	run("install", test_install);
	run("effective", test_effective);
	run("install refused", test_install_refused);
	run("install old", test_install_old);
	run("install, ULTRA3", test_install_ultra3);
	run("jbm version", test_jbm_version);
	run("jbm version, old places", test_jbm_version_old);
	run("jbm version, no table", test_jbm_version_no_table);
	run("jbm version, none", test_jbm_version_none);
	printf("%d failure(s)\n", s_failures);
	exit(s_failures == 0 ? 0 : 1);
	return 0;
}
