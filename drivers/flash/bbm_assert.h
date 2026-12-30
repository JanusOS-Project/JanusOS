/* SPDX-License-Identifier: GPL-3.0-only */
/*
 * Copyright (c) 2026 Troy Mitchell <me@troy-y.org>
 *
 * Included ahead of sifli_bbm.c (CMakeLists.txt): the HAL_ASSERT() it uses, which only
 * bf0_hal.h defines and sifli_bbm.c does not include, as a failed one ending in
 * nand_bbm_assert() rather than in bf0_hal.h's endless loop, whether or not bf0_hal.h came
 * first.
 */
#ifndef DRIVERS_FLASH_BBM_ASSERT_H
#define DRIVERS_FLASH_BBM_ASSERT_H

void nand_bbm_assert(const char *file, int line);

#undef HAL_ASSERT
#define HAL_ASSERT(expr)                                     \
	do {                                                 \
		if (!(expr))                                 \
			nand_bbm_assert(__FILE__, __LINE__); \
	} while (0)

#endif /* DRIVERS_FLASH_BBM_ASSERT_H */
