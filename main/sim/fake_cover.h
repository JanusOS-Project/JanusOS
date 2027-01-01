/* SPDX-License-Identifier: GPL-3.0-only */
/*
 * Copyright (c) 2026 Troy Mitchell <me@troy-y.org>
 *
 * Covers for the simulator's music: the sun over the sea, drawn by code.
 */
#ifndef PORTS_SIM_FAKE_COVER_H
#define PORTS_SIM_FAKE_COVER_H

#include <stddef.h>
#include <stdint.h>

/* Room for any cover, in bytes */
#define FAKE_COVER_MAX 4096

/*
 * Write a baseline JPEG of DC_COVER_EDGE pixels each way into buf, FAKE_COVER_MAX bytes. Another
 * look has other colours. Returns its bytes, 0 if they do not fit.
 */
size_t fake_cover_draw(unsigned int look, uint8_t *buf, size_t size);

#endif /* PORTS_SIM_FAKE_COVER_H */
