/* SPDX-License-Identifier: GPL-3.0-only */
/*
 * Copyright (c) 2026 Troy Mitchell <me@troy-y.org>
 *
 * Opt-in Zephyr CPUFreq integration for single-CPU ports.
 */

#ifndef JANUS_PORT_CPU_FREQ_H
#define JANUS_PORT_CPU_FREQ_H

#include <stdbool.h>

#ifdef CONFIG_JANUS_CPU_GOVERNOR
/* The display owner brackets active sampling. Input may renew a boost. */
void port_cpu_screen(bool on);
void port_cpu_interact(void);
#endif

/* Only from the idle decision with device readiness checked. */
void port_cpu_idle(void);

#endif
