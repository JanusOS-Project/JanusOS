// SPDX-License-Identifier: GPL-3.0-only
/*
 * Copyright (c) 2026 Troy Mitchell <me@troy-y.org>
 *
 * gui tests: apps' pages. A page binds to its app's topics by their short names, which no other
 * page sees, and to the system's by their full names. Pages of several apps, and several pages
 * of one app, are built at a time, each with its own bindings.
 */
#include "harness.h"
#include "resources/path.h"

#include "gui/gui.h"
#include "gui/preload.h"
#include "loader/fonts.h"
#include "loader/loader.h"
#include "text/text.h"

#include "datacenter/topics/topics.h"

#include <zephyr/devicetree.h>
#include <zephyr/fs/fs.h>
#include <zephyr/storage/flash_map.h>

#include <string.h>

FS_FSTAB_DECLARE_ENTRY(DT_NODELABEL(user_fs));

static const struct dc_topic *const s_tapp_topics[] = { &tapp_main };
static const struct dc_topic *const s_other_topics[] = { &other_main };

static const struct gui_app_page s_tapp = {
	.path = "S:test/xml/app_tapp.xml",
	.app = "tapp",
	.topics = s_tapp_topics,
	.ntopics = 1,
};

/* The same page for another app, with that app's topic of the same short name */
static const struct gui_app_page s_other = {
	.path = "S:test/xml/app_other.xml",
	.app = "other",
	.topics = s_other_topics,
	.ntopics = 1,
};

/* A second page of tapp */
static const struct gui_app_page s_tapp2 = {
	.path = "S:test/xml/app_tapp2.xml",
	.app = "tapp",
	.topics = s_tapp_topics,
	.ntopics = 1,
};

/* An app that has no topics: the short names on its page are not found */
static const struct gui_app_page s_bare = {
	.path = "S:test/xml/app_other.xml",
	.app = "other",
};

/* A topic not named after the app */
static const struct gui_app_page s_wrong = {
	.path = "S:test/xml/app_other.xml",
	.app = "tapp",
	.topics = s_other_topics,
	.ntopics = 1,
};

static void publish(const struct dc_topic *t, int32_t count, const char *label)
{
	struct test_main m = { .count = count };

	strncpy(m.label, label, sizeof(m.label) - 1);
	CHECK_EQ(dc_publish(t, &m, sizeof(m)), DC_OK);
}

static void prepare_pages(void)
{
	CHECK_EQ(wait_ready(&s_tapp, s_tapp.path), GUI_READY);
	CHECK_EQ(wait_ready(&s_tapp2, s_tapp2.path), GUI_READY);
	CHECK_EQ(wait_ready(&s_other, s_other.path), GUI_READY);
}

/* A page under apps/ used to verify /user override priority */
static const struct gui_app_page s_override = {
	.path = "S:apps/tapp/main.xml",
	.app = "tapp",
};

static bool write_user_file(const char *path, const char *text)
{
	struct fs_file_t f;
	ssize_t n;

	fs_file_t_init(&f);
	if (fs_open(&f, path, FS_O_CREATE | FS_O_WRITE | FS_O_TRUNC) != 0)
		return false;
	n = fs_write(&f, text, strlen(text));
	fs_close(&f);
	return n == (ssize_t)strlen(text);
}

static void check_user_override(lv_obj_t *scr)
{
	struct fs_mount_t *mp = &FS_FSTAB_ENTRY(DT_NODELABEL(user_fs));
	const struct flash_area *fa;
	lv_obj_t *p;
	int rc;

	CHECK_EQ(wait_ready(&s_override, s_override.path), GUI_READY);
	p = gui_page_create(scr, &s_override);
	CHECK(p != NULL);
	if (p) {
		CHECK_STR(text_of(p, "msg"), "from sys");
		gui_page_delete(p, &s_override);
	}
	gui_preload_release(&s_override);

	if (flash_area_open(PARTITION_ID(user_partition), &fa) != 0) {
		CHECK(false);
		return;
	}
	rc = flash_area_erase(fa, 0, fa->fa_size);
	flash_area_close(fa);
	CHECK_EQ(rc, 0);
	CHECK_EQ(fs_mount(mp), 0);
	CHECK_EQ(fs_mkdir("/user/apps"), 0);
	CHECK_EQ(fs_mkdir("/user/apps/tapp"), 0);
	CHECK(write_user_file("/user/apps/tapp/main.xml",
			      "<Page version='2'><Label id='msg' text='from user'/></Page>\n"));

	resource_changed();
	CHECK_EQ(wait_ready(&s_override, s_override.path), GUI_READY);
	p = gui_page_create(scr, &s_override);
	CHECK(p != NULL);
	if (p) {
		CHECK_STR(text_of(p, "msg"), "from user");
		gui_page_delete(p, &s_override);
	}
	gui_preload_release(&s_override);

	CHECK_EQ(fs_unlink("/user/apps/tapp/main.xml"), 0);
	CHECK_EQ(fs_unlink("/user/apps/tapp"), 0);
	CHECK_EQ(fs_unlink("/user/apps"), 0);
	CHECK_EQ(fs_unmount(mp), 0);

	resource_changed();
	CHECK_EQ(wait_ready(&s_override, s_override.path), GUI_READY);
	p = gui_page_create(scr, &s_override);
	CHECK(p != NULL);
	if (p) {
		CHECK_STR(text_of(p, "msg"), "from sys");
		gui_page_delete(p, &s_override);
	}
	gui_preload_release(&s_override);
}

static void check_oom_step(lv_obj_t *scr)
{
	static void *chunks[512];
	lv_mem_monitor_t before, after;
	size_t nchunks = 0, heap;
	lv_obj_t *a = NULL;
	int rc = 0;

	gui_step();
	heap = osal_heap_used();
	lv_mem_monitor(&before);
	CHECK_EQ(gui_page_step(scr, &s_tapp, &a), 0);
	CHECK(!a);

	for (size_t sz = 32768; sz >= 16; sz /= 2) {
		while (nchunks < 512) {
			void *p = lv_malloc(sz);

			if (!p)
				break;
			chunks[nchunks++] = p;
		}
	}
	CHECK(nchunks > 0);
	for (int i = 0; i < 32 && rc == 0; i++)
		rc = gui_page_step(scr, &s_tapp, &a);
	CHECK_EQ(rc, -1);
	CHECK(!a);

	for (size_t i = 0; i < nchunks; i++)
		lv_free(chunks[i]);
	gui_step();
	CHECK_EQ(lv_obj_get_child_count(scr), 0);
	lv_mem_monitor(&after);
	CHECK_EQ(after.total_size - after.free_size, before.total_size - before.free_size);
	CHECK_EQ(osal_heap_used(), heap);
}

static void wait_preload_idle(void)
{
	struct gui_preload_stats st;

	for (int i = 0; i < 500; i++) {
		gui_preload_stats(&st);
		if (st.pending == 0)
			return;
		osal_sleep_ms(2);
	}
}

/* Pages half built, then cancelled or gone stale with a new resource revision */
static void abandon_pages(lv_obj_t *scr)
{
	lv_obj_t *a;

	for (unsigned i = 0; i < 4; i++) {
		CHECK_EQ(gui_page_step(scr, &s_tapp, &a), 0);
		CHECK(!a);
		CHECK_EQ(gui_page_step(scr, &s_tapp, &a), 0);
		CHECK(!a);
		if (i % 2) {
			resource_changed();
			CHECK_EQ(gui_page_step(scr, &s_tapp, &a), -1);
			prepare_pages();
		} else
			gui_page_cancel(&s_tapp);
		CHECK_EQ(lv_obj_get_child_count(scr), 0);
	}
	gui_step();
	wait_preload_idle();
}

/*
 * Pages built and deleted many times: everything they took is given back.
 *
 * Abandoning pages is measured on its second, identical round. A label not laid out yet
 * registers on the display for LV_EVENT_UPDATE_LAYOUT_COMPLETED (lv_label.c) and leaves when it
 * goes, which grows and then shrinks the display's event array with lv_realloc(). TLSF keeps a
 * remainder too small to split inside the block (block_trim_used() in lv_tlsf.c), so that
 * array's block is 12 or 16 bytes after the first round depending on its neighbours, which any
 * earlier allocation moves, the language packs' buffers among them. After one round the array
 * is where the round leaves it, and the second must give back exactly what it took.
 */
static void check_memory(lv_obj_t *scr)
{
	lv_mem_monitor_t before, after;
	size_t heap;
	lv_obj_t *a, *b;

	gui_step();
	wait_preload_idle();
	abandon_pages(scr);
	heap = osal_heap_used();
	lv_mem_monitor(&before);
	abandon_pages(scr);
	lv_mem_monitor(&after);
	CHECK_EQ(after.total_size - after.free_size, before.total_size - before.free_size);
	CHECK_EQ(after.used_cnt, before.used_cnt);
	CHECK_EQ(osal_heap_used(), heap);

	heap = osal_heap_used();
	lv_mem_monitor(&before);
	for (int i = 0; i < 20; i++) {
		a = gui_page_create(scr, &s_tapp);
		b = gui_page_create(scr, &s_tapp2);
		CHECK(a != NULL && b != NULL);
		publish(&tapp_main, i, "loop");
		gui_step();
		gui_page_delete(b, &s_tapp2);
		gui_page_delete(a, &s_tapp);
	}
	gui_step();
	lv_mem_monitor(&after);
	CHECK_EQ(after.total_size - after.free_size, before.total_size - before.free_size);
	CHECK_EQ(osal_heap_used(), heap);
	CHECK_EQ(subscribers(&tapp_main), 0);
}

/*
 * A file built before a change of the language and again after it: the two stand side by side,
 * each with its own component and bindings, and either goes without the other. In one language it
 * is built once.
 */
static void check_two_languages(lv_obj_t *scr)
{
	const struct gui_app_page next = s_tapp, last = s_tapp;
	char language[8];
	lv_obj_t *a, *b, *c;

	snprintf(language, sizeof(language), "%s", text_language());
	text_set_language("en");
	CHECK_EQ(wait_ready(&s_tapp, s_tapp.path), GUI_READY);
	CHECK(gui_page_current(&s_tapp));
	a = gui_page_create(scr, &s_tapp);
	CHECK(a != NULL);
	CHECK(gui_page_current(&s_tapp));
	CHECK(gui_page_create(scr, &next) == NULL);
	CHECK(gui_page_current(&next));

	text_set_language("zh");
	CHECK(!gui_page_current(&s_tapp));
	CHECK_EQ(wait_ready(&s_tapp, s_tapp.path), GUI_READY);
	b = gui_page_create(scr, &next);
	CHECK(b != NULL && b != a);
	CHECK(gui_page_current(&next) && !gui_page_current(&s_tapp));
	CHECK(gui_page_create(scr, &last) == NULL);
	CHECK_EQ(subscribers(&tapp_main), 2);
	publish(&tapp_main, 21, "both");
	if (gui_step() == 0)
		gui_step();
	CHECK_STR(text_of(a, "count"), "tapped 21");
	CHECK_STR(text_of(b, "count"), "tapped 21");

	/* The first goes; the other goes on, and its name is not taken by a third */
	gui_page_delete(a, &s_tapp);
	CHECK_EQ(subscribers(&tapp_main), 1);
	publish(&tapp_main, 22, "one");
	gui_step();
	CHECK_STR(text_of(b, "count"), "tapped 22");
	text_set_language("en");
	CHECK_EQ(wait_ready(&s_tapp, s_tapp.path), GUI_READY);
	c = gui_page_create(scr, &last);
	CHECK(c != NULL);
	gui_page_delete(b, &next);
	publish(&tapp_main, 23, "last");
	gui_step();
	CHECK_STR(text_of(c, "count"), "tapped 23");
	gui_page_delete(c, &last);
	CHECK_EQ(lv_obj_get_child_count(scr), 0);
	CHECK_EQ(subscribers(&tapp_main), 0);
	text_set_language(language);
	CHECK_EQ(wait_ready(&s_tapp, s_tapp.path), GUI_READY);
}

void test_app_page(void)
{
	struct dc_power_battery b = { .percent = 87 };
	lv_obj_t *scr = lv_screen_active();
	lv_obj_t *t, *t2, *o;

	CHECK_EQ(dc_publish(&dc_power_battery, &b, sizeof(b)), DC_OK);
	publish(&tapp_main, 3, "three");
	publish(&other_main, 9, "nine");

	prepare_pages();
	/* Published before it was built: there at once */
	t = gui_page_create(scr, &s_tapp);
	CHECK(t != NULL);
	CHECK_EQ(lv_obj_get_child_count(scr), 1);
	CHECK(strcmp(text_of(t, "count"), "tapped 3") == 0);
	CHECK(strcmp(text_of(t, "label"), "three") == 0);
	CHECK(strcmp(text_of(t, "pct"), "battery 87%") == 0);
	publish(&tapp_main, 4, "four");
	gui_step();
	CHECK(strcmp(text_of(t, "count"), "tapped 4") == 0);
	CHECK(strcmp(text_of(t, "label"), "four") == 0);
	CHECK_EQ(subscribers(&tapp_main), 1);
	CHECK_EQ(subscribers(&other_main), 0);
	/* One file, one page at a time */
	CHECK(gui_page_create(scr, &s_tapp) == NULL);
	CHECK(gui_page_create(NULL, &s_tapp2) == NULL);
	CHECK_EQ(lv_obj_get_child_count(scr), 1);

	/* Any other page: the short name is nowhere */
	CHECK_EQ(test_component("t_short", "S:test/xml/short_name.xml"), 0);
	CHECK(loader_create(scr, "t_short") == NULL);
	loader_component_drop("t_short");

	/* The other app's page next to it: the same short name is the other app's topic */
	o = gui_page_create(scr, &s_other);
	CHECK(o != NULL);
	CHECK_EQ(lv_obj_get_child_count(scr), 2);
	CHECK(strcmp(text_of(o, "count"), "tapped 9") == 0);
	CHECK(strcmp(text_of(t, "count"), "tapped 4") == 0);
	CHECK_EQ(subscribers(&tapp_main), 1);
	CHECK_EQ(subscribers(&other_main), 1);
	publish(&other_main, 10, "ten");
	gui_step();
	CHECK(strcmp(text_of(o, "count"), "tapped 10") == 0);
	CHECK(strcmp(text_of(t, "count"), "tapped 4") == 0);
	gui_page_delete(o, &s_other);
	CHECK_EQ(subscribers(&other_main), 0);

	/* A second page of the same app: both follow; one deleted, the other still does */
	t2 = gui_page_create(scr, &s_tapp2);
	CHECK(t2 != NULL);
	CHECK(strcmp(text_of(t2, "count"), "tapped 4") == 0);
	publish(&tapp_main, 5, "five");
	/* The executor checks its time budget between the two deliveries.
	 * A zero delay asks for another turn without waiting for a producer. */
	if (gui_step() == 0)
		gui_step();
	CHECK(strcmp(text_of(t, "count"), "tapped 5") == 0);
	CHECK(strcmp(text_of(t2, "count"), "tapped 5") == 0);
	CHECK_EQ(subscribers(&tapp_main), 2);
	gui_page_delete(t, &s_tapp);
	CHECK_EQ(subscribers(&tapp_main), 1);
	publish(&tapp_main, 6, "six");
	gui_step();
	CHECK(strcmp(text_of(t2, "count"), "tapped 6") == 0);

	/* Deleted and built again: it shows the datacenter's value at once */
	publish(&tapp_main, 7, "seven");
	t = gui_page_create(scr, &s_tapp);
	CHECK(t != NULL);
	CHECK(strcmp(text_of(t, "count"), "tapped 7") == 0);
	gui_page_delete(t, &s_tapp);
	gui_page_delete(t2, &s_tapp2);
	CHECK_EQ(lv_obj_get_child_count(scr), 0);
	CHECK_EQ(subscribers(&tapp_main), 0);
	CHECK_EQ(subscribers(&dc_power_battery), 0);

	/* Pages that do not load leave nothing built, and nothing subscribed */
	CHECK(gui_page_create(scr, &s_bare) == NULL);
	CHECK(gui_page_create(scr, &s_wrong) == NULL);
	CHECK_EQ(lv_obj_get_child_count(scr), 0);
	CHECK_EQ(subscribers(&other_main), 0);
	CHECK_EQ(subscribers(&dc_power_battery), 0);
	/* Nor anything in the way of a good one from the same file */
	o = gui_page_create(scr, &s_other);
	CHECK(o != NULL);
	gui_page_delete(o, &s_other);

	check_two_languages(scr);
	check_memory(scr);
	check_oom_step(scr);
	gui_preload_release(&s_tapp);
	gui_preload_release(&s_tapp2);
	gui_preload_release(&s_other);
	check_user_override(scr);
	/* Leave no idle face behind for the memory checks of the next groups */
	font_trim();
}
