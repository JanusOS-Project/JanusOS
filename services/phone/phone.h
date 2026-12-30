/* SPDX-License-Identifier: GPL-3.0-only */
/*
 * Copyright (c) 2026 Troy Mitchell <me@troy-y.org>
 *
 * The phone service: phone/forget (datacenter/topics/phone.h), the bonds kept by the storage, and
 * what a phone that pairs asks (ask.h). Only with CONFIG_JANUS_COMPANION.
 */
#ifndef SERVICES_PHONE_PHONE_H
#define SERVICES_PHONE_PHONE_H

/*
 * phone/forget, on the system work queue, and what the link asks about pairing. Only
 * services_start() calls it, after ask_start() and before weblink_start(). 0, or -1
 */
int phone_start(void);

/*
 * Wait until the storage is ready for what Bluetooth saves. On the thread that starts the link,
 * right before it does: Bluetooth would otherwise start the settings itself, on that thread.
 */
void phone_wait_storage(void);

#endif /* SERVICES_PHONE_PHONE_H */
