/* SPDX-License-Identifier: GPL-3.0-only */
/*
 * Copyright (c) 2026 Troy Mitchell <me@troy-y.org>
 *
 * The one question that the link has for the watch's user, whether somebody may connect:
 * phone/pairing and phone/pair_reply (datacenter/topics/phone.h), on the system work queue. A web
 * page or an app asks through the serial service (link/client.h), which this file sees to by
 * itself, and a phone by pairing with the watch, which is phone.c's.
 */
#ifndef SERVICES_PHONE_ASK_H
#define SERVICES_PHONE_ASK_H

#include <stdbool.h>
#include <stdint.h>

/* Who asks, as far as the question depends on it */
struct ask_from {
	/* The link's call for the answer: false if this number is not what is asked now */
	bool (*reply)(uint32_t number, bool yes);
	/* How long the user has for it, in ms */
	uint32_t ms;
};

/* A question begins, and is over, as the link says it, one at a time. From any thread */
void ask_begin(const struct ask_from *from, uint32_t number);
void ask_over(bool yes);

/* Only services_start() calls it, before the link comes up. 0, or -1 */
int ask_start(void);

#endif /* SERVICES_PHONE_ASK_H */
