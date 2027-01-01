// SPDX-License-Identifier: GPL-3.0-only
/*
 * Copyright (c) 2026 Troy Mitchell <me@troy-y.org>
 *
 * The watch's model, see model.h, from the original name of it: in the device info block once the
 * takeover wrote it, before that in the watch's own firmware in one of its code slots, as the
 * tables at 0x0 and 0x20000 have them (boot/ftab.h). And from the table at 0x0, which is the same
 * on every watch of the models known (ftab_main_known()). The models known are the HK10 Pro Max,
 * "HK10 PRO MAX", the Pro Max+, "HK10 PRO MAX+", and the ULTRA3, "HK10 ULTRA3"; the number each of
 * their firmwares gives with the name is only logged, as it changes between versions of one watch
 * (6540 on a Pro Max+ of 2.06, 6529 on its 3.02). Of the models known this build installs on those
 * whose screen it can drive (jbm/Kconfig.watches).
 */
#include "jbm/watch/model.h"

#include "jbm/watch/devinfo.h"
#include "jbm/guard/bytes.h"
#include "jbm/guard/chip.h"
#include "jbm/guard/region.h"
#include "jbm/watch/vendor.h"

#include "dfu/dfu.h"

#include "boot/ftab.h"
#include "boot/layout.h"
#include "osal/log.h"

#include <errno.h>
#include <stdio.h>
#include <string.h>

LOG_MODULE_DECLARE(jbm, CONFIG_JBM_LOG_LEVEL);

/* A simulator's flash with no table at all taken for a development board's (model.h) */
#ifdef CONFIG_JANUS_BOOT_BLANK_IS_DEV
#define BLANK_IS_DEV true
#else
#define BLANK_IS_DEV false
#endif

/* The watches this build of JBM can light the screen of (jbm/Kconfig.watches) */
#ifdef CONFIG_JBM_SERVES_PROMAX
#define SERVES_PROMAX true
#else
#define SERVES_PROMAX false
#endif
#ifdef CONFIG_JBM_SERVES_ULTRA3
#define SERVES_ULTRA3 true
#else
#define SERVES_ULTRA3 false
#endif

/* A name's length without the spaces the watch's own firmware pads it with: "HK10 PRO MAX " */
static int unpadded(const char *name)
{
	size_t n = strlen(name);

	while (n > 0 && name[n - 1] == ' ')
		n--;
	return (int)n;
}

/*
 * The models JBM knows, by the original name of each, as its own firmware has it, spaces trimmed,
 * and whether this build serves it
 */
static const struct {
	enum model model;
	const char *name;
	bool served;
} s_known[] = {
	{ MODEL_PROMAX, "HK10 PRO MAX", SERVES_PROMAX },
	{ MODEL_PROMAX_PLUS, "HK10 PRO MAX+", SERVES_PROMAX },
	{ MODEL_ULTRA3, "HK10 ULTRA3", SERVES_ULTRA3 },
};

/* 11 KB each, too much for JBM's stack */
static struct ftab s_main, s_backup;
/* The table in effect, one of the two; NULL if none is */
static const struct ftab *s_table;
/* What model_detect() read of the watch's own firmware, or of the device info block */
static struct vendor_info s_vendor, s_slot;
static bool s_have_vendor;
/* And that it is a watch for another build of JBM */
static bool s_unserved;
static char s_why[96];

const char *model_name(enum model m)
{
	switch (m) {
	case MODEL_PROMAX:
		return "HK10 Pro Max";
	case MODEL_PROMAX_PLUS:
		return "HK10 Pro Max+";
	case MODEL_ULTRA3:
		return "HK10 ULTRA3";
	case MODEL_DEV:
		return "development";
	default:
		return "unknown";
	}
}

const char *model_key(enum model m)
{
	switch (m) {
	case MODEL_PROMAX:
		return "hk10promax";
	case MODEL_PROMAX_PLUS:
		return "hk10promaxplus";
	case MODEL_ULTRA3:
		return "hk10ultra3";
	case MODEL_DEV:
		return "dev";
	default:
		return "unknown";
	}
}

bool model_installable(enum model m)
{
	for (size_t i = 0; i < ARRAY_SIZE(s_known); i++) {
		if (s_known[i].model == m)
			return s_known[i].served;
	}
	return m == MODEL_DEV;
}

enum model model_of_name(const char *name)
{
	int n = unpadded(name);

	for (size_t i = 0; i < ARRAY_SIZE(s_known); i++) {
		const char *want = s_known[i].name;

		if ((int)strlen(want) == n && memcmp(name, want, n) == 0)
			return s_known[i].model;
	}
	return MODEL_UNKNOWN;
}

/* A partition's offset in the NAND, or UINT32_MAX for one that is not in it */
static uint32_t nand_off(const struct ftab_part *p)
{
	return p->base >= FTAB_NAND_BASE ? p->base - FTAB_NAND_BASE : UINT32_MAX;
}

/* Whether the table at 0x0 is erased whole, as on a simulator's new flash */
static bool blank(void)
{
	uint8_t *p = (uint8_t *)&s_main;

	if (region_read(REGION_FTAB, 0, p, sizeof(s_main)) != 0)
		return false;
	for (size_t i = 0; i < sizeof(s_main); i++) {
		if (p[i] != 0xff)
			return false;
	}
	return true;
}

static const struct ftab *read_one(enum ftab_copy which, struct ftab *t, const char *name)
{
	enum ftab_slot slot;
	int rc = ftab_read(which, t, NULL);

	if (rc != 0) {
		LOG_INF("%s: not a table (%d)", name, rc);
		return NULL;
	}
	if (ftab_running(t, &slot) == 0)
		LOG_INF("%s: runs JBM's slot %c", name, slot == FTAB_SLOT_A ? 'A' : 'B');
	else
		LOG_INF("%s: runs the watch's own firmware", name);
	return t;
}

/* The code slot whose image header running_imgs[HCPU] names, -1 for none */
static int running_part(const struct ftab *t)
{
	uint32_t hdr = t->running_imgs[FTAB_CORE_HCPU] - FTAB_NAND_BASE -
		       region_offset(REGION_FTAB) - offsetof(struct ftab, imgs);
	uint32_t part = hdr / sizeof(struct ftab_img) + 2;

	if (hdr % sizeof(struct ftab_img) != 0 || part >= FTAB_PARTS)
		return -1;
	return (int)part;
}

/*
 * The watch's own firmware in the code slots of t, the one t does not run first: true with
 * s_vendor and *from, the first slot's partition table kept should no slot have device info
 */
static bool from_slots(const struct ftab *t, const char **from)
{
	int run = running_part(t);
	const int parts[2] = { run == FTAB_PART_CODE_A ? FTAB_PART_CODE_B : FTAB_PART_CODE_A,
			       run == FTAB_PART_CODE_A ? FTAB_PART_CODE_A : FTAB_PART_CODE_B };
	bool table = false;

	for (int i = 0; i < 2; i++) {
		const struct ftab_part *p = &t->part[parts[i]];
		uint32_t off = nand_off(p), len = MIN(p->size, t->imgs[parts[i] - 2].length);
		int rc;

		if (off == UINT32_MAX || len == 0)
			continue;
		rc = vendor_info_at(off, len, &s_slot);
		if (rc == 0) {
			s_vendor = s_slot;
			*from = parts[i] == FTAB_PART_CODE_A ? "slot A" : "slot B";
			return true;
		}
		if (s_slot.parts != 0 && !table) {
			s_vendor = s_slot;
			table = true;
		}
	}
	return false;
}

enum model model_detect(const char **why)
{
	const struct ftab *main, *backup;
	const char *no = NULL, *from = NULL;
	const struct chip *c = chip_get();
	enum ftab_slot jbm;
	struct devinfo d;
	uint64_t size = 0;
	enum model m = MODEL_UNKNOWN, named;

	if (c != NULL) {
		size = (uint64_t)c->blocks * c->pages_per_block * c->page_size;
		LOG_INF("NAND %02x %02x %02x, %u MB", c->id[0], c->id[1], c->id[2],
			(unsigned int)(size >> 20));
	}
	memset(&s_vendor, 0, sizeof(s_vendor));
	s_have_vendor = false;
	s_unserved = false;
	main = read_one(FTAB_MAIN, &s_main, "ftab");
	backup = read_one(FTAB_BACKUP, &s_backup, "ftab-backup");
	/* As ftab_read_effective() has it */
	s_table = main != NULL && backup != NULL ? backup : main;
	if (BLANK_IS_DEV && main == NULL && blank() && size != 0) {
		m = MODEL_DEV;
	} else if (devinfo_read(&d) == 0) {
		memcpy(s_vendor.name, d.name, sizeof(s_vendor.name));
		s_vendor.type_id = d.type_id;
		memcpy(s_vendor.version, d.version, sizeof(s_vendor.version));
		s_have_vendor = true;
		from = "the device info";
	} else if (layout_is_old() || (backup != NULL && ftab_running(backup, &jbm) == 0)) {
		no = "The takeover recorded no model.";
	} else if (main == NULL && backup == NULL) {
		no = "The flash's tables do not read.";
	} else if (from_slots(backup ? backup : main, &from)) {
		s_have_vendor = true;
	} else {
		no = "The vendor's firmware says nothing of the watch.";
	}
	if (s_have_vendor) {
		named = model_of_name(s_vendor.name);
		if (model_installable(named)) {
			m = named;
		} else if (named != MODEL_UNKNOWN) {
			/* As one it does not know from here on, but the menu says what it needs */
			s_unserved = true;
			snprintf(s_why, sizeof(s_why), "%s needs a boot manager of its own.",
				 model_name(named));
			no = s_why;
		} else {
			snprintf(s_why, sizeof(s_why), "%.*s (%u) is not a watch JBM knows.",
				 unpadded(s_vendor.name), s_vendor.name,
				 (unsigned int)s_vendor.type_id);
			no = s_why;
		}
		LOG_INF("model %s: \"%s\" id %u, firmware %s, from %s", model_name(m),
			s_vendor.name, (unsigned int)s_vendor.type_id, s_vendor.version, from);
	} else if (no != NULL) {
		LOG_INF("model unknown: %s", no);
	} else {
		LOG_INF("model %s", model_name(m));
	}
	/*
	 * Whatever its name: one whose table at 0x0 does not start JBM's slot A has nothing to
	 * start should the backup be lost. One that a JBM from before 0.0.1 left to run its slot B
	 * by that table is such a watch
	 */
	if (m != MODEL_UNKNOWN && m != MODEL_DEV && (main == NULL || !ftab_main_known(main))) {
		m = MODEL_UNKNOWN;
		no = "Its partition table is not one JBM knows.";
		LOG_INF("model unknown: %s", no);
	}
	if (s_vendor.parts != 0)
		LOG_INF("the vendor's partition table: %u partitions", s_vendor.parts);
	/*
	 * A chip the raw NAND only reads, of blocks not the board's or not in hal_sifli's table:
	 * whatever the watch, as one JBM does not know, backed up and nothing installed
	 */
	if (m != MODEL_UNKNOWN && c != NULL && c->read_only) {
		m = MODEL_UNKNOWN;
		no = "Its flash is a chip JBM cannot write.";
		LOG_INF("model unknown: %s", no);
	}
	if (why)
		*why = no;
	return m;
}

bool model_unserved(void)
{
	return s_unserved;
}

const struct vendor_info *model_vendor(void)
{
	return s_have_vendor || s_vendor.parts != 0 ? &s_vendor : NULL;
}

int model_devinfo(struct devinfo *d)
{
	const struct chip *c = chip_get();

	if (!s_have_vendor)
		return -ENOENT;
	memcpy(d->name, s_vendor.name, sizeof(d->name));
	d->type_id = s_vendor.type_id;
	memcpy(d->version, s_vendor.version, sizeof(d->version));
	if (c != NULL) {
		memcpy(d->nand_id, c->id, sizeof(c->id));
		d->nand_id_len = sizeof(c->id);
	}
	return 0;
}

void model_device_info(enum model m, struct dfu_device_info *info)
{
	const struct chip *c = chip_get();

	memset(info, 0, sizeof(*info));
	snprintf(info->model, sizeof(info->model), "%s", model_key(m));
	if (c != NULL) {
		memcpy(info->nand_id, c->id, sizeof(c->id));
		info->nand_id_len = sizeof(c->id);
		info->page_size = c->page_size;
		info->spare_size = c->spare_size;
		info->pages_per_block = c->pages_per_block;
		info->blocks = c->blocks;
	}
	if (s_table != NULL) {
		memcpy(info->ftab, s_table, sizeof(info->ftab));
		info->ftab_len = sizeof(info->ftab);
	}
	if (s_have_vendor) {
		memcpy(info->vendor_name, s_vendor.name, sizeof(info->vendor_name));
		info->vendor_type_id = s_vendor.type_id;
		memcpy(info->vendor_version, s_vendor.version, sizeof(info->vendor_version));
	}
	info->parts = MIN(s_vendor.parts, ARRAY_SIZE(info->part));
	for (uint8_t i = 0; i < info->parts; i++) {
		memcpy(info->part[i].name, s_vendor.part[i].name, sizeof(info->part[i].name));
		info->part[i].base = s_vendor.part[i].base;
		info->part[i].size = s_vendor.part[i].size;
	}
}
