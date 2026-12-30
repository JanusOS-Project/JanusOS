/* SPDX-License-Identifier: GPL-3.0-only */
/*
 * Copyright (c) 2026 Troy Mitchell <me@troy-y.org>
 *
 * /sys in pages (DFU_IMG_SYS_SPARSE): an image as the web page sends it, only its pages that
 * are not all 0xff, and what JBM makes of it. The form, little-endian:
 *
 *   head     magic "JSP1" (4) | the image's length (4) | the page size (4) | 0 (4)
 *   records  the offset of a page in the image (4) | its bytes: a page, or what the image has
 *            left for its last one
 *   end      0xffffffff (4)
 *
 * the records in the order of their offsets, each a multiple of the page size and below the
 * length, none all 0xff. tools/webota/src/package.js makes it.
 *
 * Taken (sparse_in_*): into a range erased before, as far as the image may go, each record
 * written where it says and nothing else, so that the flash then holds what writing the whole
 * image would have left, its pages of 0xff erased instead of written. JBM erases its
 * whole /sys partition as the image begins: while the link brings packets, an erase of tens of
 * MB would hold it up long enough for some to be lost. The CRC-32 is the whole
 * image's, the pages not sent counted as the 0xff they are.
 *
 * Given back (sparse_out_*): the form made again from the flash, the head, a record of every
 * page of the image's range that is not all 0xff, and the end, so that the signature of the form
 * holds of what is read back only if the flash is the image, byte for byte: a page left over
 * from before, or written where it does not go, makes a record the form does not have.
 */
#ifndef JBM_JOBS_INSTALL_SPARSE_H
#define JBM_JOBS_INSTALL_SPARSE_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#define SPARSE_MAGIC 0x3150534aU
#define SPARSE_HEAD  16U
#define SPARSE_END   0xffffffffU

/* The flash the image goes into, at offsets in the image */
struct sparse_flash {
	/* A whole page written at off */
	int (*write)(uint32_t off, const void *page, void *user);
	int (*read)(uint32_t off, void *buf, size_t len, void *user);
	/* Called now and then in long work, which the watchdog and the threads below wait out */
	void (*pause)(void *user);
	void *user;
};

/* An image being taken in its form */
struct sparse_in {
	const struct sparse_flash *flash;
	/* A page, the record's bytes */
	uint8_t *page;
	uint32_t page_size, max;
	/* The image's length, once the head is in, and its CRC up to crc_to */
	uint32_t len, crc, crc_to;
	/*
	 * The head's or the record's bytes so far, the record's offset, the least the next may have
	 */
	uint32_t at, off, next;
	/* Pages written */
	uint32_t pages;
	uint8_t word[SPARSE_HEAD];
	bool head, end;
};

/* The form made again from the flash */
struct sparse_out {
	const struct sparse_flash *flash;
	uint8_t *page;
	uint32_t page_size, len;
	/* Bytes of the form given, the next page to look at, pages read */
	uint32_t given, scan, reads;
	/*
	 * What is being given, unit bytes, at of them so far: wlen of word[], the head or a
	 * record's offset, then a record's page[]
	 */
	uint8_t word[SPARSE_HEAD];
	uint32_t wlen, unit, at;
	bool head, end;
};

/* The longest form an image of len bytes may have, every page of it sent */
uint64_t sparse_max(uint32_t len, uint32_t page_size);

/* Start taking an image of at most max bytes, erased already, page a buffer of page_size */
void sparse_in_start(struct sparse_in *s, const struct sparse_flash *flash, uint8_t *page,
		     uint32_t page_size, uint32_t max);

/*
 * The form's next len bytes: 0, -EINVAL if they are not of the form or past its
 * end, -EFBIG for an image of more than max bytes, or the flash's error
 */
int sparse_in_take(struct sparse_in *s, const void *buf, size_t len);

/*
 * All of it came: the image's length and CRC; -EINVAL if the form stopped short of its end, or
 * the flash's error
 */
int sparse_in_end(struct sparse_in *s, uint32_t *len, uint32_t *crc);

/* Start making the form of the len bytes of the image again from the flash */
void sparse_out_start(struct sparse_out *s, const struct sparse_flash *flash, uint8_t *page,
		      uint32_t page_size, uint32_t len);

/*
 * The form's len bytes at off, one after the other from 0, as a check reads it; off 0 starts
 * over. Past the end of the form the flash makes, 0. -EINVAL for another off, or the flash's
 * error.
 */
int sparse_out_give(struct sparse_out *s, uint32_t off, void *buf, size_t len);

#endif /* JBM_JOBS_INSTALL_SPARSE_H */
