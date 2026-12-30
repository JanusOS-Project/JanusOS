/* SPDX-License-Identifier: GPL-3.0-only */
/*
 * Copyright (c) 2026 Troy Mitchell <me@troy-y.org>
 *
 * The simulator's panel and touch controller, as the debug command "touch" breaks them
 * (touch_sim.c).
 */
#ifndef JBM_PORTS_SIM_TOUCH_SIM_H
#define JBM_PORTS_SIM_TOUCH_SIM_H

/* The command "touch", with its arguments: 0, or -1 for wrong ones (sim_cmd.c) */
int touch_sim_cmd(const char *args);

#endif /* JBM_PORTS_SIM_TOUCH_SIM_H */
