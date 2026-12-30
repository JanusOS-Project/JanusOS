// SPDX-License-Identifier: GPL-3.0-only
/*
 * Copyright (c) 2026 Troy Mitchell <me@troy-y.org>
 *
 * Where a program goes in the PSRAM, see boot/place.h.
 */
#include "boot/place.h"

#include <errno.h>
#include <string.h>

int boot_place(const struct boot_psram *psram, const void *image, size_t len, bool jbm,
	       uint32_t *at)
{
	uint32_t room = jbm ? psram->jbm : psram->janus;
	uint32_t reset;

	*at = psram->at;
	if (len < 8 || len > room)
		return -EINVAL;
	if (!jbm) {
		*at = psram->at + psram->size - (uint32_t)len;
		/* Bytes past its own room, as a trailer, would start it lower than it is linked */
		if (len % BOOT_JANUS_ALIGN != 0)
			return -ENOEXEC;
	}
	/* The second word of the vector table, a Thumb address */
	memcpy(&reset, (const uint8_t *)image + 4, sizeof(reset));
	reset &= ~1U;
	return reset >= *at && reset - *at < len ? 0 : -ENOEXEC;
}
