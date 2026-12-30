/* SPDX-License-Identifier: GPL-3.0-only */
/*
 * Copyright (c) 2026 Troy Mitchell <me@troy-y.org>
 *
 * Pages of a recording in the window of the flash, inside services/record only
 * (docs/architecture/motion-recording.md, "The window"). It writes to erased blocks alone, each
 * page once, in order, and never comes back to a block. One thread calls it.
 */
#ifndef SERVICES_RECORD_WINDOW_H
#define SERVICES_RECORD_WINDOW_H

#include "record/record_hw.h"

#include <stdbool.h>
#include <stdint.h>

enum window_kind {
	WINDOW_BLANK,
	WINDOW_OURS, /* pages of a recording, and none of anything else */
	WINDOW_TORN, /* nothing that can be read, but not erased */
	WINDOW_OTHER, /* something else, or it failed: never written to nor erased */
	WINDOW_BAD, /* marked so */
	WINDOW_KINDS
};

/* Blocks count from the window's start */
struct window {
	uint8_t kind[CONFIG_JANUS_RECORD_BLOCKS];
	uint16_t count[WINDOW_KINDS];
	/* Pages of recordings that read right, and the newest of them; number 0 if there is none */
	uint32_t pages, number, session;
	uint8_t flags;
	/* Where the next page goes; block is RECORD_BLOCKS if there is no room */
	uint32_t block, page;
	/* Blocks given up since the window was read */
	uint32_t errors;
};

/* Fill in what a page's header lacks */
void window_seal(struct record_page *page, uint32_t session, uint32_t number, uint8_t flags);

/* Read the whole window: 0, or the negative errno of a chip that does not answer */
int window_scan(struct window *w);

/* Pages that can still be written */
uint32_t window_free(const struct window *w);

#ifdef CONFIG_JANUS_RECORD_WRITES
/*
 * Write a page behind the last one, sealed with the next number. A block that fails is left for the
 * next one. 0; -ENOSPC without room; -EIO after too many blocks have failed; or another negative
 * errno, as the driver refuses.
 */
int window_append(struct window *w, struct record_page *page, uint32_t session, uint8_t flags);

/* Erase what window_scan() found to be a recording's, and see that it is erased: how many blocks,
 * or a negative errno */
int window_erase(struct window *w);

struct window_trial {
	uint32_t erase_us, write_us, write_max_us, read_us;
};

/* Write a block full, read it back and erase it, the first of the window, which must be blank */
int window_trial(struct window *w, struct window_trial *t);
#endif

#endif
