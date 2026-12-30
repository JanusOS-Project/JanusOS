/* SPDX-License-Identifier: GPL-3.0-only */
/*
 * Copyright (c) 2026 Troy Mitchell <me@troy-y.org>
 *
 * The takeover's write of the device info block (jbm/watch/devinfo.h), once, before anything
 * else of the takeover is written. Private to the takeover, and its test (tests/jbm).
 */
#ifndef JBM_JOBS_TAKEOVER_DEVINFO_WRITE_H
#define JBM_JOBS_TAKEOVER_DEVINFO_WRITE_H

#include "jbm/watch/devinfo.h"

/*
 * Write the record, once: 0 if one is there already, whatever it says; else the block erased,
 * whatever it held, and the record written and read back; a negative errno if not
 */
int devinfo_write(const struct devinfo *d);

/*
 * What the watch's own firmware says of the watch and its NAND's ID, with the version jbm of the
 * JBM taking it over: 0 if a record is there already, or written and read back; -ENOENT if the
 * watch's own firmware said nothing of it; another negative errno if not written
 */
int takeover_devinfo(const char *jbm);

#endif /* JBM_JOBS_TAKEOVER_DEVINFO_WRITE_H */
