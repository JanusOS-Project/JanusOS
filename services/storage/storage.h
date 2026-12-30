/* SPDX-License-Identifier: GPL-3.0-only */
/*
 * Copyright (c) 2026 Troy Mitchell <me@troy-y.org>
 *
 * The storage subsystem: keys and values kept in the flash. Its users call it directly, not
 * through topics. They are the services and, of the gui, only the watch face engine, which keeps
 * the faces' choices itself; the rest of the gui, wm and apps cannot see it (library
 * janus_storage, services/CMakeLists.txt). Its one topic is the storage service's
 * system/storage, how much of /user is in use, measured on the storage thread
 * (datacenter/topics/system.h).
 *
 * Only the storage thread, a work queue of the subsystem's own, touches the flash. A save is
 * copied and returns at once; values wait in a table, a key in one entry with its last value,
 * and are written together CONFIG_JANUS_STORAGE_SAVE_DELAY_MS after the last save. Loading runs
 * on the storage thread too, in the order asked, after the backend is up.
 *
 * Keys are "<user>/<item>/<field>", e.g. "settings/display/brightness": each user has a prefix
 * of its own and loads what is under it. A value is bytes, whatever their type.
 *
 * What grows instead of changing goes into a log, sto_log_open(): blocks of bytes in the order
 * they came, the oldest given up as new ones need the room.
 */
#ifndef SERVICES_STORAGE_STORAGE_H
#define SERVICES_STORAGE_STORAGE_H

#include <stdbool.h>
#include <stddef.h>

#define STO_OK 0
/* A key, a value or a block too long, or empty */
#define STO_EINVAL (-1)
/* The backend is broken: not mounted, or a read or write failed */
#define STO_EIO (-2)
/* sto_kv_post() has no room, or a log is still busy: nothing kept, try again later */
#define STO_EFULL (-3)

/*
 * Start the storage subsystem: make the storage work queue and queue mounting the backend. Only
 * services_start() calls it, before anything else, after dc_init(). system/storage is unknown
 * until the storage thread has mounted the backend, or left it alone; system/storage_refresh is
 * handled from now on.
 *
 * With user_later, the backend is left alone until sto_user_attach(): the partition is not
 * Janus's yet, as in a trial run, where it still holds the watch's own firmware, and mounting an
 * empty one would format it. Until then nothing touches the flash: loads find nothing, as on a
 * new watch; saved and posted values wait in their tables, are not written nor tried again, and
 * a save or a delete that finds the table full gets STO_EIO at once, as no write can free it;
 * sto_kv_flush() and services_erase_storage() fail at once.
 *
 * Returns STO_OK, or STO_EIO if the work queue or the handler of system/storage_refresh cannot be
 * made.
 */
int storage_start(bool user_later);

/* Called on the storage thread for each key loaded; key is what follows the prefix and its '/' */
typedef void (*sto_kv_item_fn)(const char *key, const void *val, size_t len, void *user);
/*
 * Called on the storage thread once loading is over: status is STO_OK, or STO_EIO when the
 * backend failed, after the keys it could read were given.
 */
typedef void (*sto_kv_done_fn)(int status, void *user);

/*
 * Load every key under prefix, e.g. "settings": item for each, then done. Returns at once; both
 * run later on the storage thread, and may save and delete. Values saved and not written yet
 * are not among those loaded.
 *
 * Returns STO_OK; STO_EINVAL for an empty or too long prefix, or a NULL done; STO_EIO if out of
 * memory.
 */
int sto_kv_load(const char *prefix, sto_kv_item_fn item, sto_kv_done_fn done, void *user);

/*
 * Save a value of len bytes, e.g. ("settings/display/brightness", &v, 1). From any thread but
 * an interrupt. The value is copied, and replaces one of the same key still waiting; it is
 * written CONFIG_JANUS_STORAGE_SAVE_DELAY_MS after the last save. When every entry is taken,
 * they are all written at once, and the caller waits until one is free, at most
 * CONFIG_JANUS_STORAGE_FULL_WAIT_MS; on the storage thread, which cannot wait for itself, it
 * writes them there and then. A value taken in is never dropped: one that fails to write waits
 * in the table, and is tried again.
 *
 * Returns STO_OK; STO_EINVAL for an empty key, one longer than CONFIG_JANUS_STORAGE_KEY_MAX, or
 * a value of 0 bytes or more than CONFIG_JANUS_STORAGE_VALUE_MAX; STO_EIO if every entry is
 * taken and none was freed in time, as when the flash keeps failing: the value is not kept.
 */
int sto_kv_save(const char *key, const void *val, size_t len);

/*
 * Save a value as sto_kv_save() does, but never wait, whatever the table and the flash are
 * doing: for the gui thread. The value is copied into a posted table of the subsystem's own,
 * CONFIG_JANUS_STORAGE_POST_MAX keys, where it replaces one of the same key still posted, and
 * the storage thread moves it into the table later, then writes it like a saved value. While
 * the table is full and the flash keeps failing, posted values stay posted, and are moved and
 * written once the writes go well again: none is dropped. sto_kv_flush() writes them too.
 *
 * Returns STO_OK; STO_EINVAL as sto_kv_save(); STO_EFULL, at once, when the key is not posted
 * already and every posted entry is taken: the value is not kept, and the caller tries again
 * later.
 */
int sto_kv_post(const char *key, const void *val, size_t len);

/* Delete a key: waits and merges like sto_kv_save(), and returns the same */
int sto_kv_delete(const char *key);

#ifdef CONFIG_JANUS_STORAGE_SETTINGS
/*
 * Zephyr's own subsystems keep things with its settings subsystem as well, Bluetooth its bonds.
 * From storage_start() on, what they save or delete is posted as by sto_kv_post(), under the
 * name they have for it with a '/' before, whatever thread they do it on, and written there and
 * then instead of after the delay, as a restart may follow a pairing. One that finds no room or is
 * too long is an error to them.
 *
 * Reading is asked for here: give them what is kept under subtree, e.g. "bt", on the storage
 * thread, after what was asked before, then call done there. With user_later there is
 * nothing to give, which is STO_OK. Returns as sto_kv_load().
 */
int sto_settings_restore(const char *subtree, sto_kv_done_fn done, void *user);
#endif

/*
 * Write everything waiting now, posted values too, without the delay, and wait until it is
 * written. From any thread but an interrupt; on the storage thread, in a load's callbacks, it
 * writes them itself.
 *
 * Returns STO_OK, or STO_EIO if some value could not be written: it waits to be tried again.
 */
int sto_kv_flush(void);

/*
 * Make the backend Janus's, after a storage_start() with user_later: on the storage thread, the
 * partition is given a new, empty file system, whatever was on it, and mounted; then the values
 * that waited are written, and done is called there with STO_OK, or STO_EIO if it could not be
 * formatted or mounted, in which case storage goes on as with a broken flash. Returns at once.
 * After a storage_start() without user_later, nothing is formatted, and done is told how the
 * mount at boot went.
 *
 * Returns STO_OK; STO_EINVAL for a NULL done, or when called before in this boot; STO_EIO before
 * storage_start().
 */
int sto_user_attach(sto_kv_done_fn done, void *user);

#ifdef CONFIG_JANUS_STORAGE_LOG
/*
 * A log: blocks of bytes, kept in the order they were appended. A block is read back whole and
 * right, or not at all. They are in two files, /user/<name>/0.log and 1.log: when the one in use is
 * full the other one is emptied and used, so the log takes at most two files' room and always
 * keeps the last full one. storage/log.c describes the files.
 *
 * Every call returns at once and never waits, for the flash or for anyone. What it asked for is
 * done on the storage thread, which then calls done there. A log does one thing at a time: until
 * done is called its buffer is the storage's, and another call gets STO_EFULL. done may already
 * make the next one, and use the keys and values.
 */
typedef struct sto_log *sto_log_t;

/* The longest block, in bytes */
#define STO_LOG_BLOCK_MAX 4096
/* The longest name of a log, in bytes without its NUL, and the smallest file */
#define STO_LOG_NAME_MAX 15
#define STO_LOG_FILE_MIN 8192

/* On the storage thread, once what was asked for is over: rc as the call describes */
typedef void (*sto_log_done_fn)(int rc, void *user);

/*
 * Make the log called name, a directory's name of its own on /user, of two files of file_max
 * bytes each. After storage_start(), once for a name; for good. Nothing is read or written yet, so
 * it says nothing of the flash. A log kept before with larger files is read whole, and comes
 * down to the new size as its files are used again.
 *
 * Returns the log, or NULL for a name that is empty, too long or has a '/', for a file_max below
 * STO_LOG_FILE_MIN, or if out of memory.
 */
sto_log_t sto_log_open(const char *name, size_t file_max);

/*
 * Read the next block, the oldest first, into buf, of size bytes, at least STO_LOG_BLOCK_MAX. done
 * is told the block's length, 0 when none is left, or STO_EIO. The call after a 0 or an error
 * begins again with the oldest block. So does the first one: call it until the 0 to have it all.
 *
 * A block that is torn or damaged ends what is read of its file, as nothing after it can be
 * trusted, and reading goes on with the other file. With user_later, before the attach, there is no
 * block, as on a new watch. STO_EIO is a flash that is not mounted or a file that does not open.
 *
 * Returns STO_OK if done will be called; STO_EINVAL for a NULL or a short buffer; STO_EFULL while
 * the log is still at the last call.
 */
int sto_log_read(sto_log_t log, void *buf, size_t size, sto_log_done_fn done, void *user);

/*
 * Append a block of len bytes, 1 to STO_LOG_BLOCK_MAX, which are not copied: they stay as they are
 * until done is called. done is told STO_OK once the block is in the flash and outlives a power
 * cut, or STO_EIO: what the log had is still there, and the next append takes this one's place. If
 * none follows, a later reading may find the block all the same, when only the flash's answer to
 * the last write was lost. Nothing tries again by itself: the caller does, when it next has a
 * reason to. The second failure in a row has the block after it start the other file, in case it
 * is this file or the room that fails. A log needs not be read first, and a reading under way ends:
 * the next one begins again.
 *
 * With user_later, before the attach, it is STO_EIO, and nothing touches the flash. After
 * services_erase_storage() the log is empty and goes on as a new one.
 *
 * Each append costs the flash about a block's erase, as littlefs writes the last block of a file
 * again to add to it (docs/architecture/storage.md): gather what can wait, and append it at once.
 *
 * Returns as sto_log_read(), STO_EINVAL also for a len out of range.
 */
int sto_log_append(sto_log_t log, const void *data, size_t len, sto_log_done_fn done, void *user);
#endif

/*
 * Code that must never wait for the storage, the gui thread's (gui/watchface), is built with
 * STO_NEVER_WAIT: there, the calls that may wait do not compile, and sto_kv_post() is the way to
 * save.
 */
#ifdef STO_NEVER_WAIT
#pragma GCC poison sto_kv_save sto_kv_delete sto_kv_flush
#endif

#endif /* SERVICES_STORAGE_STORAGE_H */
