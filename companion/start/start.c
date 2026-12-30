// SPDX-License-Identifier: GPL-3.0-only
/*
 * Copyright (c) 2026 Troy Mitchell <me@troy-y.org>
 *
 * Which protocol of this build speaks on which endpoint of the link: the only place that knows
 * both. Built with CONFIG_JANUS_COMPANION_SERVICE. The tests join the host to endpoints of their
 * own.
 */
#include "companion/companion.h"
#include "companion/protocol.h"

#include "link/endpoint.h"

/* The host logs what fails, and phone/link says that there is none */
void companion_service_start(void)
{
	(void)companion_start(&companion_janus, &link_companion);
}
