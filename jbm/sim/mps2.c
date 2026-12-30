// SPDX-License-Identifier: GPL-3.0-only
/*
 * Copyright (c) 2026 Troy Mitchell <me@troy-y.org>
 *
 * JBM on mps2: the screen and the page's lines through ports/mps2/screen.c and the
 * bridge, the flash in the bridge's file, as for JanusOS. The keys are up at the start and move by
 * the page's lines (ports/mps2/keys.c). There is no boot state, every start counting as the first
 * (boot/state.h), but in the boot chain's build (jbm/boards/mps2_chain.overlay).
 */
#include "port.h"

#include "screen.h"

#include <zephyr/kernel.h>
#include <zephyr/logging/log.h>

LOG_MODULE_DECLARE(jbm, CONFIG_JBM_LOG_LEVEL);

#define GUI_MAX_SLEEP_MS 5

int port_init(void)
{
	LOG_INF("Janus Boot Manager on mps2");
	return 0;
}

int port_gui(void)
{
	main_ui_start(screen_create());
	main_gui_loop(screen_poll, GUI_MAX_SLEEP_MS);
	return 0;
}

void port_exit(int status)
{
	LOG_INF("JBM stopped, status %d", status);
	/* The bridge stops QEMU once it sees the line */
	k_sleep(K_FOREVER);
}
