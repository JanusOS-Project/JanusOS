/* SPDX-License-Identifier: GPL-3.0-only */
/*
 * Copyright (c) 2026 Troy Mitchell <me@troy-y.org>
 *
 * The simulated phone link, as the debug commands drive it (link_sim.c).
 */
#ifndef JBM_PORTS_SIM_LINK_SIM_H
#define JBM_PORTS_SIM_LINK_SIM_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

/*
 * Replay the recording called name, "NAME unplug" to unplug the charger once its first bytes
 * are written. Returns 0 on success or -1 if unavailable.
 */
int link_sim_send(const char *name);

/*
 * Read the backup offered from its first page, the web page connecting first if it is not, and
 * the link lost at page drop (UINT32_MAX for never)
 */
void link_sim_pull(uint32_t drop);

/*
 * The web page connected, one the user has allowed, or gone (link_client_trusted()); connected as
 * the simulator starts
 */
void link_sim_connect(bool connected);

/* A client connected in its place that the user has not allowed */
void link_sim_client(void);

/* The same, and it asks to be, with that number to compare. 0, or -ENODEV before the link is up */
int link_sim_ask(uint32_t number);

/* Print JBM's view as the web page is sent it */
void link_sim_view(void);

/*
 * The web page's answer a, numbered as remote.h has them, given on screen (-1 for the one
 * shown): the DFU_ERR_* it is told
 */
int link_sim_answer(unsigned int a, int screen);

/* A message the web page's log window was sent: its id and body */
typedef void (*link_sim_log_fn)(uint16_t id, const uint8_t *body, size_t len);

/*
 * The web page's log window, over the protocol: subscribed from the log's byte from
 * (DFU_LOG_NEW for what comes next only), given what the log holds, then the crash record,
 * each message to out. 0, or -ENODEV before the link is up, -EBUSY while the receiver has a
 * sender of its own
 */
int link_sim_log(uint64_t from, link_sim_log_fn out);

/* The web page's command line, over the protocol: line run, the result to out. 0, or as above */
int link_sim_shell(const char *line, link_sim_log_fn out);

/* The web page's DEVICE_INFO, over the protocol, the answer to out. 0, or as above */
int link_sim_info(link_sim_log_fn out);

#endif /* JBM_PORTS_SIM_LINK_SIM_H */
