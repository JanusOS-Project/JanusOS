/* SPDX-License-Identifier: GPL-3.0-only */
/*
 * Copyright (c) 2026 Troy Mitchell <me@troy-y.org>
 *
 * CONFIG_JANUS_RAM_TEST_PROBE: the commands of "probe" that read an SF32LB52x's registers.
 */
#ifndef RAM_PROBE_H
#define RAM_PROBE_H

#include <zephyr/shell/shell.h>

/* "probe pins" and "probe chip"; both only read */
int probe_pins(const struct shell *sh, size_t argc, char **argv);
int probe_chip(const struct shell *sh, size_t argc, char **argv);

#endif
