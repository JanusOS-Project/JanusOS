/* SPDX-License-Identifier: GPL-3.0-only */
/*
 * Copyright (c) 2026 Troy Mitchell <me@troy-y.org>
 */

/**
 * @file
 * @brief JBM's one way of writing the boot record (boot/record.h): held against a restore of the
 * watch's own firmware, as every change to the flash is (region_hold()).
 */
#ifndef JBM_GUARD_RECORD_H
#define JBM_GUARD_RECORD_H

#include "boot/record.h"

#include <stdint.h>

/**
 * @brief Append a record of type for target, with its code image, its /sys image for sys_target if
 *        sys has one, and its text.
 *
 * @param type       The record's type.
 * @param target     Its target.
 * @param code       The program, or NULL.
 * @param sys        /sys, or NULL.
 * @param sys_target The slot whose /sys it is.
 * @param text       The version text, or NULL.
 *
 * @return 0; -ECANCELED once the restore has begun; boot_rec_append()'s error.
 */
int record_append(enum boot_rec_type type, uint8_t target, const struct boot_rec_image *code,
		  const struct boot_rec_image *sys, uint8_t sys_target, const char *text);

#endif /* JBM_GUARD_RECORD_H */
