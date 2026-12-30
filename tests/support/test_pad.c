// SPDX-License-Identifier: GPL-3.0-only
/*
 * Copyright (c) 2026 Troy Mitchell <me@troy-y.org>
 *
 * A program made larger on purpose, by CONFIG_JANUS_TEST_CODE_PAD bytes of constants and
 * CONFIG_JANUS_TEST_DATA_PAD of zeroed data, for the tests of the watch's layout of the PSRAM:
 * JBM's and JanusOS's builds too large to run fail. Only in the builds for those
 * tests.
 */
#include <zephyr/init.h>
#include <zephyr/sys/util.h>

#include <stdint.h>

#if CONFIG_JANUS_TEST_CODE_PAD > 0
static const uint8_t s_code_pad[CONFIG_JANUS_TEST_CODE_PAD] = { 1 };
#endif
#if CONFIG_JANUS_TEST_DATA_PAD > 0
static uint8_t s_data_pad[CONFIG_JANUS_TEST_DATA_PAD];
#endif

/*
 * Read at boot, and the data written: kept by the link, which drops what nothing reads, and the
 * data left in the RAM, where the compiler would make data never written a constant
 */
static int pad_touch(void)
{
	uint8_t sum = 0;

#if CONFIG_JANUS_TEST_CODE_PAD > 0
	sum += ((const volatile uint8_t *)s_code_pad)[CONFIG_JANUS_TEST_CODE_PAD - 1];
#endif
#if CONFIG_JANUS_TEST_DATA_PAD > 0
	((volatile uint8_t *)s_data_pad)[CONFIG_JANUS_TEST_DATA_PAD - 1] = sum;
#endif
	ARG_UNUSED(sum);
	return 0;
}

SYS_INIT(pad_touch, APPLICATION, 99);
