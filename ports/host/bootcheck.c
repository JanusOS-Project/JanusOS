// SPDX-License-Identifier: GPL-3.0-only
/*
 * Copyright (c) 2026 Troy Mitchell <me@troy-y.org>
 *
 *   janus_bootcheck [--geometry PAGE,SPARE,PAGES,BLOCKS] [--id XX,YY,ZZ] FLASH [IMAGE]
 *
 * Whether the boot loader starts the watch whose NAND a simulator's flash file is
 * (janus/drivers/sim_nand_file.h): its start played as vendor_boot.c has it, its
 * sifli_bbm's table taken from the spare area, the ftab at 0x0 or the backup at 0x20000, and the
 * image of the slot the ftab runs, read through the table. A page reads as the fake NAND's
 * does: as written, erased if it is not, and not at all if it was cut off as it was written or
 * has more bits wrong than the ECC corrects. Nothing is written to the file: the boot loader
 * writes nothing.
 *
 * Prints the table the boot loader went by, the ftab, and the image it loads: partition,
 * offset, length and CRC-32 (zlib's); with IMAGE, the image must be IMAGE's bytes. Exits 0 if
 * the watch starts, 1 if the boot loader hangs, restarts the watch for want of an ftab, or loads
 * an image short or not IMAGE, 2 if FLASH or IMAGE cannot be read.
 *
 * The chip is the watch's unless --geometry names another, as the simulator was given it, and
 * --id the ID it answers with, by which the boot loader's table of chips gives its size. The
 * boot loader reads a page by its byte address, block << 17 | page << 11, whatever the chip's
 * blocks (jbm/vendor/vendor_boot.c); a chip whose pages are not 2048 bytes it does not read.
 */
#ifndef _GNU_SOURCE
#define _GNU_SOURCE
#endif

#include "vendor_boot.h"

#include "../../drivers/include/janus/drivers/sim_nand_file.h"

#include <errno.h>
#include <fcntl.h>
#include <setjmp.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

/* The watch's NAND, which the fake NAND is: HSESYHDSW1G, unless --id names another */
static uint8_t s_id[3] = { 0x3c, 0xd1, 0xd1 };
static struct sim_nand_geometry s_g = SIM_NAND_GEOMETRY_WATCH;

static int s_fd = -1;
/* The meta's head, then its bitmaps and odd pages, by s_g */
static struct sim_nand_meta s_meta;
static uint8_t *s_written;
static struct sim_nand_odd s_odd[SIM_NAND_ODD_PAGES];
static jmp_buf s_hang;

void vb_hang(uint32_t addr, const char *why)
{
	if (addr == 0xffffffffu)
		printf("bootcheck: hangs: %s, which the check does not follow\n", why);
	else
		printf("bootcheck: hangs at %#010x: %s\n", addr, why);
	longjmp(s_hang, 1);
}

static bool bit(const uint8_t *bits, uint32_t n)
{
	return bits[n / 8] & (1u << (n % 8));
}

/* Whether page n reads, the ECC correcting what it can, as nand_sim.c reads it */
static bool reads_right(uint32_t n)
{
	for (uint32_t i = 0; i < s_meta.odd_count; i++) {
		if (s_odd[i].page != n)
			continue;
		if (s_odd[i].torn)
			return false;
		for (uint32_t s = 0; s < SIM_NAND_ECC_STEPS; s++) {
			if (s_odd[i].flips[s] > SIM_NAND_ECC_BITS)
				return false;
		}
	}
	return true;
}

int vb_read_page(int blk, int page, uint8_t *data, uint8_t *spare, int spare_len)
{
	/* By its byte address: the boot loader's 128 KB blocks of 64 pages */
	uint64_t n = ((uint64_t)blk << 6) + (uint64_t)page;

	if (blk < 0 || page < 0 || page >= 64 || n >= sim_nand_pages(&s_g) ||
	    spare_len > (int)s_g.spare_size || !reads_right((uint32_t)n))
		return 0;
	if (!bit(s_written, (uint32_t)n)) {
		memset(data, 0xff, SIM_NAND_PAGE_SIZE);
		memset(spare, 0xff, (size_t)spare_len);
		return SIM_NAND_PAGE_SIZE;
	}
	if (pread(s_fd, data, SIM_NAND_PAGE_SIZE, (off_t)(n * SIM_NAND_PAGE_SIZE)) !=
		    SIM_NAND_PAGE_SIZE ||
	    pread(s_fd, spare, (size_t)spare_len,
		  (off_t)(sim_nand_spare_off(&s_g) + n * s_g.spare_size)) != spare_len)
		return 0;
	return SIM_NAND_PAGE_SIZE;
}

static uint32_t le32(const uint8_t *p)
{
	return p[0] | p[1] << 8 | p[2] << 16 | (uint32_t)p[3] << 24;
}

static uint16_t le16(const uint8_t *p)
{
	return (uint16_t)(p[0] | p[1] << 8);
}

static uint32_t crc32(const uint8_t *p, size_t len)
{
	uint32_t c = 0xffffffffu;

	while (len--) {
		c ^= *p++;
		for (int i = 0; i < 8; i++)
			c = c >> 1 ^ (0xedb88320u & -(c & 1));
	}
	return ~c;
}

/* The table the boot loader went by, a line */
static void print_table(void)
{
	uint16_t blocks[2];
	const uint8_t *t = vb_table(blocks);

	printf("bootcheck: table v%u in blocks %u and %u, %u bad, %u free from %u:",
	       le32(t + VB_TABLE_VERSION) & 0x7fffffffu, blocks[0], blocks[1],
	       le16(t + VB_TABLE_BAD), le16(t + VB_TABLE_FREE), le16(t + VB_TABLE_NEXT));
	for (int i = 0; i < VB_TABLE_ENTRIES && le16(t + VB_TABLE_MAP + 4 * i); i++)
		printf(" %u>%u", le16(t + VB_TABLE_MAP + 4 * i),
		       le16(t + VB_TABLE_MAP + 4 * i + 2));
	printf("\n");
}

/* IMAGE's bytes, malloc()ed, its length in *len; NULL having said why */
static uint8_t *read_image(const char *path, size_t *len)
{
	FILE *f = fopen(path, "rb");
	uint8_t *buf = NULL;
	long n = -1;

	if (f && fseek(f, 0, SEEK_END) == 0)
		n = ftell(f);
	if (n >= 0 && fseek(f, 0, SEEK_SET) == 0)
		buf = malloc((size_t)n + 1);
	if (buf != NULL && fread(buf, 1, (size_t)n, f) == (size_t)n) {
		fclose(f);
		*len = (size_t)n;
		return buf;
	}
	fprintf(stderr, "bootcheck: %s: %s\n", path, strerror(errno));
	if (f)
		fclose(f);
	free(buf);
	return NULL;
}

int main(int argc, char **argv)
{
	static struct vb_boot o;
	uint8_t *want = NULL;
	size_t want_len = 0;
	int rc = 1;

	unsigned int v[4];
	uint64_t meta;

	while (argc > 2 && argv[1][0] == '-') {
		if (!strcmp(argv[1], "--geometry") &&
		    sscanf(argv[2], "%u,%u,%u,%u", &v[0], &v[1], &v[2], &v[3]) == 4) {
			s_g = (struct sim_nand_geometry){ v[0], v[1], v[2], v[3] };
		} else if (!strcmp(argv[1], "--id") &&
			   sscanf(argv[2], "%x,%x,%x", &v[0], &v[1], &v[2]) == 3) {
			s_id[0] = (uint8_t)v[0];
			s_id[1] = (uint8_t)v[1];
			s_id[2] = (uint8_t)v[2];
		} else {
			break;
		}
		argc -= 2;
		argv += 2;
	}
	if ((argc != 2 && argc != 3) || s_g.page_size != SIM_NAND_PAGE_SIZE) {
		fprintf(stderr,
			"usage: %s [--geometry 2048,SPARE,PAGES,BLOCKS] [--id XX,YY,ZZ] "
			"FLASH [IMAGE]\n",
			argv[0]);
		return 2;
	}
	if (argc == 3) {
		want = read_image(argv[2], &want_len);
		if (want == NULL)
			return 2;
	}
	meta = sim_nand_meta_off(&s_g);
	s_written = malloc(sim_nand_pages(&s_g) / 8);
	s_fd = open(argv[1], O_RDONLY | O_CLOEXEC);
	if (s_fd < 0 || s_written == NULL ||
	    pread(s_fd, &s_meta, SIM_NAND_HEAD_SIZE, (off_t)meta) != SIM_NAND_HEAD_SIZE ||
	    memcmp(s_meta.magic, SIM_NAND_MAGIC, sizeof(s_meta.magic)) != 0 ||
	    s_meta.version != SIM_NAND_VERSION || s_meta.page_size != s_g.page_size ||
	    s_meta.spare_size != s_g.spare_size || s_meta.pages_per_block != s_g.pages_per_block ||
	    s_meta.blocks != s_g.blocks || s_meta.odd_count > SIM_NAND_ODD_PAGES ||
	    pread(s_fd, s_written, sim_nand_pages(&s_g) / 8,
		  (off_t)(meta + sim_nand_written_at(&s_g))) !=
		    (ssize_t)(sim_nand_pages(&s_g) / 8) ||
	    pread(s_fd, s_odd, sizeof(s_odd), (off_t)(meta + sim_nand_odd_at(&s_g))) !=
		    (ssize_t)sizeof(s_odd)) {
		fprintf(stderr, "bootcheck: %s: %s\n", argv[1],
			s_fd < 0 ? strerror(errno) : "not a fake NAND of that shape");
		free(want);
		free(s_written);
		return 2;
	}
	if (setjmp(s_hang) != 0)
		goto out;
	switch (vb_boot(vb_nand_size(s_id), &o)) {
	case VB_NO_FTAB:
		print_table();
		printf("bootcheck: no ftab at 0x0: boot_error('C'), the watch restarts\n");
		goto out;
	case VB_ENCRYPTED:
		print_table();
		printf("bootcheck: partition %u is encrypted, which the check does not follow\n",
		       o.part);
		goto out;
	case VB_STARTS:
		break;
	}
	print_table();
	printf("bootcheck: by the %s\n", o.by_backup ? "backup at 0x20000" : "ftab at 0x0");
	if (o.loaded != o.length) {
		printf("bootcheck: partition %u at %#x: %u of its %u bytes read, the rest not "
		       "loaded\n",
		       o.part, o.base - 0x62000000u, o.loaded, o.length);
		goto out;
	}
	printf("bootcheck: boots partition %u at %#x, %u bytes, crc32 %#010x\n", o.part,
	       o.base - 0x62000000u, o.length, crc32(o.image, o.length));
	if (want && (o.length != want_len || memcmp(o.image, want, want_len) != 0)) {
		printf("bootcheck: the image is not %s's\n", argv[2]);
		goto out;
	}
	rc = 0;
out:
	close(s_fd);
	free(o.image);
	free(want);
	free(s_written);
	return rc;
}
