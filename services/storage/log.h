/* SPDX-License-Identifier: GPL-3.0-only */
/*
 * Copyright (c) 2026 Troy Mitchell <me@troy-y.org>
 *
 * The logs' side of the storage thread, for storage.c alone: it has the thread, the work queue and
 * the volume, and log.c everything about the logs. Nothing without CONFIG_JANUS_STORAGE_LOG.
 */
#ifndef SERVICES_STORAGE_LOG_H
#define SERVICES_STORAGE_LOG_H

#include "osal/osal.h"

/* How the volume the logs are on stands */
enum log_volume {
	/* Mounted */
	LOG_VOLUME_READY,
	/* Not Janus's yet: storage_start() with user_later, before the attach */
	LOG_VOLUME_LATER,
	/* It could not be mounted */
	LOG_VOLUME_BROKEN
};

#ifdef CONFIG_JANUS_STORAGE_LOG
/*
 * From storage_start(): run is the work item that calls log_run(). 0, or -1 if it is NULL or memory
 * runs out
 */
int log_start(osal_work_t run);
/* On the storage thread: do what was asked of every log */
void log_run(enum log_volume volume);
/* On the storage thread, before the volume is erased: close the files, and forget what they held */
void log_release(void);
#else
static inline void log_release(void)
{
}
#endif

#endif /* SERVICES_STORAGE_LOG_H */
