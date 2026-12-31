/* SPDX-License-Identifier: GPL-3.0-only */
/*
 * Copyright (c) 2026 Troy Mitchell <me@troy-y.org>
 *
 * The Do Not Disturb service, inside services/ only. It is started with quiet_start()
 * (core/svc.h); everyone else sees its topics (datacenter/topics/quiet.h).
 */
#ifndef SERVICES_QUIET_QUIET_H
#define SERVICES_QUIET_QUIET_H

/*
 * Begin again with what storage has, as at a start of the watch, whatever there is now. Values
 * saved and not written yet are not in it. For the tests. On the system work queue's side it
 * takes effect later: 0, or -1 if out of memory.
 */
int quiet_reload(void);

#endif /* SERVICES_QUIET_QUIET_H */
