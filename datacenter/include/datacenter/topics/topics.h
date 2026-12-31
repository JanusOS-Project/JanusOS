/* SPDX-License-Identifier: GPL-3.0-only */
/*
 * Copyright (c) 2026 Troy Mitchell <me@troy-y.org>
 */

/**
 * @file
 * @brief Every topic of the system, and the table dc_init() is given.
 *
 * Provisional: these topics are a first cut, shaped by the UI design and the simulator's fake
 * services before any real service exists. Expect each domain to change when its service is
 * written. Nothing outside this repository depends on them yet.
 *
 * To add a topic, define it in the header and source file of its domain under
 * datacenter/topics/, then list it in datacenter/topics/topics.c.
 */
#ifndef DATACENTER_TOPICS_TOPICS_H
#define DATACENTER_TOPICS_TOPICS_H

#include "datacenter/topics/time.h"
#include "datacenter/topics/power.h"
#include "datacenter/topics/health.h"
#include "datacenter/topics/notify.h"
#include "datacenter/topics/phone.h"
#include "datacenter/topics/input.h"
#include "datacenter/topics/system.h"
#include "datacenter/topics/haptics.h"
#include "datacenter/topics/quiet.h"
#include "datacenter/topics/settings.h"
#include "datacenter/topics/face.h"

#include <stddef.h>

#ifdef __cplusplus
extern "C" {
#endif

/** Every topic, for dc_init(). */
extern const struct dc_topic *const dc_topics[];
/** Number of entries in #dc_topics. */
extern const size_t dc_topic_count;

#ifdef __cplusplus
}
#endif

#endif /* DATACENTER_TOPICS_TOPICS_H */
