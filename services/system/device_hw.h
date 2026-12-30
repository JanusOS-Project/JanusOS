/* SPDX-License-Identifier: GPL-3.0-only */
/*
 * Copyright (c) 2026 Troy Mitchell <me@troy-y.org>
 *
 * The device identity's backend, in zephyr/device_hw.c: what the board says it is.
 */
#ifndef SERVICES_SYSTEM_DEVICE_HW_H
#define SERVICES_SYSTEM_DEVICE_HW_H

#include <stddef.h>
#include <stdint.h>

/* The devicetree root's model, as "HK10 Pro Max+"; NULL if the board declares none */
const char *device_hw_model(void);

/*
 * The first size bytes of the device ID at most, into buf: how many were given, or a negative
 * errno, -ENOSYS where the board has no device ID, as in QEMU
 */
int device_hw_id(uint8_t *buf, size_t size);

#endif /* SERVICES_SYSTEM_DEVICE_HW_H */
