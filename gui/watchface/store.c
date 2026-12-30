// SPDX-License-Identifier: GPL-3.0-only
/*
 * Copyright (c) 2026 Troy Mitchell <me@troy-y.org>
 *
 * What the watch face engine keeps in the storage subsystem: the face in use, face/use, its
 * package's name, and for each face whose options or slots were changed a record of them,
 * face/<name>, struct face_record. A face with no record is at its defaults. The only file of
 * the gui that sees storage/storage.h; built without the services, which own the storage, it
 * keeps nothing, and the faces are what the engine has in memory.
 *
 * The keys are read back once, as the engine starts, on the storage thread, into a list of the
 * load's own; the boot thread waits for the load to be over, CONFIG_JANUS_FACE_LOAD_WAIT_MS at
 * most, and takes the list then. A load that is later than that is dropped, and the engine
 * starts at its defaults. Saving is a post to the storage, sto_kv_post(), which never waits and
 * writes it later. A value the storage turns down, its posted values all taken, as when the
 * flash keeps failing, is marked unsaved here and posted again every RETRY_MS until taken.
 *
 * The boot thread hands the records to the GUI by starting its thread.
 */
#include "watchface/watchface.h"
#include "gui/face.h"

#include "osal/osal.h"
#include "osal/log.h"
#ifdef CONFIG_JANUS_SERVICES
#include "storage/storage.h"
#endif

#include <stdio.h>
#include <string.h>

LOG_MODULE_DECLARE(gui, CONFIG_JANUS_GUI_LOG_LEVEL);

#define PREFIX "face"
#define USE    "use"

/* A face record owned by the GUI after boot */
struct record {
	struct record *next;
	char name[WF_NAME_LEN];
	struct face_record r;
	/* Changed, and not taken by the storage yet */
	bool unsaved;
};

static char s_use[WF_NAME_LEN];
static bool s_use_unsaved;
static struct record *s_rec;

static struct record *find(const char *name)
{
	for (struct record *r = s_rec; r; r = r->next)
		if (!strcmp(r->name, name))
			return r;
	return NULL;
}

/* name's record, or a new one at the defaults; NULL if memory ran out */
static struct record *find_or_add(const char *name)
{
	struct record *r = find(name);

	if (r)
		return r;
	r = osal_malloc(sizeof(*r));
	if (!r)
		return NULL;
	memset(r, 0, sizeof(*r));
	lv_snprintf(r->name, sizeof(r->name), "%s", name);
	r->r.version = FACE_RECORD_VERSION;
	r->next = s_rec;
	s_rec = r;
	return r;
}

bool watchface_store_get(const char *name, struct face_record *rec)
{
	const struct record *r = find(name);

	if (r == NULL) {
		memset(rec, 0, sizeof(*rec));
		rec->version = FACE_RECORD_VERSION;
		return false;
	}
	*rec = r->r;
	return true;
}

const char *watchface_store_use(void)
{
	return s_use;
}

#ifdef CONFIG_JANUS_SERVICES

/*
 * One load, shared by the storage thread, which fills it, and the boot thread, which waits for
 * it; whoever is last to let it go frees it, under lock
 */
struct load {
	osal_mutex_t lock;
	osal_sem_t over;
	struct record *list;
	char use[WF_NAME_LEN];
	/* The boot thread waited no more, or the storage thread is done */
	bool left, done;
};

static void load_free(struct load *l)
{
	struct record *next;

	for (struct record *p = l->list; p; p = next) {
		next = p->next;
		osal_free(p);
	}
	osal_sem_delete(l->over);
	osal_mutex_delete(l->lock);
	osal_free(l);
}

/*
 * A key under face/, on the storage thread: the face in use, or a face's record. A record of
 * another version or size is no record, and its face is at its defaults.
 */
static void on_item(const char *key, const void *val, size_t len, void *user)
{
	struct load *l = user;
	struct record *p;

	if (strcmp(key, USE) == 0) {
		if (len > 0 && len < sizeof(l->use)) {
			memcpy(l->use, val, len);
			l->use[len] = '\0';
		}
		return;
	}
	if (len != sizeof(struct face_record) || ((const uint8_t *)val)[0] != FACE_RECORD_VERSION ||
	    strlen(key) >= WF_NAME_LEN)
		return;
	p = osal_malloc(sizeof(*p));
	if (p == NULL)
		return;
	memset(p, 0, sizeof(*p));
	snprintf(p->name, sizeof(p->name), "%s", key);
	memcpy(&p->r, val, len);
	p->next = l->list;
	l->list = p;
}

/* The load is over, on the storage thread: the boot thread is told, or, gone, the load freed */
static void on_done(int status, void *user)
{
	struct load *l = user;
	bool left;

	if (status != STO_OK)
		LOG_ERR("face: storage failed, some faces are at their defaults");
	/* Told under lock: the boot thread frees the load once it has the lock after the wait */
	osal_mutex_lock(l->lock, OSAL_WAIT_FOREVER);
	l->done = true;
	left = l->left;
	if (!left)
		osal_sem_post(l->over);
	osal_mutex_unlock(l->lock);
	if (left)
		load_free(l);
}

int gui_face_prepare_settings(void)
{
	struct load *l = osal_malloc(sizeof(*l));
	bool done;

	if (l == NULL)
		return -1;
	memset(l, 0, sizeof(*l));
	l->lock = osal_mutex_create();
	l->over = osal_sem_create(0, 1);
	if (l->lock == NULL || l->over == NULL ||
	    sto_kv_load(PREFIX, on_item, on_done, l) != STO_OK) {
		load_free(l);
		return -1;
	}
	/* Done or not, as l->done says: it may come between the wait and the lock */
	osal_sem_wait(l->over, CONFIG_JANUS_FACE_LOAD_WAIT_MS);
	osal_mutex_lock(l->lock, OSAL_WAIT_FOREVER);
	done = l->done;
	l->left = true;
	osal_mutex_unlock(l->lock);
	if (!done) {
		/* Freed by on_done(), whenever it comes */
		LOG_WRN("face: stored faces not read in %u ms, using the default",
			(unsigned int)CONFIG_JANUS_FACE_LOAD_WAIT_MS);
		return -1;
	}
	/* The storage callback has relinquished ownership. Transfer its
	 * allocations intact before LVGL or the GUI thread exists. */
	memcpy(s_use, l->use, sizeof(s_use));
	s_rec = l->list;
	l->list = NULL;
	load_free(l);
	return 0;
}

/* Posted again this often while some value is unsaved */
#define RETRY_MS (CONFIG_JANUS_STORAGE_SAVE_DELAY_MS ? CONFIG_JANUS_STORAGE_SAVE_DELAY_MS : 1000)

/* Post key's value; false if the storage has no room for it now, and it is to be posted again */
static bool save(const char *key, const void *val, size_t len)
{
	char full[sizeof(PREFIX "/") + WF_NAME_LEN];
	int rc;

	lv_snprintf(full, sizeof(full), PREFIX "/%s", key);
	rc = sto_kv_post(full, val, len);
	if (rc == STO_EFULL)
		return false;
	/* Only a key or value storage can never take: trying again would not help */
	if (rc != STO_OK)
		LOG_ERR("face: cannot save %s", full);
	return true;
}

#else /* !CONFIG_JANUS_SERVICES */

int gui_face_prepare_settings(void)
{
	return 0;
}

#define RETRY_MS 1000

static bool save(const char *key, const void *val, size_t len)
{
	LV_UNUSED(key);
	LV_UNUSED(val);
	LV_UNUSED(len);
	return true;
}

#endif /* CONFIG_JANUS_SERVICES */

static lv_timer_t *s_retry;

/* Note the first time a value is not taken; retries do not print again */
static void mark_unsaved(bool *unsaved, const char *key)
{
	if (!*unsaved)
		LOG_INF("face: " PREFIX "/%s waits to be saved", key);
	*unsaved = true;
}

/* Post every unsaved value again; once none is left, the timer goes, and the log says so */
static void retry(lv_timer_t *t)
{
	bool left = false;

	LV_UNUSED(t);
	if (s_use_unsaved)
		s_use_unsaved = !save(USE, s_use, strlen(s_use));
	left |= s_use_unsaved;
	for (struct record *r = s_rec; r; r = r->next) {
		if (r->unsaved)
			r->unsaved = !save(r->name, &r->r, sizeof(r->r));
		left |= r->unsaved;
	}
	if (!left && s_retry != NULL) {
		lv_timer_delete(s_retry);
		s_retry = NULL;
		LOG_INF("face: the values that waited are taken");
	}
}

/* A value was not taken: post it again later */
static void retry_later(void)
{
	if (s_retry == NULL)
		s_retry = lv_timer_create(retry, RETRY_MS, NULL);
}

void watchface_store_put(const char *name, const struct face_record *rec)
{
	struct record *r = find_or_add(name);
	struct face_record v = *rec;

	/*
	 * Older values first, so they keep their place ahead of this one. An unsaved one is posted
	 * again here, so the same value again is skipped, saved or not.
	 */
	retry(NULL);
	v.version = FACE_RECORD_VERSION;
	if (r == NULL || memcmp(&r->r, &v, sizeof(v)) == 0)
		return;
	r->r = v;
	if (save(name, &r->r, sizeof(r->r))) {
		r->unsaved = false;
		return;
	}
	mark_unsaved(&r->unsaved, name);
	retry_later();
}

void watchface_store_put_use(const char *name)
{
	retry(NULL);
	if (strcmp(s_use, name) == 0)
		return;
	lv_snprintf(s_use, sizeof(s_use), "%s", name);
	if (save(USE, s_use, strlen(s_use))) {
		s_use_unsaved = false;
		return;
	}
	mark_unsaved(&s_use_unsaved, USE);
	retry_later();
}
