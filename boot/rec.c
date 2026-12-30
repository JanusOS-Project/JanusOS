// SPDX-License-Identifier: GPL-3.0-only
/*
 * Copyright (c) 2026 Troy Mitchell <me@troy-y.org>
 *
 * The boot record, version 1, see boot/record.h: records one page each, in the two erase
 * blocks of boot_record_partition, the newer block taking over from the older when it is full.
 */
#include "boot/record.h"

#include <zephyr/devicetree.h>
#include <zephyr/kernel.h>
#include <zephyr/storage/flash_map.h>
#include <zephyr/sys/byteorder.h>
#include <zephyr/sys/crc.h>

#include <errno.h>
#include <stddef.h>
#include <string.h>

#define PART PARTITION_ID(boot_record_partition)
/* The flash's: the partitions are children of a child of it, as Zephyr's flash map has them */
#define FLASH_NODE DT_GPARENT(DT_NODELABEL(boot_record_partition))
#define PAGE	   DT_PROP(FLASH_NODE, write_block_size)
#define BLOCK	   DT_PROP(FLASH_NODE, erase_block_size)
#define PAGES	   (BLOCK / PAGE)
#define BLOCKS	   2

BUILD_ASSERT(DT_REG_SIZE(DT_NODELABEL(boot_record_partition)) == BLOCKS * BLOCK,
	     "the boot record is two erase blocks");
BUILD_ASSERT(BOOT_REC_SIZE <= PAGE);

/* The offsets of version 1's fields, boot/record.h */
#define OFF_MAGIC     0
#define OFF_VERSION   4
#define OFF_TYPE      6
#define OFF_SEQ	      8
#define OFF_TARGET    12
#define OFF_IMAGE_SEQ 16
#define OFF_CODE      20
#define OFF_SYS	      28
#define OFF_SYS_TGT   36
#define OFF_TEXT      40
#define OFF_CRC	      72

/* A record as read, the fields this version knows */
struct rec {
	uint16_t type;
	uint32_t seq;
	uint8_t target;
	uint32_t image_seq;
	struct boot_rec_image code, sys;
	uint8_t sys_target;
	char text[BOOT_REC_VERSION_TEXT];
};

/*
 * Held over each call: JanusOS writes the record from more than one thread, its confirmation's
 * and the link's, and every call works out of the statics below
 */
static K_MUTEX_DEFINE(s_lock);

/* One page as written: the record, then 0xff; static, as a page may be a few KB */
static uint8_t s_page[PAGE];

/*
 * Of each type this version does not know, the latest record of each target, as read, for a
 * roll over to copy: see boot/record.h
 */
#define UNKNOWN_MAX 16
static struct {
	uint16_t type;
	uint8_t target;
	uint32_t seq;
	uint8_t raw[BOOT_REC_SIZE];
} s_unknown[UNKNOWN_MAX];
static unsigned int s_unknowns;

/* A roll over fits in a block: four records of each target, USER_READY, those, and a BLOCK */
BUILD_ASSERT(BOOT_TARGET_COUNT * 4 + 1 + UNKNOWN_MAX + 1 < PAGES);

/* Where each block stands: its pages used, and the seq of its latest BLOCK record, 0 for none */
struct block {
	unsigned int used;
	uint32_t taken;
};

static bool erased(const uint8_t *p, size_t len)
{
	for (size_t i = 0; i < len; i++) {
		if (p[i] != 0xff)
			return false;
	}
	return true;
}

static bool decode(const uint8_t *p, struct rec *r)
{
	if (sys_get_le32(&p[OFF_MAGIC]) != BOOT_REC_MAGIC ||
	    sys_get_le32(&p[OFF_CRC]) != crc32_ieee(p, OFF_CRC))
		return false;
	r->type = sys_get_le16(&p[OFF_TYPE]);
	r->seq = sys_get_le32(&p[OFF_SEQ]);
	r->target = p[OFF_TARGET];
	r->image_seq = sys_get_le32(&p[OFF_IMAGE_SEQ]);
	r->code.len = sys_get_le32(&p[OFF_CODE]);
	r->code.crc = sys_get_le32(&p[OFF_CODE + 4]);
	r->sys.len = sys_get_le32(&p[OFF_SYS]);
	r->sys.crc = sys_get_le32(&p[OFF_SYS + 4]);
	r->sys_target = p[OFF_SYS_TGT];
	memcpy(r->text, &p[OFF_TEXT], sizeof(r->text));
	r->text[sizeof(r->text) - 1] = '\0';
	return true;
}

static void encode(uint8_t *p, const struct rec *r)
{
	memset(p, 0xff, PAGE);
	memset(p, 0, BOOT_REC_SIZE);
	sys_put_le32(BOOT_REC_MAGIC, &p[OFF_MAGIC]);
	sys_put_le16(BOOT_REC_VERSION, &p[OFF_VERSION]);
	sys_put_le16(r->type, &p[OFF_TYPE]);
	sys_put_le32(r->seq, &p[OFF_SEQ]);
	p[OFF_TARGET] = r->target;
	sys_put_le32(r->image_seq, &p[OFF_IMAGE_SEQ]);
	sys_put_le32(r->code.len, &p[OFF_CODE]);
	sys_put_le32(r->code.crc, &p[OFF_CODE + 4]);
	sys_put_le32(r->sys.len, &p[OFF_SYS]);
	sys_put_le32(r->sys.crc, &p[OFF_SYS + 4]);
	p[OFF_SYS_TGT] = r->sys_target;
	memcpy(&p[OFF_TEXT], r->text, strnlen(r->text, BOOT_REC_VERSION_TEXT - 1));
	sys_put_le32(crc32_ieee(p, OFF_CRC), &p[OFF_CRC]);
}

/*
 * What one record changes, in seq order. A PREPARED starts a new image in its target; the
 * others are of the image they name, and ignored for any other, older or newer.
 */
static void apply(struct boot_rec_state *st, const struct rec *r)
{
	struct boot_slot *s = r->target < BOOT_TARGET_COUNT ? &st->slot[r->target] : NULL;

	st->records++;
	if (r->seq > st->seq)
		st->seq = r->seq;
	switch (r->type) {
	case BOOT_REC_PREPARED:
		if (s != NULL && r->seq > s->image_seq) {
			memset(s, 0, sizeof(*s));
			s->image_seq = r->seq;
			s->sys_target = BOOT_TARGET_NONE;
		}
		break;
	case BOOT_REC_IMAGE_OK:
		if (s != NULL && s->image_seq != 0 && r->image_seq == s->image_seq) {
			s->image_ok = true;
			s->code = r->code;
			s->sys = r->sys;
			s->sys_target = r->sys_target;
			memcpy(s->version, r->text, sizeof(s->version));
		}
		break;
	case BOOT_REC_CONFIRMED:
		if (s != NULL && s->image_seq != 0 && r->image_seq == s->image_seq)
			s->confirmed = true;
		break;
	case BOOT_REC_ABANDONED:
		if (s != NULL && s->image_seq != 0 && r->image_seq == s->image_seq)
			s->abandoned = true;
		break;
	case BOOT_REC_USER_READY:
		st->user_ready = true;
		break;
	case BOOT_REC_BLOCK:
		break;
	default:
		st->unknown++;
		break;
	}
}

/* A record of a type this version does not know, kept if it is its type's and target's latest */
static void keep_unknown(const uint8_t *p, const struct rec *r)
{
	unsigned int i;

	for (i = 0; i < s_unknowns; i++) {
		if (s_unknown[i].type == r->type && s_unknown[i].target == r->target)
			break;
	}
	if (i == s_unknowns) {
		if (s_unknowns == UNKNOWN_MAX)
			return;
		s_unknowns++;
	} else if (s_unknown[i].seq > r->seq) {
		return;
	}
	s_unknown[i].type = r->type;
	s_unknown[i].target = r->target;
	s_unknown[i].seq = r->seq;
	memcpy(s_unknown[i].raw, p, BOOT_REC_SIZE);
}

/*
 * The records of both blocks, in seq order, applied to st; and where each block stands. A page
 * that does not read, as one a power cut left half written, counts as used; so does one that
 * does not check. The first erased page ends a block's records: pages are written in order.
 * Within a block seqs need not grow, a roll over copying PREPAREDs under their own: the records
 * of both are sorted together.
 */
static int scan(const struct flash_area *fa, int (*raw)(uint32_t off, void *buf, size_t len),
		struct boot_rec_state *st, struct block blk[BLOCKS])
{
	static struct rec recs[BLOCKS * PAGES];
	unsigned int n = 0;
	int rc;

	memset(st, 0, sizeof(*st));
	for (int t = 0; t < BOOT_TARGET_COUNT; t++)
		st->slot[t].sys_target = BOOT_TARGET_NONE;
	s_unknowns = 0;
	for (int b = 0; b < BLOCKS; b++) {
		blk[b] = (struct block){ 0 };
		for (unsigned int i = 0; i < PAGES; i++) {
			uint8_t p[BOOT_REC_SIZE];
			struct rec *r = &recs[n];

			rc = fa != NULL ? flash_area_read(fa, b * BLOCK + i * PAGE, p, sizeof(p)) :
					  raw(b * BLOCK + i * PAGE, p, sizeof(p));
			if (rc == -EFAULT || rc == -EBADMSG) {
				blk[b].used = i + 1;
				continue;
			}
			if (rc != 0)
				return rc;
			if (erased(p, sizeof(p)))
				break;
			blk[b].used = i + 1;
			if (!decode(p, r))
				continue;
			if (r->type == BOOT_REC_BLOCK && r->seq > blk[b].taken)
				blk[b].taken = r->seq;
			if (r->type < BOOT_REC_PREPARED || r->type > BOOT_REC_BLOCK)
				keep_unknown(p, r);
			/* In seq order as they come: a few hundred at most */
			for (unsigned int k = n; k > 0 && recs[k - 1].seq > recs[k].seq; k--) {
				struct rec tmp = recs[k];

				recs[k] = recs[k - 1];
				recs[k - 1] = tmp;
			}
			n++;
		}
	}
	/* A record a roll over copied, in both blocks under the same seq, is one */
	for (unsigned int k = 0; k < n; k++) {
		if (k > 0 && recs[k].seq == recs[k - 1].seq && recs[k].type == recs[k - 1].type &&
		    recs[k].target == recs[k - 1].target)
			continue;
		apply(st, &recs[k]);
	}
	return 0;
}

int boot_rec_scan(struct boot_rec_state *st)
{
	struct block blk[BLOCKS];
	const struct flash_area *fa;
	int rc;

	k_mutex_lock(&s_lock, K_FOREVER);
	rc = flash_area_open(PART, &fa);
	if (rc == 0) {
		rc = scan(fa, NULL, st, blk);
		flash_area_close(fa);
	}
	k_mutex_unlock(&s_lock);
	return rc;
}

int boot_rec_scan_raw(int (*read)(uint32_t off, void *buf, size_t len), struct boot_rec_state *st)
{
	struct block blk[BLOCKS];

	return scan(NULL, read, st, blk);
}

static int put(const struct flash_area *fa, int b, unsigned int page, const struct rec *r)
{
	encode(s_page, r);
	return flash_area_write(fa, b * BLOCK + page * PAGE, s_page, PAGE);
}

/*
 * Block b erased, and what st says written into it, each target's latest PREPARED, IMAGE_OK,
 * CONFIRMED and ABANDONED, USER_READY, and the records of types this version does not know that
 * the scan kept, as they are; then the BLOCK that has it take the record over, from seq on. The
 * next page is returned.
 */
static int roll_over(const struct flash_area *fa, int b, const struct boot_rec_state *st,
		     uint32_t *seq, unsigned int *page)
{
	unsigned int i = 0;
	int rc;

	rc = flash_area_erase(fa, b * BLOCK, BLOCK);
	for (int t = 0; rc == 0 && t < BOOT_TARGET_COUNT; t++) {
		const struct boot_slot *s = &st->slot[t];
		struct rec r = { .target = (uint8_t)t,
				 .image_seq = s->image_seq,
				 .sys_target = BOOT_TARGET_NONE };

		if (s->image_seq == 0)
			continue;
		/*
		 * The PREPARED keeps its own seq, which names the image: copied, it is a record
		 * of an earlier seq than any here, and applies as it did
		 */
		r.type = BOOT_REC_PREPARED;
		r.seq = s->image_seq;
		rc = put(fa, b, i++, &r);
		if (rc == 0 && s->image_ok) {
			r.type = BOOT_REC_IMAGE_OK;
			r.seq = (*seq)++;
			r.code = s->code;
			r.sys = s->sys;
			r.sys_target = s->sys_target;
			memcpy(r.text, s->version, sizeof(r.text));
			rc = put(fa, b, i++, &r);
		}
		if (rc == 0 && s->confirmed) {
			r.type = BOOT_REC_CONFIRMED;
			r.seq = (*seq)++;
			rc = put(fa, b, i++, &r);
		}
		if (rc == 0 && s->abandoned) {
			r.type = BOOT_REC_ABANDONED;
			r.seq = (*seq)++;
			rc = put(fa, b, i++, &r);
		}
	}
	if (rc == 0 && st->user_ready) {
		struct rec r = { .type = BOOT_REC_USER_READY,
				 .seq = (*seq)++,
				 .target = BOOT_TARGET_NONE,
				 .sys_target = BOOT_TARGET_NONE };

		rc = put(fa, b, i++, &r);
	}
	/* Under their own seqs, which still order them among the others */
	for (unsigned int k = 0; rc == 0 && k < s_unknowns; k++) {
		memset(s_page, 0xff, PAGE);
		memcpy(s_page, s_unknown[k].raw, BOOT_REC_SIZE);
		rc = flash_area_write(fa, b * BLOCK + i++ * PAGE, s_page, PAGE);
	}
	if (rc == 0) {
		struct rec r = { .type = BOOT_REC_BLOCK,
				 .seq = (*seq)++,
				 .target = BOOT_TARGET_NONE,
				 .sys_target = BOOT_TARGET_NONE };

		rc = put(fa, b, i++, &r);
	}
	*page = i;
	return rc;
}

int boot_rec_append(enum boot_rec_type type, enum boot_target target,
		    const struct boot_rec_image *code, const struct boot_rec_image *sys,
		    uint8_t sys_target, const char *version, uint32_t *seq_out)
{
	static struct boot_rec_state st;
	struct block blk[BLOCKS];
	const struct flash_area *fa;
	struct rec r = { .type = type, .target = target, .sys_target = BOOT_TARGET_NONE };
	unsigned int page;
	uint32_t seq;
	int b, rc;

	if (type < BOOT_REC_PREPARED || type > BOOT_REC_USER_READY ||
	    (type == BOOT_REC_USER_READY) != (target == BOOT_TARGET_NONE) ||
	    (target != BOOT_TARGET_NONE && target >= BOOT_TARGET_COUNT))
		return -EINVAL;
	k_mutex_lock(&s_lock, K_FOREVER);
	rc = flash_area_open(PART, &fa);
	if (rc != 0) {
		k_mutex_unlock(&s_lock);
		return rc;
	}
	rc = scan(fa, NULL, &st, blk);
	if (rc != 0)
		goto out;
	if (type != BOOT_REC_PREPARED && type != BOOT_REC_USER_READY &&
	    st.slot[target].image_seq == 0) {
		rc = -ENOENT;
		goto out;
	}
	seq = st.seq + 1;
	/*
	 * The block whose BLOCK is the latest goes on; with none, an empty record, the first one,
	 * which gets its BLOCK first. A full block, or one with no BLOCK, rolls over into the
	 * other.
	 */
	b = blk[1].taken > blk[0].taken ? 1 : 0;
	page = blk[b].used;
	if (blk[b].taken == 0 && page == 0) {
		struct rec m = { .type = BOOT_REC_BLOCK,
				 .seq = seq++,
				 .target = BOOT_TARGET_NONE,
				 .sys_target = BOOT_TARGET_NONE };

		rc = put(fa, b, page++, &m);
		if (rc != 0)
			goto out;
	} else if (page >= PAGES || blk[b].taken == 0) {
		b = blk[b].taken == 0 ? b : 1 - b;
		rc = roll_over(fa, b, &st, &seq, &page);
		if (rc != 0)
			goto out;
		if (page >= PAGES) {
			rc = -ENOSPC;
			goto out;
		}
	}
	r.seq = seq;
	if (type == BOOT_REC_PREPARED)
		r.image_seq = seq;
	else if (target != BOOT_TARGET_NONE)
		r.image_seq = st.slot[target].image_seq;
	if (type == BOOT_REC_IMAGE_OK) {
		if (code != NULL)
			r.code = *code;
		if (sys != NULL)
			r.sys = *sys;
		r.sys_target = sys_target;
		if (version != NULL)
			strncpy(r.text, version, sizeof(r.text) - 1);
	}
	rc = put(fa, b, page, &r);
	if (rc == 0 && seq_out != NULL)
		*seq_out = seq;
out:
	flash_area_close(fa);
	k_mutex_unlock(&s_lock);
	return rc;
}

int boot_rec_erase(void)
{
	const struct flash_area *fa;
	int rc;

	k_mutex_lock(&s_lock, K_FOREVER);
	rc = flash_area_open(PART, &fa);
	if (rc == 0) {
		rc = flash_area_erase(fa, 0, BLOCKS * BLOCK);
		flash_area_close(fa);
	}
	k_mutex_unlock(&s_lock);
	return rc;
}
