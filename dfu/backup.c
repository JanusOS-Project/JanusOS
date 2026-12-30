// SPDX-License-Identifier: GPL-3.0-only
/*
 * Copyright (c) 2026 Troy Mitchell <me@troy-y.org>
 *
 * The backup, our own messages on the DFU link: the receiver, the web page, pulls the NAND page by
 * page, as it is, spare bytes and all.
 *
 *   BACKUP_INFO      ([offset, size])           -> BACKUP_INFO_RSP
 *   BACKUP_READ      (first page, count)        -> count BACKUP_PAGE, then BACKUP_READ_DONE
 *   BACKUP_END       (status)                   -> BACKUP_END_RSP
 *
 * BACKUP_INFO: what the receiver is to read, offset and size in bytes from the chip's start (4
 * each), which the progress JBM shows is counted over; none, or a size of 0, for the
 * whole chip. A receiver of before sends none.
 *
 * BACKUP_INFO_RSP: result (2), version 1 (2), page size, spare size, pages a block, blocks (4
 * each), ID length (1), ID (8), 3 spare bytes. Result 0 ready, DFU_ERR_NOT_READY not answered
 * on the watch yet (ask again), DFU_ERR_USER_REJECT turned down on the watch.
 *
 * BACKUP_PAGE: page number, counted over the whole chip (4), flags (1: bit 0 the block is
 * marked bad, bit 1 more bits wrong than the ECC corrects, bit 2 the page could not be read),
 * bits the ECC corrected, at most 255 (1), data length (2), spare length (2), 2 spare bytes, the
 * CRC-32 of data and spare bytes (4), the data, the spare bytes. A page that could not be read
 * has neither.
 *
 * BACKUP_READ_DONE: result (2), 2 spare bytes, the page after the last one sent (4). A count
 * is cut to a block, and to the end of the chip.
 *
 * BACKUP_END's status: 0 the receiver has the whole of it; else why it has not, 1 it was
 * stopped, 2 a page did not come whole, 3 this end could not read, 4 the receiver could not keep
 * it, 5 it was another chip's (a receiver of before sends 1 for all of them).
 *
 * A receiver that lost the link asks again from where it was: nothing here keeps state
 * between two reads.
 */
#include "dfu_internal.h"

#include <errno.h>
#include <string.h>

#define BACKUP_VERSION 1
#define PAGE_HEAD      16

#define FLAG_BAD      0x01
#define FLAG_ECC_FAIL 0x02
#define FLAG_READ_ERR 0x04

static struct {
	const struct dfu_backup *b;
	bool declined;
	/* The pages the receiver reads, as BACKUP_INFO said: the progress's */
	uint32_t from, count;
	uint8_t page[PAGE_HEAD + 4096 + 256];
} s;

static uint32_t total_pages(void)
{
	return s.b->pages_per_block * s.b->blocks;
}

/* The pages of offset and size bytes, cut to the chip; the whole chip for a size of 0 */
static void set_range(uint32_t offset, uint32_t size)
{
	uint32_t total = total_pages();
	uint64_t end = ((uint64_t)offset + size + s.b->page_size - 1) / s.b->page_size;

	s.from = 0;
	s.count = total;
	if (size == 0)
		return;
	s.from = offset / s.b->page_size < total ? offset / s.b->page_size : total;
	s.count = (uint32_t)(end < total ? end : total) - s.from;
}

static void send_info(const uint8_t *body, size_t len)
{
	uint8_t r[32] = { 0 };

	if (s.b)
		set_range(len >= 8 ? get_le32(&body[0]) : 0, len >= 8 ? get_le32(&body[4]) : 0);

	put_le16(&r[0], s.b ? DFU_ERR_NONE : s.declined ? DFU_ERR_USER_REJECT : DFU_ERR_NOT_READY);
	put_le16(&r[2], BACKUP_VERSION);
	if (s.b) {
		put_le32(&r[4], s.b->page_size);
		put_le32(&r[8], s.b->spare_size);
		put_le32(&r[12], s.b->pages_per_block);
		put_le32(&r[16], s.b->blocks);
		r[20] = s.b->nand_id_len;
		memcpy(&r[21], s.b->nand_id, s.b->nand_id_len);
	}
	dfu_send(DFU_MSG_BACKUP_INFO_RSP, r, sizeof(r));
}

/* One page into s.page, as BACKUP_PAGE has it; its length */
static size_t read_page(uint32_t index, int bad)
{
	const struct dfu_backup *b = s.b;
	uint32_t block = index / b->pages_per_block, page = index % b->pages_per_block;
	uint8_t *data = &s.page[PAGE_HEAD], *spare = data + b->page_size;
	uint32_t dlen = b->page_size, slen = b->spare_size;
	uint8_t flags = bad ? FLAG_BAD : 0, corrected = 0;
	int ret;

	ret = b->read_page(block, page, data, spare, b->user);
	if (ret == -EBADMSG) {
		flags |= FLAG_ECC_FAIL;
	} else if (ret < 0) {
		flags |= FLAG_READ_ERR;
		dlen = 0;
		slen = 0;
	} else {
		corrected = ret > 255 ? 255 : (uint8_t)ret;
	}
	memset(s.page, 0, PAGE_HEAD);
	put_le32(&s.page[0], index);
	s.page[4] = flags;
	s.page[5] = corrected;
	put_le16(&s.page[6], (uint16_t)dlen);
	put_le16(&s.page[8], (uint16_t)slen);
	put_le32(&s.page[12], dfu_crc32(dfu_crc32(0, data, dlen), spare, slen));
	/* A page not read has no spare bytes either: they would follow no data */
	if (dlen == 0)
		return PAGE_HEAD;
	return PAGE_HEAD + dlen + slen;
}

static void send_done(uint16_t result, uint32_t next)
{
	uint8_t r[8] = { 0 };

	put_le16(&r[0], result);
	put_le32(&r[4], next);
	dfu_send(DFU_MSG_BACKUP_READ_DONE, r, sizeof(r));
}

static void on_read(const uint8_t *body, size_t len)
{
	uint32_t first, count, total;
	int bad = 0;

	if (len < 8)
		return;
	first = get_le32(&body[0]);
	count = get_le32(&body[4]);
	if (s.b == NULL) {
		send_done(s.declined ? DFU_ERR_USER_REJECT : DFU_ERR_NOT_READY, first);
		return;
	}
	total = total_pages();
	if (first >= total) {
		send_done(DFU_ERR_PARAMETER_INVALID, first);
		return;
	}
	if (count > s.b->pages_per_block)
		count = s.b->pages_per_block;
	if (count > total - first)
		count = total - first;

	for (uint32_t i = first; i < first + count; i++) {
		size_t n;

		if (i == first || i % s.b->pages_per_block == 0)
			bad = s.b->is_bad(i / s.b->pages_per_block, s.b->user) > 0;
		n = read_page(i, bad);
		if (dfu_send(DFU_MSG_BACKUP_PAGE, s.page, n) != 0)
			return;
		/* Only the receiver's range counts: not a page it peeks at outside it */
		if (s.b->progress && i >= s.from && i - s.from < s.count)
			s.b->progress(i + 1 - s.from, s.count, s.b->user);
	}
	send_done(DFU_ERR_NONE, first + count);
}

static void on_end(const uint8_t *body, size_t len)
{
	static const int why[] = { 0, -ECANCELED, -EBADMSG, -EIO, -ENOSPC, -EXDEV };
	const struct dfu_backup *b = s.b;
	uint8_t r[2] = { 0 };
	uint16_t status;

	dfu_send(DFU_MSG_BACKUP_END_RSP, r, sizeof(r));
	if (b == NULL || len < 2)
		return;
	status = get_le16(body);
	s.b = NULL;
	b->end(status < sizeof(why) / sizeof(why[0]) ? why[status] : -ECANCELED, b->user);
}

bool dfu_backup_handle(uint16_t id, const uint8_t *body, size_t len)
{
	switch (id) {
	case DFU_MSG_BACKUP_INFO:
		send_info(body, len);
		return true;
	case DFU_MSG_BACKUP_READ:
		on_read(body, len);
		return true;
	case DFU_MSG_BACKUP_END:
		on_end(body, len);
		return true;
	default:
		return false;
	}
}

int dfu_backup_offer(const struct dfu_backup *b)
{
	if (b == NULL || b->page_size == 0 || b->page_size > 4096 || b->spare_size > 256 ||
	    b->pages_per_block == 0 || b->blocks == 0 || b->nand_id_len > sizeof(b->nand_id) ||
	    b->read_page == NULL || b->is_bad == NULL || b->end == NULL)
		return -EINVAL;
	s.b = b;
	s.declined = false;
	set_range(0, 0);
	return 0;
}

void dfu_backup_decline(void)
{
	s.b = NULL;
	s.declined = true;
}

uint32_t dfu_crc32(uint32_t crc, const void *data, size_t len)
{
	static uint32_t table[256];
	const uint8_t *p = data;

	/* The reflected polynomial 0xedb88320, a table made the first time */
	if (table[1] == 0) {
		for (uint32_t i = 0; i < 256; i++) {
			uint32_t c = i;

			for (int k = 0; k < 8; k++)
				c = c & 1 ? 0xedb88320 ^ (c >> 1) : c >> 1;
			table[i] = c;
		}
	}
	crc = ~crc;
	while (len--)
		crc = table[(crc ^ *p++) & 0xff] ^ (crc >> 8);
	return ~crc;
}
