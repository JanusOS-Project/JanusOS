/* SPDX-License-Identifier: GPL-3.0-only */
/*
 * Copyright (c) 2026 Troy Mitchell <me@troy-y.org>
 *
 * The storage subsystem's backend for keys and values, implemented in zephyr/kv.c on Zephyr's
 * settings subsystem, and the size of the file system they are on. Only called on the storage
 * thread, so it takes no lock. Every key is kept under "janus/", which callers do not give; only
 * one that begins with '/' is the name, after it, of a setting of Zephyr's own.
 */
#ifndef SERVICES_STORAGE_KV_BACKEND_H
#define SERVICES_STORAGE_KV_BACKEND_H

#include "storage/storage.h"

#include <stddef.h>
#include <stdint.h>

/* Mount the file system the values are on and start the settings subsystem: 0, or -1 */
int sto_be_init(void);
#ifdef CONFIG_JANUS_STORAGE_SETTINGS
/*
 * After sto_be_init(), or without it where the storage is left alone, and before any subsystem of
 * Zephyr's uses the settings: from now on what one saves goes to post, on whatever thread it does
 * so, instead of the file. val is NULL and len 0 for a deletion. post returns 0, or a negative
 * errno if it is not kept. 0, or -1
 */
int sto_be_divert(int (*post)(const char *name, const void *val, size_t len));
/* Give Zephyr's subsystems the settings under subtree back, in this thread: 0, or -1 */
int sto_be_restore(const char *subtree);
#endif
/*
 * Call item for each key under "janus/<prefix>", with what follows "<prefix>/". 0, or -1 if
 * the backend failed; item was called for whatever it could read.
 */
int sto_be_load(const char *prefix, sto_kv_item_fn item, void *user);
/* Write a value: 0, or -1 */
int sto_be_save(const char *key, const void *val, size_t len);
/* Delete a key, which need not exist: 0, or -1 */
int sto_be_delete(const char *key);
/*
 * Erase everything kept, and mount an empty file system in its place, ready for saves: 0, or -1
 * if it could not be erased or mounted again
 */
int sto_be_erase(void);

/*
 * Give the partition a new, empty file system, whatever is on it, then mount it as sto_be_init()
 * does. Only the blocks of the new file system are written, not the whole partition: 0, or -1
 */
int sto_be_format(void);

/*
 * The size of the mounted file system and how much of it is free, in bytes, from Zephyr's
 * fs_statvfs(): 0, or -1 if it could not be measured. Only once sto_be_init(), sto_be_format()
 * or sto_be_erase() has mounted it; littlefs walks its blocks to count those in use.
 */
int sto_be_usage(uint64_t *size, uint64_t *avail);

#endif /* SERVICES_STORAGE_KV_BACKEND_H */
