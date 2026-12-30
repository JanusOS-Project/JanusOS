// SPDX-License-Identifier: GPL-3.0-only
/*
 * Copyright (c) 2026 Troy Mitchell <me@troy-y.org>
 *
 * The slots' places, see boot/layout.h.
 */
#include "boot/layout.h"

#include <zephyr/devicetree.h>
#include <zephyr/storage/flash_map.h>
#include <zephyr/sys/util.h>
#include <zephyr/toolchain.h>

#include <errno.h>
#include <stddef.h>

#define JBM_SIZE  DT_REG_SIZE(DT_NODELABEL(jbm_a_partition))
#define CODE_SIZE DT_REG_SIZE(DT_NODELABEL(code_a_partition))

/* The old places, one slot after the other */
#define OLD_CODE_A 0x2c0000
#define OLD_CODE_B 0x680000
#define OLD_JBM_A  0xa40000
#define OLD_JBM_B  0xc40000

/* Each as large as the devicetree's slot, and nothing past them theirs */
BUILD_ASSERT(OLD_CODE_B - OLD_CODE_A == CODE_SIZE && OLD_JBM_A - OLD_CODE_B == CODE_SIZE &&
		     DT_REG_SIZE(DT_NODELABEL(code_b_partition)) == CODE_SIZE,
	     "JanusOS's slots are not of the old ones' size");
BUILD_ASSERT(OLD_JBM_B - OLD_JBM_A == JBM_SIZE &&
		     DT_REG_ADDR(DT_NODELABEL(boot_record_partition)) - OLD_JBM_B == JBM_SIZE &&
		     DT_REG_SIZE(DT_NODELABEL(jbm_b_partition)) == JBM_SIZE,
	     "JBM's slots are not of the old ones' size");

/* The slots by enum boot_target: the devicetree's partition, where it is, and the old place */
#define SLOT(label, old) { PARTITION_ID(label), DT_REG_ADDR(DT_NODELABEL(label)), old }
static const struct {
	uint8_t id;
	uint32_t off;
	uint32_t old;
} s_slots[] = {
	[BOOT_TARGET_JANUS_A] = SLOT(code_a_partition, OLD_CODE_A),
	[BOOT_TARGET_JANUS_B] = SLOT(code_b_partition, OLD_CODE_B),
	[BOOT_TARGET_JBM_A] = SLOT(jbm_a_partition, OLD_JBM_A),
	[BOOT_TARGET_JBM_B] = SLOT(jbm_b_partition, OLD_JBM_B),
};

/* As layout_choose() left them */
static bool s_known, s_old;

#if defined(CONFIG_JANUS_BOOT_FTAB)
/* Whether t runs this partition, a slot of JBM's at its old place */
static bool runs_old(const struct ftab *t, int part, uint32_t place)
{
	return t->running_imgs[FTAB_CORE_HCPU] == ftab_img_addr(part) &&
	       t->part[part].base == FTAB_NAND_BASE + place && t->part[part].size == JBM_SIZE;
}

bool layout_table_old(enum ftab_copy which, const struct ftab *t)
{
	const struct ftab_part *a = &t->part[FTAB_PART_CODE_A];
	const struct ftab_img *img = &t->imgs[FTAB_PART_CODE_A - 2];

	if (which == FTAB_BACKUP)
		return runs_old(t, FTAB_PART_CODE_A, OLD_JBM_A) ||
		       runs_old(t, FTAB_PART_CODE_B, OLD_JBM_B);
	return runs_old(t, FTAB_PART_CODE_A, OLD_JBM_A) && ftab_image_plain(img, a) &&
	       img->length >= a->size;
}

void layout_choose(enum ftab_copy which, const struct ftab *t)
{
	s_known = t != NULL || IS_ENABLED(CONFIG_JANUS_BOOT_BLANK_IS_DEV);
	s_old = t != NULL && layout_table_old(which, t);
}
#endif

bool layout_known(void)
{
	return s_known;
}

bool layout_is_old(void)
{
	return s_old;
}

uint32_t layout_offset(enum boot_target slot)
{
	return s_old ? s_slots[slot].old : s_slots[slot].off;
}

int layout_open(enum boot_target slot, const struct flash_area **fa)
{
	/* An old slot is no partition of the devicetree's: that one's area, moved to it */
	static struct flash_area s_area[ARRAY_SIZE(s_slots)];
	int rc;

	if ((size_t)slot >= ARRAY_SIZE(s_slots))
		return -EINVAL;
	rc = flash_area_open(s_slots[slot].id, fa);
	if (rc == 0 && s_old) {
		s_area[slot] = **fa;
		s_area[slot].fa_off = s_slots[slot].old;
		*fa = &s_area[slot];
	}
	return rc;
}
