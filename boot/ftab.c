// SPDX-License-Identifier: GPL-3.0-only
/*
 * Copyright (c) 2026 Troy Mitchell <me@troy-y.org>
 *
 * The SF32LB52's ftab: the device's own table with the code slots of the one the build made, which
 * are JBM's, where the watch has them (boot/layout.h), checked, and written as the backup through
 * Zephyr's flash map. The one at 0x0 is only read.
 */

#include <errno.h>
#include <stdbool.h>
#include <stddef.h>
#include <string.h>

#include <zephyr/devicetree.h>
#include <zephyr/logging/log.h>
#include <zephyr/storage/flash_map.h>
#include <zephyr/sys/util.h>
#include <zephyr/toolchain.h>

#include "janus/drivers/nand_bbm.h"
#include "boot/ftab.h"
#include "boot/layout.h"

LOG_MODULE_DECLARE(boot, CONFIG_JANUS_BOOT_LOG_LEVEL);

#define FTAB_NODE   DT_NODELABEL(ftab_partition)
#define BACKUP_NODE DT_NODELABEL(ftab_backup_partition)
#define BOOT_NODE   DT_NODELABEL(vendor_boot_partition)
#define JBM_A_NODE  DT_NODELABEL(jbm_a_partition)
#define JBM_B_NODE  DT_NODELABEL(jbm_b_partition)
/* The flash the table is in: its pages are what a write is made of, its blocks what is erased */
#define FLASH_NODE DT_MEM_FROM_MAPPED_PARTITION(FTAB_NODE)
#define PAGE_SIZE  DT_PROP(FLASH_NODE, write_block_size)
#define BLOCK_SIZE DT_PROP(FLASH_NODE, erase_block_size)

/* The backup's state (the SDK's dfu_nand_info): running_target is 1 for A, 2 for B */
struct ftab_info {
	uint32_t magic;
	uint8_t running_target;
	uint8_t pad[3];
};

/* The backup: the table, erased bytes up to its state, and the state */
#define BACKUP_SIZE (FTAB_INFO_OFFSET + sizeof(struct ftab_info))

BUILD_ASSERT(sizeof(struct ftab_part) == 16);
BUILD_ASSERT(sizeof(struct ftab_img) == 512);
BUILD_ASSERT(offsetof(struct ftab, imgs) == 0x1000);
BUILD_ASSERT(sizeof(struct ftab) == 11280);
BUILD_ASSERT(sizeof(struct ftab) <= FTAB_INFO_OFFSET);
BUILD_ASSERT(ROUND_UP(BACKUP_SIZE, PAGE_SIZE) <= BLOCK_SIZE);
BUILD_ASSERT(FTAB_INFO_OFFSET % PAGE_SIZE == 0, "the state on a page of its own");
BUILD_ASSERT(DT_REG_SIZE(FTAB_NODE) >= BLOCK_SIZE && DT_REG_SIZE(BACKUP_NODE) >= BLOCK_SIZE);

/* The build's table, tools/gen_ftab.py's output for this devicetree */
static const uint8_t template_bin[] __aligned(4) = {
#include "ftab.bin.inc"
};
BUILD_ASSERT(sizeof(template_bin) == sizeof(struct ftab));

/* One page of a write or a read back; the callers write one table at a time */
static uint8_t page_buf[PAGE_SIZE];

const struct ftab *ftab_template(void)
{
	return (const struct ftab *)template_bin;
}

/*
 * Where an image of the watch's own firmware may have its initial stack pointer, the HCPU's
 * 512 KB of SRAM, and its reset vector: inside the image, which the boot loader copies to
 * FTAB_CODE_XIP and the HCPU runs from this alias of it
 */
#define SP_MIN	   0x20000000u
#define SP_MAX	   0x20080000u
#define CODE_ALIAS 0x10000000u
/* The image header flag of an encrypted image (the SDK's DFU_FLAG_ENC) */
#define IMG_ENCRYPTED BIT(0)

/* In the table at 0x0, which the ROM and the boot loader read, also for the backup, a copy of it */
uint32_t ftab_img_addr(int part)
{
	return FTAB_NAND_BASE + DT_REG_ADDR(FTAB_NODE) + offsetof(struct ftab, imgs) +
	       (part - 2) * sizeof(struct ftab_img);
}

static int slot_part(enum ftab_slot slot)
{
	return slot == FTAB_SLOT_A ? FTAB_PART_CODE_A : FTAB_PART_CODE_B;
}

static int open_copy(enum ftab_copy which, const struct flash_area **fa)
{
	int err = flash_area_open(which == FTAB_MAIN ? PARTITION_ID(ftab_partition) :
						       PARTITION_ID(ftab_backup_partition),
				  fa);

	if (err == 0 && !flash_area_device_is_ready(*fa)) {
		flash_area_close(*fa);
		err = -ENOENT;
	}
	return err == -ENODEV ? -ENOENT : err;
}

/* Byte @off of the backup's partition: the table, its state after it, and erased bytes elsewhere */
static uint8_t image_byte(const struct ftab *t, const struct ftab_info *info, size_t off)
{
	if (off < sizeof(*t))
		return ((const uint8_t *)t)[off];
	if (off >= FTAB_INFO_OFFSET && off < BACKUP_SIZE)
		return ((const uint8_t *)info)[off - FTAB_INFO_OFFSET];
	return 0xff;
}

void ftab_backup_page(const struct ftab *t, enum ftab_slot running, uint32_t off, uint8_t *page,
		      size_t size)
{
	const struct ftab_info info = {
		.magic = FTAB_MAGIC,
		.running_target = running == FTAB_SLOT_A ? 1 : 2,
		.pad = { 0xff, 0xff, 0xff },
	};

	for (size_t i = 0; i < size; i++)
		page[i] = image_byte(t, &info, off + i);
}

bool ftab_image_plain(const struct ftab_img *img, const struct ftab_part *p)
{
	return p->xip_base == FTAB_CODE_XIP && img->length != 0 && img->length <= p->size &&
	       !(img->flags & IMG_ENCRYPTED);
}

bool ftab_image_vectors(const struct ftab_img *img, const uint32_t vec[2])
{
	return (vec[0] & 7) == 0 && vec[0] >= SP_MIN && vec[0] <= SP_MAX && (vec[1] & 1) &&
	       vec[1] >= CODE_ALIAS && vec[1] - CODE_ALIAS < img->length;
}

int ftab_read(enum ftab_copy which, struct ftab *t, enum ftab_slot *running)
{
	const struct flash_area *fa;
	struct ftab_info info;
	int err;

	err = open_copy(which, &fa);
	if (err)
		return err;
	err = flash_area_read(fa, 0, t, sizeof(*t));
	if (err == 0 && which == FTAB_BACKUP)
		err = flash_area_read(fa, FTAB_INFO_OFFSET, &info, sizeof(info));
	flash_area_close(fa);
	if (err)
		return err;

	if (t->magic != FTAB_MAGIC)
		return -EBADMSG;
	if (which != FTAB_BACKUP)
		return 0;
	if (info.magic != FTAB_MAGIC || (info.running_target != 1 && info.running_target != 2))
		return -EBADMSG;
	if (running)
		*running = info.running_target == 1 ? FTAB_SLOT_A : FTAB_SLOT_B;
	return 0;
}

int ftab_read_effective(struct ftab *t, enum ftab_copy *which)
{
	int err = ftab_read(FTAB_MAIN, t, NULL);

	if (err)
		return err;
	/*
	 * The boot loader reads both and copies the backup over the one at 0x0 when the backup's
	 * magic and its state's are right. A backup that does not read, as when a cut tore the
	 * page of its state and the ECC gives up on it, is none here, though the boot loader,
	 * which does not look at the ECC, may still find the magic in it: JBM started
	 * then writes the backup again
	 */
	err = ftab_read(FTAB_BACKUP, t, NULL);
	if (err == 0) {
		if (which)
			*which = FTAB_BACKUP;
		return 0;
	}
	if (err == -ENOENT)
		return err;
	if (which)
		*which = FTAB_MAIN;
	return ftab_read(FTAB_MAIN, t, NULL);
}

/* Whether a table starts a boot loader where the devicetree has it */
static bool vendor_boot_ok(const struct ftab *dev)
{
	const struct ftab_part *boot = &dev->part[FTAB_PART_BOOT];
	uint32_t start = FTAB_NAND_BASE + DT_REG_ADDR(BOOT_NODE);
	uint32_t end = start + DT_REG_SIZE(BOOT_NODE);

	/* The ROM starts the image running_imgs[BL] points at; the SDK's is partition 3's */
	if (dev->running_imgs[FTAB_CORE_BL] != ftab_img_addr(FTAB_PART_BOOT)) {
		LOG_ERR("the device boots no boot loader of partition %d (running_imgs[BL] 0x%08x)",
			FTAB_PART_BOOT, dev->running_imgs[FTAB_CORE_BL]);
		return false;
	}
	if (boot->base < start || boot->base >= end || boot->size > end - boot->base ||
	    dev->imgs[FTAB_PART_BOOT - 2].length > boot->size) {
		LOG_ERR("the device's boot loader at 0x%08x, 0x%x bytes, is not in vendor-boot",
			boot->base, boot->size);
		return false;
	}
	return true;
}

void ftab_set_image(struct ftab *t, enum ftab_slot slot, uint32_t length)
{
	t->imgs[slot_part(slot) - 2].length = length;
}

void ftab_set_running(struct ftab *t, enum ftab_slot slot)
{
	t->running_imgs[FTAB_CORE_HCPU] = ftab_img_addr(slot_part(slot));
}

/* Where a slot of JBM's is, as a table has it */
static uint32_t slot_base(enum ftab_slot slot)
{
	return FTAB_NAND_BASE +
	       layout_offset(slot == FTAB_SLOT_A ? BOOT_TARGET_JBM_A : BOOT_TARGET_JBM_B);
}

/* Whether a table has a slot as JBM's is */
static bool slot_is_ours(const struct ftab_part *p, enum ftab_slot slot)
{
	uint32_t size = slot == FTAB_SLOT_A ? DT_REG_SIZE(JBM_A_NODE) : DT_REG_SIZE(JBM_B_NODE);

	return p->base == slot_base(slot) && p->size == size;
}

int ftab_running(const struct ftab *t, enum ftab_slot *slot)
{
	uint32_t hdr = t->running_imgs[FTAB_CORE_HCPU];
	enum ftab_slot s;

	/*
	 * The original table runs its own slot A through the same image header as ours, partition
	 * 4's, and from the same place: only the partition's size tells them apart
	 */
	if (hdr == ftab_img_addr(FTAB_PART_CODE_A))
		s = FTAB_SLOT_A;
	else if (hdr == ftab_img_addr(FTAB_PART_CODE_B))
		s = FTAB_SLOT_B;
	else
		return -ENOENT;
	if (!slot_is_ours(&t->part[slot_part(s)], s))
		return -ENOENT;
	*slot = s;
	return 0;
}

void ftab_put_slots(struct ftab *t)
{
	const struct ftab *ours = ftab_template();

	for (enum ftab_slot s = FTAB_SLOT_A; s <= FTAB_SLOT_B; s++) {
		int part = slot_part(s);

		t->part[part] = ours->part[part];
		t->part[part].base = slot_base(s);
		t->imgs[part - 2] = ours->imgs[part - 2];
	}
}

bool ftab_main_known(const struct ftab *main)
{
	const struct ftab_part *a = &main->part[FTAB_PART_CODE_A];
	const struct ftab_img *img = &main->imgs[FTAB_PART_CODE_A - 2];

	return layout_known() &&
	       main->running_imgs[FTAB_CORE_HCPU] == ftab_img_addr(FTAB_PART_CODE_A) &&
	       a->base == slot_base(FTAB_SLOT_A) && ftab_image_plain(img, a) &&
	       img->length >= DT_REG_SIZE(JBM_A_NODE) && vendor_boot_ok(main);
}

int ftab_install(enum ftab_slot slot, uint32_t length)
{
	static struct ftab dev, t;
	enum ftab_slot was;
	enum ftab_slot other = slot == FTAB_SLOT_A ? FTAB_SLOT_B : FTAB_SLOT_A;
	int err;

	err = ftab_read(FTAB_MAIN, &t, NULL);
	if (err) {
		LOG_ERR("no table at 0x0 to install over: %d", err);
		return err;
	}
	/*
	 * The device's table as it is, but for the code slots, their image headers and which one
	 * runs: what else it has, as the original partitions 1, 5, 7 and 9, which nothing here is
	 * known to read, stays. Its boot loader is checked to be where the devicetree has it.
	 */
	if (!vendor_boot_ok(&t))
		return -EINVAL;
	/* And its slots are where this table has them: else they were looked for by another one */
	if (!layout_known() || layout_table_old(FTAB_MAIN, &t) != layout_is_old()) {
		LOG_ERR("the slots are not where the table at 0x0 has them");
		return -EINVAL;
	}
	ftab_put_slots(&t);
	/* Over a table of ours, as after an update: the other slot keeps its image */
	err = ftab_read_effective(&dev, NULL);
	if (err)
		return err;
	if (ftab_running(&dev, &was) == 0)
		t.imgs[slot_part(other) - 2] = dev.imgs[slot_part(other) - 2];
	ftab_set_image(&t, slot, length);
	ftab_set_running(&t, slot);
	if (ftab_check(&t))
		return -EINVAL;

	/*
	 * Only the backup, as an update of the watch's own firmware writes it (dfu_ctrl_ext_sol.c,
	 * update_backup_ftab()): its block erased, the table, then its state, the last page.
	 * Until the state is in, the backup does not read right and the boot loader goes by the
	 * table at 0x0, which nothing ever writes: a cut anywhere leaves a watch that boots what
	 * 0x0 says or this table.
	 */
	return ftab_write(&t, slot);
}

int ftab_check(const struct ftab *t)
{
	const struct ftab_part *boot = &t->part[FTAB_PART_BOOT];
	const struct ftab_part *code;
	enum ftab_slot slot;
	uint32_t length;

	if (t->magic != FTAB_MAGIC) {
		LOG_ERR("the table's magic is 0x%08x", t->magic);
		return -EINVAL;
	}
	if (ftab_running(t, &slot)) {
		LOG_ERR("running_imgs[HCPU] 0x%08x is neither slot of the devicetree",
			t->running_imgs[FTAB_CORE_HCPU]);
		return -EINVAL;
	}
	/* The boot loader copies length bytes of the running slot: never more than the slot */
	for (enum ftab_slot s = FTAB_SLOT_A; s <= FTAB_SLOT_B; s++) {
		code = &t->part[slot_part(s)];
		length = t->imgs[slot_part(s) - 2].length;
		if (code->xip_base != FTAB_CODE_XIP || length > code->size ||
		    (s == slot && length == 0)) {
			LOG_ERR("slot %c has an image of 0x%x bytes in 0x%x",
				s == FTAB_SLOT_A ? 'A' : 'B', length, code->size);
			return -EINVAL;
		}
	}
	if (t->running_imgs[FTAB_CORE_BL] != ftab_img_addr(FTAB_PART_BOOT) ||
	    boot->xip_base == FTAB_UNINIT || t->imgs[FTAB_PART_BOOT - 2].length == FTAB_UNINIT) {
		LOG_ERR("the table has no boot loader: not made from the device's");
		return -EINVAL;
	}
	return 0;
}

/* A page of the backup, as image_byte() has it: written, and read back before anything goes on */
static int put_page(const struct flash_area *fa, const struct ftab *t, const struct ftab_info *info,
		    size_t off)
{
	int err;

	for (size_t i = 0; i < PAGE_SIZE; i++)
		page_buf[i] = image_byte(t, info, off + i);
	err = flash_area_write(fa, off, page_buf, PAGE_SIZE);
	if (err == 0)
		err = flash_area_read(fa, off, page_buf, PAGE_SIZE);
	for (size_t i = 0; err == 0 && i < PAGE_SIZE; i++) {
		if (page_buf[i] != image_byte(t, info, off + i))
			err = -EIO;
	}
	return err;
}

int ftab_write(const struct ftab *t, enum ftab_slot running)
{
	const struct ftab_info info = {
		.magic = FTAB_MAGIC,
		.running_target = running == FTAB_SLOT_A ? 1 : 2,
		.pad = { 0xff, 0xff, 0xff },
	};
	const struct flash_area *fa;
	int err, undo;

	if (ftab_check(t))
		return -EINVAL;
	err = open_copy(FTAB_BACKUP, &fa);
	if (err)
		return err;
#if DT_HAS_COMPAT_STATUS_OKAY(janus_nand_bbm)
	/* It is read only on the flash device over the NAND, but to this, its writer */
	err = nand_bbm_unlock(fa->fa_dev, fa->fa_off, fa->fa_size);
	if (err < 0) {
		flash_area_close(fa);
		return err;
	}
#endif

	/* A NAND page is written once after its block is erased, so each page is written whole */
	err = flash_area_erase(fa, 0, BLOCK_SIZE);
	if (err) {
		LOG_ERR("erasing the backup table: %d", err);
		flash_area_close(fa);
		return err;
	}
	/*
	 * The boot loader takes the backup by its magic and its state's, and does not look at the
	 * ECC: the state, on the last page, goes in only once all of the table read back
	 */
	for (size_t off = 0; err == 0 && off < BACKUP_SIZE; off += PAGE_SIZE)
		err = put_page(fa, t, &info, off);
	if (err) {
		LOG_ERR("writing the backup table: %d", err);
		/* Whatever went in, none of it: the boot loader goes by the table at 0x0 */
		undo = flash_area_erase(fa, 0, BLOCK_SIZE);
		if (undo)
			LOG_ERR("the backup table not erased again: %d", undo);
	}
	flash_area_close(fa);
	return err;
}
