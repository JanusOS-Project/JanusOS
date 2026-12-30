// SPDX-License-Identifier: GPL-3.0-only
/*
 * Copyright (c) 2026 Troy Mitchell <me@troy-y.org>
 *
 * The boot record's writes, see record.h.
 */
#include "jbm/guard/record.h"

#include "jbm/guard/region.h"

int record_append(enum boot_rec_type type, uint8_t target, const struct boot_rec_image *code,
		  const struct boot_rec_image *sys, uint8_t sys_target, const char *text)
{
	int rc = region_hold();

	if (rc != 0)
		return rc;
	rc = boot_rec_append(type, target, code, sys,
			     sys != NULL && sys->len != 0 ? sys_target : BOOT_TARGET_NONE, text,
			     NULL);
	region_release();
	return rc;
}
