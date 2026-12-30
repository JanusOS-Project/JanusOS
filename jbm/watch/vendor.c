// SPDX-License-Identifier: GPL-3.0-only
/*
 * Copyright (c) 2026 Troy Mitchell <me@troy-y.org>
 *
 * Reading the original image, see vendor.h. Two passes over it, a chunk at a time, each chunk
 * read again from a little short of the last one's end so that nothing looked for is cut: the
 * first finds the keys and the partition table, the second the words that hold the name's key's
 * address, of which the one in the device info's pool has the rest around it.
 */
#include "jbm/watch/vendor.h"

#include "jbm/guard/bytes.h"
#include "jbm/guard/region.h"

#include "osal/osal.h"

#include <errno.h>
#include <stdbool.h>
#include <string.h>

/* Where the HCPU runs the image, which the addresses in it are of */
#define CODE_ALIAS 0x10000000u
#define CHUNK	   4096u
/* Read again of the chunk before: the longest key, with its NUL */
#define OVERLAP 16u
/* Of each key, the places it is found at, as many as are kept */
#define CANDIDATES 8
/* How far before the pool the LDR may be, and how far past the pool the version ends */
#define LDR_REACH  1024u
#define POOL_AFTER 96u
/* How far after the LDR the MOVW may be, and after the MOVW its STRH */
#define MOVW_REACH 64u
#define STRH_REACH 16u

/* RT-Thread FAL's entries, the format of the watch's own partition table */
#define FAL_ENTRY  0x74u
#define FAL_NAME   0x04u
#define FAL_FLASH  0x1cu
#define FAL_OFFSET 0x68u
#define FAL_SIZE   0x6cu
#define FAL_MAX	   32
#define FAL_TABLES 4

enum {
	KEY_NAME,
	KEY_TYPE,
	KEY_VERSION,
	KEYS
};

static const char *const s_keys[KEYS] = { "device_name", "device_type_id", "sw_verno" };

static struct {
	uint8_t chunk[CHUNK];
	uint8_t win[LDR_REACH + POOL_AFTER];
	uint32_t key[KEYS][CANDIDATES];
	uint8_t keys[KEYS];
	uint32_t fal[FAL_TABLES];
	uint8_t fals;
} s;

static void add(uint32_t *list, uint8_t *n, uint8_t max, uint32_t at)
{
	for (uint8_t i = 0; i < *n; i++) {
		if (list[i] == at)
			return;
	}
	if (*n < max)
		list[(*n)++] = at;
}

/* Pass 1 on a chunk at of n bytes: each key with its NUL, and each "01PE" a word's start */
static void find_keys(uint32_t at, size_t n)
{
	for (size_t i = 0; i < n; i++) {
		for (int k = 0; k < KEYS; k++) {
			size_t len = strlen(s_keys[k]) + 1;

			if (i + len <= n && s.chunk[i] == (uint8_t)s_keys[k][0] &&
			    memcmp(&s.chunk[i], s_keys[k], len) == 0)
				add(s.key[k], &s.keys[k], CANDIDATES, at + i);
		}
		if ((at + i) % 4 == 0 && i + 4 <= n && memcmp(&s.chunk[i], "01PE", 4) == 0)
			add(s.fal, &s.fals, FAL_TABLES, at + i);
	}
}

/* Whether addr is the code's address of one of key's places */
static bool is_key(int key, uint32_t addr)
{
	for (uint8_t i = 0; i < s.keys[key]; i++) {
		if (addr == CODE_ALIAS + s.key[key][i])
			return true;
	}
	return false;
}

/* The text at p, printable and NUL-terminated in less than max: its length, 0 if it is not */
static size_t text(const uint8_t *p, size_t max)
{
	for (size_t i = 0; i < max; i++) {
		if (p[i] == '\0')
			return i;
		if (p[i] < 0x20 || p[i] > 0x7e)
			return 0;
	}
	return 0;
}

static bool wide(uint16_t h)
{
	return (h >> 11) >= 0x1d;
}

/* The register a STRH at p stores, or -1 if it is no STRH */
static int strh_reg(const uint8_t *p)
{
	uint16_t h = bytes_le16(p), h2 = bytes_le16(p + 2);

	if ((h & 0xf800) == 0x8000 || (h & 0xfe00) == 0x5200)
		return h & 7;
	if ((h & 0xfff0) == 0xf8a0 || (h & 0xfff0) == 0xf820)
		return h2 >> 12;
	return -1;
}

/*
 * The number a MOVW sets at most MOVW_REACH bytes from the instruction at o of the window,
 * which a STRH stores soon after, o to end; 0 if none
 */
static uint32_t movw_stored(size_t o, size_t end)
{
	for (size_t i = o; i + 4 <= end && i < o + MOVW_REACH;) {
		uint16_t h = bytes_le16(&s.win[i]), h2 = bytes_le16(&s.win[i + 2]);

		if ((h & 0xfbf0) == 0xf240 && !(h2 & 0x8000)) {
			uint32_t imm = (h & 0xfu) << 12 | ((h >> 10) & 1u) << 11 |
				       ((h2 >> 12) & 7u) << 8 | (h2 & 0xffu);
			int rd = (h2 >> 8) & 0xf;

			for (size_t j = i + 4; j + 4 <= end && j < i + 4 + STRH_REACH;) {
				if (strh_reg(&s.win[j]) == rd)
					return imm;
				j += wide(bytes_le16(&s.win[j])) ? 4 : 2;
			}
		}
		i += wide(h) ? 4 : 2;
	}
	return 0;
}

/* The device info's number: the MOVW after the LDR of the pool at pool of the window from base */
static uint32_t type_id(uint32_t base, size_t pool)
{
	for (size_t o = 0; o + 4 <= pool; o += 2) {
		uint16_t h = bytes_le16(&s.win[o]), h2 = bytes_le16(&s.win[o + 2]);
		uint32_t pc = ((base + (uint32_t)o + 4) & ~3u), to;
		uint32_t id;

		/* LDR (literal), 16 bit, and 32 bit adding or taking off */
		if ((h & 0xf800) == 0x4800)
			to = pc + (h & 0xffu) * 4;
		else if (h == 0xf8df)
			to = pc + (h2 & 0xfffu);
		else if (h == 0xf85f)
			to = pc - (h2 & 0xfffu);
		else
			continue;
		if (to != base + pool)
			continue;
		id = movw_stored(o, pool);
		if (id != 0)
			return id;
	}
	return 0;
}

/* The pool at off of the image of len bytes, if it is the device info's: 0, *vi filled in */
static int pool_at(vendor_read_fn read, void *user, uint32_t len, uint32_t off,
		   struct vendor_info *vi)
{
	uint32_t base = off > LDR_REACH ? off - LDR_REACH : 0;
	size_t n = MIN((size_t)(len - base), sizeof(s.win)), pool = off - base;
	size_t name, version, p;
	int rc;

	rc = read(base, s.win, n, user);
	if (rc != 0)
		return rc;
	name = pool + 4 < n ? text(&s.win[pool + 4], MIN(n - pool - 4, VENDOR_NAME)) : 0;
	if (name == 0)
		return -ENOENT;
	p = pool + 4 + ROUND_UP(name + 1, 4);
	if (p + 8 >= n || !is_key(KEY_TYPE, bytes_le32(&s.win[p])) ||
	    !is_key(KEY_VERSION, bytes_le32(&s.win[p + 4])))
		return -ENOENT;
	version = text(&s.win[p + 8], MIN(n - p - 8, VENDOR_VERSION));
	if (version == 0)
		return -ENOENT;
	vi->type_id = type_id(base, pool);
	if (vi->type_id == 0)
		return -ENOENT;
	memcpy(vi->name, &s.win[pool + 4], name + 1);
	memcpy(vi->version, &s.win[p + 8], version + 1);
	return 0;
}

/*
 * The partition table at off: its entries with an offset and a size on the flash its first such
 * entry is on, into *vi. 0, or -ENOENT if it is not one
 */
static int fal_at(vendor_read_fn read, void *user, uint32_t len, uint32_t off,
		  struct vendor_info *vi)
{
	char flash[VENDOR_PART_NAME] = "";
	uint8_t *e = s.win;
	int n = 0, rc;

	vi->parts = 0;
	for (; n < FAL_MAX && off + FAL_ENTRY <= len; n++, off += FAL_ENTRY) {
		struct vendor_part *p = &vi->part[vi->parts];
		uint32_t base, size;
		size_t name;

		rc = read(off, e, FAL_ENTRY, user);
		if (rc != 0)
			return rc;
		name = text(&e[FAL_NAME], VENDOR_PART_NAME);
		if (memcmp(e, "01PE", 4) != 0 || name == 0 ||
		    text(&e[FAL_FLASH], VENDOR_PART_NAME) == 0)
			break;
		base = bytes_le32(&e[FAL_OFFSET]);
		size = bytes_le32(&e[FAL_SIZE]);
		if (base == 0 || size == 0 || base + size < base || vi->parts == VENDOR_PARTS)
			continue;
		if (flash[0] == '\0')
			memcpy(flash, &e[FAL_FLASH], sizeof(flash));
		else if (strncmp(flash, (const char *)&e[FAL_FLASH], sizeof(flash)) != 0)
			continue;
		memcpy(p->name, &e[FAL_NAME], name + 1);
		p->base = base;
		p->size = size;
		vi->parts++;
	}
	return vi->parts != 0 ? 0 : -ENOENT;
}

int vendor_info_scan(vendor_read_fn read, void *user, uint32_t len, struct vendor_info *vi)
{
	int rc = -ENOENT;

	memset(vi, 0, sizeof(*vi));
	memset(s.keys, 0, sizeof(s.keys));
	s.fals = 0;
	for (uint32_t at = 0; at < len; at += CHUNK - OVERLAP) {
		size_t n = MIN(CHUNK, len - at);
		int err = read(at, s.chunk, n, user);

		if (err != 0)
			return err;
		find_keys(at, n);
		osal_wdog_feed();
		if (n < CHUNK)
			break;
	}
	for (uint8_t i = 0; i < s.fals; i++) {
		int err = fal_at(read, user, len, s.fal[i], vi);

		if (err == 0)
			break;
		if (err != -ENOENT)
			return err;
	}
	if (s.keys[KEY_NAME] == 0 || s.keys[KEY_TYPE] == 0 || s.keys[KEY_VERSION] == 0)
		return -ENOENT;
	for (uint32_t at = 0; at < len && rc == -ENOENT; at += CHUNK - OVERLAP) {
		size_t n = MIN(CHUNK, len - at);
		int err = read(at, s.chunk, n, user);

		if (err != 0)
			return err;
		/* Each word's start of the image, once: the overlap is a multiple of 4 */
		for (size_t i = at == 0 ? 0 : OVERLAP; i + 4 <= n && rc == -ENOENT; i += 4) {
			if (is_key(KEY_NAME, bytes_le32(&s.chunk[i]))) {
				rc = pool_at(read, user, len, at + (uint32_t)i, vi);
				if (rc == 0)
					break;
				if (rc != -ENOENT)
					return rc;
			}
		}
		osal_wdog_feed();
		if (n < CHUNK)
			break;
	}
	return rc;
}

static int flash_read_at(uint32_t off, void *buf, size_t len, void *user)
{
	return region_flash_read(*(const uint32_t *)user + off, buf, len);
}

int vendor_info_at(uint32_t off, uint32_t len, struct vendor_info *vi)
{
	return vendor_info_scan(flash_read_at, &off, len, vi);
}
