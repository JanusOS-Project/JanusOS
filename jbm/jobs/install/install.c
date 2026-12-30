// SPDX-License-Identifier: GPL-3.0-only
/*
 * Copyright (c) 2026 Troy Mitchell <me@troy-y.org>
 *
 * JanusOS's package taken in, see install.h.
 */
#include "jbm/jobs/install.h"
#include "sparse.h"

#include "jbm/guard/bytes.h"
#include "jbm/guard/record.h"
#include "jbm/guard/slots.h"
#include "jbm/guard/test_switch.h"

#include "boot/boot.h"
#include "boot/select.h"
#include "boot/version.h"
#include "osal/log.h"
#include "osal/osal.h"

#include <errno.h>
#include <string.h>

LOG_MODULE_DECLARE(jbm, CONFIG_JBM_LOG_LEVEL);

#define PAGE REGION_PAGE
/*
 * How many pages of /sys a read back takes before it lets the threads below it run: 32 MB is
 * some seconds of the NAND, which the watchdog would take for a hang of the threads kept waiting
 */
#define READS_A_PAUSE 32

/* JanusOS's images, as the link numbers them, and where each goes */
enum image {
	IMG_JANUS,
	IMG_SYS,
	IMG_COUNT,
};

/*
 * An image coming in, on the link's thread: its region, what it has had, the page not written;
 * or /sys in pages (sparse.h), taken through s_sparse_in, off its form's bytes. Its size is what
 * the link sends, form the bytes the check reads back (the image's, or its form's), len what it
 * is in the flash once in, and crc len's.
 */
static struct incoming {
	enum region region;
	bool sparse;
	uint32_t size, form, max, off, len;
	uint32_t crc;
	size_t fill;
	bool begun;
} s_in[IMG_COUNT];
static uint8_t s_page[PAGE];
/* JanusOS's version, as its program carries it, for the boot record */
static struct boot_version_scan s_version;
static struct sparse_in s_sparse_in;
/* /sys's form made again from the flash, for the link's check, with a page of its own */
static struct sparse_out s_sparse_out;
static uint8_t s_give[PAGE];
/* The session's, to read back with */
static uint8_t s_check[PAGE];
/*
 * The slot whose /sys is in the partition as an install begins (boot_sys_owner()), which a
 * package of JanusOS's program alone goes with; BOOT_TARGET_NONE for none, which it cannot
 */
static uint8_t s_sys_owner = BOOT_TARGET_NONE;

char install_slot_name(uint8_t slot)
{
	return slot == BOOT_TARGET_JANUS_B ? 'B' : 'A';
}

enum region install_slot_region(uint8_t slot)
{
	return slot == BOOT_TARGET_JANUS_B ? REGION_CODE_B : REGION_CODE_A;
}

uint8_t install_target(const struct boot_rec_state *rec)
{
	const struct boot_slot *a = &rec->slot[BOOT_TARGET_JANUS_A];
	const struct boot_slot *b = &rec->slot[BOOT_TARGET_JANUS_B];
	const struct boot_slot *newer = b->image_seq > a->image_seq ? b : a;
	struct boot_state bs = { .trying = BOOT_TARGET_NONE };
	uint8_t keep = BOOT_TARGET_NONE;
	struct boot_pick pick;

	if (newer->image_seq != 0 && !newer->image_ok)
		return newer == b ? BOOT_TARGET_JANUS_B : BOOT_TARGET_JANUS_A;
	for (uint8_t t = BOOT_TARGET_JANUS_A; t <= BOOT_TARGET_JANUS_B; t++) {
		const struct boot_slot *s = &rec->slot[t];

		if (s->image_ok && s->confirmed && !s->abandoned &&
		    (keep == BOOT_TARGET_NONE || s->image_seq > rec->slot[keep].image_seq))
			keep = t;
	}
	if (keep == BOOT_TARGET_NONE) {
		boot_select(rec, &bs, CONFIG_JANUS_BOOT_FAIL_LIMIT, &pick);
		keep = pick.start;
	}
	return keep == BOOT_TARGET_JANUS_A ? BOOT_TARGET_JANUS_B : BOOT_TARGET_JANUS_A;
}

void install_receive_into(uint8_t slot, uint32_t max, uint8_t sys_owner)
{
	s_in[IMG_JANUS].region = install_slot_region(slot);
	s_in[IMG_JANUS].max = max;
	s_in[IMG_SYS].region = REGION_SYS;
	s_in[IMG_SYS].max = region_size(REGION_SYS);
	s_sys_owner = sys_owner;
}

/* Where an image of the link's goes, or IMG_COUNT for one JBM does not take */
static enum image image_of(uint8_t id)
{
	if (id == DFU_IMG_HCPU)
		return IMG_JANUS;
	if (id == DFU_IMG_RES || id == DFU_IMG_SYS_SPARSE)
		return IMG_SYS;
	return IMG_COUNT;
}

bool install_image(uint8_t id)
{
	return image_of(id) != IMG_COUNT;
}

/* The most bytes the link may send of an image that goes where at most max bytes fit */
static uint64_t image_max(uint8_t id, uint32_t max)
{
	return id == DFU_IMG_SYS_SPARSE ? sparse_max(max, PAGE) : max;
}

int install_check(const struct dfu_image *imgs, size_t n, const char **why)
{
	bool janus = false, seen[IMG_COUNT] = { false };

	for (size_t i = 0; i < n; i++) {
		enum image img = image_of(imgs[i].id);

		if (img == IMG_COUNT) {
			LOG_INF("image %u is not JanusOS's", imgs[i].id);
			*why = "The package is not JanusOS.";
			return DFU_ERR_FW_INVALID;
		}
		/* /sys whole and in pages both */
		if (seen[img]) {
			LOG_INF("image %u goes where another of the package does", imgs[i].id);
			*why = "The package is not JanusOS.";
			return DFU_ERR_FW_INVALID;
		}
		seen[img] = true;
		if (imgs[i].size == 0 || imgs[i].size > image_max(imgs[i].id, s_in[img].max)) {
			LOG_ERR("image %u of %u bytes does not fit in %u", imgs[i].id,
				(unsigned int)imgs[i].size, (unsigned int)s_in[img].max);
			*why = "The package does not fit.";
			return DFU_ERR_SPACE_NOT_ENOUGH;
		}
		janus |= img == IMG_JANUS;
	}
	if (!janus) {
		LOG_INF("the package has no JanusOS");
		*why = "The package is not JanusOS.";
		return DFU_ERR_FW_INVALID;
	}
	if (!seen[IMG_SYS] && s_sys_owner == BOOT_TARGET_NONE) {
		LOG_WRN("JanusOS's program alone, and no /sys installed for it: refused");
		*why = "Its program alone needs a /sys installed.";
		return DFU_ERR_FW_INVALID;
	}
	return 0;
}

void install_take(void)
{
	for (int i = 0; i < IMG_COUNT; i++)
		s_in[i].begun = false;
}

/* The page under way written at in->off, padded with what erased flash holds */
static int flush_page(struct incoming *in)
{
	int rc;

	if (in->fill == 0)
		return 0;
	/* JanusOS's first page: one that would not run where it goes is not written anywhere */
	if (in == &s_in[IMG_JANUS] && in->off == 0) {
		rc = boot_image_check(s_page, in->size, false);
		if (rc != 0)
			return rc;
	}
	memset(s_page + in->fill, 0xff, sizeof(s_page) - in->fill);
	rc = region_write(in->region, in->off, s_page, sizeof(s_page));
	in->off += sizeof(s_page);
	in->fill = 0;
	return rc;
}

/* /sys's region, for its form (sparse.h) */
static int sys_write(uint32_t off, const void *page, void *user)
{
	(void)user;
	return region_write(REGION_SYS, off, page, PAGE);
}

static int sys_read(uint32_t off, void *buf, size_t len, void *user)
{
	(void)user;
	return region_read(REGION_SYS, off, buf, len);
}

/* On the link's thread, above the gui's: checked in, and the gui let run */
static void sys_pause(void *user)
{
	(void)user;
	osal_wdog_feed();
	osal_sleep_ms(1);
}

static const struct sparse_flash s_sys_flash = {
	.write = sys_write,
	.read = sys_read,
	.pause = sys_pause,
};

int install_begin(uint8_t id, uint32_t size, const struct region_watch *w)
{
	enum image img = image_of(id);
	struct incoming *in;
	int rc;

	if (img == IMG_COUNT)
		return -EINVAL;
	in = &s_in[img];
	if (size == 0 || size > image_max(id, in->max))
		return -EFBIG;
	/* Until then this is the watch's own firmware, or the JBM that runs (takeover.h) */
	if (test_takeover_allowed() && !slots_taken_over(NULL)) {
		LOG_ERR("not taken over, by a backup table that reads: nothing written");
		return -EPERM;
	}
	LOG_INF("receiving image %u, %u bytes, into %s", id, (unsigned int)size,
		region_name(in->region));
	in->sparse = id == DFU_IMG_SYS_SPARSE;
	/*
	 * Erased before the first packet: in pages, as far as the image may go, the whole region,
	 * its length being in the form
	 */
	rc = region_erase_blocks(in->region, in->sparse ? in->max : size, w);
	if (rc != 0)
		return rc;
	if (in->sparse)
		sparse_in_start(&s_sparse_in, &s_sys_flash, s_page, PAGE, in->max);
	if (img == IMG_JANUS)
		boot_version_start(&s_version, "JanusOS");
	in->size = size;
	in->form = size;
	in->len = size;
	in->off = 0;
	in->fill = 0;
	in->crc = 0;
	in->begun = true;
	return 0;
}

/* Written a page at a time, as the flash takes it, whatever pieces the link brings */
int install_write(uint8_t id, uint32_t off, const void *buf, size_t len)
{
	enum image img = image_of(id);
	struct incoming *in = &s_in[img];
	const uint8_t *p = buf;
	int rc;

	if (img == IMG_COUNT || !in->begun || off != in->off + in->fill || off + len > in->size)
		return -EINVAL;
	if (in->sparse) {
		rc = sparse_in_take(&s_sparse_in, p, len);
		in->off += len;
		if (rc == 0 && in->off == in->size) {
			rc = sparse_in_end(&s_sparse_in, &in->len, &in->crc);
			if (rc == 0)
				LOG_INF("/sys is %u bytes, %u pages of it sent",
					(unsigned int)in->len, (unsigned int)s_sparse_in.pages);
		}
		if (rc != 0)
			LOG_ERR("/sys in pages, at %u: %d", (unsigned int)off, rc);
		return rc;
	}
	in->crc = bytes_crc32(in->crc, p, len);
	if (img == IMG_JANUS)
		boot_version_feed(&s_version, p, len);
	while (len > 0) {
		size_t n = MIN(len, sizeof(s_page) - in->fill);

		memcpy(s_page + in->fill, p, n);
		in->fill += n;
		p += n;
		len -= n;
		if (in->fill == sizeof(s_page)) {
			rc = flush_page(in);
			if (rc != 0)
				return rc;
		}
	}
	if (in->off + in->fill == in->size) {
		LOG_DBG("image %u whole, checksum 0x%08x", id, (unsigned int)in->crc);
		return flush_page(in);
	}
	return 0;
}

/* For the link's check of a whole image against its signature */
int install_read(uint8_t id, uint32_t off, void *buf, size_t len)
{
	enum image img = image_of(id);

	if (img == IMG_COUNT || !s_in[img].begun || off > s_in[img].form ||
	    len > s_in[img].form - off)
		return -EINVAL;
	/* In pages: the form made again from what the flash holds, read from its start */
	if (s_in[img].sparse) {
		if (off == 0)
			sparse_out_start(&s_sparse_out, &s_sys_flash, s_give, PAGE, s_in[img].len);
		return sparse_out_give(&s_sparse_out, off, buf, len);
	}
	return region_read(s_in[img].region, off, buf, len);
}

/*
 * READS_A_PAUSE pages more of an image read back: 1 if there is more, 0 at its end if the checksum
 * is its own, else -EBADMSG. /sys may be tens of MB, seconds of the NAND: watched as it goes
 * (osal/wdog.h).
 */
static int read_more(struct install_reading *r)
{
	for (int i = 0; i < READS_A_PAUSE && r->off < r->len; i++) {
		size_t n = MIN(sizeof(s_check), r->len - r->off);

		if (region_read(r->region, r->off, s_check, n) != 0)
			return -EBADMSG;
		r->got = bytes_crc32(r->got, s_check, n);
		r->off += n;
		osal_wdog_feed();
	}
	if (r->off < r->len)
		return 1;
	return r->got == r->crc ? 0 : -EBADMSG;
}

/* Read len bytes of r back from the flash: whether their checksum is crc */
static bool read_back(enum region r, uint32_t len, uint32_t crc)
{
	struct install_reading all = { .region = r, .len = len, .crc = crc };
	uint32_t began = osal_time_ms();
	int rc;

	for (;;) {
		rc = read_more(&all);
		if (rc <= 0) {
			LOG_DBG("%s read back in %u ms: %u of %u bytes, checksum 0x%08x, wanted "
				"0x%08x",
				region_name(r), osal_time_ms() - began, (unsigned int)all.off,
				(unsigned int)len, (unsigned int)all.got, (unsigned int)crc);
			return rc == 0;
		}
		/* The threads below this one let run, which the watchdog watches too */
		osal_sleep_ms(1);
	}
}

int install_verify(const struct boot_rec_state *rec)
{
	if (!s_in[IMG_JANUS].begun ||
	    !read_back(s_in[IMG_JANUS].region, s_in[IMG_JANUS].size, s_in[IMG_JANUS].crc) ||
	    (s_in[IMG_SYS].begun && !read_back(REGION_SYS, s_in[IMG_SYS].len, s_in[IMG_SYS].crc)))
		return -EBADMSG;
	/*
	 * Its program alone: only if the partition still holds the /sys it is to go with, which
	 * an install that stopped half way through /sys, or one of the other slot's since, has
	 * changed
	 */
	if (!s_in[IMG_SYS].begun && !read_back(REGION_SYS, rec->slot[s_sys_owner].sys.len,
					       rec->slot[s_sys_owner].sys.crc)) {
		LOG_WRN("JanusOS's program alone: /sys is no longer slot %c's, "
			"send it with its /sys",
			install_slot_name(s_sys_owner));
		return -EBADMSG;
	}
	return 0;
}

int install_record(const struct boot_rec_state *rec, uint8_t slot, uint32_t *code_len,
		   uint32_t *sys_len)
{
	struct boot_rec_image code, sys;
	uint8_t sys_target = slot;

	code.len = s_in[IMG_JANUS].size;
	code.crc = s_in[IMG_JANUS].crc;
	if (s_in[IMG_SYS].begun) {
		sys.len = s_in[IMG_SYS].len;
		sys.crc = s_in[IMG_SYS].crc;
	} else {
		/* Its program alone: it goes with the /sys there, the one that brought it's */
		sys = rec->slot[s_sys_owner].sys;
		sys_target = rec->slot[s_sys_owner].sys_target;
		LOG_INF("JanusOS's program alone, with the /sys of slot %c",
			install_slot_name(s_sys_owner));
	}
	*code_len = code.len;
	*sys_len = sys.len;
	return record_append(BOOT_REC_IMAGE_OK, slot, &code, &sys, sys_target,
			     boot_version(&s_version));
}

bool install_any(const struct boot_rec_state *rec)
{
	return rec->slot[BOOT_TARGET_JANUS_A].image_ok || rec->slot[BOOT_TARGET_JANUS_B].image_ok;
}

void install_look_begin(struct install_look *l, const struct boot_rec_state *rec, uint8_t slot)
{
	const struct boot_slot *s = &rec->slot[slot];

	*l = (struct install_look){
		.part = {
			{ install_slot_region(slot), s->code.len, s->code.crc },
			{ REGION_SYS, s->sys.len, s->sys.crc },
		},
	};
}

int install_look_more(struct install_look *l)
{
	int rc = read_more(&l->part[l->at]);

	if (rc != 0)
		return rc;
	return ++l->at < ARRAY_SIZE(l->part) ? 1 : 0;
}

bool install_intact(const struct boot_rec_state *rec, uint8_t slot)
{
	const struct boot_slot *s = &rec->slot[slot];

	return read_back(install_slot_region(slot), s->code.len, s->code.crc) &&
	       read_back(REGION_SYS, s->sys.len, s->sys.crc);
}
