// SPDX-License-Identifier: GPL-3.0-only
/*
 * Copyright (c) 2026 Troy Mitchell <me@troy-y.org>
 *
 * The device identity's backend, see device_hw.h: the devicetree root's model, which the binding
 * of the board's root compatible declares (dts/bindings/board/), and the device ID of Zephyr's
 * hwinfo, on the boards that have it (CONFIG_HWINFO). The watch's is the chip's unique ID in its
 * eFuse, through Zephyr's hwinfo of an NVMEM cell (boards/hk/hk10promax/).
 */
#include "system/device_hw.h"

#include <zephyr/devicetree.h>
#ifdef CONFIG_HWINFO
#include <zephyr/drivers/hwinfo.h>
#endif

#include <errno.h>

const char *device_hw_model(void)
{
	return DT_PROP_OR(DT_ROOT, model, NULL);
}

int device_hw_id(uint8_t *buf, size_t size)
{
#ifdef CONFIG_HWINFO
	return (int)hwinfo_get_device_id(buf, size);
#else
	(void)buf;
	(void)size;
	return -ENOSYS;
#endif
}
