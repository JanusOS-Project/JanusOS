// SPDX-License-Identifier: GPL-3.0-only
/*
 * Copyright (c) 2026 Troy Mitchell <me@troy-y.org>
 *
 * The host's answer to whether a program writes the NAND, a line on the console: on the watch
 * the debug UART, which tools/ramboot/run.sh answers ("write" with --write, "end" without).
 */
#include "ask_write.h"

#include <zephyr/device.h>
#include <zephyr/drivers/uart.h>
#include <zephyr/kernel.h>

#include <stdio.h>
#include <string.h>

static const struct device *const s_uart = DEVICE_DT_GET(DT_CHOSEN(zephyr_console));

bool ask_write(const char *who)
{
	char line[16];
	size_t n = 0;
	uint8_t c;

	if (!device_is_ready(s_uart))
		return false;
	printf("%s: write? send \"write\" to write, anything else stops\n", who);
	for (;;) {
		/* The polled UART has no receive buffer. */
		while (uart_poll_in(s_uart, &c) != 0)
			k_busy_wait(1);
		if (c == '\n')
			break;
		if (c != '\r' && n + 1 < sizeof(line))
			line[n++] = (char)c;
	}
	line[n] = '\0';
	return !strcmp(line, "write");
}
