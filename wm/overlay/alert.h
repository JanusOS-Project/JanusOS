/* SPDX-License-Identifier: GPL-3.0-only */
/*
 * Copyright (c) 2026 Troy Mitchell <me@troy-y.org>
 *
 * The one gate for what comes to the user by itself (docs/architecture/alerts.md): a service
 * publishes an event, and this decides whether and when it is shown. Alerts share the modal slot
 * with the other panels and give way to them. GUI thread only.
 */

#ifndef JANUS_ALERT_OVERLAY_H
#define JANUS_ALERT_OVERLAY_H

#include <stdbool.h>

/* Follow the events, once the data center and the GUI are up */
void alert_start(void);

/* Show an alert that had to wait, or give it up. Cheap when there is none */
void alert_poll(void);

/* Whether there is an alert, shown or its page on its way */
bool alert_active(void);

/* Another panel takes the place: an alert that is shown goes, one that is not waits again */
void alert_yield(void);

#endif
