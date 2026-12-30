// SPDX-License-Identifier: GPL-3.0-only
/*
 * Copyright (c) 2026 Troy Mitchell <me@troy-y.org>
 *
 * /sys in pages (jbm/jobs/install/sparse.c) on a flash in RAM that keeps NAND's rules, a write only
 * into an erased page: an image with pages of 0xff at its start, in its middle and at its end,
 * and a last page cut short, made into its form as tools/webota/src/package.js makes it, taken
 * in pieces of every size over a flash that held something else, erased first as JBM
 * erases it, then given back. The flash must be the image, the CRC the whole image's; the form
 * given back must be the form, and must not be once a page of the flash is changed, left over or
 * moved. Forms that break a rule of sparse.h are refused. The power is cut at each erase and write
 * in turn, and the image taken again after.
 */
#include "sparse.h"

#include <zephyr/sys/byteorder.h>
#include <zephyr/sys/crc.h>
#include <zephyr/sys/util.h>

#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static int failures;

#define CHECK(cond)                                                              \
	do {                                                                     \
		if (!(cond)) {                                                   \
			printf("  FAIL %s:%d: %s\n", __FILE__, __LINE__, #cond); \
			failures++;                                              \
		}                                                                \
	} while (0)

#define CHECK_EQ(a, b)                                                                            \
	do {                                                                                      \
		long long a_ = (long long)(a), b_ = (long long)(b);                               \
		if (a_ != b_) {                                                                   \
			printf("  FAIL %s:%d: %s == %s (%lld != %lld)\n", __FILE__, __LINE__, #a, \
			       #b, a_, b_);                                                       \
			failures++;                                                               \
		}                                                                                 \
	} while (0)

/* ---------------------------------------------------------------- the flash */

#define PAGE   2048
#define BLOCK  (8 * PAGE)
#define BLOCKS 4
#define SIZE   (BLOCKS * BLOCK)
/* 10 pages and 100 bytes */
#define LEN (10 * PAGE + 100)

static struct {
	uint8_t data[SIZE];
	bool written[SIZE / PAGE];
	/* Writes and erases so far, the one the power goes at, 0 for none */
	unsigned int ops, cut_at;
	bool dead;
} f;

static bool cut_now(void)
{
	return ++f.ops == f.cut_at;
}

/* One block erased at b; cut, half of it */
static int f_erase_one(uint32_t b)
{
	if (f.dead || b >= SIZE)
		return -EIO;
	if (cut_now()) {
		memset(&f.data[b], 0xff, BLOCK / 2);
		f.dead = true;
		return -EIO;
	}
	memset(&f.data[b], 0xff, BLOCK);
	memset(&f.written[b / PAGE], 0, BLOCK / PAGE);
	return 0;
}

/* As JBM erases the whole partition before the image */
static int f_erase(uint32_t len)
{
	int rc;

	if (len > SIZE)
		return -EINVAL;
	for (uint32_t b = 0; b < ROUND_UP(len, BLOCK); b += BLOCK) {
		rc = f_erase_one(b);
		if (rc != 0)
			return rc;
	}
	return 0;
}

static int f_write(uint32_t off, const void *page, void *user)
{
	ARG_UNUSED(user);
	if (f.dead)
		return -EIO;
	if (off % PAGE != 0 || off >= SIZE || f.written[off / PAGE])
		return -EINVAL;
	f.written[off / PAGE] = true;
	/* Cut: the page half written */
	if (cut_now()) {
		memcpy(&f.data[off], page, PAGE / 2);
		f.dead = true;
		return -EIO;
	}
	memcpy(&f.data[off], page, PAGE);
	return 0;
}

static int f_read(uint32_t off, void *buf, size_t len, void *user)
{
	ARG_UNUSED(user);
	if (f.dead || off + len > SIZE)
		return -EIO;
	memcpy(buf, &f.data[off], len);
	return 0;
}

static const struct sparse_flash s_flash = {
	.write = f_write,
	.read = f_read,
};

/* What another image left: every page written, none erased */
static void f_old(void)
{
	memset(&f, 0, sizeof(f));
	for (size_t i = 0; i < SIZE; i++)
		f.data[i] = (uint8_t)(i * 7 + 3);
	memset(f.written, 1, sizeof(f.written));
}

/* ---------------------------------------------------------------- the image and its form */

static uint8_t s_image[LEN];
/* The form, at most every page sent */
static uint8_t s_form[SPARSE_HEAD + (LEN / PAGE + 1) * (4 + PAGE) + 4];
static size_t s_form_len;
static uint8_t s_page[PAGE], s_out_page[PAGE];

/*
 * Pages 0, 1, 5, 6 and 10 with bytes: 6 all 0xff but its last, 10 those of its 100 the image
 * has; 2 to 4 and 7 to 9 all 0xff. With tail, 10 all 0xff too.
 */
static void make_image(bool tail)
{
	memset(s_image, 0xff, sizeof(s_image));
	for (int p = 0; p <= 10; p++) {
		uint8_t *b = &s_image[p * PAGE];
		size_t n = MIN(PAGE, LEN - p * PAGE);

		if (p == 0 || p == 1 || p == 5 || (p == 10 && !tail)) {
			for (size_t i = 0; i < n; i++)
				b[i] = (uint8_t)(p * 31 + i);
		}
		if (p == 6)
			b[PAGE - 1] = 0x12;
	}
}

static bool all_ff(const uint8_t *p, size_t n)
{
	for (size_t i = 0; i < n; i++) {
		if (p[i] != 0xff)
			return false;
	}
	return true;
}

/* The form of s_image, as package.js makes it; the pages sent */
static int make_form(void)
{
	uint8_t *o = s_form;
	int sent = 0;

	sys_put_le32(SPARSE_MAGIC, o);
	sys_put_le32(LEN, o + 4);
	sys_put_le32(PAGE, o + 8);
	sys_put_le32(0, o + 12);
	o += SPARSE_HEAD;
	for (uint32_t off = 0; off < LEN; off += PAGE) {
		size_t n = MIN(PAGE, LEN - off);

		if (all_ff(&s_image[off], n))
			continue;
		sys_put_le32(off, o);
		memcpy(o + 4, &s_image[off], n);
		o += 4 + n;
		sent++;
	}
	sys_put_le32(SPARSE_END, o);
	o += 4;
	s_form_len = o - s_form;
	return sent;
}

/* The form taken in pieces of step bytes: what sparse_in_take() or _end() said */
static int take(const uint8_t *form, size_t len, size_t step, uint32_t *got_len, uint32_t *crc)
{
	struct sparse_in in;
	int rc = f_erase(SIZE);

	if (rc != 0)
		return rc;
	sparse_in_start(&in, &s_flash, s_page, PAGE, SIZE);
	for (size_t off = 0; off < len && rc == 0; off += step)
		rc = sparse_in_take(&in, form + off, MIN(step, len - off));
	if (rc != 0)
		return rc;
	return sparse_in_end(&in, got_len, crc);
}

/* Whether the flash holds the image, the rest of its last page and of the range 0xff */
static bool flash_is_image(void)
{
	return memcmp(f.data, s_image, LEN) == 0 &&
	       all_ff(&f.data[LEN], ROUND_UP(LEN, BLOCK) - LEN);
}

/* Whether the form given back from the flash, in pieces of step, is the form */
static bool given_is_form(size_t step)
{
	static uint8_t got[sizeof(s_form)];
	struct sparse_out out;

	sparse_out_start(&out, &s_flash, s_out_page, PAGE, LEN);
	for (size_t off = 0; off < s_form_len; off += step) {
		if (sparse_out_give(&out, off, got + off, MIN(step, s_form_len - off)) != 0)
			return false;
	}
	return memcmp(got, s_form, s_form_len) == 0;
}

/* ---------------------------------------------------------------- tests */

static void test_taken(void)
{
	static const size_t steps[] = { 1, 3, 4, 7, 16, 17, 2048, 2052, 3000, sizeof(s_form) };
	uint32_t len, crc;

	printf("taken in pieces\n");
	for (int tail = 0; tail <= 1; tail++) {
		make_image(tail);
		CHECK_EQ(make_form(), tail ? 4 : 5);
		for (size_t i = 0; i < ARRAY_SIZE(steps); i++) {
			f_old();
			CHECK_EQ(take(s_form, s_form_len, steps[i], &len, &crc), 0);
			CHECK_EQ(len, LEN);
			CHECK_EQ(crc, crc32_ieee(s_image, LEN));
			CHECK(flash_is_image());
			/* Only the pages sent written */
			CHECK(!f.written[2] && !f.written[3] && !f.written[9] && f.written[6]);
			CHECK(given_is_form(steps[i]));
			CHECK(given_is_form(PAGE));
		}
	}
}

static void test_given_back(void)
{
	static uint8_t got[sizeof(s_form) + 100];
	struct sparse_out out;
	uint32_t len, crc;

	printf("given back\n");
	make_image(false);
	make_form();
	f_old();
	CHECK_EQ(take(s_form, s_form_len, PAGE, &len, &crc), 0);
	/* Started over at 0, and nothing but one after another */
	sparse_out_start(&out, &s_flash, s_out_page, PAGE, LEN);
	CHECK_EQ(sparse_out_give(&out, 0, got, 100), 0);
	CHECK_EQ(sparse_out_give(&out, 200, got, 100), -EINVAL);
	CHECK_EQ(sparse_out_give(&out, 0, got, s_form_len), 0);
	CHECK(memcmp(got, s_form, s_form_len) == 0);
	/* Past its end, 0 */
	CHECK_EQ(sparse_out_give(&out, s_form_len, got, 100), 0);
	CHECK(got[0] == 0 && got[99] == 0);

	/* A page left over in a gap: the form given back is not the form */
	f.data[3 * PAGE + 10] = 0;
	CHECK(!given_is_form(PAGE));
	f.data[3 * PAGE + 10] = 0xff;
	CHECK(given_is_form(PAGE));
	/* Past the image's last page, in its block: not in the image, not given */
	f.data[LEN + 5] = 0;
	CHECK(given_is_form(PAGE));
	f.data[11 * PAGE] = 0;
	CHECK(given_is_form(PAGE));
	/* A byte of a page changed */
	f.data[5 * PAGE + 1] ^= 1;
	CHECK(!given_is_form(PAGE));
	f.data[5 * PAGE + 1] ^= 1;
	/* Page 5 moved to 4 */
	memcpy(&f.data[4 * PAGE], &f.data[5 * PAGE], PAGE);
	memset(&f.data[5 * PAGE], 0xff, PAGE);
	CHECK(!given_is_form(PAGE));
	/* A page lost */
	memset(&f.data[4 * PAGE], 0xff, PAGE);
	CHECK(!given_is_form(PAGE));
}

/* The form with its bytes at off changed to v, 4 of them, taken: what it says */
static int take_spoilt(size_t off, uint32_t v)
{
	static uint8_t form[sizeof(s_form)];
	uint32_t len, crc;

	memcpy(form, s_form, s_form_len);
	sys_put_le32(v, form + off);
	f_old();
	return take(form, s_form_len, 1000, &len, &crc);
}

static void test_refused(void)
{
	static uint8_t form[sizeof(s_form) + 8];
	/* Record k's offset in the form, records being 4 + PAGE but the last */
	size_t rec1 = SPARSE_HEAD + (4 + PAGE), rec2 = rec1 + (4 + PAGE);
	uint32_t len, crc;

	printf("refused\n");
	make_image(false);
	make_form();
	CHECK_EQ(take_spoilt(0, 0x3250534a), -EINVAL);
	CHECK_EQ(take_spoilt(4, 0), -EINVAL);
	CHECK_EQ(take_spoilt(4, SIZE + 1), -EFBIG);
	CHECK_EQ(take_spoilt(8, 4096), -EINVAL);
	CHECK_EQ(take_spoilt(12, 1), -EINVAL);
	/* Offsets: not a page's, going back, twice the same, past the image */
	CHECK_EQ(take_spoilt(rec1, PAGE + 1), -EINVAL);
	CHECK_EQ(take_spoilt(rec1, 0), -EINVAL);
	CHECK_EQ(take_spoilt(rec2, PAGE), -EINVAL);
	CHECK_EQ(take_spoilt(rec1, 11 * PAGE), -EINVAL);
	/* A page all 0xff sent */
	memcpy(form, s_form, s_form_len);
	memset(form + rec1 + 4, 0xff, PAGE);
	f_old();
	CHECK_EQ(take(form, s_form_len, PAGE, &len, &crc), -EINVAL);
	/* Bytes past the end */
	memcpy(form, s_form, s_form_len);
	f_old();
	CHECK_EQ(take(form, s_form_len + 1, PAGE, &len, &crc), -EINVAL);
	/* Stopped short: of the end, in a record, in the head */
	f_old();
	CHECK_EQ(take(s_form, s_form_len - 4, PAGE, &len, &crc), -EINVAL);
	f_old();
	CHECK_EQ(take(s_form, rec1 + 100, PAGE, &len, &crc), -EINVAL);
	f_old();
	CHECK_EQ(take(s_form, 10, PAGE, &len, &crc), -EINVAL);
	/* Just the head and the end: an image all 0xff */
	memcpy(form, s_form, SPARSE_HEAD);
	sys_put_le32(SPARSE_END, form + SPARSE_HEAD);
	f_old();
	CHECK_EQ(take(form, SPARSE_HEAD + 4, 3, &len, &crc), 0);
	memset(s_image, 0xff, LEN);
	CHECK_EQ(crc, crc32_ieee(s_image, LEN));
	CHECK(flash_is_image());
}

/* The power cut at each erase and write in turn, then the image taken again from the start */
static void test_cuts(void)
{
	unsigned int n;
	uint32_t len, crc;

	printf("power cuts\n");
	make_image(false);
	make_form();
	for (n = 1;; n++) {
		f_old();
		f.cut_at = n;
		if (take(s_form, s_form_len, 700, &len, &crc) == 0)
			break;
		CHECK(f.dead);
		f.dead = false;
		f.cut_at = 0;
		CHECK_EQ(take(s_form, s_form_len, 700, &len, &crc), 0);
		CHECK_EQ(crc, crc32_ieee(s_image, LEN));
		CHECK(flash_is_image());
		CHECK(given_is_form(PAGE));
	}
	/* 4 blocks erased, 5 pages written */
	CHECK_EQ(n, 10);
}

/* Long gaps: 33 MB, pages with bytes at 0, 4 MB and the last, its CRC the whole image's */
#define LONG_LEN (33U * 1024U * 1024U + 100U)

static unsigned int l_writes;

static int l_write(uint32_t off, const void *page, void *user)
{
	ARG_UNUSED(off);
	ARG_UNUSED(page);
	ARG_UNUSED(user);
	l_writes++;
	return 0;
}

static void test_long_gap(void)
{
	static const struct sparse_flash flash = { .write = l_write };
	static const uint32_t at[] = { 0, 4U * 1024U * 1024U, LONG_LEN / PAGE * PAGE };
	/* A page and its offset: over 2 KB, not on the stack */
	static uint8_t rec[4 + PAGE];
	uint8_t word[4];
	uint32_t expected = 0, pos = 0;
	struct sparse_in in;
	uint32_t len, crc;

	printf("long gaps\n");
	sparse_in_start(&in, &flash, s_page, PAGE, LONG_LEN);
	sys_put_le32(SPARSE_MAGIC, word);
	CHECK_EQ(sparse_in_take(&in, word, 4), 0);
	sys_put_le32(LONG_LEN, word);
	CHECK_EQ(sparse_in_take(&in, word, 4), 0);
	sys_put_le32(PAGE, word);
	CHECK_EQ(sparse_in_take(&in, word, 4), 0);
	sys_put_le32(0, word);
	CHECK_EQ(sparse_in_take(&in, word, 4), 0);
	for (size_t k = 0; k < ARRAY_SIZE(at); k++) {
		uint32_t n = MIN(PAGE, LONG_LEN - at[k]);

		/* Stream the full reference image through one page of RAM. */
		memset(rec + 4, 0xff, PAGE);
		while (pos < at[k]) {
			expected = crc32_ieee_update(expected, rec + 4, PAGE);
			pos += PAGE;
		}
		for (uint32_t i = 0; i < n; i++)
			rec[4 + i] = (uint8_t)(k * 50 + i);
		expected = crc32_ieee_update(expected, rec + 4, n);
		pos += n;
		sys_put_le32(at[k], rec);
		CHECK_EQ(sparse_in_take(&in, rec, 4 + n), 0);
	}
	sys_put_le32(SPARSE_END, word);
	CHECK_EQ(sparse_in_take(&in, word, 4), 0);
	CHECK_EQ(sparse_in_end(&in, &len, &crc), 0);
	CHECK_EQ(len, LONG_LEN);
	CHECK_EQ(crc, expected);
	CHECK_EQ(l_writes, 3);
}

int main(void)
{
	test_taken();
	test_given_back();
	test_refused();
	test_cuts();
	test_long_gap();
	printf("%d failure(s)\n", failures);
	exit(failures ? 1 : 0);
}
