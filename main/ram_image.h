/* SPDX-License-Identifier: GPL-3.0-only */
/*
 * Copyright (c) 2026 Troy Mitchell <me@troy-y.org>
 *
 * What the RAM image does as it starts (-DJANUS_RAM_IMAGE=ON): every file of the system's goes onto
 * its volatile /user, where it stands in for the one on /sys, so that nothing is needed of the
 * flash. Any other JanusOS finds its files on /sys, and these do nothing there.
 */
#ifndef JANUS_MAIN_RAM_IMAGE_H
#define JANUS_MAIN_RAM_IMAGE_H

#include <stdbool.h>

#ifdef CONFIG_JANUS_RAM_IMAGE
/* Before services_start() */
void ram_image_start(void);
/* Whether the files are on /user, once services_wait_ready() has returned. From any thread */
bool ram_image_ready(void);
#else
static inline void ram_image_start(void)
{
}

static inline bool ram_image_ready(void)
{
	return false;
}
#endif

#endif /* JANUS_MAIN_RAM_IMAGE_H */
