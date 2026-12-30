/* SPDX-License-Identifier: GPL-3.0-only */
/*
 * Copyright (c) 2026 Troy Mitchell <me@troy-y.org>
 *
 * When the devices of a dark screen get their power, and when they lose it again.
 */

/**
 * @file
 * @brief The power of the panel, its controller and the touch panel behind a dark screen.
 */
#ifndef JANUS_POWER_PANEL_H
#define JANUS_POWER_PANEL_H

#include <errno.h>
#include <stdbool.h>

/** What the owner of the devices does with them. */
struct panel_ops {
	/** Keep the processor at the latency that powered devices need, or no longer. */
	void (*hold)(bool on);
	/** The screen is about to be lit, or it could not be. */
	void (*wake)(bool on);
	/**
	 * Power them, or tell how far that is: 0 once they are ready, @c -EINPROGRESS, after which
	 * panel_dark() is called again when it is over, or another negative errno.
	 */
	int (*resume)(void);
	/** Take their power away. Called only once @c resume has ended. */
	void (*suspend)(void);
};

/** The devices of a dark screen. Zero as it goes dark, when they have no power. */
struct panel_power {
	bool up; /**< They have power, or are about to get it. */
	bool lighting; /**< The screen is to be lit as soon as they are ready. */
	bool failed; /**< They did not come up for this preparation, and are left alone. */
};

/**
 * @brief Go on with the power of a dark screen. Called at every turn while it is dark.
 * @param p       The devices.
 * @param ops     What to do with them.
 * @param light   The screen is to be lit. Asked for once, it is remembered.
 * @param prepare It may have to be lit at once. Without it, or @p light, they lose their power.
 * @param error   Set to the errno with which they failed as they were to light the screen, else 0.
 *                The next request tries again.
 * @return Whether the screen can be lit now. It is not dark any more then: @p p starts anew.
 */
static inline bool panel_dark(struct panel_power *p, const struct panel_ops *ops, bool light,
			      bool prepare, int *error)
{
	int rc;

	*error = 0;
	p->failed &= prepare;
	if (light && !p->lighting) {
		p->lighting = true;
		ops->wake(true);
	}
	if (p->lighting || (prepare && !p->failed)) {
		if (!p->up)
			ops->hold(true);
		p->up = true;
		rc = ops->resume();
		if (rc == -EINPROGRESS || (rc == 0 && !p->lighting))
			return false;
		if (rc == 0) {
			ops->hold(false);
			*p = (struct panel_power){ 0 };
			return true;
		}
		if (p->lighting) {
			*error = rc;
			ops->wake(false);
		}
		p->lighting = false;
		p->failed = prepare;
	} else if (!p->up || ops->resume() == -EINPROGRESS) {
		return false;
	}
	ops->suspend();
	ops->hold(false);
	p->up = false;
	return false;
}

#endif
