// SPDX-License-Identifier: GPL-3.0-only
/*
 * Copyright (c) 2026 Troy Mitchell <me@troy-y.org>
 *
 * Stored face tests (janus.face.stored): the engine with the storage subsystem, on the port's
 * flash, as in the firmware. The storage is made to turn the engine's values down for real: the
 * flash fails every write, the storage's pending table is filled by the test, and so are its
 * posted values. The engine's saves then get STO_EFULL; each value is kept unsaved, logged once,
 * posted again once at each put, the same value too, and by the engine's retry timer, and
 * written once the flash mends.
 * What the flash has at the end, read back from it as the engine reads it at boot, is the last
 * value of each key.
 *
 * The runner is the gui thread: every post must return at once there. The wrappers, which
 * CMakeLists.txt links in, count the engine's posts and its "waits to be saved" lines, and fail
 * the flash's writes while told to.
 */
#include "harness.h"

#include "gui/face.h"
#include "gui/gui.h"
#include "storage/storage.h"
#include "watchface/watchface.h"

#include "datacenter/topics/topics.h"
#include "osal/log.h"
#include "lvgl.h"
#include "src/misc/lv_timer_private.h"

#include <stdarg.h>
#include <string.h>

#define PENDING CONFIG_JANUS_STORAGE_PENDING_MAX
#define POSTED	CONFIG_JANUS_STORAGE_POST_MAX
/* How often the engine and the storage try again */
#define RETRY_MS (CONFIG_JANUS_STORAGE_SAVE_DELAY_MS ? CONFIG_JANUS_STORAGE_SAVE_DELAY_MS : 1000)

int __real_sto_be_save(const char *key, const void *val, size_t len);
int __wrap_sto_be_save(const char *key, const void *val, size_t len);
int __real_sto_kv_post(const char *key, const void *val, size_t len);
int __wrap_sto_kv_post(const char *key, const void *val, size_t len);
void __real_osal_vlog(const struct osal_log_module *module, unsigned int level, const char *fmt,
		      va_list ap);
void __wrap_osal_vlog(const struct osal_log_module *module, unsigned int level, const char *fmt,
		      va_list ap);

/* The flash's writes fail while set */
static volatile bool s_fail_writes;
/* The engine's posts of face/use and of face/tdefault, and how long the longest took */
static unsigned int s_posts_use, s_posts_rec;
static uint32_t s_post_ms;
/* Its "waits to be saved" lines, per key */
static unsigned int s_waits_use, s_waits_rec;

int __wrap_sto_be_save(const char *key, const void *val, size_t len)
{
	if (s_fail_writes)
		return -1;
	return __real_sto_be_save(key, val, len);
}

int __wrap_sto_kv_post(const char *key, const void *val, size_t len)
{
	uint32_t t0 = osal_time_ms();
	int rc = __real_sto_kv_post(key, val, len);
	uint32_t took = osal_time_ms() - t0;

	if (strcmp(key, "face/use") == 0)
		s_posts_use++;
	else if (strcmp(key, "face/tdefault") == 0)
		s_posts_rec++;
	if (took > s_post_ms)
		s_post_ms = took;
	return rc;
}

/* A line about to be logged: the engine's "waits to be saved" lines are counted */
static void count_waits(const char *fmt, va_list ap)
{
	const char *key;

	if (strstr(fmt, "waits to be saved") == NULL)
		return;
	key = va_arg(ap, const char *);
	if (strcmp(key, "use") == 0)
		s_waits_use++;
	else if (strcmp(key, "tdefault") == 0)
		s_waits_rec++;
}

void __wrap_osal_vlog(const struct osal_log_module *module, unsigned int level, const char *fmt,
		      va_list ap)
{
	va_list copy;

	va_copy(copy, ap);
	count_waits(fmt, copy);
	va_end(copy);
	__real_osal_vlog(module, level, fmt, ap);
}

/* The gui running for ms: its timers fire, the storage thread runs between its turns */
static void run_for(uint32_t ms)
{
	uint32_t end = osal_time_ms() + ms;

	while ((int32_t)(osal_time_ms() - end) < 0) {
		gui_step();
		osal_sleep_ms(10);
	}
}

/* The engine's retry timers: LVGL timers of RETRY_MS with no user data */
static unsigned int retry_timers(void)
{
	unsigned int n = 0;

	for (lv_timer_t *t = lv_timer_get_next(NULL); t; t = lv_timer_get_next(t)) {
		if (t->period == RETRY_MS && t->user_data == NULL && t->repeat_count < 0)
			n++;
	}
	return n;
}

static void set_done(int status, const void *result, void *user)
{
	LV_UNUSED(result);
	*(int *)user = status;
}

/* face/watchface_set, as the gui runs: what the engine replies */
static int call_set(const struct dc_face_watchface_set *a)
{
	int status = 1;

	CHECK_EQ(dc_call(&dc_face_watchface_set, a, sizeof(*a), gui_dc_exec(), set_done, &status,
			 1000, NULL),
		 DC_OK);
	for (int i = 0; i < 500 && status == 1; i++) {
		gui_step();
		osal_sleep_ms(1);
	}
	return status;
}

/* The face in use, its slot 0 set to thing number v */
static int set_slot0(uint8_t v)
{
	struct dc_face_watchface_set a = { .mask = 1u << DC_FACE_WATCHFACE_SLOT0, .v.slot0 = v };

	return call_set(&a);
}

/* The face called name put on, through face/watchface_set */
static int put_on(const char *name)
{
	struct dc_face_watchface_set a = { .mask = 1u << DC_FACE_WATCHFACE_NAME };

	snprintf(a.v.name, sizeof(a.v.name), "%s", name);
	return call_set(&a);
}

/* What the flash has under face/, read back as the engine reads it at boot */
struct flash_faces {
	osal_sem_t over;
	char use[WF_NAME_LEN];
	struct face_record rec;
	bool has_rec;
	int status;
};

static void on_item(const char *key, const void *val, size_t len, void *user)
{
	struct flash_faces *f = user;

	if (strcmp(key, "use") == 0 && len < sizeof(f->use)) {
		memcpy(f->use, val, len);
		f->use[len] = '\0';
	} else if (strcmp(key, "tdefault") == 0 && len == sizeof(f->rec)) {
		memcpy(&f->rec, val, len);
		f->has_rec = true;
	}
}

static void on_done(int status, void *user)
{
	struct flash_faces *f = user;

	f->status = status;
	osal_sem_post(f->over);
}

static void read_flash(struct flash_faces *f)
{
	memset(f, 0, sizeof(*f));
	f->status = -1;
	f->over = osal_sem_create(0, 1);
	CHECK(f->over != NULL);
	if (f->over == NULL)
		return;
	CHECK_EQ(sto_kv_load("face", on_item, on_done, f), STO_OK);
	CHECK_EQ(osal_sem_wait(f->over, 10000), 0);
	CHECK_EQ(f->status, STO_OK);
	osal_sem_delete(f->over);
}

/* A value of the test's own under t16/, which the storage takes before the engine's */
static void fill(const char *kind, unsigned int i, bool post)
{
	char key[24];
	uint32_t v = i;

	snprintf(key, sizeof(key), "t16/%s/%u", kind, i);
	CHECK_EQ(post ? sto_kv_post(key, &v, sizeof(v)) : sto_kv_save(key, &v, sizeof(v)), STO_OK);
}

static void check_turned_down(void)
{
	struct face_record want;
	struct flash_faces f;
	unsigned int base = retry_timers(), posts, rec_posts;

	CHECK(strcmp(gui_face_current(), "tdefault") == 0);
	/* The flash broken, the storage's tables all taken: the engine's values are turned down */
	s_fail_writes = true;
	for (unsigned int i = 0; i < PENDING; i++)
		fill("a", i, false);
	for (unsigned int i = 0; i < POSTED; i++)
		fill("p", i, true);
	CHECK_EQ(sto_kv_post("t16/new", &base, sizeof(base)), STO_EFULL);
	s_post_ms = 0;

	/* A slot changed: unsaved, said once, and posted again later */
	CHECK_EQ(set_slot0(1), DC_OK);
	CHECK_EQ(s_posts_rec, 1);
	CHECK_EQ(s_waits_rec, 1);
	CHECK_EQ(retry_timers(), base + 1);
	/*
	 * The same value again, still turned down: the put posts the unsaved value again, once, and
	 * skips the same value after it; not said again, the timer kept
	 */
	posts = s_posts_rec;
	CHECK_EQ(set_slot0(1), DC_OK);
	CHECK_EQ(s_posts_rec, posts + 1);
	CHECK_EQ(s_waits_rec, 1);
	CHECK_EQ(retry_timers(), base + 1);
	/* Changed again, still turned down: the last value is the one kept */
	CHECK_EQ(set_slot0(2), DC_OK);
	CHECK_EQ(s_waits_rec, 1);
	/* Another face put on: face/use is turned down too, said once */
	CHECK_EQ(put_on("other"), DC_OK);
	CHECK(strcmp(gui_face_current(), "other") == 0);
	CHECK_EQ(s_waits_use, 1);
	CHECK_EQ(retry_timers(), base + 1);
	/*
	 * Kept again as the face in use, still unsaved: each unsaved value is posted again, once,
	 * and the same face skipped after them. The engine only keeps a face in use it switches to,
	 * never the one in use, so asked directly.
	 */
	posts = s_posts_use;
	rec_posts = s_posts_rec;
	watchface_store_put_use("other");
	CHECK_EQ(s_posts_use, posts + 1);
	CHECK_EQ(s_posts_rec, rec_posts + 1);
	CHECK_EQ(s_waits_use, 1);
	CHECK_EQ(retry_timers(), base + 1);

	/* While the flash stays broken, the timer posts both again, and nothing is said again */
	posts = s_posts_rec + s_posts_use;
	run_for(3 * RETRY_MS + 100);
	CHECK(s_posts_rec + s_posts_use >= posts + 2 * 3);
	CHECK_EQ(s_waits_rec, 1);
	CHECK_EQ(s_waits_use, 1);
	CHECK_EQ(retry_timers(), base + 1);
	/*
	 * Not one post waited on the gui thread for the retry's timer, RETRY_MS: a post only takes
	 * the store's lock, which the storage thread may hold for a while on a target that
	 * preempts the gui thread
	 */
	CHECK(s_post_ms < 50);

	/*
	 * The flash mends: the storage writes its tables, the engine's values get in, the timer
	 * goes
	 */
	s_fail_writes = false;
	run_for(4 * RETRY_MS + 100);
	CHECK_EQ(retry_timers(), base);
	posts = s_posts_rec + s_posts_use;
	run_for(2 * RETRY_MS + 100);
	CHECK_EQ(s_posts_rec + s_posts_use, posts);
	CHECK_EQ(s_waits_rec, 1);
	CHECK_EQ(s_waits_use, 1);
	CHECK(s_post_ms < 50);

	/* The flash has the last of each: other in use, tdefault's slot 0 at thing 2 */
	CHECK_EQ(sto_kv_flush(), STO_OK);
	read_flash(&f);
	CHECK(strcmp(f.use, "other") == 0);
	CHECK(f.has_rec);
	CHECK(watchface_store_get("tdefault", &want));
	CHECK_EQ(want.slot[0], 2);
	CHECK(memcmp(&f.rec, &want, sizeof(want)) == 0);
}

void test_stored(void)
{
	lv_obj_t *face;

	CHECK_EQ(gui_face_init(), 0);
	for (int i = 0; i < 500 && !gui_face_boot_ready(); i++)
		osal_sleep_ms(2);
	CHECK(gui_face_boot_ready());
	/* An empty /user: nothing stored, the default */
	face = gui_face_create(lv_screen_active());
	gui_face_boot_release();
	CHECK(face != NULL);
	if (face == NULL)
		return;
	check_turned_down();
	gui_face_delete(face);
}
