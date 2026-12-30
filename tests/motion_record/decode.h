/* SPDX-License-Identifier: GPL-3.0-only */
/*
 * Copyright (c) 2026 Troy Mitchell <me@troy-y.org>
 *
 * The recorder's pages read back, by the description in trace/record.h alone: what the packing is
 * checked against, and the pages in the flash.
 */
#ifndef TESTS_MOTION_RECORD_DECODE_H
#define TESTS_MOTION_RECORD_DECODE_H

#include "trace/record.h"

#include <stdbool.h>

struct decoder {
	/* A sample; join is that of its block for the first one, RECORD_NEXT for the others */
	void (*sample)(uint32_t ms, const int16_t *mg, enum record_join join);
	void (*mark)(enum record_mark mark, uint32_t ms, const uint8_t *data, size_t size);
};

/* Whether the page's header and checksum are right */
bool page_right(const struct record_page *page);

/* Every record of the page: false if it does not come out even */
bool page_read(const struct record_page *page, const struct decoder *d);

#endif
