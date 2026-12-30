/* SPDX-License-Identifier: GPL-3.0-only */
/*
 * Copyright (c) 2026 Troy Mitchell <me@troy-y.org>
 *
 * The recorder (docs/architecture/motion-recording.md, "Recording"), for services_start().
 */
#ifndef SERVICES_RECORD_RECORD_H
#define SERVICES_RECORD_RECORD_H

#include <stdint.h>

/* Called once, before health_start(): 0, or -1. A recording to the flash that a restart has cut off
 * goes on by itself. */
int record_service_start(void);

/* Store what waits, in at most wait_ms: for svc_stopping() */
void record_service_stopping(uint32_t wait_ms);

#endif
