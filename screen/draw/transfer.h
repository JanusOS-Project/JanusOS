/* SPDX-License-Identifier: GPL-3.0-only */
/*
 * Copyright (c) 2026 Troy Mitchell <me@troy-y.org>
 *
 * One band is in flight at a time. Only the submitter advances it.
 */
#ifndef JANUS_DRAW_TRANSFER_H
#define JANUS_DRAW_TRANSFER_H

#include "janus/drivers/blit.h"

#include <stddef.h>

struct draw_band {
	struct blit_job job;
	unsigned rows;
	uint32_t stamp;
	bool direct;
};

bool draw_band_ready(void);
int draw_band_start(struct draw_band *p);
int draw_band_collect(struct draw_band *p, bool wait);

/* The memory of private bands, free while none is in flight */
void *draw_band_memory(size_t *size);

#endif /* JANUS_DRAW_TRANSFER_H */
