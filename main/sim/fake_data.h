/* SPDX-License-Identifier: GPL-3.0-only */
/*
 * Copyright (c) 2026 Troy Mitchell <me@troy-y.org>
 *
 * Fake data for the simulator: publishers, query providers and command handlers standing in
 * for the services.
 */
#ifndef PORTS_SIM_FAKE_DATA_H
#define PORTS_SIM_FAKE_DATA_H

#include "datacenter/datacenter.h"

/* Publish the initial values and attach the fake providers and handlers; after dc_init() */
int fake_data_start(void);

#ifndef CONFIG_JANUS_COMPANION
/* What the phone does, for "phone ..." (sim_cmd.c): 0, or -1 for an error, the reason printed */
int fake_phone_cmd(const char *args);

/*
 * Keep how the phone stands on /user from now on, and have it as it was kept, or not paired if
 * nothing was, as on a new watch. For a web page; a script starts with one that is connected.
 */
void fake_phone_keep(void);
#endif

/* The executor of the fake work queue, for the "dc" script commands (sim_cmd.c) */
dc_exec_t fake_data_exec(void);

/* The fake work queue runs an item that never returns, for "stall work" (sim_cmd.c) */
int fake_data_stall(void);

#endif /* PORTS_SIM_FAKE_DATA_H */
