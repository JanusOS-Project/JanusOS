// SPDX-License-Identifier: GPL-3.0-only
/*
 * Copyright (c) 2026 Troy Mitchell <me@troy-y.org>
 *
 * The panel the bridge plays, as far as the touch controller goes: as on the watch, its supply is
 * the panel's, on once port_display() brings that up. What the command breaks is so from the next
 * start on, and is kept over it.
 */
#include "touch_sim.h"

#include "janus/drivers/emul_ft3168.h"
#include "port.h"
#include "sim_cmd.h"

#include <zephyr/device.h>
#include <zephyr/devicetree.h>
#include <zephyr/kernel.h>
#include <zephyr/sys/util.h>

#include <string.h>

#define CHIP EMUL_DT_GET(DT_CHOSEN(zephyr_touch))

/* The panel does not come up: beside what the controller's emulator knows */
#define NO_PANEL (EMUL_FT3168_STUCK + 1)

/* By enum emul_ft3168_fault, and NO_PANEL */
static const char *const s_faults[] = { "well", "silent", "garbage", "stuck", "no-panel" };
BUILD_ASSERT(ARRAY_SIZE(s_faults) == NO_PANEL + 1);

/* How long a panel takes to come up: whatever was started before it has done its reset by then */
#define PANEL_MS 60

/* RAM the program does not have as its own: 0 at power-on, and as it was after a restart */
static volatile uint32_t *const s_kept = (volatile uint32_t *)DT_REG_ADDR(DT_NODELABEL(sim_keep));

const struct device *port_display(void)
{
	uint32_t fault = *s_kept;

	k_msleep(PANEL_MS);
	if (fault == NO_PANEL)
		return NULL;
	if (fault < NO_PANEL)
		emul_ft3168_break(CHIP, (enum emul_ft3168_fault)fault);
	emul_ft3168_supply(CHIP, true);
	/* Where the bridge has the screen from: JBM draws it itself (screen_create()) */
	return DEVICE_DT_GET(DT_NODELABEL(uart1));
}

int touch_sim_cmd(const char *args)
{
	struct emul_ft3168_count n;

	if (*args == '\0') {
		emul_ft3168_count(CHIP, &n);
		sim_echo("touch: %u transfers, %u frames, %u resets, %u without its supply\n",
			 n.transfers, n.frames, n.resets, n.unsupplied);
		return 0;
	}
	for (uint32_t i = 0; i < ARRAY_SIZE(s_faults); i++) {
		if (strcmp(args, s_faults[i]) == 0) {
			*s_kept = i;
			return 0;
		}
	}
	sim_echo_error("touch: '%s' is not well, silent, garbage, stuck or no-panel\n", args);
	return -1;
}
