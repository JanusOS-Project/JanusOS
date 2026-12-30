/* SPDX-License-Identifier: GPL-3.0-only */
/*
 * Copyright (c) 2026 Troy Mitchell <me@troy-y.org>
 *
 * Low-power wake edges and GPIO debounce for the default port.
 */
#ifndef JANUS_PORT_POWER_H
#define JANUS_PORT_POWER_H

#include <stdbool.h>
#include <stdint.h>

#define PORT_CROWN 1U
#define PORT_LOWER 2U

/* The same physical press can reach us first through the AON latch,
 * then through the debounced GPIO. The latch also survives a short tap
 * with no GPIO report. Unsigned age handles the uptime wrap. */
struct wake_edges {
	uint32_t at;
	uint8_t pending;
};

static inline bool wake_duplicate(struct wake_edges *edges, uint8_t key, uint32_t now,
				  uint32_t debounce)
{
	bool match = (edges->pending & key) && now - edges->at <= debounce;

	edges->pending &= ~key;
	return match;
}

#ifdef CONFIG_JANUS_STANDBY_AUDIT
void port_power_frame(void *unused);
#endif
/* The screen is lit, or about to be: everything it needs of the processor. Or it is dark. */
void port_power_screen(bool on);
/* The devices of a dark screen have power, in case it is lit soon, or have lost it */
void port_power_prepare(bool on);
void port_wake_keys(uint8_t keys);
bool port_dark_idle(void);

#endif
