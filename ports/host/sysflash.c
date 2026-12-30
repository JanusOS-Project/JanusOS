// SPDX-License-Identifier: GPL-3.0-only
/*
 * Copyright (c) 2026 Troy Mitchell <me@troy-y.org>
 *
 * The simulator's flash file before the firmware starts, see sysflash.h. Built against the
 * host's C library for the bridge and the image builder.
 *
 * The file is the fake NAND's (janus/drivers/sim_nand_file.h): /sys goes in a block at a time,
 * compared before written, as a block erased and its pages written; a block already as the image
 * has it costs one read and no write, so the file's other parts, and its time stamp, stay. The
 * partitions are in the flash device over the NAND, which sifli_bbm manages (flash_nand_bbm.c), so
 * each block goes into the chip's block the bbm table has it at, read by the same sifli_bbm
 * (sysflash_bbm.c), which first makes the table on a chip that has none.
 */
#ifndef _GNU_SOURCE
#define _GNU_SOURCE
#endif

#include "sysflash.h"
#include "sysflash_bbm.h"

#include "../../drivers/include/janus/drivers/sim_nand_file.h"

#include <errno.h>
#include <fcntl.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

#define BLOCK_SIZE (SIM_NAND_PAGES_PER_BLOCK * SIM_NAND_PAGE_SIZE)

unsigned long sysflash_writes;

/* Bytes into buf from fd at off, all of them; 0, or -1 with errno set */
static int read_all(int fd, void *buf, size_t len, off_t off)
{
	uint8_t *p = buf;

	while (len) {
		ssize_t n = pread(fd, p, len, off);

		if (n <= 0) {
			if (n == 0)
				errno = EIO;
			return -1;
		}
		p += n;
		len -= (size_t)n;
		off += n;
	}
	return 0;
}

static int write_all(int fd, const void *buf, size_t len, off_t off)
{
	const uint8_t *p = buf;

	while (len) {
		ssize_t n = pwrite(fd, p, len, off);

		if (n <= 0) {
			if (n == 0)
				errno = EIO;
			return -1;
		}
		p += n;
		len -= (size_t)n;
		off += n;
	}
	return 0;
}

static bool all(const uint8_t *p, size_t len, uint8_t v)
{
	for (size_t i = 0; i < len; i++) {
		if (p[i] != v)
			return false;
	}
	return true;
}

static bool written(const struct sim_nand_meta *m, uint32_t n)
{
	return m->written[n / 8] & (1u << (n % 8));
}

static void set_written(struct sim_nand_meta *m, uint32_t n, bool on)
{
	if (on)
		m->written[n / 8] |= 1u << (n % 8);
	else
		m->written[n / 8] &= ~(1u << (n % 8));
}

/*
 * A flash file of before the fake NAND, the 128 MB of the flash and nothing else, made the fake
 * NAND's, /user and all: its bytes are where the fake NAND has them, and every page that holds
 * anything is taken for written, with spare bytes of 0xff. A page all 0xff or all 0 is taken
 * for erased: that file's erase wrote 0xff, and what it never wrote was a hole, read as 0.
 */
static int convert(int fd, off_t size, struct sim_nand_meta *m)
{
	static uint8_t page[SIM_NAND_PAGE_SIZE], spare[SIM_NAND_SPARE_SIZE];
	uint32_t pages = (uint32_t)(size / SIM_NAND_PAGE_SIZE);

	memset(spare, 0xff, sizeof(spare));
	for (uint32_t n = 0; n < pages && n < SIM_NAND_PAGES; n++) {
		if (read_all(fd, page, sizeof(page), (off_t)n * SIM_NAND_PAGE_SIZE) != 0)
			return -1;
		if (all(page, sizeof(page), 0xff) || all(page, sizeof(page), 0))
			continue;
		set_written(m, n, true);
		if (write_all(fd, spare, sizeof(spare),
			      (off_t)(SIM_NAND_SPARE_OFF +
				      (unsigned long long)n * SIM_NAND_SPARE_SIZE)) != 0)
			return -1;
	}
	return 0;
}

/*
 * fd's meta into *m, the file made a fake NAND first if it is not one: a new file, or a short
 * one, all of it erased, its holes taking no disk; a flash file of before, converted: *made then.
 * 0, or -1 having printed why.
 */
static int nand_ready(int fd, const char *flash, struct sim_nand_meta *m, bool *made)
{
	struct stat st;

	*made = false;
	if (fstat(fd, &st) != 0)
		goto fail;
	if ((unsigned long long)st.st_size >= SIM_NAND_FILE_SIZE) {
		if (read_all(fd, m, sizeof(*m), (off_t)SIM_NAND_META_OFF) != 0)
			goto fail;
		if (memcmp(m->magic, SIM_NAND_MAGIC, sizeof(m->magic)) == 0 &&
		    m->version == SIM_NAND_VERSION && m->page_size == SIM_NAND_PAGE_SIZE &&
		    m->spare_size == SIM_NAND_SPARE_SIZE &&
		    m->pages_per_block == SIM_NAND_PAGES_PER_BLOCK &&
		    m->blocks == SIM_NAND_BLOCKS && m->odd_count <= SIM_NAND_ODD_PAGES)
			return 0;
	}
	*made = true;
	memset(m, 0, sizeof(*m));
	memcpy(m->magic, SIM_NAND_MAGIC, sizeof(m->magic));
	m->version = SIM_NAND_VERSION;
	m->page_size = SIM_NAND_PAGE_SIZE;
	m->spare_size = SIM_NAND_SPARE_SIZE;
	m->pages_per_block = SIM_NAND_PAGES_PER_BLOCK;
	m->blocks = SIM_NAND_BLOCKS;
	if (st.st_size > 0) {
		if (st.st_size > (off_t)SIM_NAND_SIZE) {
			fprintf(stderr, "sysflash: %s is neither a fake NAND nor a flash file\n",
				flash);
			return -1;
		}
		if (convert(fd, st.st_size, m) != 0)
			goto fail;
		fprintf(stderr, "sysflash: %s made a fake NAND, what it kept kept\n", flash);
	}
	if (ftruncate(fd, (off_t)SIM_NAND_FILE_SIZE) != 0 ||
	    write_all(fd, m, sizeof(*m), (off_t)SIM_NAND_META_OFF) != 0)
		goto fail;
	sysflash_writes++;
	return 0;
fail:
	fprintf(stderr, "sysflash: %s: %s\n", flash, strerror(errno));
	return -1;
}

/*
 * Block b holding want, BLOCK_SIZE bytes, as a block erased and then its pages written but for
 * those all 0xff, which stay erased; left as it is if it already reads so, and nothing about
 * it is odd. cur is a BLOCK_SIZE buffer. *changed is set if it was not.
 */
static int put_block(int fd, struct sim_nand_meta *m, uint32_t b, const uint8_t *want, uint8_t *cur,
		     bool *changed)
{
	static uint8_t spare[SIM_NAND_SPARE_SIZE];
	uint32_t n0 = b * SIM_NAND_PAGES_PER_BLOCK, kept = 0;
	bool same = true;

	if (read_all(fd, cur, BLOCK_SIZE, (off_t)n0 * SIM_NAND_PAGE_SIZE) != 0)
		return -1;
	for (uint32_t i = 0; i < SIM_NAND_PAGES_PER_BLOCK && same; i++) {
		const uint8_t *w = want + i * SIM_NAND_PAGE_SIZE;

		if (written(m, n0 + i))
			same = !memcmp(cur + i * SIM_NAND_PAGE_SIZE, w, SIM_NAND_PAGE_SIZE);
		else
			same = all(w, SIM_NAND_PAGE_SIZE, 0xff);
	}
	for (uint32_t i = 0; i < m->odd_count; i++)
		same = same && m->odd[i].page - n0 >= SIM_NAND_PAGES_PER_BLOCK;
	if (same)
		return 0;

	memset(spare, 0xff, sizeof(spare));
	for (uint32_t i = 0; i < SIM_NAND_PAGES_PER_BLOCK; i++) {
		const uint8_t *w = want + i * SIM_NAND_PAGE_SIZE;
		bool on = !all(w, SIM_NAND_PAGE_SIZE, 0xff);

		set_written(m, n0 + i, on);
		if (!on)
			continue;
		if (write_all(fd, w, SIM_NAND_PAGE_SIZE, (off_t)(n0 + i) * SIM_NAND_PAGE_SIZE) !=
			    0 ||
		    write_all(fd, spare, sizeof(spare),
			      (off_t)(SIM_NAND_SPARE_OFF +
				      (unsigned long long)(n0 + i) * SIM_NAND_SPARE_SIZE)) != 0)
			return -1;
	}
	for (uint32_t i = 0; i < m->odd_count; i++) {
		if (m->odd[i].page - n0 >= SIM_NAND_PAGES_PER_BLOCK)
			m->odd[kept++] = m->odd[i];
	}
	memset(&m->odd[kept], 0, (m->odd_count - kept) * sizeof(m->odd[0]));
	m->odd_count = kept;
	sysflash_writes++;
	*changed = true;
	return 0;
}

/* The whole image file, *len bytes; NULL having printed why */
static uint8_t *image_read(const char *img, size_t sys_size, size_t *len)
{
	struct stat st;
	uint8_t *buf = NULL;
	int fd = open(img, O_RDONLY | O_CLOEXEC);

	if (fd < 0 || fstat(fd, &st) != 0) {
		fprintf(stderr, "sysflash: %s: %s\n", img, strerror(errno));
		goto out;
	}
	if ((size_t)st.st_size > sys_size) {
		fprintf(stderr, "sysflash: %s is %lld bytes, more than the %zu of /sys\n", img,
			(long long)st.st_size, sys_size);
		goto out;
	}
	buf = malloc(st.st_size ? (size_t)st.st_size : 1);
	if (buf == NULL || read_all(fd, buf, (size_t)st.st_size, 0) != 0) {
		fprintf(stderr, "sysflash: %s: %s\n", img, strerror(buf ? errno : ENOMEM));
		free(buf);
		buf = NULL;
		goto out;
	}
	*len = (size_t)st.st_size;
out:
	if (fd >= 0)
		close(fd);
	return buf;
}

/* The flash file, open, a fake NAND, *made if it was none before; -1 having printed why */
static int open_nand(const char *flash, size_t size, struct sim_nand_meta *m, bool *made)
{
	int fd;

	/* The flash device over the NAND (janus,nand-bbm): the chip less sifli_bbm's spare 1/32 */
	if (size != SIM_NAND_SIZE - SIM_NAND_SIZE / 32) {
		fprintf(stderr, "sysflash: a flash of %zu bytes, where the fake NAND's has %u\n",
			size, SIM_NAND_SIZE - SIM_NAND_SIZE / 32);
		return -1;
	}
	fd = open(flash, O_RDWR | O_CREAT | O_CLOEXEC, 0644);
	if (fd < 0) {
		fprintf(stderr, "sysflash: %s: %s\n", flash, strerror(errno));
		return -1;
	}
	if (nand_ready(fd, flash, m, made) != 0) {
		close(fd);
		return -1;
	}
	return fd;
}

int sysflash_prepare(const char *flash, size_t size, const char *img, size_t off, size_t sys_size,
		     bool broken)
{
	static struct sim_nand_meta m;
	uint8_t *image = NULL, *want = malloc(BLOCK_SIZE), *cur = malloc(BLOCK_SIZE);
	size_t image_len = 0;
	bool changed = false, made;
	int fd = -1, rc = -1;

	if (want == NULL || cur == NULL) {
		fprintf(stderr, "sysflash: out of memory\n");
		goto out;
	}
	if (off % BLOCK_SIZE || sys_size % BLOCK_SIZE || off + sys_size > size) {
		fprintf(stderr, "sysflash: /sys at %zu, %zu bytes, is not whole blocks of %s\n",
			off, sys_size, flash);
		goto out;
	}
	if (!broken) {
		image = image_read(img, sys_size, &image_len);
		if (image == NULL)
			goto out;
	}
	fd = open_nand(flash, size, &m, &made);
	if (fd < 0 || sysflash_bbm_start(fd, &m, &changed) != 0)
		goto out;

	for (size_t at = 0; at < sys_size; at += BLOCK_SIZE) {
		size_t n = at < image_len ? image_len - at : 0;

		n = n < BLOCK_SIZE ? n : BLOCK_SIZE;
		memset(want, 0xff, BLOCK_SIZE);
		if (n)
			memcpy(want, image + at, n);
		if (put_block(fd, &m, sysflash_bbm_block((uint32_t)((off + at) / BLOCK_SIZE)), want,
			      cur, &changed) != 0)
			goto io;
	}
	if (changed && write_all(fd, &m, sizeof(m), (off_t)SIM_NAND_META_OFF) != 0)
		goto io;
	rc = 0;
	goto out;
io:
	fprintf(stderr, "sysflash: %s: %s\n", flash, strerror(errno));
out:
	if (fd >= 0)
		close(fd);
	free(image);
	free(want);
	free(cur);
	return rc;
}

int sysflash_extend(const char *flash, size_t size)
{
	static struct sim_nand_meta m;
	bool changed = false, made;
	int fd = open_nand(flash, size, &m, &made);
	int rc = -1;

	if (fd < 0)
		return -1;
	if (made && sysflash_bbm_start(fd, &m, &changed) != 0)
		goto out;
	if (changed && write_all(fd, &m, sizeof(m), (off_t)SIM_NAND_META_OFF) != 0) {
		fprintf(stderr, "sysflash: %s: %s\n", flash, strerror(errno));
		goto out;
	}
	rc = 0;
out:
	close(fd);
	return rc;
}
