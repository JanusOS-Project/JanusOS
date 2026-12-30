/* SPDX-License-Identifier: GPL-3.0-only */
/*
 * Copyright (c) 2026 Troy Mitchell <me@troy-y.org>
 *
 * What the board and the screen bridge share in the board's RAM besides the frame buffer: the
 * page's touch points on their way to the board, and how many boxes of the frame buffer the
 * bridge has copied. It sits where the board's host_link says, and the board tells the bridge
 * where that is in its H line (screen.c). The firmware, built for the Cortex-M33, and the
 * bridge, built for the host, both include this; the layout is the same for both: fixed width
 * fields, naturally aligned, little endian.
 *
 * Each field has a single writer, and the counters only grow, wrapping at 2^32: what counts is
 * the difference of two of them. A writer fills in what a counter is about before it moves the
 * counter on, with a release store; a reader loads the counter with an acquire load before it
 * reads what the counter is about, or before it writes what the other side must have finished
 * reading. The board's code runs on a host thread of QEMU's and the RAM is a shared mapping of
 * one file, so this is two processes sharing memory, and C11 atomics give the ordering on both
 * sides: the board's acquire and release are LDA and STL, which QEMU keeps ordered on the host.
 * There is no cache to clean: QEMU does not model one, and the M33 of the mps2 has none.
 *
 * A script goes by the board's clock, not the host's. QEMU then counts the board's time in
 * instructions, so the board does as much in a millisecond on a busy host as on an idle one, and
 * the board waits for the bridge in a semihosting read of SCREEN_ANSWERS, a FIFO of the bridge's
 * in the directory QEMU runs in. No instruction runs during that read, so no time passes for the
 * board, however long the host takes. The bridge answers each H, D and S line (screen.c) with one
 * struct screen_answer. Without the FIFO, as on a page, the board never waits so.
 */
#ifndef PORTS_MPS2_SCREEN_LINK_H
#define PORTS_MPS2_SCREEN_LINK_H

#include <stdint.h>

/* Points in the ring; a power of two, so that the free running counters index it */
#define SCREEN_LINK_POINTS 256

#define SCREEN_POINT_PRESS   'p'
#define SCREEN_POINT_MOVE    'm'
#define SCREEN_POINT_RELEASE 'r'

/* A point as the page sent it: off the screen, too, where a finger went past an edge */
struct screen_point {
	int16_t x;
	int16_t y;
	/* SCREEN_POINT_*; a release leaves the finger where it was and has no x, y */
	uint8_t kind;
	uint8_t reserved[3];
};

struct screen_link {
	/* Written by the bridge: the points it has put in the ring */
	uint32_t head;
	/* Written by the board: the points it has taken out */
	uint32_t tail;
	/* Written by the bridge: the boxes (F lines) it has copied out of the frame buffer */
	uint32_t copied;
	uint32_t reserved;
	/* Point n is at points[n % SCREEN_LINK_POINTS] */
	struct screen_point points[SCREEN_LINK_POINTS];
};

/* The FIFO the bridge writes its answers into, by its name for the board's semihosting */
#define SCREEN_ANSWERS "bridge.answers"
/* The longest line to the board, with the 0 that ends it: "x " and one as long as the link takes */
#define SCREEN_LINE_LEN 260

struct screen_answer {
	/* How long the board goes on, in ms of its uptime, before it asks for more of the script */
	uint32_t wait_ms;
	/* A line for the board to take now, as those on UART1; empty for none */
	char line[SCREEN_LINE_LEN];
};

_Static_assert(sizeof(struct screen_point) == 8, "the same layout on the board and the host");
_Static_assert((SCREEN_LINK_POINTS & (SCREEN_LINK_POINTS - 1)) == 0, "a power of two");

#endif /* PORTS_MPS2_SCREEN_LINK_H */
