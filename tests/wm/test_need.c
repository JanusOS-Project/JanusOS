// SPDX-License-Identifier: GPL-3.0-only
/*
 * Copyright (c) 2026 Troy Mitchell <me@troy-y.org>
 *
 * wm tests: destinations that need a feature of the connected phone
 * (docs/architecture/phone-features.md). A surface and an application need a phone that rings, and
 * the test is that phone: it publishes phone/features. Each is opened as the launcher opens one, in
 * steps, and left by a crown press, which the test answers in the launcher's place. The turns do
 * what wm_poll() does for a launch. In every frame drawn the box has one content, and the
 * destination runs if and only if it is its own.
 */
#include "harness.h"
#include "settings_pages.h"

#include "datacenter/datacenter.h"
#include "datacenter/fields.h"
#include "datacenter/topics/phone.h"
#include "gui/gui.h"
#include "gui/transition.h"
#include "music/music.h"
#include "need/need.h"
#include "overlay/phone.h"
#include "runtime/abi.h"
#include "runtime/app.h"
#include "runtime/isolation/syscall.h"
#include "settings/settings.h"
#include "wm/app_manager.h"
#include "wm/input.h"
#include "wm/layer.h"
#include "wm/navigation.h"

#include <string.h>

/* How long a phone may be gone from a destination that runs (wm/need/need.c) */
#define PATIENCE_MS 10000

/* ---------------------------------------------------------------- the two destinations */

struct taps {
	int32_t taps;
};

static const struct dc_field taps_fields[] = { DC_FIELD(struct taps, taps, DC_S32) };
DC_STATE_DEFINE(need_app_main, "needapp/main", struct taps, taps_fields);
RTM_APP_EVENTS_DEFINE(need_app_ui, "needapp");
RTM_APP_EVENTS_DEFINE(need_surface_ui, "needsys");

static const struct dc_topic *const app_topics[] = { &need_app_main };

/* In user mode, with its stack alone: it publishes the taps so far, first thing and after each */
static void app_run(void *arg)
{
	struct taps t = { 0 };
	struct rtm_event ev;
	int rc = 0;

	(void)arg;
	do {
		if (rc >= 0)
			rtm_syscall(RTM_CALL_PUBLISH, (uintptr_t)"main", (uintptr_t)&t, sizeof(t),
				    0);
		rc = rtm_syscall(RTM_CALL_WAIT, (uintptr_t)&ev, sizeof(ev), RTM_FOREVER, 0);
		t.taps += rc >= 0;
		/* Stopped while it waits and let go on, a wait can end without an event */
	} while (rc >= 0 || rc == RTM_ETIMEOUT);
}

static int s_prepares, s_enters, s_leaves, s_answer;

static void prepare(void)
{
	s_prepares++;
}

static int enter(void)
{
	s_enters++;
	return s_answer;
}

static void leave(void)
{
	s_leaves++;
}

static const struct apps_system controller = { .prepare = prepare, .enter = enter, .leave = leave };

static const struct apps_page surface_pages[] = {
	{ "root", "S:system/needsys/root.xml" },
	{ "detail", "S:system/needsys/detail.xml" },
};

static const struct apps_page app_pages[] = {
	{ "main", "S:apps/needapp/main.xml" },
	{ "second", "S:apps/needapp/second.xml" },
};

const struct apps_desc test_need_surface = {
	.name = "needsys",
	.pages = surface_pages,
	.npages = DC_ARRAY_SIZE(surface_pages),
	.events = &need_surface_ui,
	.title = "Need surface",
	.flags = APP_HIDDEN | APP_NO_ROOT,
	.system = &controller,
	.needs = "ring",
};

const struct apps_desc test_need_app = {
	.name = "needapp",
	.entry = app_run,
	.pages = app_pages,
	.npages = DC_ARRAY_SIZE(app_pages),
	.topics = app_topics,
	.ntopics = DC_ARRAY_SIZE(app_topics),
	.events = &need_app_ui,
	.title = "@settings.phone",
	.flags = APP_HIDDEN | APP_NO_ROOT | APP_RESTARTABLE,
	.needs = "ring",
};

static const struct am_app *s_surface, *s_app;

/* ---------------------------------------------------------------- the launch and its owner */

static nav_token_t s_token;
/* The layer it is under, which a visit has of its own */
static const char *s_layer = "launched";
static unsigned int s_backs;

static bool menu_open(void)
{
	return false;
}

static bool menu_back(void)
{
	s_backs++;
	CHECK_EQ(nav_leave(s_token), 0);
	s_token = 0;
	return true;
}

static const struct nav_menu_ops s_ops = { .open = menu_open, .back = menu_back };

static void offers(uint8_t ring)
{
	const struct dc_phone_features f = { .ring = ring, .update = ring == DC_FEATURE_MISSING };

	CHECK_EQ(dc_publish(&dc_phone_features, &f, sizeof(f)), DC_OK);
	run_for(5);
}

/* A turn of the gui every 5 ms, and every 40 what wm_poll() does then, which these tests do not
 * run */
static void turn(uint32_t ms)
{
	for (uint32_t t = 0; t < ms; t += 40) {
		run_for(40);
		phone_panel_poll();
		if (nav_poll())
			nav_menu_back();
		else
			nav_follow();
	}
}

/* Asked for as the launcher does: true once its page is there and it is admitted */
static bool predict(const struct apps_desc *app)
{
	int rc = 0;

	s_token = nav_predict(app->name);
	CHECK(s_token != 0);
	for (int i = 0; s_token && rc == 0 && i < 400; i++) {
		run_for(5);
		rc = nav_continue(s_token);
	}
	CHECK_EQ(rc, 1);
	CHECK(nav_host(s_token) != NULL);
	return rc == 1;
}

static bool open(const struct apps_desc *app)
{
	int rc = predict(app) ? nav_commit(s_token) : -1;

	CHECK_EQ(rc, 0);
	run_for(50);
	return rc == 0;
}

static void crown(void)
{
	const struct wm_input press = { .kind = WM_INPUT_CROWN_PRESS };

	CHECK(wm_input(&press));
	run_for(50);
}

static bool on_top(const char *name)
{
	const struct layer *top = layer_top();

	return top && !strcmp(top->name, name);
}

/* What is in the box has a part of that name */
static bool in_box(const char *name)
{
	lv_obj_t *host = nav_host(s_token);

	return host && lv_obj_find_by_name(host, name);
}

/* The line for the user has the box, not a page of the destination's */
static bool waits(void)
{
	return in_box("unpaired");
}

/*
 * The frames that were not right: the box empty or with two contents, a destination that runs
 * under the line, or its own page while it does not
 */
static int s_wrong;

static void look(void)
{
	lv_obj_t *host = nav_host(s_token);
	const struct am_app *front = am_foreground();

	if (!host || !on_top(s_layer))
		return;
	if (lv_obj_get_child_count(host) != 1 || waits() != (am_state(front) == AM_HELD))
		s_wrong++;
}

/* Threads of the application started so far */
static unsigned int starts(void)
{
	struct am_stats s;

	am_stats(&s);
	return s.starts;
}

static void find_main(const struct dc_topic_info *info, void *user)
{
	if (info->t == &need_app_main)
		*(uint32_t *)user = info->count;
}

/* How often the application has published, which it does first thing */
static uint32_t published(void)
{
	uint32_t n = 0;

	osal_sleep_ms(20);
	dc_foreach(find_main, &n);
	return n;
}

static int32_t taps(void)
{
	struct taps t = { -1 };

	osal_sleep_ms(20);
	(void)dc_read(&need_app_main, &t, sizeof(t));
	return t.taps;
}

static void send_tap(void)
{
	const struct rtm_event ev = { .callback = "tap", .code = RTM_EVENT_CLICKED };

	CHECK_EQ(dc_publish(&need_app_ui, &ev, sizeof(ev)), DC_OK);
}

/* The page has the title and one line, that of the part, or none (NULL); inside the box */
static void says(const char *title, const char *name, const char *text, unsigned int line)
{
	static const char *const names[] = { "unknown", "unpaired", "away", "missing", "never" };
	lv_obj_t *view = nav_host(s_token);

	if (!waits()) {
		printf("  FAIL %s:%u: no line\n", __FILE__, line);
		test_failures++;
		return;
	}
	shows(view, "title", title, line);
	for (size_t i = 0; i < DC_ARRAY_SIZE(names); i++) {
		lv_obj_t *obj = part(view, names[i]);
		bool there = name && !strcmp(name, names[i]);

		if (lv_obj_is_hidden(obj) != !there) {
			printf("  FAIL %s:%u: %s is%s shown\n", __FILE__, line, names[i],
			       there ? " not" : "");
			test_failures++;
		}
		if (there) {
			lv_obj_t *label = lv_obj_get_child(obj, 1);
			lv_area_t at, box;

			CHECK_EQ(strcmp(lv_label_get_text(label), text), 0);
			lv_obj_update_layout(view);
			lv_obj_get_coords(label, &at);
			lv_obj_get_coords(obj, &box);
			CHECK(at.x1 >= box.x1 && at.x2 <= box.x2 && at.y1 >= box.y1 &&
			      at.y2 <= box.y2);
			CHECK_EQ(lv_obj_get_child_count(obj), 2);
		}
	}
}

/* In front and held, or running with its own page */
static void held(const struct am_app *a, bool yes, unsigned int line)
{
	if (am_foreground() != a || am_state(a) != (yes ? AM_HELD : AM_FOREGROUND) ||
	    waits() != yes || !on_top(s_layer)) {
		printf("  FAIL %s:%u: %s is in state %d, with %s\n", __FILE__, line,
		       am_desc(a)->name, (int)am_state(a), waits() ? "the line" : "its own page");
		test_failures++;
	}
}

/* Back at the root by a crown press, and nothing is left of the launch */
static void back(const struct am_app *before, unsigned int line)
{
	unsigned int backs = s_backs;

	crown();
	if (s_backs != backs + 1 || !on_top("root") || nav_busy() || pm_depth() ||
	    am_foreground() != before) {
		printf("  FAIL %s:%u: not back\n", __FILE__, line);
		test_failures++;
	}
}

/* ---------------------------------------------------------------- the catalog */

/* A page binds phone/ something other than who is there and what they can do: into bad */
static bool binds_phone(const char *path)
{
	static const char *const free_to_all[] = { "phone/link", "phone/features" };
	static char text[16384];
	uint32_t n = 0;
	lv_fs_file_t file;
	bool found = false;

	CHECK_EQ(lv_fs_open(&file, path, LV_FS_MODE_RD), LV_FS_RES_OK);
	CHECK_EQ(lv_fs_read(&file, text, sizeof(text) - 1, &n), LV_FS_RES_OK);
	lv_fs_close(&file);
	CHECK(n > 0 && n < sizeof(text) - 1);
	text[n] = '\0';
	/* What a comment says is no binding */
	for (char *from; (from = strstr(text, "<!--"));) {
		char *to = strstr(from, "-->");

		CHECK(to != NULL);
		if (!to)
			return true;
		memmove(from, to + 3, strlen(to + 3) + 1);
	}
	for (const char *at = text; (at = strstr(at, "phone/")); at++) {
		bool ok = false;

		for (size_t i = 0; i < DC_ARRAY_SIZE(free_to_all); i++) {
			size_t len = strlen(free_to_all[i]);

			ok |= !strncmp(at, free_to_all[i], len) && at[len] == '.';
		}
		found |= !ok;
	}
	return found;
}

/* Pages of the destination that show what a phone does, though it does not say it needs one */
static unsigned int unsaid(const struct apps_desc *app)
{
	unsigned int n = 0;

	for (size_t i = 0; i < app->npages; i++)
		n += binds_phone(app->pages[i].path) && !app->needs;
	return n;
}

static void catalog(void)
{
	const struct apps_catalog *all = apps_catalog();
	struct apps_desc d = test_need_app;
	const struct apps_desc *items[] = { &d };
	const struct apps_catalog one = { items, 1 };

	for (size_t i = 0; i < all->count; i++)
		CHECK_EQ(unsaid(all->items[i]), 0);
	CHECK_EQ(unsaid(&settings_desc), 0);
	CHECK_EQ(unsaid(&music_desc), 0);
	CHECK(music_desc.needs && !strcmp(music_desc.needs, "media"));

	CHECK(apps_validate(&one, NULL));
	d.needs = NULL;
	CHECK(apps_validate(&one, NULL));
	/* Its second page binds phone/pairing */
	CHECK_EQ(unsaid(&d), 1);
	d.needs = "rings";
	CHECK(!apps_validate(&one, NULL));
	d.needs = "";
	CHECK(!apps_validate(&one, NULL));
	/* A field of the topic, and no feature */
	d.needs = "update";
	CHECK(!apps_validate(&one, NULL));
	/* It could be in sight without being opened */
	d.needs = "ring";
	d.flags &= ~APP_NO_ROOT;
	CHECK(!apps_validate(&one, NULL));
}

/* ---------------------------------------------------------------- the app manager alone */

static void holding(void)
{
	const struct am_app *hello = am_find("hello1");
	unsigned int n = starts();

	CHECK_EQ(am_hold(NULL), -1);
	/* One that has not run: in front, and nothing of it is made */
	CHECK_EQ(am_hold(s_app), 0);
	CHECK(am_foreground() == s_app);
	CHECK_EQ(am_state(s_app), AM_HELD);
	CHECK_EQ(am_hold(s_app), 0);
	CHECK_EQ(am_start(s_app), -1);
	CHECK(am_collect() == NULL);
	CHECK_EQ(am_state(s_app), AM_HELD);
	/* Another held in its place, and none */
	CHECK_EQ(am_hold(s_surface), 0);
	CHECK_EQ(am_state(s_app), AM_REGISTERED);
	CHECK_EQ(am_state(s_surface), AM_HELD);
	CHECK_EQ(am_activate(NULL), 0);
	CHECK_EQ(am_state(s_surface), AM_REGISTERED);
	CHECK(s_enters == 0 && s_leaves == 0);
	CHECK_EQ(starts(), n);
	/* Its place in memory is given back with it */
	CHECK_EQ(am_hold(s_app), 0);
	CHECK_EQ(am_prepare(s_app), 1);
	CHECK_EQ(am_state(s_app), AM_HELD);
	CHECK_EQ(am_activate(NULL), 0);
	CHECK_EQ(am_state(s_app), AM_REGISTERED);

	/* One that runs behind the foreground, or in front, stops as it is held, once */
	CHECK_EQ(am_activate(hello), 0);
	CHECK_EQ(am_hold(s_surface), 0);
	CHECK_EQ(am_state(hello), AM_SUSPENDED);
	CHECK_EQ(am_activate(s_surface), 0);
	CHECK(s_enters == 1 && s_leaves == 0);
	CHECK_EQ(am_hold(s_surface), 0);
	CHECK(s_enters == 1 && s_leaves == 1);
	/* It refuses: it stays held */
	s_answer = -1;
	CHECK_EQ(am_activate(s_surface), -1);
	CHECK_EQ(am_state(s_surface), AM_HELD);
	CHECK(am_foreground() == s_surface);
	s_answer = 0;
	CHECK_EQ(am_activate(NULL), 0);
	CHECK(s_enters == 2 && s_leaves == 1);
	s_enters = s_leaves = 0;
}

/* ---------------------------------------------------------------- opened, and not ready */

static const struct line {
	uint8_t value;
	const char *part, *en, *zh;
} s_lines[] = {
	{ DC_FEATURE_UNPAIRED, "unpaired", "Open Janus on\nyour phone to pair",
	  "在手机上打开 Janus\n来配对" },
	{ DC_FEATURE_AWAY, "away", "Your phone is not nearby", "手机不在附近" },
	{ DC_FEATURE_MISSING, "missing", "Update Janus\non your phone", "请更新手机上的 Janus" },
	{ DC_FEATURE_NEVER, "never", "Not available\nwith this phone", "这部手机不支持" },
};

static void lines(const struct am_app *a, const char *en, const char *zh)
{
	const struct apps_desc *d = am_desc(a);
	unsigned int n = starts();

	for (size_t i = 0; i < DC_ARRAY_SIZE(s_lines); i++) {
		offers(s_lines[i].value);
		if (!open(d))
			return;
		held(a, true, __LINE__);
		says(en, s_lines[i].part, s_lines[i].en, __LINE__);
		turn(200);
		held(a, true, __LINE__);
		back(NULL, __LINE__);
		CHECK_EQ(am_state(a), AM_REGISTERED);
	}
	/* One launch through them all, in another language half way */
	if (!open(d))
		return;
	for (size_t i = 0; i < DC_ARRAY_SIZE(s_lines); i++) {
		offers(s_lines[i].value);
		turn(40);
		says(en, s_lines[i].part, s_lines[i].en, __LINE__);
	}
	publish_language("zh");
	turn(200);
	for (size_t i = DC_ARRAY_SIZE(s_lines); i-- > 0;) {
		offers(s_lines[i].value);
		turn(40);
		says(zh, s_lines[i].part, s_lines[i].zh, __LINE__);
	}
	publish_language("en");
	turn(200);
	says(en, "unpaired", s_lines[0].en, __LINE__);
	held(a, true, __LINE__);
	back(NULL, __LINE__);
	CHECK_EQ(starts(), n);
	CHECK_EQ(published(), 0);
	CHECK(s_enters == 0 && s_leaves == 0);
}

/* The watch does not know yet whether there is a phone: it says so after a while only */
static void unknown(void)
{
	offers(DC_FEATURE_READY);
	offers(DC_FEATURE_UNKNOWN);
	if (!open(&test_need_app))
		return;
	says("Phone", NULL, NULL, __LINE__);
	turn(PATIENCE_MS - 1000);
	says("Phone", NULL, NULL, __LINE__);
	turn(1500);
	says("Phone", "unknown", "This watch can't connect to a phone yet.", __LINE__);
	held(s_app, true, __LINE__);
	back(NULL, __LINE__);
	CHECK_EQ(published(), 0);
}

/* ---------------------------------------------------------------- the phone comes and goes */

/* The number is asked for over a destination that waits, and pairing brings the phone */
static void panel_above(void)
{
	struct dc_phone_pairing p = { .state = DC_PAIRING_ASKING, .number = 1 };
	unsigned int backs = s_backs;

	offers(DC_FEATURE_UNPAIRED);
	if (!open(&test_need_surface))
		return;
	CHECK_EQ(dc_publish(&dc_phone_pairing, &p, sizeof(p)), DC_OK);
	turn(400);
	CHECK(layer_modal() && on_top("phone"));
	/* It is there, and what is below it changes */
	offers(DC_FEATURE_READY);
	turn(600);
	CHECK(on_top("phone"));
	CHECK(!waits() && in_box("open"));
	CHECK(s_enters == 1 && s_leaves == 0);
	/* The press is the panel's */
	crown();
	CHECK_EQ(s_backs, backs);
	p.state = DC_PAIRING_IDLE;
	CHECK_EQ(dc_publish(&dc_phone_pairing, &p, sizeof(p)), DC_OK);
	turn(200);
	held(s_surface, false, __LINE__);
	/* Unpaired is for certain: at once, with a page open over the first */
	test_open("needsys", "open", 1);
	offers(DC_FEATURE_UNPAIRED);
	turn(400);
	CHECK_EQ(pm_depth(), 0);
	CHECK(s_enters == 1 && s_leaves == 1);
	held(s_surface, true, __LINE__);
	back(NULL, __LINE__);
	CHECK(s_enters == 1 && s_leaves == 1);
	s_enters = s_leaves = 0;
}

/* An application that is started, stopped and resumed by the phone, and loses nothing by it */
static void comes_and_goes(void)
{
	unsigned int n = starts();
	uint32_t seen;

	offers(DC_FEATURE_AWAY);
	if (!open(&test_need_app))
		return;
	held(s_app, true, __LINE__);
	CHECK_EQ(published(), 0);
	/* Nothing changes under a finger */
	finger(0, 205, 300, true);
	offers(DC_FEATURE_READY);
	turn(600);
	held(s_app, true, __LINE__);
	CHECK(starts() == n && published() == 0);
	finger(5, 205, 300, false);
	turn(400);
	held(s_app, false, __LINE__);
	CHECK_EQ(starts(), n + 1);
	CHECK_EQ(published(), 1);
	/* It is its page, and it hears of what is done there */
	shows(nav_host(s_token), "taps", "0", __LINE__);
	tap(nav_host(s_token), "tap");
	turn(80);
	CHECK_EQ(taps(), 1);
	shows(nav_host(s_token), "taps", "1", __LINE__);

	/* Gone for less than it takes, twice: nobody sees it, whatever is open */
	test_open("needapp", "open", 1);
	seen = published();
	offers(DC_FEATURE_AWAY);
	turn(PATIENCE_MS - 3000);
	offers(DC_FEATURE_READY);
	turn(400);
	offers(DC_FEATURE_UNKNOWN);
	turn(PATIENCE_MS - 1000);
	CHECK_EQ(am_state(s_app), AM_FOREGROUND);
	CHECK_EQ(pm_depth(), 1);
	CHECK_EQ(published(), seen);
	/* For longer: it stops where it is, and its pages close */
	offers(DC_FEATURE_AWAY);
	turn(1600);
	CHECK_EQ(pm_depth(), 0);
	held(s_app, true, __LINE__);
	says("Phone", "away", "Your phone is not nearby", __LINE__);
	send_tap();
	CHECK_EQ(taps(), 1);
	/* It keeps its place in front, and its memory */
	am_trim(0);
	turn(80);
	held(s_app, true, __LINE__);
	offers(DC_FEATURE_READY);
	turn(400);
	held(s_app, false, __LINE__);
	CHECK_EQ(starts(), n + 1);
	CHECK_EQ(taps(), 2);
	/* Connected, and it does not offer it: at once */
	offers(DC_FEATURE_MISSING);
	turn(400);
	held(s_app, true, __LINE__);
	back(NULL, __LINE__);
	CHECK_EQ(am_state(s_app), AM_SUSPENDED);
}

/* It changes its mind faster than a page is built, and while the launch is under way */
static void changes_back(void)
{
	unsigned int n = starts(), backs = s_backs;

	offers(DC_FEATURE_UNPAIRED);
	s_prepares = 0;
	if (!open(&test_need_surface))
		return;
	for (int i = 0; i < 3; i++) {
		/* It has nothing to say while its page is not wanted, and says it before the page
		 * is built */
		CHECK_EQ(s_prepares, i);
		offers(DC_FEATURE_READY);
		nav_follow();
		CHECK_EQ(s_prepares, i + 1);
		run_for(5 * i);
		offers(DC_FEATURE_UNPAIRED);
		turn(120);
		held(s_surface, true, __LINE__);
	}
	/* Closed with its page asked for, then with it built: nothing of that is left to go on */
	for (int i = 0; i < 2; i++) {
		if (i > 0 && !open(&test_need_surface))
			return;
		test_log_watch("nav: ");
		offers(DC_FEATURE_READY);
		nav_follow();
		run_for(5 * i);
		back(NULL, __LINE__);
		CHECK_EQ(test_log_hits, 0);
		test_log_watch(NULL);
		CHECK(s_enters == 0 && s_leaves == 0);
		offers(DC_FEATURE_UNPAIRED);
	}

	/* There as the line has been built: it starts only when its own page is */
	if (!predict(&test_need_surface))
		return;
	offers(DC_FEATURE_READY);
	CHECK_EQ(nav_commit(s_token), 0);
	run_for(20);
	held(s_surface, true, __LINE__);
	CHECK_EQ(s_enters, 0);
	turn(400);
	held(s_surface, false, __LINE__);
	CHECK_EQ(s_enters, 1);
	back(NULL, __LINE__);
	CHECK_EQ(s_leaves, 1);
	s_enters = s_leaves = 0;

	/* Gone as its page has been built: that is what opens, but nothing runs */
	frame_hook = NULL;
	if (!predict(&test_need_surface))
		return;
	offers(DC_FEATURE_UNPAIRED);
	CHECK_EQ(nav_commit(s_token), 0);
	CHECK_EQ(am_state(s_surface), AM_HELD);
	CHECK_EQ(s_enters, 0);
	turn(400);
	held(s_surface, true, __LINE__);
	back(NULL, __LINE__);
	/* And back again before the box has changed */
	offers(DC_FEATURE_READY);
	if (!predict(&test_need_surface))
		return;
	offers(DC_FEATURE_UNPAIRED);
	CHECK_EQ(nav_commit(s_token), 0);
	offers(DC_FEATURE_READY);
	turn(40);
	held(s_surface, false, __LINE__);
	CHECK_EQ(s_enters, 1);
	back(NULL, __LINE__);
	frame_hook = look;
	s_enters = s_leaves = 0;
	CHECK_EQ(s_backs, backs + 5);
	CHECK_EQ(starts(), n);
}

/* A dark screen draws and changes nothing: only the topics are heard. Time passes all the same */
static void dark(void)
{
	offers(DC_FEATURE_READY);
	if (!open(&test_need_surface))
		return;
	held(s_surface, false, __LINE__);
	/* Gone and back before anyone looks */
	offers(DC_FEATURE_UNPAIRED);
	run_for(200);
	offers(DC_FEATURE_READY);
	turn(200);
	CHECK(s_enters == 1 && s_leaves == 0);
	offers(DC_FEATURE_AWAY);
	run_for(PATIENCE_MS + 500);
	held(s_surface, false, __LINE__);
	CHECK_EQ(s_leaves, 0);
	turn(400);
	held(s_surface, true, __LINE__);
	CHECK_EQ(s_leaves, 1);
	offers(DC_FEATURE_READY);
	run_for(400);
	held(s_surface, true, __LINE__);
	turn(400);
	held(s_surface, false, __LINE__);
	back(NULL, __LINE__);
	CHECK(s_enters == 2 && s_leaves == 2);
	s_enters = s_leaves = 0;
}

/* It refuses to enter when the phone is there: back to the launcher, as one that has ended */
static void refuses(void)
{
	unsigned int backs = s_backs;

	offers(DC_FEATURE_AWAY);
	if (!open(&test_need_surface))
		return;
	s_answer = -1;
	offers(DC_FEATURE_READY);
	turn(400);
	CHECK_EQ(s_enters, 1);
	CHECK_EQ(s_backs, backs + 1);
	CHECK(on_top("root") && !nav_busy());
	CHECK_EQ(am_state(s_surface), AM_REGISTERED);
	CHECK_EQ(s_leaves, 0);
	s_answer = 0;
	s_enters = 0;
}

/* Opened over the root's page and left to it, with no menu in between, at rest or on its way in */
static bool visit(bool rest)
{
	/* The launch that a visit opens is the next one */
	s_token = nav_predict("needsys");
	CHECK(s_token != 0);
	nav_cancel(s_token++);
	CHECK_EQ(nav_visit("needsys"), 0);
	for (int i = 0; i < 400 && !tr_busy(); i++)
		run_for(5);
	CHECK(tr_busy());
	if (rest)
		turn(CONFIG_JANUS_TR_SLIDE_MS + 100);
	return nav_host(s_token) != NULL;
}

static void visit_over(unsigned int line)
{
	turn(CONFIG_JANUS_TR_SLIDE_MS + 100);
	if (!on_top("root") || nav_busy() || tr_busy() || am_foreground() != NULL) {
		printf("  FAIL %s:%u: not back from the visit\n", __FILE__, line);
		test_failures++;
	}
}

/* A visit waits for the phone as any launch does, and goes back to the page it came from */
static void visited(void)
{
	unsigned int backs = s_backs;

	s_layer = "visited";
	offers(DC_FEATURE_READY);
	if (!visit(true))
		return;
	held(s_surface, false, __LINE__);
	CHECK_EQ(s_enters, 1);
	offers(DC_FEATURE_AWAY);
	turn(PATIENCE_MS - 1000);
	held(s_surface, false, __LINE__);
	turn(1600);
	held(s_surface, true, __LINE__);
	CHECK_EQ(s_leaves, 1);
	says("Need surface", "away", "Your phone is not nearby", __LINE__);
	offers(DC_FEATURE_READY);
	turn(400);
	held(s_surface, false, __LINE__);
	offers(DC_FEATURE_MISSING);
	turn(400);
	held(s_surface, true, __LINE__);
	CHECK(s_enters == 2 && s_leaves == 2);
	crown();
	visit_over(__LINE__);
	/* Gone for certain while it slides in: the line is there once it has arrived */
	offers(DC_FEATURE_READY);
	if (!visit(false))
		return;
	offers(DC_FEATURE_UNPAIRED);
	turn(CONFIG_JANUS_TR_SLIDE_MS + 600);
	held(s_surface, true, __LINE__);
	says("Need surface", "unpaired", "Open Janus on\nyour phone to pair", __LINE__);
	/* It refuses to go on as the phone comes: that ends it */
	s_answer = -1;
	offers(DC_FEATURE_READY);
	turn(400);
	visit_over(__LINE__);
	s_answer = 0;
	CHECK_EQ(s_backs, backs);
	s_enters = s_leaves = 0;
	s_layer = "launched";
}

/* Opened again while its last instance is still ending: it is not taken for one that has ended */
static void reclaimed(void)
{
	unsigned int n = starts();

	CHECK_EQ(am_state(s_app), AM_SUSPENDED);
	am_trim(0);
	CHECK_EQ(am_state(s_app), AM_RECLAIMING);
	CHECK_EQ(am_hold(s_app), 0);
	for (int i = 0; i < 200 && am_state(s_app) == AM_RECLAIMING; i++) {
		osal_sleep_ms(5);
		CHECK(am_collect() == NULL);
	}
	CHECK_EQ(am_state(s_app), AM_HELD);
	CHECK(am_foreground() == s_app);
	CHECK_EQ(am_activate(NULL), 0);
	CHECK_EQ(am_state(s_app), AM_REGISTERED);
	/* A new one starts over */
	offers(DC_FEATURE_READY);
	if (!open(&test_need_app))
		return;
	held(s_app, false, __LINE__);
	CHECK_EQ(starts(), n + 1);
	CHECK_EQ(taps(), 0);
	back(NULL, __LINE__);
}

/* Everything built for it is gone after it, the second time round as every time */
static void memory(void)
{
	lv_mem_monitor_t before, after;

	for (int round = 0; round < 2; round++) {
		lv_mem_monitor(&before);
		offers(DC_FEATURE_UNPAIRED);
		if (!open(&test_need_app))
			return;
		offers(DC_FEATURE_READY);
		turn(400);
		held(s_app, false, __LINE__);
		offers(DC_FEATURE_UNPAIRED);
		turn(400);
		held(s_app, true, __LINE__);
		offers(DC_FEATURE_READY);
		nav_follow();
		run_for(10);
		back(NULL, __LINE__);
		run_for(200);
		lv_mem_monitor(&after);
	}
	CHECK_EQ(after.used_cnt, before.used_cnt);
}

void test_need(void)
{
	s_surface = am_find(test_need_surface.name);
	s_app = am_find(test_need_app.name);
	CHECK(s_surface != NULL && s_app != NULL);
	if (!s_surface || !s_app)
		return;
	CHECK(on_top("root") && !nav_busy());
	nav_menu_register(&s_ops);
	need_start();
	CHECK_EQ(am_activate(NULL), 0);

	catalog();
	holding();
	frame_hook = look;
	lines(s_app, "Phone", "手机");
	lines(s_surface, "Need surface", "Need surface");
	unknown();
	panel_above();
	comes_and_goes();
	changes_back();
	dark();
	refuses();
	visited();
	reclaimed();
	memory();
	frame_hook = NULL;
	CHECK_EQ(s_wrong, 0);
	nav_menu_register(NULL);
}
