// SPDX-License-Identifier: GPL-3.0-only
/*
 * Copyright (c) 2026 Troy Mitchell <me@troy-y.org>
 *
 * sifli_bbm's five port functions over the flash file, on the host, see sysflash_bbm.h. They
 * keep the fake NAND's rules as the firmware's driver does (drivers/nand/nand_sim.c) and answer
 * as the firmware's port does (drivers/flash/flash_nand_bbm.c), so that sifli_bbm makes the
 * same table here as there, page for page: a QEMU run that starts on a new flash file then does
 * what the next one does, rather than spend its first instructions making the table, which
 * under -icount shows in every time it prints.
 */
#ifndef _GNU_SOURCE
#define _GNU_SOURCE
#endif

#include "sysflash_bbm.h"
#include "sysflash.h"

#include "../../drivers/flash/bbm_assert.h"

#include "../../drivers/include/janus/drivers/sim_nand_file.h"

/* hal_sifli's, by -iquote: no angle includes reach it */
#include "sifli_bbm.h"

#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

#define PAGES SIM_NAND_PAGES_PER_BLOCK

/* Not in hal_sifli's header: the physical block a logical one is at now (sifli_bbm.c) */
int bbm_get_phy_blk(uint16_t log_blk);

static int s_fd = -1;
static struct sim_nand_meta *s_meta;
static bool *s_changed;
/* sifli_bbm's own buffer, a page and its spare bytes, as the firmware gives it */
static uint8_t s_cache[SIM_NAND_PAGE_SIZE + SIM_NAND_SPARE_SIZE];

static bool bit(const uint8_t *bits, uint32_t n)
{
	return bits[n / 8] & (1u << (n % 8));
}

static void set_bit(uint8_t *bits, uint32_t n, bool on)
{
	if (on)
		bits[n / 8] |= 1u << (n % 8);
	else
		bits[n / 8] &= ~(1u << (n % 8));
}

/* len bytes at off of the file, all of them; 0, or -1 with errno set */
static int file_io(bool write, void *buf, size_t len, unsigned long long off)
{
	uint8_t *p = buf;

	while (len > 0) {
		ssize_t n = write ? pwrite(s_fd, p, len, (off_t)off) :
				    pread(s_fd, p, len, (off_t)off);

		if (n < 0 && errno == EINTR)
			continue;
		if (n <= 0) {
			if (n == 0)
				errno = EIO;
			return -1;
		}
		p += n;
		off += (unsigned long long)n;
		len -= (size_t)n;
	}
	return 0;
}

static unsigned long long spare_off(uint32_t n)
{
	return SIM_NAND_SPARE_OFF + (unsigned long long)n * SIM_NAND_SPARE_SIZE;
}

/* Whether page n reads as written, the ECC correcting what it can, as nand_sim.c reads it */
static bool reads_right(uint32_t n)
{
	for (uint32_t i = 0; i < s_meta->odd_count; i++) {
		if (s_meta->odd[i].page != n)
			continue;
		if (s_meta->odd[i].torn)
			return false;
		for (uint32_t s = 0; s < SIM_NAND_ECC_STEPS; s++) {
			if (s_meta->odd[i].flips[s] > SIM_NAND_ECC_BITS)
				return false;
		}
	}
	return true;
}

/* Page n written: data (all 0xff if NULL) and spare_len spare bytes, the rest of them 0xff */
static int put_page(uint32_t n, const uint8_t *data, const uint8_t *spare, uint32_t spare_len)
{
	uint8_t sp[SIM_NAND_SPARE_SIZE];

	memset(sp, 0xff, sizeof(sp));
	if (spare_len)
		memcpy(sp, spare, spare_len);
	if (data == NULL) {
		memset(s_cache, 0xff, SIM_NAND_PAGE_SIZE);
		data = s_cache;
	}
	if (file_io(true, (void *)data, SIM_NAND_PAGE_SIZE,
		    (unsigned long long)n * SIM_NAND_PAGE_SIZE) != 0 ||
	    file_io(true, sp, sizeof(sp), spare_off(n)) != 0) {
		fprintf(stderr, "sysflash: bbm: page %u: %s\n", n, strerror(errno));
		return -1;
	}
	set_bit(s_meta->written, n, true);
	*s_changed = true;
	sysflash_writes++;
	return 0;
}

int port_read_page(int blk, int page, int offset, uint8_t *buff, uint32_t size, uint8_t *spare,
		   uint32_t spare_len)
{
	uint32_t n = (uint32_t)blk * PAGES + (uint32_t)page;

	if (blk < 0 || (uint32_t)blk >= SIM_NAND_BLOCKS || page < 0 || (uint32_t)page >= PAGES ||
	    offset < 0 || (uint32_t)offset + size > SIM_NAND_PAGE_SIZE ||
	    spare_len > SIM_NAND_SPARE_SIZE || !reads_right(n))
		return 0;
	if (!bit(s_meta->written, n)) {
		memset(buff, 0xff, size);
		if (spare_len)
			memset(spare, 0xff, spare_len);
		return (int)size;
	}
	if (file_io(false, buff, size,
		    (unsigned long long)n * SIM_NAND_PAGE_SIZE + (unsigned int)offset) != 0 ||
	    (spare_len && file_io(false, spare, spare_len, spare_off(n)) != 0))
		return 0;
	return (int)size;
}

static bool erased(const uint8_t *p, size_t len)
{
	for (size_t i = 0; i < len; i++) {
		if (p[i] != 0xff)
			return false;
	}
	return true;
}

/*
 * As the firmware's port: a page all 0xff with no spare bytes is left erased. A worn block's
 * write fails with its page left as it was, where the fake NAND leaves it torn: the host never
 * writes a block the firmware has seen wear out, which the table it reads has swapped already.
 */
int port_write_page(int blk, int page, uint8_t *data, uint8_t *spare, uint32_t spare_len)
{
	uint32_t n = (uint32_t)blk * PAGES + (uint32_t)page;

	if (spare == NULL && erased(data, SIM_NAND_PAGE_SIZE))
		return SIM_NAND_PAGE_SIZE;
	if (bit(s_meta->worn, (uint32_t)blk))
		return RET_P_FAIL;
	if (bit(s_meta->written, n) || spare_len > SIM_NAND_SPARE_SIZE) {
		fprintf(stderr, "sysflash: bbm: block %d page %d written again\n", blk, page);
		return RET_ERROR;
	}
	return put_page(n, data, spare, spare_len) == 0 ? (int)SIM_NAND_PAGE_SIZE : RET_ERROR;
}

int bbm_get_bb(int blk)
{
	uint32_t n = (uint32_t)blk * PAGES;
	uint8_t mark = 0xff;

	if (bit(s_meta->written, n) && file_io(false, &mark, 1, spare_off(n)) != 0)
		return 1;
	return mark != 0xff;
}

int bbm_mark_bb(int blk)
{
	static const uint8_t mark;
	uint32_t n = (uint32_t)blk * PAGES;

	/* The mark is the first spare byte of the block's first page, written or not */
	if (!bit(s_meta->written, n))
		return put_page(n, NULL, &mark, 1);
	if (file_io(true, (void *)&mark, 1, spare_off(n)) != 0)
		return -1;
	*s_changed = true;
	sysflash_writes++;
	return 0;
}

int port_erase_block(int blk)
{
	uint32_t n0 = (uint32_t)blk * PAGES, kept = 0;

	if (bit(s_meta->worn, (uint32_t)blk) || bbm_get_bb(blk))
		return RET_E_FAIL;
	for (uint32_t i = 0; i < PAGES; i++)
		set_bit(s_meta->written, n0 + i, false);
	for (uint32_t i = 0; i < s_meta->odd_count; i++) {
		if (s_meta->odd[i].page - n0 >= PAGES)
			s_meta->odd[kept++] = s_meta->odd[i];
	}
	memset(&s_meta->odd[kept], 0, (s_meta->odd_count - kept) * sizeof(s_meta->odd[0]));
	s_meta->odd_count = kept;
	*s_changed = true;
	sysflash_writes++;
	return 0;
}

void nand_bbm_assert(const char *file, int line)
{
	fprintf(stderr, "sysflash: sifli_bbm gave up at %s:%d\n", file, line);
	abort();
}

int sysflash_bbm_start(int fd, struct sim_nand_meta *m, bool *changed)
{
	s_fd = fd;
	s_meta = m;
	s_changed = changed;
	sysflash_bbm_forget();
	bbm_set_page_size(SIM_NAND_PAGE_SIZE);
	bbm_set_blk_size(SIM_NAND_PAGE_SIZE * PAGES);
	if (sif_bbm_init(SIM_NAND_SIZE, s_cache) != 0) {
		fprintf(stderr, "sysflash: sifli_bbm did not start\n");
		return -1;
	}
	return 0;
}

uint32_t sysflash_bbm_block(uint32_t blk)
{
	return (uint32_t)bbm_get_phy_blk((uint16_t)blk);
}
