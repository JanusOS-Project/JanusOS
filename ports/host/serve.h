/* SPDX-License-Identifier: GPL-3.0-only */
/*
 * Copyright (c) 2026 Troy Mitchell <me@troy-y.org>
 *
 * A simulated screen on a web page: the frame buffer goes out, input and commands come in. Runs
 * on the host, see serve.c.
 */
#ifndef PORTS_HOST_SERVE_H
#define PORTS_HOST_SERVE_H

#include <poll.h>
#include <stdint.h>

/* The most connections at once, and so sockets for serve_fds(), but for the one it listens on */
#define SERVE_CLIENTS 16

/*
 * A file of the page, built in so that the simulator can run from anywhere: serve_files.c, which
 * embed.cmake makes. The last one has no path.
 */
struct serve_file {
	const char *path, *type;
	const unsigned char *data;
	unsigned long len;
};
extern const struct serve_file serve_files[];

struct serve_ops {
	/* A line from a page, see serve.c for those it handles itself; called from serve_poll() */
	void (*line)(const char *line);
	/* A page went away, perhaps with its finger down; called from serve_poll() */
	void (*closed)(void);
};

/*
 * Listen on "[ADDR:]PORT", without ADDR on the loopback address, 127.0.0.1. From here on stdout
 * and stderr also go to the pages. fb is a w by h RGB565 frame buffer that serve_poll() may read.
 * Returns 0, or -1 having said why.
 */
int serve_start(const char *where, int32_t w, int32_t h, const uint16_t *fb,
		const struct serve_ops *ops);
/* Do whatever the sockets are ready for, never blocking: call it often from the main loop */
void serve_poll(void);
/* JSON for the pages' status, sent to those there now and to each that comes later */
void serve_status(const char *json);
/*
 * Start this program over, with the arguments it was started with, in the same process, so that
 * whoever started it (a shell, systemd) still has it; the pages then connect again by themselves.
 * It runs the program's file as it is now, rebuilt or not. Every file but stdin, stdout and
 * stderr closes on the way. For the "R" a page sends, from its serve_ops.line; returns only if it
 * cannot, having said why.
 */
void serve_restart(void);
/*
 * The sockets serve_poll() has work on, for a caller that waits on its own as well: the one it
 * listens on and each page's, for input, and for output while a page's has some waiting. Puts at
 * most n in p, in no order, and returns how many; 0 when it does not serve. They change as pages
 * come and go and output waits, so ask again before each wait; after it call serve_poll(), which
 * looks at them all again itself.
 */
int serve_fds(struct pollfd *p, int n);

#endif /* PORTS_HOST_SERVE_H */
