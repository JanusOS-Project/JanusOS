// SPDX-License-Identifier: GPL-3.0-only
/*
 * Copyright (c) 2026 Troy Mitchell <me@troy-y.org>
 *
 * CONFIG_JANUS_LINK_TEST_ANSWER, for tests only: whoever is at the console answers whether a client
 * may use the watch, on a board without a screen and in a script. A single character, for the
 * console's UART is looked at now and then and keeps few.
 */

#include "client.h"

#include <zephyr/device.h>
#include <zephyr/drivers/uart.h>
#include <zephyr/kernel.h>
#include <zephyr/logging/log.h>
#include <zephyr/pm/device_runtime.h>

LOG_MODULE_DECLARE(link, CONFIG_JANUS_LINK_LOG_LEVEL);

#define LOOK_MS 50
/*
 * Looks in a row that find nothing, before the question is asked. QEMU keeps what was typed and
 * gives the next character some time after one is read, on a busy host after more than one look
 */
#define QUIET_LOOKS 5

static const struct device *const s_console = DEVICE_DT_GET(DT_CHOSEN(zephyr_console));
/* The question is on the console; before that whatever comes was typed too early */
static bool s_shown;
static unsigned int s_quiet;

void client_test_ask(uint32_t number)
{
	ARG_UNUSED(number);
	/* Awake until the answer: a line that sleeps between two log lines hears nothing */
	(void)pm_device_runtime_get(s_console);
	s_shown = false;
	s_quiet = 0;
}

int64_t client_test_step(uint32_t number)
{
	unsigned char c;

	s_quiet++;
	while (uart_poll_in(s_console, &c) == 0) {
		s_quiet = 0;
		if (s_shown && (c == 'y' || c == 'n'))
			(void)link_client_reply(number, c == 'y');
	}
	/* Asked once nothing more comes, so that nothing typed before can answer */
	if (!s_shown && s_quiet >= QUIET_LOOKS) {
		s_shown = true;
		LOG_INF("TEST: allow the client with the number %06u? y or n, here", number);
	}
	return k_uptime_get() + LOOK_MS;
}

void client_test_over(void)
{
	(void)pm_device_runtime_put(s_console);
}
