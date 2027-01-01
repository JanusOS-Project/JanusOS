// SPDX-License-Identifier: GPL-3.0-only
/*
 * Copyright (c) 2026 Troy Mitchell <me@troy-y.org>
 *
 * wm tests: the strip's pages in another language. They stay built, so their fonts change only
 * as the root builds each again: beside the old one, which stays until the new one is complete,
 * and only with the root on top, nothing sliding and no finger down. hello0's and hello3's home
 * pages, whose text styles have Instrument Sans first in English and Noto Sans SC in Chinese, are
 * looked at in the middle and beside it. The step that builds a page and the question whether its
 * texts are there are wrapped by the linker, so that one test can fail the one, and another hold
 * the other back as a text would whose outlines are still being read: hello0 has none such.
 */
#include "harness.h"

#include "gui/crown.h"
#include "gui/gui.h"
#include "gui/text.h"
#include "gui/transition.h"
#include "wm/app_manager.h"
#include "wm/layer.h"
#include "wm/navigation.h"
#include "wm/page_manager.h"
#include "wm/root.h"

#include <string.h>

#define TITLE "Hello World"
/* Longer than a page takes to be built and its outlines to be read */
#define WAIT_MS 3000
/* Long enough for a page to be built, were it to be */
#define STILL_MS 400

/* A file of the family that is first in a text style's list */
static const char en[] = "S:fonts/instrument-sans/";
static const char zh[] = "S:fonts/noto-sans-sc/";

static bool s_fail;
bool test_texts_wait;
int (*page_step_hook)(const char *path);

int __real_gui_page_step(lv_obj_t *parent, const struct gui_app_page *p, lv_obj_t **out);
int __wrap_gui_page_step(lv_obj_t *parent, const struct gui_app_page *p, lv_obj_t **out);

int __wrap_gui_page_step(lv_obj_t *parent, const struct gui_app_page *p, lv_obj_t **out)
{
	int rc = page_step_hook ? page_step_hook(p->path) : 1;

	if (rc != 1)
		return rc;
	return s_fail ? -1 : __real_gui_page_step(parent, p, out);
}

bool __real_gui_text_settled(const lv_obj_t *tree);
bool __wrap_gui_text_settled(const lv_obj_t *tree);

bool __wrap_gui_text_settled(const lv_obj_t *tree)
{
	return !test_texts_wait && __real_gui_text_settled(tree);
}

struct search {
	const char *text;
	lv_obj_t *found;
};

static lv_obj_tree_walk_res_t match(lv_obj_t *obj, void *user)
{
	struct search *s = user;

	if (!lv_obj_check_type(obj, &lv_label_class) || strcmp(lv_label_get_text(obj), s->text))
		return LV_OBJ_TREE_WALK_NEXT;
	s->found = obj;
	return LV_OBJ_TREE_WALK_END;
}

static lv_obj_t *label(lv_obj_t *host, const char *text)
{
	struct search s = { text, NULL };

	if (host != NULL)
		lv_obj_tree_walk(host, match, &s);
	return s.found;
}

/* Whether the title of the page in a box has a font of the family first */
static bool in(lv_obj_t *host, const char *family)
{
	lv_obj_t *title = label(host, TITLE);
	const char *file = title ? gui_font_file(lv_obj_get_style_text_font(title, LV_PART_MAIN)) :
				   NULL;

	return file != NULL && strncmp(file, family, strlen(family)) == 0;
}

/* The frames drawn, and those of them that did not show the middle cell's page, whole and alone */
static int s_frames, s_torn;

static void look(void)
{
	lv_obj_t *middle = root_host(root_index()), *stage = lv_obj_get_parent(middle);
	int shown = 0;

	for (uint32_t i = 0; i < lv_obj_get_child_count(stage); i++)
		shown += !lv_obj_is_hidden(lv_obj_get_child(stage, (int32_t)i));
	s_frames++;
	if (shown != 1 || lv_obj_is_hidden(middle) || !label(middle, TITLE) ||
	    !gui_text_settled(middle))
		s_torn++;
}

/* Turns of the gui until the page at place i is another than old, and after it the others that
 * are to be built again; every frame meanwhile shows the page in the middle whole */
static void renewed(size_t i, const lv_obj_t *old, const char *family)
{
	bool hidden = lv_obj_is_hidden(root_host(i));
	int32_t place = lv_obj_get_index(root_host(i));

	s_frames = s_torn = 0;
	frame_hook = root_sys(root_index()) == NULL ? look : NULL;
	for (int t = 0; t < WAIT_MS && root_host(i) == old; t += 5)
		run_for(5);
	CHECK(root_host(i) != old);
	CHECK(in(root_host(i), family));
	CHECK(gui_text_settled(root_host(i)));
	CHECK_EQ(lv_obj_is_hidden(root_host(i)), hidden);
	CHECK_EQ(lv_obj_get_index(root_host(i)), place);
	run_for(STILL_MS);
	frame_hook = NULL;
	CHECK_EQ(s_torn, 0);
	for (size_t j = 0; j < root_size(); j++) {
		if (root_host(j) != NULL && root_sys(j) == NULL)
			CHECK(in(root_host(j), family));
	}
	/* The cells' boxes and no other: nothing is left of the pages replaced */
	CHECK_EQ(lv_obj_get_child_count(lv_obj_get_parent(root_host(i))),
		 1 + (root_index() > 0) + (root_index() + 1 < root_size()));
}

/* The page at place i stays, though of the language before */
static void stays(size_t i, const lv_obj_t *old, uint32_t ms)
{
	run_for(ms);
	CHECK(root_host(i) == old);
}

/* The cells beside the middle have their pages: until then there is nothing to drag in */
static bool complete(void)
{
	size_t i = root_index();

	return (i == 0 || root_host(i - 1) != NULL) &&
	       (i + 1 == root_size() || root_host(i + 1) != NULL);
}

static void go(size_t to)
{
	while (root_index() != to) {
		int32_t dx = root_index() < to ? -120 : 120;
		size_t before = root_index();

		swipe(dx < 0 ? 180 : 60, 120, dx, 0, 8, 20, false);
		for (int i = 0; i < 200 && tr_busy(); i++)
			run_for(5);
		for (int t = 0; t < WAIT_MS && !complete(); t += 5)
			run_for(5);
		CHECK(complete());
		CHECK(root_index() != before);
		if (root_index() == before)
			return;
	}
	run_for(STILL_MS);
}

static size_t s_hello0;

/* hello0 beside the system page, which is no page of the root's to build again */
static void check_neighbour(void)
{
	lv_obj_t *sys, *old;
	int created;

	go(s_hello0 - 1);
	created = test_sys_created;
	sys = root_host(s_hello0 - 1);
	old = root_host(s_hello0);
	CHECK(in(old, en));
	publish_language("zh");
	run_for(5);
	/* Not at once: the old one is there until the new one is complete */
	CHECK(root_host(s_hello0) == old);
	renewed(s_hello0, old, zh);
	CHECK(root_host(s_hello0 - 1) == sys);
	CHECK_EQ(test_sys_created, created);
	CHECK(am_foreground() == NULL);
	old = root_host(s_hello0);
	publish_language("en");
	renewed(s_hello0, old, en);
}

/* hello0 in the middle: replaced on the screen, its app in front all along and its count kept */
static void check_middle(void)
{
	const struct am_app *app = am_find("hello0");
	char count[32];
	lv_obj_t *old;

	go(s_hello0);
	old = root_host(s_hello0);
	CHECK(am_foreground() == app);
	snprintf(count, sizeof(count), "%s", label(old, "tapped 2") ? "tapped 2" : "tapped 0");
	CHECK(label(old, count) != NULL);
	test_log_watch("built again");
	publish_language("zh");
	renewed(s_hello0, old, zh);
	CHECK(s_frames > 0);
	/* It and the neighbour on the right, once each; the system page on the left is not */
	CHECK_EQ(test_log_hits, 2);
	CHECK(label(root_host(s_hello0), count) != NULL);
	CHECK(am_foreground() == app);
	CHECK_EQ(am_state(app), AM_FOREGROUND);

	/* Back before the first was done, after a turn each: one page each, of the language in use
	 * now */
	old = root_host(s_hello0);
	publish_language("en");
	run_for(5);
	publish_language("zh");
	run_for(5);
	publish_language("en");
	renewed(s_hello0, old, en);
	/* Nothing more to do: the same pages stay, also after a language that came and went */
	old = root_host(s_hello0);
	stays(s_hello0, old, STILL_MS);
	publish_language("zh");
	run_for(5);
	publish_language("en");
	stays(s_hello0, old, STILL_MS);
	CHECK(in(old, en));
	test_log_watch(NULL);
}

/* Not under a finger, which may be on something of the page, nor in a slide */
static void check_touched(void)
{
	lv_obj_t *old = root_host(s_hello0);

	finger(0, 5, 120, true);
	publish_language("zh");
	stays(s_hello0, old, STILL_MS);
	finger(0, 5, 120, false);
	renewed(s_hello0, old, zh);

	old = root_host(s_hello0);
	swipe(180, 120, -40, 0, 4, 20, true);
	CHECK(tr_busy());
	publish_language("en");
	stays(s_hello0, old, STILL_MS);
	CHECK(tr_busy());
	finger(200, 140, 120, false);
	for (int i = 0; i < 200 && tr_busy(); i++)
		run_for(5);
	CHECK_EQ(root_index(), s_hello0);
	renewed(s_hello0, old, en);
}

/* Complete but for a text of its own: the old page stays until that is there too */
static void check_reading(void)
{
	lv_obj_t *old = root_host(s_hello0);

	test_texts_wait = true;
	publish_language("zh");
	stays(s_hello0, old, STILL_MS);
	CHECK(!lv_obj_is_hidden(old));
	test_texts_wait = false;
	renewed(s_hello0, old, zh);
	old = root_host(s_hello0);
	publish_language("en");
	renewed(s_hello0, old, en);
}

/*
 * Under another layer nothing changes hands: a page opened over hello0's goes back to the very
 * page it was opened from. A launch of hello0 meanwhile gets a page of its own in the language in
 * use, not the strip's old one
 */
static void check_covered(void)
{
	static const struct layer cover = { .name = "cover" };
	lv_obj_t *old = root_host(s_hello0);
	nav_token_t token;
	int rc = 0;

	test_open("hello0", "next", 1);
	publish_language("zh");
	stays(s_hello0, old, STILL_MS);
	CHECK_EQ(pm_back(), 0);
	for (int i = 0; i < 200 && tr_busy(); i++)
		run_for(5);
	CHECK_EQ(pm_depth(), 0);
	renewed(s_hello0, old, zh);

	old = root_host(s_hello0);
	CHECK_EQ(layer_push(&cover), 0);
	publish_language("en");
	stays(s_hello0, old, STILL_MS);
	token = nav_predict("hello0");
	CHECK(token != 0);
	for (int t = 0; t < WAIT_MS && rc == 0; t += 5) {
		run_for(5);
		rc = nav_continue(token);
	}
	CHECK_EQ(rc, 1);
	CHECK(nav_host(token) != NULL && nav_host(token) != old);
	CHECK(in(nav_host(token), en) && in(old, zh));
	nav_cancel(token);
	CHECK(root_host(s_hello0) == old);
	layer_remove(&cover);
	renewed(s_hello0, old, en);
}

/* A page that cannot be built: the old one stays, said once, until something calls for a look. The
 * page manager has said why, for a launch too */
static void check_failure(void)
{
	static const struct layer cover = { .name = "cover" };
	static const char why[] = "pm: hello0: cannot open page main: it does not build";
	lv_obj_t *old = root_host(s_hello0);
	nav_token_t token;
	int rc = 0;

	test_log_watch("again, its page stays");
	s_fail = true;
	publish_language("zh");
	stays(s_hello0, old, STILL_MS);
	CHECK_EQ(test_log_hits, 1);
	CHECK(in(old, en) && !lv_obj_is_hidden(old));
	CHECK_EQ(layer_push(&cover), 0);
	test_log_watch(why);
	layer_remove(&cover);
	stays(s_hello0, old, STILL_MS);
	CHECK_EQ(test_log_hits, 1);
	token = nav_predict("hello0");
	CHECK(token != 0);
	for (int t = 0; t < WAIT_MS && rc == 0; t += 5) {
		run_for(5);
		rc = nav_continue(token);
	}
	CHECK_EQ(rc, -1);
	/* The launcher asks once more before it gives up */
	CHECK_EQ(nav_continue(token), -1);
	CHECK_EQ(test_log_hits, 2);
	nav_cancel(token);
	test_log_watch("again, its page stays");
	s_fail = false;
	stays(s_hello0, old, STILL_MS);
	CHECK_EQ(layer_push(&cover), 0);
	layer_remove(&cover);
	renewed(s_hello0, old, zh);
	CHECK_EQ(test_log_hits, 0);
	test_log_watch(NULL);
	old = root_host(s_hello0);
	publish_language("en");
	renewed(s_hello0, old, en);
}

/* hello3's home page scrolls: a new page is at its start, its root the crown's target */
static void check_crown(void)
{
	size_t at = root_size() - 1;
	lv_obj_t *old, *page;

	go(at);
	old = root_host(at);
	page = lv_obj_get_child(old, 0);
	CHECK(gui_crown_active(page) == page);
	lv_obj_scroll_to_y(page, 10, LV_ANIM_OFF);
	CHECK(lv_obj_get_scroll_y(page) > 0);
	publish_language("zh");
	renewed(at, old, zh);
	page = lv_obj_get_child(root_host(at), 0);
	CHECK_EQ(lv_obj_get_scroll_y(page), 0);
	CHECK(gui_crown_active(page) == page);
	CHECK(lv_obj_has_state(page, LV_STATE_FOCUSED));
	old = root_host(at);
	publish_language("en");
	renewed(at, old, en);
}

/*
 * There and back leaves nothing: the blocks LVGL's memory has out are as many as before, and so
 * are the fonts in use. The bytes in them are the same but for the remainders the allocator
 * leaves in a block when they are too small to split off (tests/gui/test_app_page.c), which
 * differ with a block's neighbours: up to 260 from one round to the next, up and down, and no
 * more after eight.
 */
#define REMAINDERS 512

static void check_kept(void)
{
	static const char *const codes[] = { "zh", "en" };
	struct gui_font_stats fonts[2];
	lv_mem_monitor_t memory[2];

	for (size_t round = 0; round < 2; round++) {
		for (size_t i = 0; i < 2; i++) {
			lv_obj_t *old = root_host(root_index());

			publish_language(codes[i]);
			renewed(root_index(), old, i ? en : zh);
		}
		gui_font_stats(&fonts[round]);
		lv_mem_monitor(&memory[round]);
	}
	CHECK_EQ(memory[1].used_cnt, memory[0].used_cnt);
	CHECK(memory[1].total_size - memory[1].free_size <
	      memory[0].total_size - memory[0].free_size + REMAINDERS);
	CHECK_EQ(fonts[1].faces_live, fonts[0].faces_live);
	CHECK_EQ(fonts[1].views, fonts[0].views);
	CHECK_EQ(fonts[1].missing, fonts[0].missing);
}

void test_language(void)
{
	while (s_hello0 < root_size() &&
	       (root_app(s_hello0) == NULL || strcmp(root_app(s_hello0), "hello0") != 0))
		s_hello0++;
	CHECK(s_hello0 > 0 && s_hello0 < root_size());
	CHECK(layer_top() != NULL && strcmp(layer_top()->name, "root") == 0);
	publish_language("en");
	run_for(STILL_MS);

	check_neighbour();
	check_middle();
	check_touched();
	check_reading();
	check_covered();
	check_failure();
	check_crown();
	go(s_hello0);
	check_kept();
	go(0);
}
