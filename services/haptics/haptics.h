/* SPDX-License-Identifier: GPL-3.0-only */
/*
 * Copyright (c) 2026 Troy Mitchell <me@troy-y.org>
 *
 * The haptics service's own interface, inside services/: the feedback switch and the timing rule
 * of haptics/play (docs/architecture/input.md, "Haptics service"). haptics_start() is in
 * core/svc.h.
 */
#ifndef SERVICES_HAPTICS_HAPTICS_H
#define SERVICES_HAPTICS_HAPTICS_H

#include <stdbool.h>
#include <stdint.h>

/*
 * Allow or suppress feedback, from the system work queue only, once services_start() has run:
 * the change is complete when the call returns. The service calls it with each settings/haptics,
 * which is where the switch is kept. Suppressing cuts a running pulse at once and cancels its
 * delayed stop; a score is then silent, but not over, and allowed again it goes on with the pulse
 * that is due. Allowing starts nothing else. Feedback is allowed until the setting is known. The
 * pattern "search" plays whether feedback is allowed or not.
 */
void haptics_set_enabled(bool on);

/*
 * Whether a request stamped at_ms and handled at now is in time to start a pulse:
 * now - at_ms is below interval_ms, and if a pulse started successfully at last_ms (started),
 * at least interval_ms + (now - at_ms) have passed since, so a request made within the interval
 * after that start stays dropped however late it is handled. Every difference is unsigned, so
 * the rule holds across the uptime's wrap, and 0 is a time like any other.
 */
bool haptics_in_time(uint32_t now, uint32_t at_ms, bool started, uint32_t last_ms,
		     uint32_t interval_ms);

#endif /* SERVICES_HAPTICS_HAPTICS_H */
