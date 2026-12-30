/* SPDX-License-Identifier: GPL-3.0-only */
/*
 * Copyright (c) 2026 Troy Mitchell <me@troy-y.org>
 */

/**
 * @file
 * @brief The companion layer from outside: what starts it (docs/architecture/companion.md). From
 * then on it hears of phones from the link, and from everybody else through the data center.
 */
#ifndef COMPANION_COMPANION_H
#define COMPANION_COMPANION_H

#ifdef __cplusplus
extern "C" {
#endif

struct companion_protocol;
struct link_endpoint;

/**
 * @brief Speak a protocol on an endpoint from now on, for good.
 *
 * All the memory a session needs is made here. The first call also starts the companion's thread
 * and what the features handle: "phone/find" and "phone/locate_stop". "phone/link" says
 * #DC_PHONE_UNAVAILABLE until the link has told whether it knows a phone. Call it after dc_init(),
 * and twice with two endpoints for two protocols.
 *
 * @param p The protocol, such as #companion_janus.
 * @param e The endpoint that its packets come and go through.
 * @retval 0       Started.
 * @retval -ENOMEM Out of memory, or more protocols than the host has room for.
 * @return Otherwise the endpoint's negative errno: this protocol is not there.
 */
int companion_start(const struct companion_protocol *p, const struct link_endpoint *e);

#ifdef CONFIG_JANUS_COMPANION_SERVICE
/**
 * @brief Start every protocol of this build on its endpoint of the link: for services_start(). If
 * one fails, that is logged, and the watch goes on without it.
 */
void companion_service_start(void);
#endif

#ifdef __cplusplus
}
#endif

#endif /* COMPANION_COMPANION_H */
