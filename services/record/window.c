// SPDX-License-Identifier: GPL-3.0-only
/*
 * Copyright (c) 2026 Troy Mitchell <me@troy-y.org>
 *
 * A recording's pages in the window, see record/window.h.
 */
#ifdef CONFIG_JANUS_RECORD
#include "record/window.h"

#include <errno.h>
#include <string.h>

/* So many blocks that fail, and the flash is given up */
#define FAILURES 3U

static struct record_page s_page;

static uint32_t crc_of(const struct record_page *page)
{
	uint32_t crc = record_hw_crc(0, page, offsetof(struct record_page, crc));

	return record_hw_crc(crc, page->body, sizeof(page->body));
}

void window_seal(struct record_page *page, uint32_t session, uint32_t number, uint8_t flags)
{
	page->session = session;
	page->number = number;
	page->flags = flags;
	page->crc = crc_of(page);
}

static bool ours(const struct record_page *page)
{
	return page->magic == RECORD_MAGIC && page->version == RECORD_VERSION &&
	       page->used <= sizeof(page->body) && page->crc == crc_of(page);
}

static void set_kind(struct window *w, uint32_t block, enum window_kind kind)
{
	w->count[w->kind[block]]--;
	w->kind[block] = (uint8_t)kind;
	w->count[kind]++;
}

/* The first blank block from this one on, or none */
static void go_to(struct window *w, uint32_t block)
{
	while (block < RECORD_BLOCKS && w->kind[block] != WINDOW_BLANK)
		block++;
	w->block = block;
	w->page = 0;
}

static int scan_block(struct window *w, uint32_t block)
{
	bool foreign = false, own = false, newest = false;
	uint32_t end = 0;
	int rc = record_hw_bad(RECORD_WINDOW + block);

	if (rc < 0)
		return rc;
	if (rc) {
		set_kind(w, block, WINDOW_BAD);
		return 0;
	}
	for (uint32_t page = 0; page < RECORD_BLOCK_PAGES; page++) {
		rc = record_hw_read(RECORD_WINDOW + block, page, &s_page);
		if (!rc)
			continue;
		end = page + 1;
		if (rc == -EBADMSG)
			continue;
		if (rc < 0)
			return rc;
		if (!ours(&s_page)) {
			foreign = true;
			continue;
		}
		own = true;
		w->pages++;
		if (s_page.number > w->number) {
			newest = true;
			w->number = s_page.number;
			w->session = s_page.session;
			w->flags = s_page.flags;
		}
	}
	if (end)
		set_kind(w, block, foreign ? WINDOW_OTHER : own ? WINDOW_OURS : WINDOW_TORN);
	if (newest) {
		/* The page after the last may have been begun as the power went, and still read as
		 * erased */
		w->block = block;
		w->page = foreign ? RECORD_BLOCK_PAGES : end + 1;
	}
	return 0;
}

int window_scan(struct window *w)
{
	*w = (struct window){ .count[WINDOW_BLANK] = RECORD_BLOCKS };
	for (uint32_t block = 0; block < RECORD_BLOCKS; block++) {
		int rc = scan_block(w, block);

		if (rc)
			return rc;
	}
	if (!w->number)
		go_to(w, 0);
	else if (w->page >= RECORD_BLOCK_PAGES)
		go_to(w, w->block + 1);
	return 0;
}

uint32_t window_free(const struct window *w)
{
	uint32_t pages = 0;

	if (w->block >= RECORD_BLOCKS)
		return 0;
	for (uint32_t block = w->block + 1; block < RECORD_BLOCKS; block++)
		pages += w->kind[block] == WINDOW_BLANK ? RECORD_BLOCK_PAGES : 0;
	return pages + RECORD_BLOCK_PAGES - w->page;
}

#ifdef CONFIG_JANUS_RECORD_WRITES
int window_append(struct window *w, struct record_page *page, uint32_t session, uint8_t flags)
{
	int rc;

	while (w->block < RECORD_BLOCKS) {
		/* An erase that was cut off, or bits a cut write has left, read as erased too */
		rc = w->page ? 0 : record_hw_erase(RECORD_WINDOW + w->block);
		if (!rc) {
			window_seal(page, session, w->number + 1,
				    flags | (window_free(w) == 1 ? RECORD_FULL : 0));
			rc = record_hw_write(RECORD_WINDOW + w->block, w->page, page);
		}
		if (!rc) {
			set_kind(w, w->block, WINDOW_OURS);
			w->number = page->number;
			w->session = session;
			w->flags = page->flags;
			w->pages++;
			if (++w->page == RECORD_BLOCK_PAGES)
				go_to(w, w->block + 1);
			return 0;
		}
		if (rc != -EIO)
			return rc;
		/* Its pages can still be read, and be erased if it lets itself */
		if (!w->page)
			set_kind(w, w->block, WINDOW_TORN);
		if (++w->errors == FAILURES)
			return -EIO;
		go_to(w, w->block + 1);
	}
	return -ENOSPC;
}

static int see_blank(uint32_t block)
{
	int rc = 0;

	for (uint32_t page = 0; !rc && page < RECORD_BLOCK_PAGES; page++)
		rc = record_hw_read(RECORD_WINDOW + block, page, &s_page);
	return rc < 0 && rc != -EBADMSG ? rc : rc ? -EIO : 0;
}

/* 0, though a block that fails is not written to again if it is blank all the same */
static int erase(struct window *w, uint32_t block)
{
	int rc = record_hw_erase(RECORD_WINDOW + block);
	int blank = rc && rc != -EIO ? rc : see_blank(block);

	if (blank == 0 || blank == -EIO)
		set_kind(w, block, rc || blank ? WINDOW_OTHER : WINDOW_BLANK);
	return blank;
}

/* From the last to the first, so that what a power cut leaves is found again as a recording */
int window_erase(struct window *w)
{
	int erased = 0, failed = 0;

	for (uint32_t block = RECORD_BLOCKS; block-- > 0;) {
		int rc;

		if (w->kind[block] != WINDOW_OURS && w->kind[block] != WINDOW_TORN)
			continue;
		rc = erase(w, block);
		if (rc)
			failed = rc;
		else
			erased++;
		if (rc && rc != -EIO)
			break;
	}
	if (failed)
		return failed;
	w->pages = w->number = w->session = 0;
	w->flags = 0;
	go_to(w, 0);
	return erased;
}

/* A page of the trial: as a recording's, so that window_erase() finds it after a cut */
static void trial_page(struct record_page *page, uint32_t n)
{
	*page = (struct record_page){ .magic = RECORD_MAGIC, .version = RECORD_VERSION };
	for (size_t i = 0; i < sizeof(page->body); i++)
		page->body[i] = (uint8_t)(i * 7 + n * 13);
	window_seal(page, 1, n + 1, RECORD_ENDED);
}

int window_trial(struct window *w, struct window_trial *t)
{
	static struct record_page page;
	uint32_t from;
	int rc, left;

	*t = (struct window_trial){ 0 };
	if (w->kind[0] != WINDOW_BLANK)
		return -ENOTEMPTY;
	from = record_hw_us();
	rc = record_hw_erase(RECORD_WINDOW);
	t->erase_us = record_hw_us() - from;
	for (uint32_t n = 0; !rc && n < RECORD_BLOCK_PAGES; n++) {
		uint32_t us;

		trial_page(&page, n);
		from = record_hw_us();
		rc = record_hw_write(RECORD_WINDOW, n, &page);
		us = record_hw_us() - from;
		t->write_us += us;
		t->write_max_us = us > t->write_max_us ? us : t->write_max_us;
	}
	for (uint32_t n = 0; !rc && n < RECORD_BLOCK_PAGES; n++) {
		trial_page(&page, n);
		from = record_hw_us();
		rc = record_hw_read(RECORD_WINDOW, n, &s_page);
		t->read_us += record_hw_us() - from;
		rc = rc < 0 ? rc : memcmp(&page, &s_page, sizeof(page)) ? -EBADMSG : 0;
	}
	t->write_us /= RECORD_BLOCK_PAGES;
	t->read_us /= RECORD_BLOCK_PAGES;
	/* Whatever went wrong, it does not stay */
	left = erase(w, 0);
	return rc ? rc : left;
}
#endif
#endif
