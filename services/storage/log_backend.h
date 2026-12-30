/* SPDX-License-Identifier: GPL-3.0-only */
/*
 * Copyright (c) 2026 Troy Mitchell <me@troy-y.org>
 *
 * The files of the storage subsystem's logs (storage/log.c), implemented in zephyr/log.c on the
 * file system mounted at /user. A log has two, 0 and 1. Only called on the storage thread, while
 * the file system is mounted, so it takes no lock.
 */
#ifndef SERVICES_STORAGE_LOG_BACKEND_H
#define SERVICES_STORAGE_LOG_BACKEND_H

#include <stddef.h>
#include <stdint.h>

/* A file open for reading */
struct sto_be_file;

/*
 * Open file which of the log called name for reading, from its start: 0, 1 if there is no such
 * file, or -1 if it cannot be opened now
 */
int sto_be_log_open(const char *name, int which, struct sto_be_file **f);
/* Read the next len bytes: how many there were, fewer only at the end of the file, or -1 */
int sto_be_log_read(struct sto_be_file *f, void *buf, size_t len);
void sto_be_log_close(struct sto_be_file *f);

/*
 * Make a file, or empty the one there is, with head alone in it: 0 once the flash has it so, or
 * -1, with the file as it was or empty
 */
int sto_be_log_create(const char *name, int which, const void *head, size_t len);
/*
 * Write head and data behind the first at bytes of a file, in place of whatever follows them: 0
 * once the flash has it all, or -1, with at least those first bytes as they were
 */
int sto_be_log_append(const char *name, int which, uint32_t at, const void *head, size_t head_len,
		      const void *data, size_t len);

/* The CRC-32 (IEEE 802.3) of len bytes at p, going on from crc, 0 for the first of them */
uint32_t sto_be_crc32(uint32_t crc, const void *p, size_t len);

#endif /* SERVICES_STORAGE_LOG_BACKEND_H */
