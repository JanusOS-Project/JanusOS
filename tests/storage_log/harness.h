/* SPDX-License-Identifier: GPL-3.0-only */
/*
 * Copyright (c) 2026 Troy Mitchell <me@troy-y.org>
 *
 * What the files of the log tests share: the start of the storage, calls to a log that wait for
 * their end, blocks that say which one they are, the log's files as they are on /user, and a flash
 * that counts and fails.
 */
#ifndef TESTS_STORAGE_LOG_HARNESS_H
#define TESTS_STORAGE_LOG_HARNESS_H

#include "../common/check.h"
#include "../common/tick.h"
#include "storage/storage.h"

#include "osal/osal.h"

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

/* The layout of a file (storage/log.c), written out here for a change of it to be noticed */
#define FILE_HEAD  16
#define BLOCK_HEAD 8

/* What littlefs asked of the flash since the last flash_clear() */
struct flash_use {
	uint32_t pages_read, pages_written, erases;
};

extern struct flash_use flash;
/* The so many-th write or erase from now fails, and does nothing; 0 for none */
extern uint32_t flash_fail_in;
/* Every write and erase fails */
extern bool flash_fails;
/* The storage's next erase of the volume fails, and leaves the volume unmounted */
extern bool erase_fails;
/* So many appends to come fail with half of the block's data written behind the others */
extern uint32_t append_tears;
/* Each append sleeps this long first, in ms */
extern uint32_t append_delay_ms;
/* Whether a done was called on another thread than the storage's */
extern bool off_thread;

void flash_clear(void);

/*
 * Start the kernel, the data center and the storage, on a /user erased first if erased, and run fn
 * on a thread. Returns only if that fails.
 */
int test_main(bool erased, bool user_later, void (*fn)(void));
/* Run fn, and print how it went under name */
void run(const char *name, void (*fn)(void));

/* A call to a log, and its end: what done was told, or what the call returned if it failed */
int append(sto_log_t l, const void *data, size_t len);
int read(sto_log_t l, void *buf);

/* Block n of the tests, of len bytes, at least 4: its number, then bytes that depend on it */
#define BLOCK(n, len) (block_make(n, len), block_buf), (len)
extern uint8_t block_buf[STO_LOG_BLOCK_MAX];
void block_make(uint32_t n, size_t len);

/*
 * Read the whole log and check it: every block as block_make() makes it, each number the one
 * after the last. How many there are, the first one's number in *first and the last one's in
 * *last; -1 if a read fails or a check does.
 */
int read_all(sto_log_t l, uint32_t *first, uint32_t *last);

/*
 * The log called name as after a restart: the file system unmounted and mounted again, so that
 * only what is in the flash is left of it, and the log made anew
 */
sto_log_t restart(const char *name, size_t file_max);

/* The files of a log as they are on /user: its size, -1 if there is none, and its number, 0 if its
 * header does not read */
long file_size(const char *name, int which);
uint32_t file_number(const char *name, int which);
/* The file with the higher number, -1 without one */
int file_newest(const char *name);
/* Turn over the bits of the byte at off, cut a file to size bytes, make one of len bytes */
void file_flip(const char *name, int which, long off);
void file_cut(const char *name, int which, long size);
void file_put(const char *name, int which, const void *p, size_t len);
/* A header as a log makes it, into h, of FILE_HEAD bytes */
void head_make(uint8_t *h, uint32_t number);

#endif /* TESTS_STORAGE_LOG_HARNESS_H */
