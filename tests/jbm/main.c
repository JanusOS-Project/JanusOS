// SPDX-License-Identifier: GPL-3.0-only
/*
 * Copyright (c) 2026 Troy Mitchell <me@troy-y.org>
 *
 * JBM's regions (jbm/guard/region.c): what JBM may not write, it does not:
 * the watch's own firmware and the flash's tables; JanusOS's two slots, whole, and nothing of
 * the boot record, which is janus_boot's, whose own tests are tests/boot. And the watch's model
 * (model.c, vendor.c), from images made up in the layout each model's own firmware has, one that
 * this build does not serve (jbm/Kconfig.watches) as one it does not know, and the device info
 * block (devinfo.c). And where the regions of the slots are, by the table at 0x0.
 * And the charger's current for a screen that is dark or never came up (screen_power.c), which the
 * simulator's JBM, whose screen always comes up, does not show.
 * Each run starts by erasing what it uses, so that the second run of tests/run.sh, on the
 * same flash, prints the same.
 */
#include "../common/check.h"
#include "jbm/watch/devinfo.h"
#include "devinfo_write.h"
#include "jbm/watch/model.h"
#include "jbm/front/rest.h"
#include "jbm/front/screen_power.h"
#include "jbm/start/recovery.h"
#include "jbm/guard/battery.h"
#include "jbm/guard/region.h"
#include "jbm/session/view.h"
#include "jbm/watch/vendor.h"

#include "boot/ftab.h"
#include "boot/record.h"
#include "dfu/dfu.h"
#include "janus/drivers/nand_bbm.h"
#include "janus/drivers/sim_nand.h"

#include "osal/osal.h"

#include <zephyr/device.h>
#include <zephyr/devicetree.h>
#include <zephyr/drivers/flash.h>
#include <zephyr/logging/log.h>
#include <zephyr/storage/flash_map.h>
#include <zephyr/sys/util.h>

#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

/* JBM's module, which region.c and model.c log as: osal's (osal/zephyr/log.c), as in JBM */
LOG_MODULE_DECLARE(jbm, CONFIG_JBM_LOG_LEVEL);

#define PAGE DT_PROP(DT_GPARENT(DT_NODELABEL(code_a_partition)), write_block_size)

int test_failures;
static uint8_t s_page[PAGE];

/*
 * Nothing written into the watch's own firmware below 0x2c0000: its tables, its boot loader,
 * its payment data and its sys volume, which the crash and log regions are over
 */
static void test_guard(void)
{
	uint32_t keep = REGION_KEEP_END - region_offset(REGION_LOG);
	uint32_t block = region_block();

	memset(s_page, 0x5a, sizeof(s_page));
	/* The log made to reach past the firmware (test.overlay): there, as usual */
	CHECK_EQ(region_erase(REGION_LOG, keep, block), 0);
	CHECK_EQ(region_write(REGION_LOG, keep, s_page, sizeof(s_page)), 0);
	/* In the firmware, and a span across its end: refused */
	CHECK_EQ(region_erase(REGION_LOG, keep - block, block), -EPERM);
	CHECK_EQ(region_erase(REGION_LOG, keep - block, 2 * block), -EPERM);
	CHECK_EQ(region_write(REGION_LOG, keep - sizeof(s_page), s_page, 2 * sizeof(s_page)),
		 -EPERM);
	/* The original sys volume: none of it */
	CHECK_EQ(region_erase(REGION_CRASH, 0, region_size(REGION_CRASH)), -EPERM);
	CHECK_EQ(region_write(REGION_CRASH, 0, s_page, sizeof(s_page)), -EPERM);
	CHECK_EQ(region_erase(REGION_LOG, 0, block), -EPERM);
	/* Past the region's end */
	CHECK_EQ(region_erase(REGION_LOG, region_size(REGION_LOG), block), -EPERM);

	/* The tables: never, JanusOS writes them; the restore the backup, see test_stop() */
	CHECK_EQ(region_erase(REGION_FTAB, 0, block), -EPERM);
	CHECK_EQ(region_write(REGION_FTAB_BACKUP, 0, s_page, sizeof(s_page)), -EPERM);
}

/* Both JanusOS slots written whole, their last page among it; the boot record not by that */
static void test_record(void)
{
	static const enum region slots[] = { REGION_CODE_A, REGION_CODE_B };
	struct boot_rec_state st;

	CHECK_EQ(boot_rec_erase(), 0);
	CHECK_EQ(boot_rec_append(BOOT_REC_PREPARED, BOOT_TARGET_JANUS_A, NULL, NULL,
				 BOOT_TARGET_NONE, NULL, NULL),
		 0);
	for (size_t i = 0; i < ARRAY_SIZE(slots); i++) {
		uint32_t size = region_size(slots[i]);

		CHECK(size >= 2 * region_block());
		CHECK_EQ(region_erase(slots[i], size - region_block(), region_block()), 0);
		CHECK_EQ(region_write(slots[i], size - sizeof(s_page), s_page, sizeof(s_page)), 0);
		CHECK_EQ(region_write(slots[i], size, s_page, sizeof(s_page)), -EPERM);
	}
	CHECK_EQ(boot_rec_scan(&st), 0);
	CHECK_EQ(st.records, 2);
	CHECK(st.slot[BOOT_TARGET_JANUS_A].image_seq != 0);
	CHECK(!st.slot[BOOT_TARGET_JANUS_A].image_ok);
	CHECK_EQ(boot_rec_erase(), 0);
}

/*
 * The table at 0x0 of another watch, or its backup with its state, id's, or none for NULL: past
 * what protects its block
 */
static void put_table(uint8_t id, const struct ftab *t)
{
	const struct device *nand = DEVICE_DT_GET(DT_NODELABEL(nand));
	const struct flash_area *fa;

	CHECK_EQ(flash_area_open(id, &fa), 0);
	CHECK(nand_bbm_unlock(fa->fa_dev, fa->fa_off, fa->fa_size) > 0);
	sim_nand_open(nand, true);
	CHECK_EQ(flash_area_erase(fa, 0, fa->fa_size), 0);
	for (size_t off = 0; t != NULL && off <= FTAB_INFO_OFFSET; off += sizeof(s_page)) {
		/* The state too, which the one at 0x0 has for nothing */
		ftab_backup_page(t, FTAB_SLOT_A, off, s_page, sizeof(s_page));
		CHECK_EQ(flash_area_write(fa, off, s_page, sizeof(s_page)), 0);
	}
	sim_nand_open(nand, false);
	flash_area_close(fa);
}

static void put_main(const struct ftab *t)
{
	put_table(PARTITION_ID(ftab_partition), t);
}

static void put_backup(const struct ftab *t)
{
	put_table(PARTITION_ID(ftab_backup_partition), t);
}

/* The four slots' regions at these places, the others where they always are; written there if so */
static void check_slots(uint32_t jbm_a, uint32_t jbm_b, uint32_t code_a, uint32_t code_b,
			bool known)
{
	static const uint8_t mark[4] = { 0x6a, 0x62, 0x6d, 0x21 };
	uint8_t got[sizeof(mark)];

	CHECK_EQ(region_init(), 0);
	CHECK_EQ(region_offset(REGION_JBM_A), jbm_a);
	CHECK_EQ(region_offset(REGION_JBM_B), jbm_b);
	CHECK_EQ(region_offset(REGION_CODE_A), code_a);
	CHECK_EQ(region_offset(REGION_CODE_B), code_b);
	CHECK_EQ(region_size(REGION_JBM_A), 0x200000);
	CHECK_EQ(region_size(REGION_JBM_B), 0x200000);
	CHECK_EQ(region_size(REGION_CODE_A), 0x3c0000);
	CHECK_EQ(region_size(REGION_CODE_B), 0x3c0000);
	CHECK_EQ(region_offset(REGION_CRASH), 0xc0000);
	CHECK_EQ(region_offset(REGION_SYS), 0xe80000);
	CHECK_EQ(region_offset(REGION_DEVINFO), 0x2e80000);
	/* What is written goes there: the last page of JBM's slot B */
	memset(s_page, 0xff, sizeof(s_page));
	memcpy(s_page, mark, sizeof(mark));
	if (!known) {
		static const enum region slots[] = { REGION_JBM_A, REGION_JBM_B, REGION_CODE_A,
						     REGION_CODE_B };

		for (size_t i = 0; i < ARRAY_SIZE(slots); i++) {
			CHECK_EQ(region_erase(slots[i], 0, region_block()), -EPERM);
			CHECK_EQ(region_write(slots[i], 0, s_page, sizeof(s_page)), -EPERM);
		}
		return;
	}
	CHECK_EQ(region_erase(REGION_JBM_B, 0x200000 - region_block(), region_block()), 0);
	CHECK_EQ(region_write(REGION_JBM_B, 0x200000 - sizeof(s_page), s_page, sizeof(s_page)), 0);
	CHECK_EQ(region_flash_read(jbm_b + 0x200000 - sizeof(s_page), got, sizeof(got)), 0);
	CHECK(memcmp(got, mark, sizeof(mark)) == 0);
	CHECK_EQ(region_erase(REGION_JBM_B, 0x200000 - region_block(), region_block()), 0);
}

#define DT_SLOTS  0x2c0000, 0x4c0000, 0x6c0000, 0xa80000
#define OLD_SLOTS 0xa40000, 0xc40000, 0x2c0000, 0x680000

/*
 * The slots' regions: the devicetree's but for the one table a JBM from before 0.0.1 left at 0x0;
 * by the backup only where that one does not read; by neither, none to write
 */
static void test_places(void)
{
	static struct ftab t, old;
	struct ftab_part *a = &t.part[FTAB_PART_CODE_A];

	put_main(NULL);
	put_backup(NULL);
	check_slots(DT_SLOTS, false);
	/* That table, and one whose slot A is not all copied */
	old = *ftab_template();
	old.part[FTAB_PART_CODE_A].base = FTAB_NAND_BASE + 0xa40000;
	old.part[FTAB_PART_CODE_B].base = FTAB_NAND_BASE + 0xc40000;
	put_main(&old);
	check_slots(DT_SLOTS, true);
	old.imgs[FTAB_PART_CODE_A - 2].length = old.part[FTAB_PART_CODE_A].size;
	put_main(&old);
	check_slots(OLD_SLOTS, true);
	/* The watch's own, whatever the backup is */
	t = *ftab_template();
	*a = (struct ftab_part){ FTAB_NAND_BASE + 0x2c0000, 0x389000, FTAB_CODE_XIP, 0 };
	t.imgs[FTAB_PART_CODE_A - 2].length = a->size;
	put_main(&t);
	put_backup(&old);
	check_slots(DT_SLOTS, true);
	/* And an old one's with a backup of the devicetree's places */
	put_main(&old);
	put_backup(ftab_template());
	check_slots(OLD_SLOTS, true);
	/* None at 0x0: by the backup, the devicetree's, the watch's own, an old slot A or B */
	put_main(NULL);
	check_slots(DT_SLOTS, true);
	put_backup(&t);
	check_slots(DT_SLOTS, true);
	put_backup(&old);
	check_slots(OLD_SLOTS, true);
	ftab_set_running(&old, FTAB_SLOT_B);
	put_backup(&old);
	check_slots(OLD_SLOTS, true);
	put_backup(NULL);
	check_slots(DT_SLOTS, false);
	/* For the tests after this one */
	put_main(&t);
	check_slots(DT_SLOTS, true);
}

/* A made up image of the original, as jbm/tests/vendor_image.py makes them */
#define IMG	   8192u
#define IMG_POOL   0x140u
#define IMG_KEYS   0x200u
#define IMG_FAL	   0x400u
#define CODE_ALIAS 0x10000000u

static uint8_t s_img[IMG];
/* Where image_read() fails, IMG for nowhere */
static uint32_t s_bad = IMG;

static void put16(uint32_t at, uint16_t v)
{
	s_img[at] = v & 0xff;
	s_img[at + 1] = v >> 8;
}

static void put32(uint32_t at, uint32_t v)
{
	put16(at, v & 0xffff);
	put16(at + 2, v >> 16);
}

static void fal_entry(uint32_t at, const char *name, const char *flash, uint32_t off, uint32_t size)
{
	memcpy(&s_img[at], "01PE", 4);
	strcpy((char *)&s_img[at + 0x04], name);
	strcpy((char *)&s_img[at + 0x1c], flash);
	put32(at + 0x68, off);
	put32(at + 0x6c, size);
}

/*
 * The image with the device info's code at code, its pool at pool, the watch's name, the number id,
 * and the partition table if fal: ldr r0, [pc, #n]; nop; movw r1, #id; strh r1, [r0]
 */
static void image_of(const char *name, uint32_t code, uint32_t pool, uint16_t id, bool fal)
{
	static const char *const keys[] = { "device_name", "device_type_id", "sw_verno" };
	uint32_t key[3], at = IMG_KEYS;

	memset(s_img, 0, sizeof(s_img));
	for (int k = 0; k < 3; k++) {
		key[k] = CODE_ALIAS + at;
		strcpy((char *)&s_img[at], keys[k]);
		at += strlen(keys[k]) + 1;
	}
	put16(code, 0x4800 | (pool - ((code + 4) & ~3u)) / 4);
	put16(code + 2, 0xbf00);
	put16(code + 4, 0xf240 | (id >> 12) | ((id >> 11) & 1) << 10);
	put16(code + 6, ((id >> 8) & 7) << 12 | 1 << 8 | (id & 0xff));
	put16(code + 8, 0x8001);
	put32(pool, key[0]);
	strcpy((char *)&s_img[pool + 4], name);
	pool += 4 + ROUND_UP(strlen(name) + 1, 4);
	put32(pool, key[1]);
	put32(pool + 4, key[2]);
	strcpy((char *)&s_img[pool + 8], "3.03");
	if (fal) {
		fal_entry(IMG_FAL, "font", "nand", 0, 0);
		fal_entry(IMG_FAL + 0x74, "sys", "nand", 0xc0000, 0x200000);
		fal_entry(IMG_FAL + 2 * 0x74, "solution_code_Y", "nand", 0x660000, 0x389000);
		fal_entry(IMG_FAL + 3 * 0x74, "psram_cache", "psram", 0x100000, 0x80000);
	}
}

static void image(uint32_t code, uint32_t pool, uint16_t id, bool fal)
{
	image_of("HK10 PRO MAX ", code, pool, id, fal);
}

static int image_read(uint32_t off, void *buf, size_t len, void *user)
{
	(void)user;
	if (off + len > IMG)
		return -EINVAL;
	if (s_bad < off + len && s_bad >= off)
		return -EIO;
	memcpy(buf, &s_img[off], len);
	return 0;
}

#define SERVES_PROMAX IS_ENABLED(CONFIG_JBM_SERVES_PROMAX)
#define SERVES_ULTRA3 IS_ENABLED(CONFIG_JBM_SERVES_ULTRA3)

static void test_model(void)
{
	struct vendor_info vi;

	/* The name tells the model: the number that comes with it only logged, never compared */
	CHECK_EQ(model_of_name("HK10 PRO MAX"), MODEL_PROMAX);
	CHECK_EQ(model_of_name("HK10 PRO MAX "), MODEL_PROMAX);
	CHECK_EQ(model_of_name("HK10 PRO MAX+"), MODEL_PROMAX_PLUS);
	CHECK_EQ(model_of_name("HK10 PRO MAX+  "), MODEL_PROMAX_PLUS);
	CHECK_EQ(model_of_name("HK10 ULTRA3"), MODEL_ULTRA3);
	CHECK_EQ(model_of_name("HK10 ULTRA3 "), MODEL_ULTRA3);
	CHECK_EQ(model_of_name("HK10 ULTRA"), MODEL_UNKNOWN);
	CHECK_EQ(model_of_name("HK10 ULTRA4"), MODEL_UNKNOWN);
	CHECK_EQ(model_of_name(""), MODEL_UNKNOWN);
	CHECK_EQ(model_installable(MODEL_PROMAX), SERVES_PROMAX);
	CHECK_EQ(model_installable(MODEL_PROMAX_PLUS), SERVES_PROMAX);
	CHECK_EQ(model_installable(MODEL_ULTRA3), SERVES_ULTRA3);
	CHECK(model_installable(MODEL_DEV));
	CHECK(!model_installable(MODEL_UNKNOWN));
	CHECK_STR(model_key(MODEL_PROMAX), "hk10promax");
	CHECK_STR(model_key(MODEL_PROMAX_PLUS), "hk10promaxplus");
	CHECK_STR(model_key(MODEL_ULTRA3), "hk10ultra3");
	CHECK_STR(model_key(MODEL_UNKNOWN), "unknown");
	CHECK_STR(model_name(MODEL_ULTRA3), "HK10 ULTRA3");

	image(0x100, IMG_POOL, 6248, true);
	CHECK_EQ(vendor_info_scan(image_read, NULL, IMG, &vi), 0);
	CHECK_STR(vi.name, "HK10 PRO MAX ");
	CHECK_EQ(vi.type_id, 6248);
	CHECK_STR(vi.version, "3.03");
	/* The table's partitions of the NAND only: none placed as the firmware runs, nor PSRAM's */
	CHECK_EQ(vi.parts, 2);
	CHECK_STR(vi.part[0].name, "sys");
	CHECK_EQ(vi.part[1].base, 0x660000);
	CHECK_EQ(vi.part[1].size, 0x389000);

	/* A pool at the first chunk's end, its number a wide one */
	image(0x0f00, 0x0ff0, 0xfedc, false);
	CHECK_EQ(vendor_info_scan(image_read, NULL, IMG, &vi), 0);
	CHECK_EQ(vi.type_id, 0xfedc);
	CHECK_EQ(vi.parts, 0);

	/* The table without the device info: -ENOENT, the table read all the same */
	image(0x100, IMG_POOL, 6248, true);
	memset(&s_img[IMG_KEYS], 0, 16);
	CHECK_EQ(vendor_info_scan(image_read, NULL, IMG, &vi), -ENOENT);
	CHECK_EQ(vi.parts, 2);
	CHECK_EQ(vi.type_id, 0);

	/* No LDR of the pool, or no STRH of the MOVW's register: no number, so no device info */
	image(0x100, IMG_POOL, 6248, false);
	put16(0x100, 0xbf00);
	CHECK_EQ(vendor_info_scan(image_read, NULL, IMG, &vi), -ENOENT);
	image(0x100, IMG_POOL, 6248, false);
	put16(0x108, 0x8002);
	CHECK_EQ(vendor_info_scan(image_read, NULL, IMG, &vi), -ENOENT);

	/* Erased flash, and a read that fails: told apart */
	memset(s_img, 0xff, sizeof(s_img));
	CHECK_EQ(vendor_info_scan(image_read, NULL, IMG, &vi), -ENOENT);
	image(0x100, IMG_POOL, 6248, true);
	s_bad = IMG_POOL;
	CHECK_EQ(vendor_info_scan(image_read, NULL, IMG, &vi), -EIO);
	s_bad = IMG;
}

/*
 * A watch as its own update leaves it, JBM in slot A: the table at 0x0 with slots of size, B at b,
 * and there its own firmware, which calls the watch name
 */
static void put_watch(const char *name, uint32_t size, uint32_t b)
{
	static struct ftab t;
	const struct flash_area *fa;

	t = *ftab_template();
	t.part[FTAB_PART_CODE_A] =
		(struct ftab_part){ FTAB_NAND_BASE + 0x2c0000, size, FTAB_CODE_XIP, 0 };
	t.part[FTAB_PART_CODE_B] = (struct ftab_part){ FTAB_NAND_BASE + b, size, FTAB_CODE_XIP, 0 };
	t.part[FTAB_PART_BOOT].xip_base = 0x20020000;
	t.imgs[FTAB_PART_BOOT - 2].length = 0x10000;
	t.running_imgs[FTAB_CORE_BL] =
		t.running_imgs[FTAB_CORE_HCPU] -
		(FTAB_PART_CODE_A - FTAB_PART_BOOT) * sizeof(struct ftab_img);
	t.imgs[FTAB_PART_CODE_A - 2].length = size;
	t.imgs[FTAB_PART_CODE_B - 2].length = size;
	put_main(&t);
	put_backup(NULL);
	CHECK_EQ(region_init(), 0);
	image_of(name, 0x100, IMG_POOL, 5657, false);
	CHECK_EQ(flash_area_open(PARTITION_ID(code_a_partition), &fa), 0);
	CHECK_EQ(flash_erase(fa->fa_dev, b, region_block()), 0);
	CHECK_EQ(flash_write(fa->fa_dev, b, s_img, sizeof(s_img)), 0);
	flash_area_close(fa);
}

/*
 * Each watch JBM knows by its name: known, if this build serves it, and else as one it does not
 * know, for what JBM does and for the web page, but for the reason, which the menu shows whole
 */
static void test_detect(void)
{
	static const struct {
		const char *name;
		uint32_t size, b;
		enum model model;
		bool served;
		const char *why;
	} known[] = {
		{ "HK10 PRO MAX ", 0x389000, 0x660000, MODEL_PROMAX, SERVES_PROMAX,
		  "HK10 Pro Max needs a boot manager of its own." },
		{ "HK10 PRO MAX+", 0x3b9000, 0x680000, MODEL_PROMAX_PLUS, SERVES_PROMAX,
		  "HK10 Pro Max+ needs a boot manager of its own." },
		{ "HK10 ULTRA3", 0x360000, 0x620000, MODEL_ULTRA3, SERVES_ULTRA3,
		  "HK10 ULTRA3 needs a boot manager of its own." },
	};
	static struct dfu_device_info info;
	const char *why;

	for (size_t i = 0; i < ARRAY_SIZE(known); i++) {
		enum model m;

		put_watch(known[i].name, known[i].size, known[i].b);
		m = model_detect(&why);
		CHECK_EQ(m, known[i].served ? known[i].model : MODEL_UNKNOWN);
		CHECK_EQ(model_installable(m), known[i].served);
		if (known[i].served)
			CHECK(why == NULL);
		else
			CHECK_STR(why, known[i].why);
		CHECK(strlen(known[i].why) < sizeof(((struct jbm_view *)0)->why));
		model_device_info(m, &info);
		CHECK_STR(info.model, known[i].served ? model_key(known[i].model) : "unknown");
		CHECK_STR(info.vendor_name, known[i].name);
	}
	/* No name JBM knows, whatever the build serves */
	put_watch("HK10 ULTRA4", 0x360000, 0x620000);
	CHECK_EQ(model_detect(&why), MODEL_UNKNOWN);
	CHECK_STR(why, "HK10 ULTRA4 (5657) is not a watch JBM knows.");
}

/* The device info block: written once, whatever comes after */
static void test_devinfo(void)
{
	struct devinfo d = { .name = "HK10 PRO MAX ",
			     .type_id = 6248,
			     .version = "3.03",
			     .nand_id = { 0xcd, 0x71, 0x71 },
			     .nand_id_len = 3,
			     .jbm = "0.0.1-abcdef0" };
	struct devinfo other = d, got;

	CHECK_EQ(region_erase(REGION_DEVINFO, 0, region_block()), 0);
	CHECK_EQ(devinfo_read(&got), -ENOENT);
	CHECK_EQ(devinfo_write(&d), 0);
	CHECK_EQ(devinfo_read(&got), 0);
	CHECK_STR(got.name, "HK10 PRO MAX ");
	CHECK_EQ(got.type_id, 6248);
	CHECK_STR(got.version, "3.03");
	CHECK_EQ(got.nand_id_len, 3);
	CHECK_EQ(got.nand_id[1], 0x71);
	CHECK_STR(got.jbm, "0.0.1-abcdef0");
	other.type_id = 6529;
	CHECK_EQ(devinfo_write(&other), 0);
	CHECK_EQ(devinfo_read(&got), 0);
	CHECK_EQ(got.type_id, 6248);
	/* A record gone wrong is none */
	CHECK_EQ(region_erase(REGION_DEVINFO, 0, region_block()), 0);
	memset(s_page, 0, sizeof(s_page));
	memcpy(s_page, "JDEV", 4);
	CHECK_EQ(region_write(REGION_DEVINFO, 0, s_page, sizeof(s_page)), 0);
	CHECK_EQ(devinfo_read(&got), -ENOENT);
	CHECK_EQ(region_erase(REGION_DEVINFO, 0, region_block()), 0);
}

/*
 * Stopped for the restore of the watch's own firmware: no more changes, and only then the backup
 * table's. For good, so the last test.
 */
static void test_stop(void)
{
	uint32_t keep = REGION_KEEP_END - region_offset(REGION_LOG);
	uint32_t block = region_block();

	CHECK_EQ(region_restore_erase(0, block), -EPERM);
	CHECK_EQ(region_restore_write(0, s_page, sizeof(s_page)), -EPERM);
	CHECK_EQ(region_hold(), 0);
	region_release();

	region_stop();
	CHECK_EQ(region_erase(REGION_LOG, keep, block), -ECANCELED);
	CHECK_EQ(region_write(REGION_LOG, keep, s_page, sizeof(s_page)), -ECANCELED);
	CHECK_EQ(region_hold(), -ECANCELED);
	CHECK_EQ(region_restore_erase(0, block), 0);
	CHECK_EQ(region_restore_write(0, s_page, sizeof(s_page)), 0);
	CHECK_EQ(region_restore_write(region_size(REGION_FTAB_BACKUP), s_page, sizeof(s_page)),
		 -EINVAL);
	/* The table at 0x0, never */
	CHECK_EQ(region_erase(REGION_FTAB, 0, block), -EPERM);
}

static void test_rest(void)
{
	struct jbm_view v = { .screen = JBM_MENU, .battery = 80 };
	struct rest r = { 0 };

	/* Lit for as long as it says, the battery and the progress changing or not */
	CHECK(!rest_dark(&r, &v, false, false, 1000, 30000));
	v.battery = 81;
	v.percent = 5;
	CHECK(!rest_dark(&r, &v, false, false, 30999, 30000));
	CHECK(rest_dark(&r, &v, false, false, 31000, 30000));
	CHECK(rest_dark(&r, &v, false, false, 90000, 30000));
	/* Somebody there: lit for as long again */
	CHECK(!rest_dark(&r, &v, false, true, 91000, 30000));
	CHECK(!rest_dark(&r, &v, false, false, 120999, 30000));
	CHECK(rest_dark(&r, &v, false, false, 121000, 30000));
	/* Another screen, and another word on the same one */
	v.screen = JBM_BACKING_UP;
	CHECK(!rest_dark(&r, &v, false, false, 122000, 30000));
	CHECK(rest_dark(&r, &v, false, false, 152000, 30000));
	v.started = true;
	CHECK(!rest_dark(&r, &v, false, false, 153000, 30000));
	CHECK(rest_dark(&r, &v, false, false, 183000, 30000));
	snprintf(v.why, sizeof(v.why), "why");
	CHECK(!rest_dark(&r, &v, false, false, 184000, 30000));
	CHECK(rest_dark(&r, &v, false, false, 214000, 30000));
	/* A screen that must not look turned off, lit until as long after it */
	CHECK(!rest_dark(&r, &v, true, false, 215000, 30000));
	CHECK(!rest_dark(&r, &v, true, false, 300000, 30000));
	CHECK(!rest_dark(&r, &v, false, false, 329999, 30000));
	CHECK(rest_dark(&r, &v, false, false, 330000, 30000));
	/* The time wrapping around, and never */
	CHECK(!rest_dark(&r, &v, false, true, UINT32_MAX - 9999, 30000));
	CHECK(!rest_dark(&r, &v, false, false, 19999, 30000));
	CHECK(rest_dark(&r, &v, false, false, 20000, 30000));
	CHECK(!rest_dark(&r, &v, false, true, 20001, 0));
	CHECK(!rest_dark(&r, &v, false, false, 4000000, 0));
}

/* The test's charger, for screen_power.c: refused while held, as the driver's is until set up */
static struct {
	unsigned int ma;
	bool held;
	/* The next call stands on the bus: says so, and waits */
	bool slow;
	osal_sem_t on_bus, go;
} s_chip;

int power_charge_ma(unsigned int ma)
{
	if (s_chip.slow) {
		s_chip.slow = false;
		osal_sem_post(s_chip.on_bus);
		(void)osal_sem_wait(s_chip.go, 5000);
	}
	if (s_chip.held)
		return -EACCES;
	s_chip.ma = ma;
	return 0;
}

/* The setup, which leaves 8 mA whatever the screen */
static void chip_set_up(void)
{
	s_chip.held = false;
	s_chip.ma = 8;
}

static osal_sem_t s_again_done, s_dark_done;

static void again(void *arg)
{
	(void)arg;
	power_screen_again();
	osal_sem_post(s_again_done);
}

static void go_dark(void *arg)
{
	(void)arg;
	power_screen(false);
	osal_sem_post(s_dark_done);
}

static void test_screen_power(void)
{
	/* No lock yet, as where there was no memory for one. A screen that did not come up */
	s_chip.held = true;
	s_chip.ma = 456;
	power_screen(false);
	CHECK_EQ(s_chip.ma, 456);
	chip_set_up();
	power_screen_again();
	CHECK_EQ(s_chip.ma, 96);
	CHECK(!screen_power_on());

	screen_power_init();
	/* One that is lit as the charger is set up, and one that went dark before */
	s_chip.held = true;
	power_screen(true);
	chip_set_up();
	power_screen_again();
	CHECK_EQ(s_chip.ma, 8);
	s_chip.held = true;
	power_screen(false);
	CHECK_EQ(s_chip.ma, 8);
	chip_set_up();
	power_screen_again();
	CHECK_EQ(s_chip.ma, 96);

	/*
	 * It goes dark on the gui thread while the current is on its way for the lit one: 96 mA
	 * last. Whether it is on is answered meanwhile, without waiting for the bus
	 */
	s_chip.on_bus = osal_sem_create(0, 1);
	s_chip.go = osal_sem_create(0, 1);
	s_again_done = osal_sem_create(0, 1);
	s_dark_done = osal_sem_create(0, 1);
	power_screen(true);
	s_chip.slow = true;
	CHECK(osal_thread_create("again", again, NULL, 2048, 9) != NULL);
	CHECK_EQ(osal_sem_wait(s_chip.on_bus, 1000), OSAL_OK);
	CHECK(osal_thread_create("dark", go_dark, NULL, 2048, 9) != NULL);
	CHECK_EQ(osal_sem_wait(s_dark_done, 20), OSAL_ETIMEOUT);
	CHECK(screen_power_on());
	CHECK_EQ(osal_sem_wait(s_again_done, OSAL_NO_WAIT), OSAL_ETIMEOUT);
	osal_sem_post(s_chip.go);
	CHECK_EQ(osal_sem_wait(s_again_done, 1000), OSAL_OK);
	CHECK_EQ(osal_sem_wait(s_dark_done, 1000), OSAL_OK);
	CHECK_EQ(s_chip.ma, 96);
	CHECK(!screen_power_on());
}

/* The choice at power-on, the first of the five that holds */
static void test_recovery(void)
{
	struct recovery_in in = { .image_ok = true, .intact = true };
	struct recovery_in all = {
		.tables = true, .asked = true, .loaded = true, .keys = true, .failing = true
	};

	CHECK_EQ(recovery_decide(&in), RECOVERY_NONE);
	in.intact = false;
	CHECK_EQ(recovery_decide(&in), RECOVERY_DAMAGED);
	in.image_ok = false;
	CHECK_EQ(recovery_decide(&in), RECOVERY_INSTALL);

	/* In the order f, d, g, a, b, e, c */
	CHECK_EQ(recovery_decide(&all), RECOVERY_TABLES);
	all.tables = false;
	CHECK_EQ(recovery_decide(&all), RECOVERY_ASKED);
	all.asked = false;
	CHECK_EQ(recovery_decide(&all), RECOVERY_LOADED);
	all.loaded = false;
	CHECK_EQ(recovery_decide(&all), RECOVERY_KEYS);
	all.keys = false;
	CHECK_EQ(recovery_decide(&all), RECOVERY_FAILED);
	all.failing = false;
	CHECK_EQ(recovery_decide(&all), RECOVERY_INSTALL);
	all.image_ok = true;
	CHECK_EQ(recovery_decide(&all), RECOVERY_DAMAGED);
}

static void run(const char *name, void (*fn)(void))
{
	int before = test_failures;

	fn();
	printf("%s - %s\n", test_failures == before ? "ok" : "not ok", name);
}

static void runner(void *arg)
{
	(void)arg;
	if (region_init() != 0) {
		printf("cannot open the regions\n");
		exit(1);
	}
	run("places", test_places);
	run("guard", test_guard);
	run("record", test_record);
	run("model", test_model);
	run("devinfo", test_devinfo);
	run("detect", test_detect);
	run("recovery", test_recovery);
	run("rest", test_rest);
	run("screen_power", test_screen_power);
	run("stop", test_stop);
	printf("%d failure(s)\n", test_failures);
	exit(test_failures == 0 ? 0 : 1);
}

int main(void)
{
	osal_kernel_init();
	if (osal_thread_create("runner", runner, NULL, 4096, 10) == NULL) {
		printf("cannot create the runner thread\n");
		return 1;
	}
	osal_kernel_start();
	return 1;
}
