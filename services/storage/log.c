// SPDX-License-Identifier: GPL-3.0-only
/*
 * Copyright (c) 2026 Troy Mitchell <me@troy-y.org>
 *
 * The storage subsystem's logs: blocks appended to one of two files, and read back in order. The
 * requests are taken from any thread; everything else runs on the storage thread, in log_run().
 *
 * A file, its numbers little endian as every board's CPU is:
 *
 *	header	"JLOG", u16 FORMAT, u16 0, u32 number, u32 CRC-32 of the 12 bytes before it
 *	block	u32 length, u32 CRC-32 of the length and the data, then the data
 *	block	...
 *
 * The number says which file is the newer one: a file is started with one more than the other
 * has, and its header is in the flash before any block of it is. So the two never have the same
 * one, whatever was interrupted, and no time or name is looked at. A file whose header does not
 * read, as that of one just made, counts as empty and is the next to be used. The number cannot
 * come around: a file a minute would take 8000 years.
 *
 * Blocks are only added to the newest file, right behind its last good one, whose place is known
 * from reading the file up to there. That is also done for an append when nobody has read the log
 * since the boot or an erase.
 */
#ifdef CONFIG_JANUS_STORAGE_LOG
#include "storage/log.h"

#include "storage/log_backend.h"
#include "storage/storage.h"

#include "osal/osal.h"
#include "osal/log.h"

#include <stdbool.h>
#include <stdint.h>
#include <string.h>

LOG_MODULE_DECLARE(svc_storage, CONFIG_JANUS_SVC_STORAGE_LOG_LEVEL);

/* Of the files' layout: a file of another one is not read, and used again as if it was empty */
#define FORMAT 1
/* So many appends in a row that failed have the next one start a file */
#define TRIES 2
/* A block nobody wants is read through a buffer of this size, on the stack */
#define CHUNK 256

struct file_head {
	char magic[4];
	uint16_t format;
	uint16_t zero;
	uint32_t number;
	uint32_t crc;
};

struct block_head {
	uint32_t len;
	uint32_t crc;
};

_Static_assert(sizeof(struct file_head) == 16 && sizeof(struct block_head) == 8,
	       "the files' layout");
_Static_assert(STO_LOG_FILE_MIN >=
		       sizeof(struct file_head) + sizeof(struct block_head) + STO_LOG_BLOCK_MAX,
	       "a new file has room for any block");

static const char magic[4] = { 'J', 'L', 'O', 'G' };

/* What was asked of a log: to read into buf, or to append data */
struct request {
	sto_log_done_fn done;
	void *user;
	void *buf;
	const void *data;
	size_t len;
};

struct sto_log {
	struct sto_log *next;
	uint32_t file_max;
	/* What is asked and not begun, with done NULL for nothing; and it is not over. s_lock. */
	struct request req;
	bool busy;

	/* The rest is the storage thread's own */

	/* The file being read, NULL if none is: which one, and how far its blocks were good */
	struct sto_be_file *f;
	int reading;
	uint32_t at;
	/* Which file is the newest, -1 if there is none, and its number */
	int newest;
	uint32_t number;
	/* Whether its end is known: how long its good part is, and that something bad follows */
	bool known;
	uint32_t size;
	bool torn;
	/* Appends that failed in a row, up to TRIES */
	int failed;
	char name[STO_LOG_NAME_MAX + 1];
};

/* Guards the list and the requests; never held over a use of the flash or a callback */
static osal_mutex_t s_lock;
static struct sto_log *s_logs;
static osal_work_t s_run;

/* ---------------------------------------------------------------- the files */

static uint32_t head_crc(const struct file_head *h)
{
	return sto_be_crc32(0, h, offsetof(struct file_head, crc));
}

/*
 * Open file which and read past its header, whose number is put in *number: 0, or 1 without a file
 * open if it has none that reads, or -1 if the file cannot be opened now
 */
static int open_file(struct sto_log *l, int which, uint32_t *number)
{
	struct file_head h;
	int rc = sto_be_log_open(l->name, which, &l->f);

	if (rc != 0) {
		l->f = NULL;
		return rc;
	}
	if (sto_be_log_read(l->f, &h, sizeof(h)) == (int)sizeof(h) &&
	    memcmp(h.magic, magic, sizeof(magic)) == 0 && h.format == FORMAT &&
	    h.crc == head_crc(&h)) {
		l->reading = which;
		l->at = sizeof(h);
		*number = h.number;
		return 0;
	}
	sto_be_log_close(l->f);
	l->f = NULL;
	return 1;
}

static void close_file(struct sto_log *l)
{
	if (l->f != NULL)
		sto_be_log_close(l->f);
	l->f = NULL;
}

/*
 * The next block of the file being read, into buf if that is not NULL: its length, 0 at the end of
 * the file, or -1 if what follows is not a whole, good block. l->at goes on past a good one only.
 */
static int next_block(struct sto_log *l, uint8_t *buf)
{
	struct block_head h;
	uint8_t chunk[CHUNK];
	uint32_t crc, done;
	int n = sto_be_log_read(l->f, &h, sizeof(h));

	if (n == 0)
		return 0;
	if (n != (int)sizeof(h) || h.len == 0 || h.len > STO_LOG_BLOCK_MAX)
		return -1;
	crc = sto_be_crc32(0, &h.len, sizeof(h.len));
	for (done = 0; done < h.len; done += (uint32_t)n) {
		uint8_t *p = buf != NULL ? buf + done : chunk;
		size_t want = h.len - done;

		if (buf == NULL && want > sizeof(chunk))
			want = sizeof(chunk);
		n = sto_be_log_read(l->f, p, want);
		if (n != (int)want)
			return -1;
		crc = sto_be_crc32(crc, p, want);
	}
	if (crc != h.crc)
		return -1;
	l->at += sizeof(h) + h.len;
	return (int)h.len;
}

/*
 * Begin with the oldest block: see which files there are and leave the older one open, or none if
 * there is no file. 0, or -1 if a file cannot be opened now, which is not taken for a missing one.
 */
static int begin(struct sto_log *l)
{
	uint32_t number[2];
	bool have[2];
	int rc;

	close_file(l);
	l->known = false;
	l->newest = -1;
	l->size = 0;
	l->torn = false;
	for (int i = 0; i < 2; i++) {
		rc = open_file(l, i, &number[i]);
		close_file(l);
		if (rc < 0)
			return -1;
		have[i] = rc == 0;
		if (have[i] && (l->newest < 0 || number[i] > l->number)) {
			l->newest = i;
			l->number = number[i];
		}
	}
	if (l->newest < 0)
		return 0;
	rc = have[!l->newest] ? !l->newest : l->newest;
	return open_file(l, rc, &number[rc]) == 0 ? 0 : -1;
}

/*
 * The next block of the log, into buf if that is not NULL: its length; 0 once none is left, when
 * the end of the newest file is known; or -1 if a file cannot be opened now
 */
static int step(struct sto_log *l, uint8_t *buf)
{
	uint32_t number;
	int n;

	while (l->f != NULL) {
		n = next_block(l, buf);
		if (n > 0)
			return n;
		close_file(l);
		if (n < 0)
			LOG_WRN("log %s: file %d is damaged from byte %u on", l->name, l->reading,
				(unsigned int)l->at);
		if (l->reading == l->newest) {
			l->size = l->at;
			l->torn = n < 0;
			break;
		}
		if (open_file(l, l->newest, &number) != 0)
			return -1;
	}
	l->known = true;
	return 0;
}

/*
 * Start a file, with the next number: the older one, or the newest itself while it has no good
 * block, so that failing again and again never costs what the other one holds
 */
static int start_file(struct sto_log *l)
{
	struct file_head h = { .format = FORMAT, .number = 1 };
	int which = 0;

	if (l->newest >= 0) {
		which = l->size > sizeof(h) ? !l->newest : l->newest;
		h.number = l->number + 1;
	}
	memcpy(h.magic, magic, sizeof(magic));
	h.crc = head_crc(&h);
	if (sto_be_log_create(l->name, which, &h, sizeof(h)) != 0)
		return -1;
	l->newest = which;
	l->number = h.number;
	l->size = sizeof(h);
	l->torn = false;
	l->failed = 0;
	LOG_INF("log %s: file %d started, number %u", l->name, which, (unsigned int)h.number);
	return 0;
}

/* ---------------------------------------------------------------- the requests */

static int read_next(struct sto_log *l, uint8_t *buf)
{
	int n;

	if (l->f == NULL && begin(l) != 0)
		return STO_EIO;
	n = step(l, buf);
	return n < 0 ? STO_EIO : n;
}

static int append(struct sto_log *l, const void *data, size_t len)
{
	struct block_head h = { .len = (uint32_t)len };
	int n;

	if (!l->known) {
		if (l->f == NULL && begin(l) != 0)
			return STO_EIO;
		do
			n = step(l, NULL);
		while (n > 0);
		if (n < 0)
			return STO_EIO;
	}
	if (l->newest < 0 || l->torn || l->failed == TRIES ||
	    l->size + sizeof(h) + len > l->file_max) {
		if (start_file(l) != 0)
			return STO_EIO;
	}
	h.crc = sto_be_crc32(sto_be_crc32(0, &h.len, sizeof(h.len)), data, len);
	if (sto_be_log_append(l->name, l->newest, l->size, &h, sizeof(h), data, len) != 0) {
		/* The next one writes at the same place, over whatever this one left */
		l->failed++;
		return STO_EIO;
	}
	l->size += sizeof(h) + (uint32_t)len;
	l->failed = 0;
	return STO_OK;
}

static int serve(struct sto_log *l, const struct request *r, enum log_volume volume)
{
	if (volume == LOG_VOLUME_LATER)
		return r->buf != NULL ? 0 : STO_EIO;
	if (volume == LOG_VOLUME_BROKEN)
		return STO_EIO;
	return r->buf != NULL ? read_next(l, r->buf) : append(l, r->data, r->len);
}

/* The logs made so far; one made later is put before them */
static struct sto_log *logs(void)
{
	struct sto_log *l;

	osal_mutex_lock(s_lock, OSAL_WAIT_FOREVER);
	l = s_logs;
	osal_mutex_unlock(s_lock);
	return l;
}

/* A log asked for something from its done has the work item come again, for all to have a turn */
void log_run(enum log_volume volume)
{
	struct request r;
	int rc;

	for (struct sto_log *l = logs(); l != NULL; l = l->next) {
		osal_mutex_lock(s_lock, OSAL_WAIT_FOREVER);
		r = l->req;
		l->req.done = NULL;
		osal_mutex_unlock(s_lock);
		if (r.done == NULL)
			continue;
		rc = serve(l, &r, volume);
		osal_mutex_lock(s_lock, OSAL_WAIT_FOREVER);
		l->busy = false;
		osal_mutex_unlock(s_lock);
		r.done(rc, r.user);
	}
}

void log_release(void)
{
	for (struct sto_log *l = logs(); l != NULL; l = l->next) {
		close_file(l);
		l->known = false;
		l->failed = 0;
	}
}

int log_start(osal_work_t run)
{
	s_lock = osal_mutex_create();
	s_run = run;
	return s_lock != NULL && run != NULL ? 0 : -1;
}

sto_log_t sto_log_open(const char *name, size_t file_max)
{
	struct sto_log *l;

	if (s_lock == NULL || name == NULL || name[0] == '\0' ||
	    memchr(name, '\0', STO_LOG_NAME_MAX + 1) == NULL || strchr(name, '/') != NULL ||
	    file_max < STO_LOG_FILE_MIN || file_max > UINT32_MAX / 2)
		return NULL;
	l = osal_malloc(sizeof(*l));
	if (l == NULL)
		return NULL;
	memset(l, 0, sizeof(*l));
	l->file_max = (uint32_t)file_max;
	l->newest = -1;
	strcpy(l->name, name);
	osal_mutex_lock(s_lock, OSAL_WAIT_FOREVER);
	l->next = s_logs;
	s_logs = l;
	osal_mutex_unlock(s_lock);
	return l;
}

static int ask(struct sto_log *l, const struct request *r)
{
	bool busy;

	osal_mutex_lock(s_lock, OSAL_WAIT_FOREVER);
	busy = l->busy;
	if (!busy) {
		l->busy = true;
		l->req = *r;
	}
	osal_mutex_unlock(s_lock);
	if (busy)
		return STO_EFULL;
	osal_work_submit(s_run);
	return STO_OK;
}

int sto_log_read(sto_log_t log, void *buf, size_t size, sto_log_done_fn done, void *user)
{
	const struct request r = { .done = done, .user = user, .buf = buf };

	if (log == NULL || buf == NULL || size < STO_LOG_BLOCK_MAX || done == NULL)
		return STO_EINVAL;
	return ask(log, &r);
}

int sto_log_append(sto_log_t log, const void *data, size_t len, sto_log_done_fn done, void *user)
{
	const struct request r = { .done = done, .user = user, .data = data, .len = len };

	if (log == NULL || data == NULL || len == 0 || len > STO_LOG_BLOCK_MAX || done == NULL)
		return STO_EINVAL;
	return ask(log, &r);
}
#endif
