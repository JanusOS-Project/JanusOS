/* SPDX-License-Identifier: GPL-3.0-only */
/*
 * Copyright (c) 2026 Troy Mitchell <me@troy-y.org>
 *
 * Health service consumer of ordered motion batches.
 */
#ifndef JANUS_HEALTH_MOTION_H
#define JANUS_HEALTH_MOTION_H

#include "health/motion_hw.h"

/* Called synchronously by the collector. No sample pointer survives the call. */
bool motion_consume(const struct motion_sample *samples, unsigned count, uint32_t first,
		    enum motion_boundary boundary);

/* Forget how the wearer moved, over lost samples too: the next batch, a MOTION_RESET, is somebody
 * else's. On the collector's thread.
 */
void motion_forget(void);

#endif
