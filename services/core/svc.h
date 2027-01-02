/* SPDX-License-Identifier: GPL-3.0-only */
/*
 * Copyright (c) 2026 Troy Mitchell <me@troy-y.org>
 *
 * What the services share, inside services/ only: the system work queue they all run on, and
 * its executor, for their command handlers and subscriptions; each service's start, which only
 * services_start() calls; and how a service that loads values at boot tells
 * services_wait_ready() it is done.
 */
#ifndef SERVICES_CORE_SVC_H
#define SERVICES_CORE_SVC_H

#include "datacenter/datacenter.h"
#include "osal/osal.h"

#include <stdbool.h>
#include <stdint.h>

/* The system work queue */
osal_workq_t svc_system_q(void);
/* The executor every service hands the datacenter, running on the system work queue */
dc_exec_t svc_system_ex(void);

/* Each service's start, called once by services_start(), after storage_start(): 0, or -1 */
int time_start(void);
int settings_start(void);
int power_start(void);
int power_profile_start(void);
/*
 * haptics/play, on the system work queue. Fails only when the data center or memory does: an
 * absent or unready motor leaves the command answering DC_ENOENT.
 */
int haptics_start(void);
/* quiet/now, quiet/choices and quiet/set, once settings, clock and storage have said what is */
int quiet_start(void);
int health_start(void);
#ifdef CONFIG_JANUS_HEALTH_HISTORY_SAVE
/* Store the steps counted since the last store, in at most wait_ms: for svc_stopping() */
void activity_stopping(uint32_t wait_ms);
#endif
/*
 * system/device, published at once on the calling thread, before the GUI starts; fails only when
 * the data center does. A second call publishes it again, from what the board gives then: only
 * the tests make one, faking the device ID.
 */
int device_start(void);
/* system/reboot, on the system work queue */
int reboot_start(void);
#ifdef CONFIG_JANUS_USAGE
/* The power diary's clock and, with CONFIG_JANUS_USAGE_SAVE, its storage */
int usage_service_start(void);
#endif
#ifdef CONFIG_JANUS_USAGE_SAVE
/* Close the power diary and store it, in at most wait_ms: for svc_stopping() */
void usage_service_stopping(uint32_t wait_ms);
#endif
#ifdef CONFIG_JANUS_WEBLINK
/*
 * The web page's link, and with CONFIG_JANUS_COMPANION the phone's: Bluetooth, brought up on a
 * thread of its own
 */
int weblink_start(void);
#endif
#ifdef CONFIG_JANUS_COMPANION
/*
 * End the link, the phone told first (LINK_STOPPING), in at most wait_ms: for svc_stopping().
 * Returns at once if the link is not up, or has ended already for the web page's restart. It does
 * not come back
 */
void weblink_stopping(uint32_t wait_ms);
#endif

/*
 * The board is about to restart or to turn off: whichever service has something to store first
 * does so now, all of them in a second at most, whatever the flash does, and a heart rate that is
 * being measured ends before that. With
 * CONFIG_JANUS_COMPANION the link ends after that, in 1.2 s at most. On the system work queue;
 * services_stopping() is for the other threads.
 */
void svc_stopping(void);

/*
 * A service that loads values from storage at boot and publishes them, which
 * services_wait_ready() waits for. The service fills in the first two members; the rest is
 * core's.
 */
struct svc_boot {
	/* Printed when it is late */
	const char *name;
	/* Publishes the defaults, when it is late; on the thread in services_wait_ready() */
	void (*defaults)(void);
	struct svc_boot *next;
	bool done;
};

/*
 * Have services_wait_ready() wait for b, until svc_boot_loaded(). In the service's start,
 * before it asks storage to load.
 */
void svc_boot_hold(struct svc_boot *b);

/*
 * The values of b are loaded: publish(arg) publishes them, and services_wait_ready() no longer
 * waits for b. From any thread, usually the storage thread, in the load's done callback.
 *
 * publish runs under the same lock as b->defaults, so that the two never cross: defaults
 * published because b was late come before the values loaded, never after them.
 */
void svc_boot_loaded(struct svc_boot *b, void (*publish)(void *arg), void *arg);

#endif /* SERVICES_CORE_SVC_H */
