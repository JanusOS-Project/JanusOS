// SPDX-License-Identifier: GPL-3.0-only
/*
 * Copyright (c) 2026 Troy Mitchell <me@troy-y.org>
 *
 * The takeover's write of the device info block, see devinfo_write.h: the record as
 * jbm/watch/devinfo.h lays it out, written through the guard.
 */
#include "devinfo_write.h"

#include "jbm/guard/region.h"
#include "jbm/watch/devinfo.h"
#include "jbm/watch/model.h"

#include "osal/log.h"

#include <errno.h>
#include <stdio.h>

LOG_MODULE_DECLARE(jbm, CONFIG_JBM_LOG_LEVEL);

int devinfo_write(const struct devinfo *d)
{
	struct devinfo had;
	const uint8_t *page;
	size_t len;
	int rc = devinfo_read(&had);

	/* Anything else there, even what does not read, is the original, erased with the block */
	if (rc == 0)
		return 0;
	page = devinfo_encode(d, &len);
	rc = region_erase(REGION_DEVINFO, 0, region_block());
	if (rc == 0)
		rc = region_write(REGION_DEVINFO, 0, page, len);
	if (rc == 0)
		rc = devinfo_read(&had);
	if (rc != 0) {
		LOG_ERR("the device info not written (%d)", rc);
		return rc == -ENOENT ? -EIO : rc;
	}
	LOG_INF("the device info written: \"%s\" id %u, firmware %s", had.name,
		(unsigned int)had.type_id, had.version);
	return 0;
}

int takeover_devinfo(const char *jbm)
{
	struct devinfo d = { 0 };
	int rc = model_devinfo(&d);

	if (rc != 0)
		return rc;
	snprintf(d.jbm, sizeof(d.jbm), "%s", jbm);
	return devinfo_write(&d);
}
