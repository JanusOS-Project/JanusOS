// SPDX-License-Identifier: GPL-3.0-only
/*
 * Copyright (c) 2026 Troy Mitchell <me@troy-y.org>
 *
 * nandrestore: the whole chip put back as a backup of it has it, block by block over the serial
 * line, for development, through the raw NAND (janus/drivers/nand.h) only: no flash device
 * and no sifli_bbm, whose table may be what is to be put back. nandrestore.py drives it, and
 * decides which blocks to send and in which order; this end reads the chip and writes what it is
 * sent.
 * Its answers are log lines, "nandrestore: ..."; what it reads are lines, and a block's bytes:
 *
 *   (start)        "ready BLOCKS PAGES PAGE SPARE": the chip's blocks, pages a block, and
 *                  bytes and spare bytes a page
 *   info           the same line again, for a host on the line only after it started
 *   sums FIRST N   "sum B CRC" for each block from FIRST, the CRC-32 of its pages' data and spare
 *                  bytes in turn, as they read; "sum B bad" for one with a page that does not
 *   marks FIRST N  "mark B bad" for each block from FIRST the chip has marked bad, "mark B ok"
 *                  for one it has not, "mark B unread" for one whose mark does not read: a
 *                  backup of the data alone has no mark, so the chip's stands
 *   data only      the chip's data compared, its spare bytes not: what is sent still has its
 *                  pages' spare bytes, all 0xff for a backup of the chip's data alone, and a page
 *                  of it is written as sent with the chip making its own spare bytes; reads back
 *                  and sums are of the data only, "data only" answered
 *   data all       data and spare bytes compared again, "data all" answered
 *   put B CRC      a block to put back: "put B refused WHY" for blocks 2 to 5, any it may not
 *                  change and one the chip has marked bad, else "put B send", then its pages'
 *                  data and spare bytes in chunks of 4096 bytes, each answered "got END" once
 *                  in. Then "put B short" if the bytes stopped coming, "put B damaged" if they
 *                  do not have CRC, "put B same" if the block reads as they are already,
 *                  "put B written" once erased, its pages but those all 0xff written and read
 *                  back right, or "put B failed WHAT RC"
 *   end            "done", and it exits
 *
 * An empty line is let by, for the host to begin a command on a line of its own after bytes
 * that went wrong.
 *
 * It writes only what it is sent: nandrestore.py sends no block without --write. Blocks 2 to 5,
 * the boot loader, are never written, whatever the devicetree lets the raw NAND change
 * (watch.overlay).
 */
#include "janus/drivers/nand.h"

#include <zephyr/device.h>
#include <zephyr/devicetree.h>
#include <zephyr/drivers/uart.h>
#include <zephyr/kernel.h>
#include <zephyr/logging/log.h>
#include <zephyr/sys/crc.h>

#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

LOG_MODULE_REGISTER(nandrestore, CONFIG_JANUS_NANDRESTORE_LOG_LEVEL);

#define PAGE_MAX  4096
#define SPARE_MAX 256
#define PAGES_MAX 128
#define CHUNK	  4096
/* How long the bytes of a block may stop before it counts as cut short */
#define IDLE_MS 2000
/* The boot loader, never written */
#define PROTECTED_FIRST 2
#define PROTECTED_LAST	5

static const struct device *const s_nand = DEVICE_DT_GET(DT_NODELABEL(nand));
static const struct device *const s_uart = DEVICE_DT_GET(DT_CHOSEN(zephyr_console));

static uint8_t s_block[PAGES_MAX * (PAGE_MAX + SPARE_MAX)];
static uint8_t s_page[PAGE_MAX + SPARE_MAX];
/* The chip's data compared, its spare bytes not: a backup of its data alone, whose pages'
 * spare bytes are all 0xff, is written with the chip making its own ("data only") */
static bool s_data_only;

/*
 * A byte from the line, waiting until the uptime until, or for ever if it is negative. The
 * watch's UART has no buffer behind a polled read, and at 1 Mbaud a byte comes every 10 us: it
 * is polled without sleeping, as ramboot's stage1 does.
 */
static bool get_byte(uint8_t *c, int64_t until)
{
	while (uart_poll_in(s_uart, c) != 0) {
		if (until >= 0 && k_uptime_get() >= until)
			return false;
		k_busy_wait(1);
	}
	return true;
}

/* A line, without its end, cut to size - 1 */
static void get_line(char *buf, size_t size)
{
	size_t n = 0;
	uint8_t c;

	for (;;) {
		(void)get_byte(&c, -1);
		if (c == '\n')
			break;
		if (c != '\r' && n + 1 < size)
			buf[n++] = (char)c;
	}
	buf[n] = '\0';
}

static uint32_t page_bytes(const struct nand_info *ni)
{
	return ni->page_size + ni->spare_size;
}

/* How many bytes of a page are compared: its data alone, or its data and spare bytes */
static size_t compared_bytes(const struct nand_info *ni)
{
	return s_data_only ? ni->page_size : page_bytes(ni);
}

/* Page p of block b, data then spare bytes, into to; false if it does not read */
static bool read_page(const struct nand_info *ni, uint32_t b, uint32_t p, uint8_t *to)
{
	return nand_read(s_nand, b, p, 0, to, ni->page_size, to + ni->page_size, ni->spare_size) >=
	       0;
}

/* The block's CRC-32 as it reads; false if a page of it does not */
static bool block_sum(const struct nand_info *ni, uint32_t b, uint32_t *crc)
{
	*crc = 0;
	for (uint32_t p = 0; p < ni->pages_per_block; p++) {
		if (!read_page(ni, b, p, s_page))
			return false;
		*crc = crc32_ieee_update(*crc, s_page, compared_bytes(ni));
	}
	return true;
}

static bool all_ff(const uint8_t *p, size_t len)
{
	for (size_t i = 0; i < len; i++) {
		if (p[i] != 0xff)
			return false;
	}
	return true;
}

/* Whether block b reads as s_block has it */
static bool reads_as_sent(const struct nand_info *ni, uint32_t b)
{
	for (uint32_t p = 0; p < ni->pages_per_block; p++) {
		if (!read_page(ni, b, p, s_page) ||
		    memcmp(s_page, s_block + p * page_bytes(ni), compared_bytes(ni)) != 0)
			return false;
	}
	return true;
}

static void sums(const struct nand_info *ni, uint32_t first, uint32_t n)
{
	for (uint32_t b = first; b < first + n && b < ni->blocks; b++) {
		uint32_t crc;

		if (block_sum(ni, b, &crc))
			LOG_INF("sum %u %08x", b, crc);
		else
			LOG_INF("sum %u bad", b);
	}
}

static void marks(const struct nand_info *ni, uint32_t first, uint32_t n)
{
	for (uint32_t b = first; b < first + n && b < ni->blocks; b++) {
		int rc = nand_is_bad(s_nand, b);

		LOG_INF("mark %u %s", b, rc > 0 ? "bad" : rc < 0 ? "unread" : "ok");
	}
}

/* The block's bytes off the line into s_block, len of them; false if they stopped coming */
static bool receive(size_t len)
{
	for (size_t off = 0; off < len; off += CHUNK) {
		size_t n = MIN((size_t)CHUNK, len - off);

		for (size_t i = 0; i < n; i++) {
			if (!get_byte(&s_block[off + i], k_uptime_get() + IDLE_MS))
				return false;
		}
		LOG_INF("got %u", (unsigned int)(off + n));
	}
	return true;
}

/* Block b erased and the pages of s_block but those all 0xff written; 0 or the step's error */
static int write_block(const struct nand_info *ni, uint32_t b, const char **what)
{
	int rc;

	*what = "erase";
	rc = nand_erase(s_nand, b);
	if (rc != 0)
		return rc;
	*what = "write";
	for (uint32_t p = 0; p < ni->pages_per_block; p++) {
		const uint8_t *at = s_block + p * page_bytes(ni);

		if (all_ff(at, page_bytes(ni)))
			continue;
		rc = nand_write(s_nand, b, p, at, at + ni->page_size, ni->spare_size);
		if (rc != 0)
			return rc;
	}
	*what = "read back";
	return reads_as_sent(ni, b) ? 0 : -EIO;
}

static void put(const struct nand_info *ni, uint32_t b, uint32_t crc)
{
	size_t len = (size_t)ni->pages_per_block * page_bytes(ni);
	const char *what;
	int rc;

	if (b >= ni->blocks) {
		LOG_INF("put %u refused not in the chip", b);
		return;
	}
	if (b >= PROTECTED_FIRST && b <= PROTECTED_LAST) {
		LOG_INF("put %u refused the vendor's boot loader", b);
		return;
	}
	if (!nand_may_change(s_nand, b)) {
		LOG_INF("put %u refused not writable", b);
		return;
	}
	/* An erase would clear the mark, and the block be taken for a good one after */
	rc = nand_is_bad(s_nand, b);
	if (rc != 0) {
		LOG_INF("put %u refused %s", b, rc > 0 ? "marked bad" : "its mark does not read");
		return;
	}
	LOG_INF("put %u send", b);
	if (!receive(len)) {
		LOG_INF("put %u short", b);
		return;
	}
	if (crc32_ieee(s_block, len) != crc) {
		LOG_INF("put %u damaged", b);
		return;
	}
	if (reads_as_sent(ni, b)) {
		LOG_INF("put %u same", b);
		return;
	}
	rc = write_block(ni, b, &what);
	if (rc != 0)
		LOG_INF("put %u failed %s %d", b, what, rc);
	else
		LOG_INF("put %u written", b);
}

static void ready(const struct nand_info *ni)
{
	LOG_INF("ready %u %u %u %u", ni->blocks, ni->pages_per_block, ni->page_size,
		ni->spare_size);
}

int main(void)
{
	const struct nand_info *ni;
	char line[64];

	if (!device_is_ready(s_nand) || !device_is_ready(s_uart)) {
		LOG_INF("no raw NAND, or no line");
		exit(1);
	}
	ni = nand_info(s_nand);
	if (ni->page_size > PAGE_MAX || ni->spare_size > SPARE_MAX ||
	    ni->pages_per_block > PAGES_MAX) {
		LOG_INF("a chip of blocks larger than this program takes");
		exit(1);
	}
	ready(ni);
	for (;;) {
		unsigned int a, b;

		get_line(line, sizeof(line));
		if (sscanf(line, "sums %u %u", &a, &b) == 2) {
			sums(ni, a, b);
		} else if (sscanf(line, "marks %u %u", &a, &b) == 2) {
			marks(ni, a, b);
		} else if (sscanf(line, "put %u %x", &a, &b) == 2) {
			put(ni, a, b);
		} else if (!strcmp(line, "info")) {
			ready(ni);
		} else if (!strcmp(line, "data only")) {
			s_data_only = true;
			LOG_INF("data only");
		} else if (!strcmp(line, "data all")) {
			s_data_only = false;
			LOG_INF("data all");
		} else if (line[0] == '\0') {
			continue;
		} else if (!strcmp(line, "end")) {
			LOG_INF("done");
			exit(0);
		} else {
			LOG_INF("what? %s", line);
		}
	}
	return 0;
}
