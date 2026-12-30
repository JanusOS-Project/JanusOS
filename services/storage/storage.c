// SPDX-License-Identifier: GPL-3.0-only
/*
 * Copyright (c) 2026 Troy Mitchell <me@troy-y.org>
 *
 * The storage subsystem: the storage work queue, the table of values waiting to be written, and
 * loading. The only code that calls the values' backend, kv_backend.h, and only on the storage
 * thread.
 *
 * Two work items write the table: one CONFIG_JANUS_STORAGE_SAVE_DELAY_MS after the last save,
 * which each save pushes back, and one at once, for sto_kv_flush() and for a save that finds the
 * table full. A third mounts the backend, first, then runs the loads asked for, in order. A
 * fourth erases everything kept, for services_erase_storage(). A fifth moves the values posted
 * with sto_kv_post() from the posted table into the table, on the storage thread, which never
 * waits for room: a value without room stays posted until a write frees some. A sixth formats
 * and mounts a backend left alone at start, for sto_user_attach(). With
 * CONFIG_JANUS_STORAGE_LOG a seventh does what was asked of the logs, whose code is log.c.
 *
 * The storage service is here too: system/storage, the size of /user and what is in use,
 * measured on the storage thread once the backend is mounted, formatted or erased, and on
 * system/storage_refresh, whose handler runs on the storage thread through an executor of the
 * storage work queue. A refresh within REFRESH_MS of the last measurement measures nothing.
 */
#include "storage/storage.h"

#include "storage/kv_backend.h"
#include "storage/log.h"

#include "services/services.h"

#include "datacenter/datacenter.h"
#include "datacenter/topics/system.h"
#include "osal/osal.h"
#include "osal/log.h"

#include <errno.h>
#include <stdbool.h>
#include <stdint.h>
#include <string.h>

LOG_MODULE_DECLARE(svc_storage, CONFIG_JANUS_SVC_STORAGE_LOG_LEVEL);

#define KEY_MAX	  CONFIG_JANUS_STORAGE_KEY_MAX
#define VALUE_MAX CONFIG_JANUS_STORAGE_VALUE_MAX
#define PENDING	  CONFIG_JANUS_STORAGE_PENDING_MAX
#define POSTED	  CONFIG_JANUS_STORAGE_POST_MAX
/* A value that could not be written is tried again after the delay, or this long without one */
#define RETRY_MS (CONFIG_JANUS_STORAGE_SAVE_DELAY_MS ? CONFIG_JANUS_STORAGE_SAVE_DELAY_MS : 1000)
/*
 * A refresh this soon after the last measurement only replies: a page may ask each time it
 * appears, and littlefs reads every block's metadata to count those in use
 */
#define REFRESH_MS 5000

/*
 * A key waiting to be written: its last value, or that it is deleted. It keeps its entry while
 * it is written, from a copy, and only gives it up once written, if it was not saved again
 * meanwhile: saved tells.
 */
struct entry {
	bool used;
	bool del;
	uint16_t len;
	/* Counts the saves of the key since it took the entry */
	uint32_t saved;
	char key[KEY_MAX + 1];
	uint8_t val[VALUE_MAX];
};

/* A value posted, waiting to be moved into the table: the key's last one, or that it is deleted */
struct posted {
	bool used;
	bool del;
	uint16_t len;
	char key[KEY_MAX + 1];
	uint8_t val[VALUE_MAX];
};

/* A copy of an entry being written, and where it is */
struct out {
	struct entry e;
	size_t i;
};

/* A load asked for, waiting for the storage thread */
struct load_req {
	struct load_req *next;
	sto_kv_item_fn item;
	sto_kv_done_fn done;
	void *user;
	/* prefix is a subtree of Zephyr's settings, for its owner */
	bool settings;
	char prefix[KEY_MAX + 1];
};

/* A key the backend gave, kept until it has finished reading: the key, its NUL, the value */
struct loaded {
	struct loaded *next;
	size_t len;
	char data[];
};

struct collect {
	struct loaded *head;
	struct loaded **tail;
	bool failed;
};

static osal_workq_t s_q;
static osal_work_t s_run_w, s_delay_w, s_now_w, s_post_w;

/*
 * Held by the storage work functions while they run, so that on_storage_thread() can tell the
 * storage thread. Taken before s_lock.
 */
static osal_mutex_t s_thread;

/* Guards everything below it, up to the storage thread's own */
static osal_mutex_t s_lock;
static struct entry s_pending[PENDING];
static struct posted s_posted[POSTED];
static struct load_req *s_loads, **s_loads_tail = &s_loads;
/* Saves waiting for a free entry, woken after each write of the table */
static uint32_t s_room_waiting;
/* A flush waiting for a write of the whole table, and how that write went */
static bool s_flush_waiting;
static int s_flush_rc;
/* No new key is posted, as if every posted entry were taken: services_refuse_posts() */
static bool s_refusing;
#ifdef CONFIG_JANUS_STORAGE_SETTINGS
/* A setting of Zephyr's was posted: what is posted is written without the delay */
static bool s_soon;
#endif

static osal_sem_t s_room;
static osal_sem_t s_flushed;
/* One flush at a time: s_flush_rc is for the flush waiting on s_flushed */
static osal_mutex_t s_flush_lock;

/* One erase at a time: s_erase_rc is for the caller waiting on s_erased */
static osal_mutex_t s_erase_lock;
static osal_sem_t s_erased;
static osal_work_t s_erase_w;
static int s_erase_rc;

/* The attach's work, and whom it tells */
static osal_work_t s_attach_w;
static sto_kv_done_fn s_attach_done;
static void *s_attach_user;
/* The backend is left alone until sto_user_attach(); only the storage thread clears it */
static bool s_later;

/* system/storage_refresh's handler runs on it, on the storage thread */
static dc_exec_t s_ex;

/* What the program puts on an empty /user, services_fill_user(); set before the thread runs */
static int (*s_fill)(void);

/* The storage thread's own */
static bool s_mounted;
/* Whether system/storage was measured, and when, by osal_time_ms() */
static bool s_measured;
static uint32_t s_measured_at;
/* Whether the last write of the table failed: its retry is set, nothing is to be sooner */
static bool s_failing;
static struct out s_out[PENDING];

/*
 * Whether the caller is the storage thread, i.e. in a callback of a load: the storage work
 * functions hold s_thread while they run, and osal_mutex_lock() fails with OSAL_EINVAL for a
 * thread that already holds the mutex, where another thread would get it, or time out.
 */
static bool on_storage_thread(void)
{
	int rc = osal_mutex_lock(s_thread, OSAL_NO_WAIT);

	if (rc == OSAL_OK)
		osal_mutex_unlock(s_thread);
	return rc == OSAL_EINVAL;
}

/*
 * The pending entry of key, or a free one if it has none; NULL if the table is full. s_lock held.
 */
static struct entry *find_entry(const char *key)
{
	struct entry *free = NULL;

	for (size_t i = 0; i < PENDING; i++) {
		if (!s_pending[i].used) {
			if (free == NULL)
				free = &s_pending[i];
			continue;
		}
		if (strcmp(s_pending[i].key, key) == 0)
			return &s_pending[i];
	}
	return free;
}

/* Put key's value, or its deletion, in entry e, free or key's own. s_lock held. */
static void fill_entry(struct entry *e, const char *key, const void *val, size_t len, bool del)
{
	if (!e->used) {
		e->used = true;
		e->saved = 0;
		strcpy(e->key, key);
	}
	e->saved++;
	e->del = del;
	e->len = (uint16_t)len;
	if (!del)
		memcpy(e->val, val, len);
}

/*
 * Move the posted values into the table, as far as it has room, on the storage thread; those
 * without room stay posted, in no particular order, for after the next write. Returns how many
 * stay.
 */
static size_t move_posted(void)
{
	size_t moved = 0, left = 0;
	struct entry *e;

	osal_mutex_lock(s_lock, OSAL_WAIT_FOREVER);
	for (size_t i = 0; i < POSTED; i++) {
		struct posted *p = &s_posted[i];

		if (!p->used)
			continue;
		e = find_entry(p->key);
		if (e == NULL) {
			left++;
			continue;
		}
		fill_entry(e, p->key, p->val, p->len, p->del);
		p->used = false;
		moved++;
	}
	osal_mutex_unlock(s_lock);
	/* As a save does: written with the others, after the delay */
	if (moved)
		osal_work_schedule(s_delay_w, CONFIG_JANUS_STORAGE_SAVE_DELAY_MS);
	return left;
}

/*
 * Write the whole table, on the storage thread. What is written is a copy, and the values stay
 * in their entries meanwhile, so that saves go on: one of a key being written replaces its value
 * in the entry, which the write then leaves taken, for the next one to write the new value. An
 * entry is only freed once its value is written; one that fails stays as it is, and is tried
 * again after a delay. Nothing is dropped.
 *
 * A flush waiting when the copy is taken has its values in it, and is woken once they are
 * written; one that came later waits for the next write. Saves waiting for a free entry are
 * woken after every write, and look again.
 *
 * Posted values are moved in first. Those the table had no room for are moved into what the
 * write freed, and written in another pass, as long as the writes go well and free entries: a
 * flush is over when what was posted before it is written too.
 */
static int write_round(void)
{
	uint32_t room;
	size_t n, failed = 0, freed, left;
	bool flush = false;
	int rc;

	do {
		left = move_posted();
		n = 0;
		freed = 0;
		osal_mutex_lock(s_lock, OSAL_WAIT_FOREVER);
		for (size_t i = 0; i < PENDING; i++) {
			if (!s_pending[i].used)
				continue;
			/* Left alone: each one fails, without a copy, and nothing is freed */
			if (s_later) {
				failed++;
				continue;
			}
			s_out[n].e = s_pending[i];
			s_out[n].i = i;
			n++;
		}
		flush |= s_flush_waiting;
		s_flush_waiting = false;
		osal_mutex_unlock(s_lock);

		for (size_t k = 0; k < n; k++) {
			struct entry *e = &s_out[k].e;

			if (!s_mounted)
				rc = -1;
			else if (e->del)
				rc = sto_be_delete(e->key);
			else
				rc = sto_be_save(e->key, e->val, e->len);
			/* Marks the copy written; one that failed keeps used set */
			if (rc == 0)
				e->used = false;
			else
				failed++;
		}

		osal_mutex_lock(s_lock, OSAL_WAIT_FOREVER);
		for (size_t k = 0; k < n; k++) {
			struct entry *e = &s_pending[s_out[k].i];

			/* Written, and not saved again since the copy was taken */
			if (!s_out[k].e.used && e->saved == s_out[k].e.saved) {
				e->used = false;
				freed++;
			}
		}
		osal_mutex_unlock(s_lock);
		/* Another pass only for posted values left out, and only if it can take some */
	} while (left && !failed && freed);

	rc = failed ? STO_EIO : STO_OK;
	s_failing = failed;
	osal_mutex_lock(s_lock, OSAL_WAIT_FOREVER);
	if (flush)
		s_flush_rc = rc;
	room = s_room_waiting;
	s_room_waiting = 0;
	osal_mutex_unlock(s_lock);

	/* Left alone, the values wait for the attach, which writes them: no retry until then */
	if (failed && !s_later) {
		LOG_WRN("%zu value(s) not written, trying again in %d ms", failed, RETRY_MS);
		osal_work_schedule(s_delay_w, RETRY_MS);
	}
	while (room--)
		osal_sem_post(s_room);
	if (flush)
		osal_sem_post(s_flushed);
	return rc;
}

/* Bytes in KiB, rounded down */
static uint32_t kib(uint64_t bytes)
{
	uint64_t k = bytes / 1024;

	return k > UINT32_MAX ? UINT32_MAX : (uint32_t)k;
}

/*
 * Measure /user and publish system/storage, on the storage thread: unavailable, its sizes 0,
 * while it is not mounted, as when it is left alone until attached, and when it cannot be
 * measured.
 */
static void measure(void)
{
	struct dc_system_storage st;
	uint64_t size, avail;

	memset(&st, 0, sizeof(st));
	st.state = DC_STORAGE_UNAVAILABLE;
	if (s_mounted && sto_be_usage(&size, &avail) == 0) {
		st.state = DC_STORAGE_MEASURED;
		st.total_kib = kib(size);
		st.free_kib = kib(avail);
		st.used_kib = st.total_kib - st.free_kib;
	}
	s_measured = true;
	s_measured_at = osal_time_ms();
	dc_publish(&dc_system_storage, &st, sizeof(st));
}

/* system/storage_refresh, on the storage thread; the reply follows the publication */
static void on_refresh(dc_call_t call, const void *args, void *user)
{
	(void)args;
	(void)user;
	osal_mutex_lock(s_thread, OSAL_WAIT_FOREVER);
	if (!s_measured || osal_time_ms() - s_measured_at >= REFRESH_MS)
		measure();
	osal_mutex_unlock(s_thread);
	dc_reply(call, DC_OK, NULL);
}

static void write_work(void *arg)
{
	(void)arg;
	osal_mutex_lock(s_thread, OSAL_WAIT_FOREVER);
	write_round();
	osal_mutex_unlock(s_thread);
}

#ifdef CONFIG_JANUS_STORAGE_SETTINGS
/* Whether one of Zephyr's settings was posted since the last look */
static bool take_soon(void)
{
	bool soon;

	osal_mutex_lock(s_lock, OSAL_WAIT_FOREVER);
	soon = s_soon;
	s_soon = false;
	osal_mutex_unlock(s_lock);
	return soon;
}
#else
static bool take_soon(void)
{
	return false;
}
#endif

/*
 * Values were posted: into the table. Those it has no room for have it written at once, as a
 * save that finds it full does, and so does a setting of Zephyr's, unless the last write failed:
 * then the retry it set writes it, and moves them, and a failing flash is not written to any
 * sooner.
 */
static void post_work(void *arg)
{
	bool soon = take_soon();

	(void)arg;
	osal_mutex_lock(s_thread, OSAL_WAIT_FOREVER);
	if ((move_posted() || soon) && !s_failing)
		write_round();
	osal_mutex_unlock(s_thread);
}

/* What the backend gives is kept, and handed on once it is done: the callbacks may then write */
static void collect(const char *key, const void *val, size_t len, void *user)
{
	struct collect *c = user;
	size_t klen = strlen(key);
	struct loaded *l = osal_malloc(sizeof(*l) + klen + 1 + len);

	if (l == NULL) {
		c->failed = true;
		return;
	}
	l->next = NULL;
	l->len = len;
	memcpy(l->data, key, klen + 1);
	memcpy(l->data + klen + 1, val, len);
	*c->tail = l;
	c->tail = &l->next;
}

static void load(const struct load_req *r)
{
	struct collect c = { .tail = &c.head };
	int status = STO_OK;

	/* Left alone, the backend has nothing of Janus's yet: an empty load, as on a new watch */
	if (s_later)
		status = STO_OK;
#ifdef CONFIG_JANUS_STORAGE_SETTINGS
	else if (r->settings)
		status = s_mounted && sto_be_restore(r->prefix) == 0 ? STO_OK : STO_EIO;
#endif
	else if (!s_mounted || sto_be_load(r->prefix, collect, &c) != 0 || c.failed)
		status = STO_EIO;
	while (c.head != NULL) {
		struct loaded *l = c.head;

		c.head = l->next;
		if (r->item != NULL)
			r->item(l->data, l->data + strlen(l->data) + 1, l->len, r->user);
		osal_free(l);
	}
	r->done(status, r->user);
}

#ifdef CONFIG_JANUS_STORAGE_SETTINGS
static int post_setting(const char *name, const void *val, size_t len);
#endif

/* A backend just mounted, with what the program puts on it: whether it is of use */
static bool filled(void)
{
	return s_fill == NULL || s_fill() == 0;
}

/* Mount the backend the first time, unless left alone; then run the loads asked for, in order */
static void run_work(void *arg)
{
	static bool started;
	struct load_req *r;

	(void)arg;
	osal_mutex_lock(s_thread, OSAL_WAIT_FOREVER);
	if (!started) {
		started = true;
		if (s_later)
			LOG_INF("/user is left alone until it is attached");
		else
			s_mounted = sto_be_init() == 0 && filled();
#ifdef CONFIG_JANUS_STORAGE_SETTINGS
		/* Whatever became of the mount: Bluetooth comes up all the same, and saves */
		(void)sto_be_divert(post_setting);
#endif
		measure();
	}
	for (;;) {
		osal_mutex_lock(s_lock, OSAL_WAIT_FOREVER);
		r = s_loads;
		if (r != NULL) {
			s_loads = r->next;
			if (s_loads == NULL)
				s_loads_tail = &s_loads;
		}
		osal_mutex_unlock(s_lock);
		if (r == NULL)
			break;
		load(r);
		osal_free(r);
	}
	osal_mutex_unlock(s_thread);
}

#ifdef CONFIG_JANUS_STORAGE_LOG
/*
 * What was asked of the logs, on the storage thread: after the mount at boot, which is queued
 * before a log can be made
 */
static void log_work(void *arg)
{
	enum log_volume volume = LOG_VOLUME_BROKEN;

	(void)arg;
	osal_mutex_lock(s_thread, OSAL_WAIT_FOREVER);
	if (s_later)
		volume = LOG_VOLUME_LATER;
	else if (s_mounted)
		volume = LOG_VOLUME_READY;
	log_run(volume);
	osal_mutex_unlock(s_thread);
}
#endif

/*
 * Erase the backend, on the storage thread, after the mount at boot: it is queued after it. The
 * values waiting, posted ones too, are dropped first, as they would otherwise be written onto the
 * empty file system; the saves waiting for a free entry are woken, as every entry now is. A flush
 * waiting is not: the write it asked for still comes, and finds the table empty.
 */
static void erase_work(void *arg)
{
	uint32_t room;

	(void)arg;
	osal_mutex_lock(s_thread, OSAL_WAIT_FOREVER);
	/* Not Janus's to erase: the values waiting are kept for the attach */
	if (s_later) {
		LOG_ERR("/user is not attached, not erased");
		s_erase_rc = -1;
		osal_mutex_unlock(s_thread);
		osal_sem_post(s_erased);
		return;
	}
	osal_mutex_lock(s_lock, OSAL_WAIT_FOREVER);
	for (size_t i = 0; i < PENDING; i++)
		s_pending[i].used = false;
	for (size_t i = 0; i < POSTED; i++)
		s_posted[i].used = false;
	room = s_room_waiting;
	s_room_waiting = 0;
	osal_mutex_unlock(s_lock);
	while (room--)
		osal_sem_post(s_room);
	log_release();
	s_mounted = sto_be_erase() == 0 && filled();
	s_erase_rc = s_mounted ? 0 : -1;
	measure();
	osal_mutex_unlock(s_thread);
	osal_sem_post(s_erased);
}

/*
 * Format and mount the backend left alone, then write what waited, on the storage thread. Queued
 * after the mount at boot, so that it finds s_later as storage_start() set it. s_later is
 * cleared before the write, under s_lock, which saves look at it under: from then on a full
 * table waits for writes as usual.
 */
static void attach_work(void *arg)
{
	int status;

	(void)arg;
	osal_mutex_lock(s_thread, OSAL_WAIT_FOREVER);
	if (s_later) {
		s_mounted = sto_be_format() == 0;
		osal_mutex_lock(s_lock, OSAL_WAIT_FOREVER);
		s_later = false;
		osal_mutex_unlock(s_lock);
		if (s_mounted)
			LOG_INF("/user formatted and mounted");
		write_round();
		measure();
	}
	status = s_mounted ? STO_OK : STO_EIO;
	s_attach_done(status, s_attach_user);
	osal_mutex_unlock(s_thread);
}

void services_fill_user(int (*fill)(void))
{
	s_fill = fill;
}

int storage_start(bool user_later)
{
	struct dc_system_storage unknown;

	s_thread = osal_mutex_create();
	s_lock = osal_mutex_create();
	s_flush_lock = osal_mutex_create();
	s_room = osal_sem_create(0, 65535);
	s_flushed = osal_sem_create(0, 1);
	s_erase_lock = osal_mutex_create();
	s_erased = osal_sem_create(0, 1);
	s_q = osal_workq_create("storage", CONFIG_JANUS_STORAGE_STACK_SIZE,
				CONFIG_JANUS_STORAGE_PRIO);
	if (s_thread == NULL || s_lock == NULL || s_flush_lock == NULL || s_room == NULL ||
	    s_flushed == NULL || s_erase_lock == NULL || s_erased == NULL || s_q == NULL) {
		LOG_ERR("cannot start");
		return STO_EIO;
	}
	s_run_w = osal_work_create(s_q, run_work, NULL);
	s_delay_w = osal_work_create(s_q, write_work, NULL);
	s_now_w = osal_work_create(s_q, write_work, NULL);
	s_erase_w = osal_work_create(s_q, erase_work, NULL);
	s_post_w = osal_work_create(s_q, post_work, NULL);
	s_attach_w = osal_work_create(s_q, attach_work, NULL);
	if (s_run_w == NULL || s_delay_w == NULL || s_now_w == NULL || s_erase_w == NULL ||
	    s_post_w == NULL || s_attach_w == NULL) {
		LOG_ERR("cannot start");
		return STO_EIO;
	}
#ifdef CONFIG_JANUS_STORAGE_LOG
	if (log_start(osal_work_create(s_q, log_work, NULL)) != 0) {
		LOG_ERR("cannot start the logs");
		return STO_EIO;
	}
#endif
	s_ex = dc_exec_create_workq(s_q);
	if (s_ex == NULL ||
	    dc_command_handle(&dc_system_storage_refresh, s_ex, on_refresh, NULL) != DC_OK) {
		LOG_ERR("cannot handle %s", dc_system_storage_refresh.name);
		return STO_EIO;
	}
	/* Until the storage thread has mounted /user, or left it alone */
	memset(&unknown, 0, sizeof(unknown));
	unknown.state = DC_STORAGE_UNKNOWN;
	dc_publish(&dc_system_storage, &unknown, sizeof(unknown));
	s_later = user_later;
	osal_work_submit(s_run_w);
	return STO_OK;
}

static bool key_ok(const char *key)
{
	/* memchr() stops at the first NUL, so a short key is not read past */
	return key != NULL && key[0] != '\0' && memchr(key, '\0', KEY_MAX + 1) != NULL;
}

static int queue_load(const char *prefix, bool settings, sto_kv_item_fn item, sto_kv_done_fn done,
		      void *user)
{
	struct load_req *r;

	if (!key_ok(prefix) || done == NULL)
		return STO_EINVAL;
	r = osal_malloc(sizeof(*r));
	if (r == NULL)
		return STO_EIO;
	r->next = NULL;
	r->item = item;
	r->done = done;
	r->user = user;
	r->settings = settings;
	strcpy(r->prefix, prefix);

	osal_mutex_lock(s_lock, OSAL_WAIT_FOREVER);
	*s_loads_tail = r;
	s_loads_tail = &r->next;
	osal_mutex_unlock(s_lock);
	osal_work_submit(s_run_w);
	return STO_OK;
}

int sto_kv_load(const char *prefix, sto_kv_item_fn item, sto_kv_done_fn done, void *user)
{
	return queue_load(prefix, false, item, done, user);
}

/*
 * Put a value, or a deletion, in the table. A full table is written at once: by the caller
 * itself on the storage thread, which cannot wait for its own work queue, and only once; by the
 * storage thread for any other, which waits, at most CONFIG_JANUS_STORAGE_FULL_WAIT_MS, for an
 * entry to be freed. While writes keep failing, nothing is freed: the next try comes after the
 * delay a failure sets, not sooner, so that a failing flash is not hammered.
 *
 * s_room counts wakeups, not free entries: one may be left from a save that timed out, so the
 * table is looked at again after every wake.
 */
static int queue(const char *key, const void *val, size_t len, bool del)
{
	bool self = on_storage_thread();
	bool asked = false;
	uint32_t start = osal_time_ms();
	uint32_t waited;
	struct entry *e;

	osal_mutex_lock(s_lock, OSAL_WAIT_FOREVER);
	while ((e = find_entry(key)) == NULL) {
		waited = osal_time_ms() - start;
		/* Left alone, no write frees an entry: no wait */
		if (s_later ||
		    (self ? asked : asked && waited >= CONFIG_JANUS_STORAGE_FULL_WAIT_MS)) {
			osal_mutex_unlock(s_lock);
			LOG_INF("%s not kept, every entry is taken", key);
			return STO_EIO;
		}
		if (self) {
			osal_mutex_unlock(s_lock);
			write_round();
		} else {
			s_room_waiting++;
			osal_mutex_unlock(s_lock);
			if (!asked)
				osal_work_submit(s_now_w);
			osal_sem_wait(s_room, CONFIG_JANUS_STORAGE_FULL_WAIT_MS - waited);
		}
		asked = true;
		osal_mutex_lock(s_lock, OSAL_WAIT_FOREVER);
	}
	fill_entry(e, key, val, len, del);
	osal_mutex_unlock(s_lock);

	/* Pushes back the write already waiting: a value saved again and again is written once */
	osal_work_schedule(s_delay_w, CONFIG_JANUS_STORAGE_SAVE_DELAY_MS);
	return STO_OK;
}

int sto_kv_save(const char *key, const void *val, size_t len)
{
	if (!key_ok(key) || val == NULL || len == 0 || len > VALUE_MAX)
		return STO_EINVAL;
	return queue(key, val, len, false);
}

/*
 * Never waits: s_lock is only ever held to copy entries, never over a write or a wait, and the
 * work is only queued. The storage thread takes the value in post_work().
 */
static int post(const char *key, const void *val, size_t len, bool del)
{
	/* Said once until a post is taken again: the poster tries again and again */
	static bool full_said;
	struct posted *p = NULL;
	bool said;

	osal_mutex_lock(s_lock, OSAL_WAIT_FOREVER);
	for (size_t i = 0; i < POSTED; i++) {
		if (!s_posted[i].used) {
			if (p == NULL && !s_refusing)
				p = &s_posted[i];
			continue;
		}
		if (strcmp(s_posted[i].key, key) == 0) {
			p = &s_posted[i];
			break;
		}
	}
	if (p == NULL) {
		said = full_said;
		full_said = true;
		osal_mutex_unlock(s_lock);
		if (!said)
			LOG_INF("%s not posted, every posted entry is taken", key);
		return STO_EFULL;
	}
	full_said = false;
	if (!p->used) {
		p->used = true;
		strcpy(p->key, key);
	}
	p->del = del;
	p->len = (uint16_t)len;
	if (!del)
		memcpy(p->val, val, len);
	osal_mutex_unlock(s_lock);
	osal_work_submit(s_post_w);
	return STO_OK;
}

int sto_kv_post(const char *key, const void *val, size_t len)
{
	if (!key_ok(key) || val == NULL || len == 0 || len > VALUE_MAX)
		return STO_EINVAL;
	return post(key, val, len, false);
}

#ifdef CONFIG_JANUS_STORAGE_SETTINGS
/*
 * What a subsystem of Zephyr's saves, on its own thread: posted under '/' and its name. It is
 * written without the delay: such saves are rare, and a bond lost to a restart soon after the
 * pairing is one that the phone still believes in.
 */
static int post_setting(const char *name, const void *val, size_t len)
{
	char key[KEY_MAX + 1];
	size_t n = strlen(name);
	int rc;

	if (n + 1 > KEY_MAX || len > VALUE_MAX) {
		LOG_ERR("%s, %zu bytes, is too long to keep", name, len);
		return -EMSGSIZE;
	}
	key[0] = '/';
	memcpy(key + 1, name, n + 1);
	osal_mutex_lock(s_lock, OSAL_WAIT_FOREVER);
	s_soon = true;
	osal_mutex_unlock(s_lock);
	rc = post(key, val, len, val == NULL || len == 0);
	return rc == STO_OK ? 0 : -ENOSPC;
}

int sto_settings_restore(const char *subtree, sto_kv_done_fn done, void *user)
{
	return queue_load(subtree, true, NULL, done, user);
}
#endif

int sto_kv_delete(const char *key)
{
	if (!key_ok(key))
		return STO_EINVAL;
	return queue(key, NULL, 0, true);
}

int sto_kv_flush(void)
{
	bool later;
	int rc;

	osal_mutex_lock(s_lock, OSAL_WAIT_FOREVER);
	later = s_later;
	osal_mutex_unlock(s_lock);
	if (later)
		return STO_EIO;
	if (on_storage_thread())
		return write_round();

	osal_mutex_lock(s_flush_lock, OSAL_WAIT_FOREVER);
	osal_mutex_lock(s_lock, OSAL_WAIT_FOREVER);
	s_flush_waiting = true;
	osal_mutex_unlock(s_lock);
	osal_work_submit(s_now_w);
	osal_sem_wait(s_flushed, OSAL_WAIT_FOREVER);
	osal_mutex_lock(s_lock, OSAL_WAIT_FOREVER);
	rc = s_flush_rc;
	osal_mutex_unlock(s_lock);
	osal_mutex_unlock(s_flush_lock);
	return rc;
}

/* Only once: a second call while the first is queued would call the first's done twice */
int sto_user_attach(sto_kv_done_fn done, void *user)
{
	static bool asked;

	if (done == NULL)
		return STO_EINVAL;
	/* Before storage_start(), there is no lock yet, nor anything to attach */
	if (s_lock == NULL)
		return STO_EIO;
	osal_mutex_lock(s_lock, OSAL_WAIT_FOREVER);
	if (asked) {
		osal_mutex_unlock(s_lock);
		LOG_INF("/user is attached already");
		return STO_EINVAL;
	}
	asked = true;
	s_attach_done = done;
	s_attach_user = user;
	osal_mutex_unlock(s_lock);
	osal_work_submit(s_attach_w);
	return STO_OK;
}

int services_erase_storage(void)
{
	int rc;

	/* The storage thread would wait for its own work queue */
	if (on_storage_thread())
		return -1;
	osal_mutex_lock(s_erase_lock, OSAL_WAIT_FOREVER);
	osal_work_submit(s_erase_w);
	osal_sem_wait(s_erased, OSAL_WAIT_FOREVER);
	rc = s_erase_rc;
	osal_mutex_unlock(s_erase_lock);
	return rc;
}

int services_flush_storage(void)
{
	return sto_kv_flush() == STO_OK ? 0 : -1;
}

void services_refuse_posts(bool refuse)
{
	osal_mutex_lock(s_lock, OSAL_WAIT_FOREVER);
	s_refusing = refuse;
	osal_mutex_unlock(s_lock);
}
