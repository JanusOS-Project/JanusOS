// SPDX-License-Identifier: GPL-3.0-only
/*
 * Copyright (c) 2026 Troy Mitchell <me@troy-y.org>
 *
 * /sys in pages, see sparse.h.
 */
#include "sparse.h"

#include "jbm/guard/bytes.h"

#include <errno.h>
#include <string.h>

/* Pages read between two pauses */
#define READS_A_PAUSE 32U
/* CRC-32's polynomial, reflected, as bytes_crc32(0, ) has it */
#define POLY 0xedb88320U
/* The runs of 0xff whose CRC s_ff_crc[] holds: FF_RUN bytes, twice that, ... any gap's */
#define FF_RUN	256U
#define FF_RUNS 24

static const uint8_t s_ff[FF_RUN] = { [0 ... FF_RUN - 1] = 0xff };
static uint32_t s_ff_crc[FF_RUNS];

static bool all_ff(const uint8_t *p, size_t n)
{
	for (size_t i = 0; i < n; i++) {
		if (p[i] != 0xff)
			return false;
	}
	return true;
}

uint64_t sparse_max(uint32_t len, uint32_t page_size)
{
	uint64_t pages = DIV_ROUND_UP((uint64_t)len, page_size);

	return SPARSE_HEAD + pages * 4U + len + 4U;
}

/*
 * a times b modulo the polynomial, both polynomials of degree below 32 as CRC-32 has them, the
 * highest power in bit 0
 */
static uint32_t mult_mod(uint32_t a, uint32_t b)
{
	uint32_t p = 0;

	for (uint32_t m = 1U << 31; m != 0; m >>= 1) {
		if (a & m)
			p ^= b;
		b = b & 1 ? (b >> 1) ^ POLY : b >> 1;
	}
	return p;
}

/* x to the power of 8 n, modulo the polynomial: what n bytes more do to a CRC */
static uint32_t x8n_mod(uint32_t n)
{
	/* x^8 */
	uint32_t sq = 1U << 23, p = 1U << 31;

	for (; n != 0; n >>= 1) {
		if (n & 1)
			p = mult_mod(sq, p);
		sq = mult_mod(sq, sq);
	}
	return p;
}

/* The CRC of crc's bytes and then those whose CRC alone is crc2, n of them */
static uint32_t crc_combine(uint32_t crc, uint32_t crc2, uint32_t n)
{
	return mult_mod(x8n_mod(n), crc) ^ crc2;
}

/*
 * The pages not sent, from crc_to up to to, into the CRC as the 0xff they are, runs of a power
 * of two times FF_RUN bytes at a time: a CRC byte by byte over the MBs of a gap would hold the
 * link up long enough for its packets to be lost
 */
static void crc_ff(struct sparse_in *s, uint32_t to)
{
	uint32_t n = to - s->crc_to, runs = n / FF_RUN;

	for (int i = 0; runs != 0; i++, runs >>= 1) {
		if (runs & 1)
			s->crc = crc_combine(s->crc, s_ff_crc[i], FF_RUN << i);
	}
	s->crc = bytes_crc32(s->crc, s_ff, n % FF_RUN);
	s->crc_to = to;
}

void sparse_in_start(struct sparse_in *s, const struct sparse_flash *flash, uint8_t *page,
		     uint32_t page_size, uint32_t max)
{
	memset(s, 0, sizeof(*s));
	s->flash = flash;
	s->page = page;
	s->page_size = page_size;
	s->max = max;
	if (s_ff_crc[0] == 0) {
		s_ff_crc[0] = bytes_crc32(0, s_ff, FF_RUN);
		for (int i = 1; i < FF_RUNS; i++)
			s_ff_crc[i] =
				crc_combine(s_ff_crc[i - 1], s_ff_crc[i - 1], FF_RUN << (i - 1));
	}
}

static int take_head(struct sparse_in *s)
{
	uint32_t len = bytes_le32(&s->word[4]);

	if (bytes_le32(&s->word[0]) != SPARSE_MAGIC || bytes_le32(&s->word[8]) != s->page_size ||
	    bytes_le32(&s->word[12]) != 0 || len == 0)
		return -EINVAL;
	if (len > s->max)
		return -EFBIG;
	s->len = len;
	s->head = true;
	s->at = 0;
	return 0;
}

/* A record's offset in: the end, or a page the image has and the records not yet */
static int take_offset(struct sparse_in *s)
{
	uint32_t off = bytes_le32(s->word);

	if (off == SPARSE_END) {
		s->end = true;
		s->at = 0;
		return 0;
	}
	if (off % s->page_size != 0 || off < s->next || off >= s->len)
		return -EINVAL;
	s->off = off;
	return 0;
}

/* A record's page in: written where it goes, padded as erased flash is */
static int take_page(struct sparse_in *s, uint32_t n)
{
	if (all_ff(s->page, n))
		return -EINVAL;
	memset(s->page + n, 0xff, s->page_size - n);
	crc_ff(s, s->off);
	s->crc = bytes_crc32(s->crc, s->page, n);
	s->crc_to = s->off + n;
	s->next = s->off + s->page_size;
	s->at = 0;
	s->pages++;
	return s->flash->write(s->off, s->page, s->flash->user);
}

int sparse_in_take(struct sparse_in *s, const void *buf, size_t len)
{
	const uint8_t *p = buf;
	int rc;

	while (len > 0) {
		uint32_t want, n;

		if (s->end)
			return -EINVAL;
		if (!s->head) {
			n = MIN(len, SPARSE_HEAD - s->at);
			memcpy(&s->word[s->at], p, n);
			s->at += n;
			rc = s->at == SPARSE_HEAD ? take_head(s) : 0;
		} else if (s->at < 4) {
			n = MIN(len, 4 - s->at);
			memcpy(&s->word[s->at], p, n);
			s->at += n;
			rc = s->at == 4 ? take_offset(s) : 0;
		} else {
			want = MIN(s->page_size, s->len - s->off);
			n = MIN(len, want - (s->at - 4));
			memcpy(&s->page[s->at - 4], p, n);
			s->at += n;
			rc = s->at - 4 == want ? take_page(s, want) : 0;
		}
		if (rc != 0)
			return rc;
		p += n;
		len -= n;
	}
	return 0;
}

int sparse_in_end(struct sparse_in *s, uint32_t *len, uint32_t *crc)
{
	if (!s->end)
		return -EINVAL;
	crc_ff(s, s->len);
	*len = s->len;
	*crc = s->crc;
	return 0;
}

void sparse_out_start(struct sparse_out *s, const struct sparse_flash *flash, uint8_t *page,
		      uint32_t page_size, uint32_t len)
{
	memset(s, 0, sizeof(*s));
	s->flash = flash;
	s->page = page;
	s->page_size = page_size;
	s->len = len;
}

/* The next of the form's head, records and end, from the flash; past the end, unit 0 */
static int next_unit(struct sparse_out *s)
{
	uint32_t n = 0;
	int rc;

	s->at = 0;
	if (!s->head) {
		bytes_put_le32(SPARSE_MAGIC, &s->word[0]);
		bytes_put_le32(s->len, &s->word[4]);
		bytes_put_le32(s->page_size, &s->word[8]);
		bytes_put_le32(0, &s->word[12]);
		s->wlen = SPARSE_HEAD;
		s->unit = SPARSE_HEAD;
		s->head = true;
		return 0;
	}
	if (s->end) {
		s->wlen = 0;
		s->unit = 0;
		return 0;
	}
	for (; s->scan < s->len; s->scan += s->page_size) {
		n = MIN(s->page_size, s->len - s->scan);
		rc = s->flash->read(s->scan, s->page, n, s->flash->user);
		if (rc != 0)
			return rc;
		if (++s->reads % READS_A_PAUSE == 0 && s->flash->pause)
			s->flash->pause(s->flash->user);
		if (!all_ff(s->page, n))
			break;
	}
	s->wlen = 4;
	if (s->scan >= s->len) {
		bytes_put_le32(SPARSE_END, s->word);
		s->unit = 4;
		s->end = true;
		return 0;
	}
	bytes_put_le32(s->scan, s->word);
	s->unit = 4 + n;
	s->scan += s->page_size;
	return 0;
}

int sparse_out_give(struct sparse_out *s, uint32_t off, void *buf, size_t len)
{
	uint8_t *p = buf;
	int rc;

	if (off == 0 && s->given != 0)
		sparse_out_start(s, s->flash, s->page, s->page_size, s->len);
	if (off != s->given)
		return -EINVAL;
	while (len > 0) {
		uint32_t n;

		if (s->at == s->unit) {
			rc = next_unit(s);
			if (rc != 0)
				return rc;
			/* Past the end of the form the flash makes */
			if (s->unit == 0) {
				memset(p, 0, len);
				s->given += len;
				return 0;
			}
		}
		if (s->at < s->wlen) {
			n = MIN(len, s->wlen - s->at);
			memcpy(p, &s->word[s->at], n);
		} else {
			n = MIN(len, s->unit - s->at);
			memcpy(p, &s->page[s->at - s->wlen], n);
		}
		s->at += n;
		s->given += n;
		p += n;
		len -= n;
	}
	return 0;
}
