// SPDX-License-Identifier: GPL-3.0-only
/*
 * Copyright (c) 2026 Troy Mitchell <me@troy-y.org>
 *
 * wm tests: Settings (wm/settings/), the firmware's own surface, its controller called as the app
 * manager calls it and its pages built and closed by the page manager. Entering asks the storage
 * service, here the test itself, to measure the storage, and waits for nothing: no handler or no
 * reply yet changes nothing but the log. About and Language are rows of General, which is one of
 * the root. About shows each fact as its topic holds it, a dash for the storage until it is
 * measured, a long one on more lines within its entry, and in another language at once, the same
 * labels. Its title bar closes it, leaving nothing of it behind.
 *
 * Language has a row for each language the system has a pack of, by its own name, with a check
 * mark on the one in use. The settings service is the test as well: it takes the change a tap asks
 * for, in time, too late or not at all, or with a newer one after it. Without a change nothing on
 * the page does, and a notice says why; with one, every text there and under it is in the new
 * language, the same labels, and so is the mark. While a phone is known, there or away, the first
 * row is its language's, and the only mark is on that one while the language is the phone's. Who
 * chooses a language then asks for the two in one change, and a phone that is forgotten takes its
 * row along.
 */
#include "harness.h"
#include "settings_pages.h"

#include "datacenter/datacenter.h"
#include "datacenter/topics/phone.h"
#include "datacenter/topics/settings.h"
#include "datacenter/topics/system.h"
#include "gui/gui.h"
#include "gui/text.h"
#include "overlay/notice.h"
#include "runtime/abi.h"
#include "settings/settings.h"
#include "wm/layer.h"
#include "wm/page_manager.h"

#include <string.h>

#define SENT_FAILED "settings: system/storage_refresh not sent"
#define CLOSED	    "pm: close S:system/preferences/"
/* What the settings service has to reply within, with the time a turn of the gui takes */
#define REPLY_MS 2100

/* The handler of system/storage_refresh: how many came, and the last one, not replied to yet */
static unsigned int s_refreshes;
static dc_call_t s_call;

static void on_refresh(dc_call_t call, const void *args, void *user)
{
	(void)args;
	(void)user;
	s_refreshes++;
	s_call = call;
}

/* The runner runs the test's executor itself */
static void kick(void *user)
{
	(void)user;
}

/* The services' executor: a command's handler stays for good, and this with it, so this group is
 * the last */
static dc_exec_t s_ex;

/* The subscriptions to what the Language page is made of, the gui's and any others' among them */
static void count_followers(const struct dc_topic_info *info, void *user)
{
	if (info->t == &dc_phone_link || info->t == &dc_settings_locale)
		*(unsigned int *)user += info->subscribers;
}

static unsigned int followers(void)
{
	unsigned int n = 0;

	dc_foreach(count_followers, &n);
	return n;
}

static void refresh(void)
{
	const struct apps_system *controller = settings_desc.system;
	unsigned int before = followers();
	dc_exec_t ex = s_ex;

	/* Nobody measures: logged once a visit, and Settings opens all the same */
	test_log_watch(SENT_FAILED);
	CHECK_EQ(controller->enter(), 0);
	CHECK_EQ(test_log_hits, 1);
	CHECK(followers() > before);
	controller->leave();
	CHECK_EQ(test_log_hits, 1);
	CHECK_EQ(followers(), before);

	CHECK_EQ(dc_command_handle(&dc_system_storage_refresh, ex, on_refresh, NULL), DC_OK);
	test_log_watch(SENT_FAILED);
	for (unsigned int visit = 1; visit <= 2; visit++) {
		s_call = NULL;
		/* Back before the handler has run, and so before any reply */
		CHECK_EQ(controller->enter(), 0);
		CHECK_EQ(s_refreshes, visit - 1);
		dc_exec_run(ex);
		CHECK_EQ(s_refreshes, visit);
		/* The reply may come after Settings has gone: nobody waits for it */
		controller->leave();
		dc_exec_run(ex);
		CHECK_EQ(s_refreshes, visit);
		CHECK(s_call != NULL);
		if (s_call != NULL)
			dc_reply(s_call, DC_OK, NULL);
		run_for(10);
	}
	CHECK_EQ(test_log_hits, 0);
	test_log_watch(NULL);
}

static void publish_device(const char *version, const char *serial)
{
	struct dc_system_device d = { .model = "Test model" };

	strncpy(d.version, version, sizeof(d.version) - 1);
	strncpy(d.serial, serial, sizeof(d.serial) - 1);
	CHECK_EQ(dc_publish(&dc_system_device, &d, sizeof(d)), DC_OK);
}

static void publish_name(const char *name)
{
	struct dc_settings_device d = { 0 };

	strncpy(d.name, name, sizeof(d.name) - 1);
	CHECK_EQ(dc_publish(&dc_settings_device, &d, sizeof(d)), DC_OK);
}

static void publish_storage(enum dc_storage_state state, uint32_t used_kib, uint32_t total_kib)
{
	const struct dc_system_storage s = { .state = (uint8_t)state,
					     .total_kib = total_kib,
					     .used_kib = used_kib,
					     .free_kib = total_kib - used_kib };

	CHECK_EQ(dc_publish(&dc_system_storage, &s, sizeof(s)), DC_OK);
}

lv_obj_t *part(lv_obj_t *page, const char *name)
{
	lv_obj_t *obj = page != NULL ? lv_obj_find_by_name(page, name) : NULL;

	if (obj == NULL) {
		printf("  FAIL: no %s on the page\n", name);
		test_failures++;
	}
	return obj;
}

void shows(lv_obj_t *page, const char *name, const char *text, unsigned int line)
{
	lv_obj_t *label = part(page, name);
	lv_area_t at, entry, host;

	if (label == NULL)
		return;
	if (strcmp(lv_label_get_text(label), text) != 0) {
		/* Not the texts: the console takes ASCII alone */
		printf("  FAIL %s:%u: %s shows another text\n", __FILE__, line, name);
		test_failures++;
	}
	lv_obj_update_layout(page);
	lv_obj_get_coords(label, &at);
	lv_obj_get_coords(lv_obj_get_parent(label), &entry);
	lv_obj_get_coords(page, &host);
	CHECK(at.x1 >= entry.x1 && at.x2 <= entry.x2 && at.y1 >= entry.y1 && at.y2 <= entry.y2);
	CHECK(entry.x1 >= host.x1 && entry.x2 <= host.x2);
}

/* Whether the storage's sizes are drawn and the dash is not, or the reverse */
static void measured(lv_obj_t *page, bool yes, unsigned int line)
{
	lv_obj_t *sizes = part(page, "storage"), *dash = part(page, "unmeasured");

	if (sizes == NULL || dash == NULL)
		return;
	if ((lv_obj_get_style_opa_recursive(sizes, LV_PART_MAIN) != LV_OPA_TRANSP) != yes ||
	    (lv_obj_get_style_opa_recursive(dash, LV_PART_MAIN) != LV_OPA_TRANSP) == yes) {
		printf("  FAIL %s:%u: the storage is %sshown\n", __FILE__, line, yes ? "not " : "");
		test_failures++;
	}
	CHECK(strcmp(lv_label_get_text(dash), DC_SYSTEM_UNKNOWN) == 0);
}

void tap(lv_obj_t *page, const char *name)
{
	lv_obj_t *obj = part(page, name);
	lv_area_t at;

	if (obj == NULL)
		return;
	lv_obj_update_layout(page);
	lv_obj_get_coords(obj, &at);
	finger(0, (at.x1 + at.x2) / 2, (at.y1 + at.y2) / 2, true);
	finger(50, (at.x1 + at.x2) / 2, (at.y1 + at.y2) / 2, false);
}

lv_obj_t *open_page(lv_obj_t *from, const char *name)
{
	lv_obj_t *row = from != NULL ? part(from, name) : NULL;
	size_t depth = pm_depth() + 1;

	if (row == NULL)
		return NULL;
	lv_obj_update_layout(from);
	lv_obj_scroll_to_view(row, LV_ANIM_OFF);
	run_for(20);
	tap(from, name);
	for (int i = 0; i < 200 && pm_open_pending(); i++)
		run_for(5);
	run_for(CONFIG_JANUS_TR_SLIDE_MS + SLIDE_MARGIN_MS);
	CHECK_EQ(pm_depth(), depth);
	return pm_depth() == depth ? pm_settle() : NULL;
}

/* Each value against what its topic holds, as it changes */
static void facts(lv_obj_t *about)
{
	lv_obj_t *label = part(about, "name");
	int32_t line;

	shows(about, "title", "About", __LINE__);
	shows(about, "name", "Test watch", __LINE__);
	shows(about, "version", "1.2.3-0123abc", __LINE__);
	shows(about, "model", "Test model", __LINE__);
	shows(about, "serial", DC_SYSTEM_UNKNOWN, __LINE__);
	measured(about, false, __LINE__);

	publish_storage(DC_STORAGE_MEASURED, 12698, 16384);
	run_for(10);
	shows(about, "storage", "12.4 MB / 16 MB", __LINE__);
	measured(about, true, __LINE__);
	publish_storage(DC_STORAGE_MEASURED, 512, 1536);
	run_for(10);
	shows(about, "storage", "512 KB / 1.5 MB", __LINE__);
	publish_storage(DC_STORAGE_UNAVAILABLE, 0, 0);
	run_for(10);
	measured(about, false, __LINE__);
	publish_storage(DC_STORAGE_MEASURED, 1023, 1048576);
	run_for(10);
	shows(about, "storage", "1023 KB / 1 GB", __LINE__);
	measured(about, true, __LINE__);

	/* The longest there can be, 31 bytes without a space: on more lines, inside the entry */
	if (label == NULL)
		return;
	line = lv_obj_get_height(label);
	publish_name("A-watch-with-the-longest-name-x");
	publish_device("1.2.3-0123abc-dirty-and-so-on-x", "0123456789ABCDEF0123");
	run_for(10);
	shows(about, "name", "A-watch-with-the-longest-name-x", __LINE__);
	shows(about, "version", "1.2.3-0123abc-dirty-and-so-on-x", __LINE__);
	shows(about, "serial", "0123456789ABCDEF0123", __LINE__);
	CHECK(lv_obj_get_height(label) >= 2 * line);
	publish_name("Test watch");
	publish_device("1.2.3-0123abc", DC_SYSTEM_UNKNOWN);
	run_for(10);
	lv_obj_update_layout(about);
	CHECK_EQ(lv_obj_get_height(label), line);
}

/* Another language while About is open: the same labels, their words changed, the values not */
static void in_place(lv_obj_t *root, lv_obj_t *general, lv_obj_t *about)
{
	lv_obj_t *title = part(about, "title");

	publish_language("zh");
	run_for(50);
	CHECK_EQ(pm_depth(), 2);
	CHECK(pm_settle() == about && part(about, "title") == title);
	shows(about, "title", "关于", __LINE__);
	shows(about, "name", "Test watch", __LINE__);
	/* The pages under it too, ahead of going back */
	shows(general, "title", "通用", __LINE__);
	shows(root, "title", "设置", __LINE__);
	publish_language("en");
	run_for(50);
	shows(about, "title", "About", __LINE__);
	shows(general, "title", "General", __LINE__);
	shows(root, "title", "Settings", __LINE__);
}

/* The topics only About shows, and Settings' events: how many of them are subscribed to */
static void count_subscribers(const struct dc_topic_info *info, void *user)
{
	if (info->t == &dc_system_device || info->t == &dc_system_storage ||
	    info->t == &dc_settings_device || info->t == settings_desc.events)
		*(unsigned int *)user += info->subscribers;
}

static unsigned int subscribers(void)
{
	unsigned int n = 0;

	dc_foreach(count_subscribers, &n);
	return n;
}

void go_back(lv_obj_t *under, lv_obj_t *page, const char *closed)
{
	lv_obj_t *back = part(page, "back"), *title = part(page, "title");
	size_t depth = pm_depth();

	if (back == NULL || title == NULL)
		return;
	CHECK(lv_obj_get_height(back) >= 44);
	CHECK(lv_obj_get_parent(title) == back && !lv_obj_is_clickable(title));
	test_log_watch(closed);
	tap(page, "back");
	CHECK_EQ(test_log_hits, 1);
	run_for(CONFIG_JANUS_TR_SLIDE_MS + SLIDE_MARGIN_MS);
	test_log_watch(NULL);
	CHECK_EQ(pm_depth(), depth - 1);
	CHECK(depth == 1 || pm_settle() == under);
	CHECK(!lv_obj_is_hidden(under));
}

/* The settings service's side of a change of the language: those that came, and the last one, not
 * replied to yet */
static struct {
	unsigned int count;
	dc_call_t call;
	uint32_t mask;
	char language[8];
	uint8_t automatic;
} s_set;

#define LANGUAGE  (1u << DC_LOCALE_LANGUAGE)
#define AUTOMATIC (1u << DC_LOCALE_AUTOMATIC)

static void on_locale_set(dc_call_t call, const void *args, void *user)
{
	const struct dc_settings_locale_set *set = args;

	(void)user;
	s_set.count++;
	s_set.call = call;
	s_set.mask = set->mask;
	memcpy(s_set.language, set->v.language, sizeof(s_set.language));
	s_set.automatic = set->v.automatic;
}

/* What a tap asked the service for, once it has run: the fields in mask and no other, all of them
 * in one change, or nothing (0) */
static void asked_for(uint32_t mask, const char *language, uint8_t automatic, unsigned int line)
{
	unsigned int before = s_set.count;

	run_for(10);
	dc_exec_run(s_ex);
	if (s_set.count - before != (mask != 0) ||
	    (mask != 0 &&
	     (s_set.mask != mask || ((mask & LANGUAGE) && strcmp(s_set.language, language) != 0) ||
	      ((mask & AUTOMATIC) && s_set.automatic != automatic)))) {
		printf("  FAIL %s:%u: %u asked for, the last %s, automatic %u, mask %x\n", __FILE__,
		       line, s_set.count - before, s_set.language, s_set.automatic,
		       (unsigned int)s_set.mask);
		test_failures++;
	}
}

/* Without a phone: want, the language alone, or nothing (NULL) */
static void asked(const char *want, unsigned int line)
{
	asked_for(want != NULL ? LANGUAGE : 0, want, 0, line);
}

/* The service's reply to the last change, which it has made, or not */
static void reply(int status)
{
	struct dc_settings_locale now;

	if (status == DC_OK) {
		CHECK_EQ(dc_read(&dc_settings_locale, &now, sizeof(now)), DC_OK);
		if (s_set.mask & LANGUAGE)
			memcpy(now.language, s_set.language, sizeof(now.language));
		if (s_set.mask & AUTOMATIC)
			now.automatic = s_set.automatic;
		CHECK_EQ(dc_publish(&dc_settings_locale, &now, sizeof(now)), DC_OK);
	}
	CHECK_EQ(dc_reply(s_set.call, status, NULL), DC_OK);
	run_for(50);
}

void noticed(const char *text, unsigned int line)
{
	lv_obj_t *label = NULL;

	for (int i = 0; i < 100 && label == NULL; i++) {
		run_for(5);
		label = lv_obj_find_by_name(lv_layer_top(), "text");
	}
	if ((label != NULL) != (text != NULL) ||
	    (label && strcmp(lv_label_get_text(label), text) != 0)) {
		printf("  FAIL %s:%u: %s notice\n", __FILE__, line,
		       !label ? "no" :
		       text   ? "another" :
				"a");
		test_failures++;
	}
	notice_hide();
}

/* The row of a language: its name in itself, and whether the check mark is drawn on it */
static void row(lv_obj_t *page, const char *code, const char *name, bool marked, unsigned int line)
{
	lv_obj_t *obj = part(page, code), *list = part(page, "list"), *label, *mark;
	lv_area_t at, host;

	if (obj == NULL || list == NULL || lv_obj_get_child_count(obj) != 2) {
		printf("  FAIL %s:%u: the row %s is not there\n", __FILE__, line, code);
		test_failures++;
		return;
	}
	label = lv_obj_get_child(obj, 0);
	mark = lv_obj_get_child(obj, 1);
	if (strcmp(lv_label_get_text(label), name) != 0 ||
	    (lv_obj_get_style_opa_recursive(mark, LV_PART_MAIN) != LV_OPA_TRANSP) != marked) {
		printf("  FAIL %s:%u: the row %s has another name, or is %smarked\n", __FILE__,
		       line, code, marked ? "not " : "");
		test_failures++;
	}
	CHECK_EQ(lv_color_to_u32(lv_obj_get_style_text_color(mark, LV_PART_MAIN)),
		 lv_color_to_u32(lv_color_hex(0x30d158)));
	CHECK(lv_obj_get_parent(obj) == list);
	lv_obj_update_layout(page);
	CHECK_EQ(lv_obj_get_height(obj), 84);
	lv_obj_get_coords(obj, &host);
	lv_obj_get_coords(label, &at);
	CHECK(at.x1 >= host.x1 && at.x2 <= host.x2 && at.y1 >= host.y1 && at.y2 <= host.y2);
}

/* The page, and the two it is over, of which the root is the first */
static void shown(lv_obj_t *const under[2], lv_obj_t *page, bool chinese, unsigned int line)
{
	shows(page, "title", chinese ? "语言" : "Language", line);
	shows(under[1], "title", chinese ? "通用" : "General", line);
	shows(under[0], "title", chinese ? "设置" : "Settings", line);
	row(page, "en", "English", !chinese, line);
	row(page, "zh", "简体中文", chinese, line);
	CHECK(pm_depth() == 2 && pm_settle() == page);
}

/* A tap's row changes under the finger, ahead of any reply */
static void pressed(lv_obj_t *page, const char *code)
{
	lv_obj_t *obj = part(page, code);
	lv_area_t at;
	lv_color_t color;

	if (obj == NULL)
		return;
	lv_obj_get_coords(obj, &at);
	color = lv_obj_get_style_bg_color(obj, LV_PART_MAIN);
	finger(0, (at.x1 + at.x2) / 2, (at.y1 + at.y2) / 2, true);
	CHECK(!lv_color_eq(lv_obj_get_style_bg_color(obj, LV_PART_MAIN), color));
	finger(50, (at.x1 + at.x2) / 2, (at.y1 + at.y2) / 2, false);
	CHECK(lv_color_eq(lv_obj_get_style_bg_color(obj, LV_PART_MAIN), color));
}

/* The page open in English, Settings in front: every way a change can go */
static void languages(lv_obj_t *const under[2], lv_obj_t *page)
{
	const struct apps_system *controller = settings_desc.system;
	struct rtm_event event = { .callback = "language", .user_data = "zh-hans-cn" };
	lv_obj_t *title = part(page, "title"), *zh = part(page, "zh");
	dc_call_t first;

	shown(under, page, false, __LINE__);

	/* Nobody handles the change */
	test_log_watch("settings: language zh not set");
	tap(page, "zh");
	noticed("Couldn't change language", __LINE__);
	CHECK_EQ(test_log_hits, 1);
	shown(under, page, false, __LINE__);

	CHECK_EQ(dc_command_handle(&dc_settings_locale_set, s_ex, on_locale_set, NULL), DC_OK);
	/* The one in use, and one no settings/locale holds */
	tap(page, "en");
	asked(NULL, __LINE__);
	noticed(NULL, __LINE__);
	CHECK_EQ(dc_publish(settings_desc.events, &event, sizeof(event)), DC_OK);
	asked(NULL, __LINE__);
	noticed("Couldn't change language", __LINE__);

	/* Refused */
	test_log_watch("settings: language");
	pressed(page, "zh");
	asked("zh", __LINE__);
	shown(under, page, false, __LINE__);
	reply(DC_EINVAL);
	noticed("Couldn't change language", __LINE__);
	CHECK_EQ(test_log_hits, 1);
	shown(under, page, false, __LINE__);

	/* Made: the page and those under it, the labels they had, in the other language */
	tap(page, "zh");
	asked("zh", __LINE__);
	reply(DC_OK);
	noticed(NULL, __LINE__);
	CHECK(part(page, "title") == title && part(page, "zh") == zh);
	shown(under, page, true, __LINE__);

	/* No reply in time, which comes after all: too late to change what was said */
	tap(page, "en");
	asked("en", __LINE__);
	run_for(REPLY_MS / 2);
	CHECK(lv_obj_find_by_name(lv_layer_top(), "text") == NULL);
	run_for(REPLY_MS / 2);
	noticed("无法更改语言", __LINE__);
	CHECK_EQ(test_log_hits, 2);
	reply(DC_EINVAL);
	noticed(NULL, __LINE__);
	shown(under, page, true, __LINE__);

	/* A tap on the row asked for already asks for nothing more; one on the marked row takes the
	 * change back, and the reply to the first is nobody's */
	tap(page, "en");
	asked("en", __LINE__);
	first = s_set.call;
	tap(page, "en");
	asked(NULL, __LINE__);
	tap(page, "zh");
	asked("zh", __LINE__);
	CHECK_EQ(dc_reply(first, DC_EINVAL, NULL), DC_OK);
	noticed(NULL, __LINE__);
	reply(DC_OK);
	noticed(NULL, __LINE__);
	shown(under, page, true, __LINE__);

	/* Settings leaves the foreground before the reply: nothing is said of it then */
	tap(page, "en");
	asked("en", __LINE__);
	controller->leave();
	CHECK_EQ(subscribers(), 0);
	reply(DC_EINVAL);
	noticed(NULL, __LINE__);
	tap(page, "en");
	asked(NULL, __LINE__);
	CHECK_EQ(controller->enter(), 0);
	dc_exec_run(s_ex);
	dc_reply(s_call, DC_OK, NULL);
	CHECK_EQ(test_log_hits, 2);
	test_log_watch(NULL);

	tap(page, "en");
	asked("en", __LINE__);
	reply(DC_OK);
	shown(under, page, false, __LINE__);
}

static void phone_is(uint8_t state)
{
	const struct dc_phone_link link = { .state = state };

	CHECK_EQ(dc_publish(&dc_phone_link, &link, sizeof(link)), DC_OK);
	run_for(50);
}

/* settings/locale changes by the service itself: a phone's change, or the companion's */
static void locale_is(const char *language, bool automatic)
{
	struct dc_settings_locale now = { .automatic = automatic };

	strncpy(now.language, language, sizeof(now.language) - 1);
	CHECK_EQ(dc_publish(&dc_settings_locale, &now, sizeof(now)), DC_OK);
	run_for(50);
}

/* The page's rows from the top, with the phone's or without, and marked the one mark there is */
static void listed(lv_obj_t *page, bool phone, const char *marked, bool chinese, unsigned int line)
{
	const struct {
		const char *name, *text;
	} rows[] = {
		{ "as_phone", chinese ? "跟随手机" : "Same as Phone" },
		{ "en", "English" },
		{ "zh", "简体中文" },
	};
	lv_obj_t *obj = part(page, rows[0].name), *list = part(page, "list");
	lv_area_t at, top;
	int32_t y;

	if (obj == NULL || list == NULL)
		return;
	if (lv_obj_is_hidden(obj) != !phone) {
		printf("  FAIL %s:%u: the phone's row is %sthere\n", __FILE__, line,
		       phone ? "not " : "");
		test_failures++;
	}
	lv_obj_update_layout(page);
	lv_obj_get_coords(list, &top);
	y = top.y1;
	for (size_t i = phone ? 0 : 1; i < DC_ARRAY_SIZE(rows); i++) {
		row(page, rows[i].name, rows[i].text, strcmp(rows[i].name, marked) == 0, line);
		obj = part(page, rows[i].name);
		if (obj == NULL)
			return;
		lv_obj_get_coords(obj, &at);
		if (at.y1 != y) {
			printf("  FAIL %s:%u: the row %s is at %d, not %d\n", __FILE__, line,
			       rows[i].name, (int)at.y1, (int)y);
			test_failures++;
		}
		y += 94;
	}
	shows(page, "title", chinese ? "语言" : "Language", line);
	CHECK(pm_depth() == 2 && pm_settle() == page);
}

#define FAILED_EN "Couldn't change language"
#define FAILED_ZH "无法更改语言"

/* The page open in English without a phone, Settings in front: the phone comes, and goes at last */
static void with_phone(lv_obj_t *page)
{
	const struct apps_system *controller = settings_desc.system;
	const struct rtm_event event = { .callback = "phoneLanguage" };
	dc_call_t first;

	/* Whose the language is says nothing without a phone, or while nobody knows of one */
	locale_is("en", true);
	listed(page, false, "en", false, __LINE__);
	phone_is(DC_PHONE_NONE);
	listed(page, false, "en", false, __LINE__);
	locale_is("en", false);
	listed(page, false, "en", false, __LINE__);
	phone_is(DC_PHONE_UNAVAILABLE);
	listed(page, false, "en", false, __LINE__);
	/* One mark, wherever the phone is and whatever it sets */
	phone_is(DC_PHONE_AWAY);
	listed(page, true, "en", false, __LINE__);
	locale_is("en", true);
	listed(page, true, "as_phone", false, __LINE__);
	phone_is(DC_PHONE_CONNECTED);
	listed(page, true, "as_phone", false, __LINE__);
	locale_is("zh", true);
	listed(page, true, "as_phone", true, __LINE__);
	locale_is("zh", false);
	listed(page, true, "zh", true, __LINE__);
	locale_is("en", true);
	listed(page, true, "as_phone", false, __LINE__);

	/* It is so already */
	tap(page, "as_phone");
	asked_for(0, NULL, 0, __LINE__);
	/* The language in use, which is the phone's until now: the mark waits for the service */
	pressed(page, "en");
	asked_for(LANGUAGE | AUTOMATIC, "en", 0, __LINE__);
	listed(page, true, "as_phone", false, __LINE__);
	reply(DC_OK);
	listed(page, true, "en", false, __LINE__);
	tap(page, "en");
	asked_for(0, NULL, 0, __LINE__);
	tap(page, "zh");
	asked_for(LANGUAGE | AUTOMATIC, "zh", 0, __LINE__);
	listed(page, true, "en", false, __LINE__);
	reply(DC_OK);
	listed(page, true, "zh", true, __LINE__);
	/* Back to the phone's, and the language stays until the phone sets its own */
	pressed(page, "as_phone");
	asked_for(AUTOMATIC, NULL, 1, __LINE__);
	listed(page, true, "zh", true, __LINE__);
	reply(DC_OK);
	listed(page, true, "as_phone", true, __LINE__);
	noticed(NULL, __LINE__);

	/* Refused, and no reply in time, after which it is changed all the same */
	test_log_watch("settings: language");
	tap(page, "zh");
	asked_for(LANGUAGE | AUTOMATIC, "zh", 0, __LINE__);
	reply(DC_EINVAL);
	noticed(FAILED_ZH, __LINE__);
	CHECK_EQ(test_log_hits, 1);
	listed(page, true, "as_phone", true, __LINE__);
	locale_is("en", false);
	tap(page, "as_phone");
	asked_for(AUTOMATIC, NULL, 1, __LINE__);
	reply(DC_EINVAL);
	noticed(FAILED_EN, __LINE__);
	CHECK_EQ(test_log_hits, 2);
	listed(page, true, "en", false, __LINE__);
	tap(page, "as_phone");
	asked_for(AUTOMATIC, NULL, 1, __LINE__);
	run_for(REPLY_MS);
	noticed(FAILED_EN, __LINE__);
	CHECK_EQ(test_log_hits, 3);
	listed(page, true, "en", false, __LINE__);
	reply(DC_OK);
	noticed(NULL, __LINE__);
	listed(page, true, "as_phone", false, __LINE__);

	/* The newest counts, whichever row it is on, also on the one with the mark; the same row
	 * twice is one change. The reply to one that was given up is nobody's */
	tap(page, "zh");
	asked_for(LANGUAGE | AUTOMATIC, "zh", 0, __LINE__);
	first = s_set.call;
	tap(page, "zh");
	asked_for(0, NULL, 0, __LINE__);
	tap(page, "as_phone");
	asked_for(AUTOMATIC, NULL, 1, __LINE__);
	CHECK_EQ(dc_reply(first, DC_EINVAL, NULL), DC_OK);
	first = s_set.call;
	tap(page, "as_phone");
	asked_for(0, NULL, 0, __LINE__);
	tap(page, "en");
	asked_for(LANGUAGE | AUTOMATIC, "en", 0, __LINE__);
	CHECK_EQ(dc_reply(first, DC_EINVAL, NULL), DC_OK);
	noticed(NULL, __LINE__);
	reply(DC_OK);
	noticed(NULL, __LINE__);
	listed(page, true, "en", false, __LINE__);

	/* Settings leaves the foreground before the reply, and is back */
	tap(page, "as_phone");
	asked_for(AUTOMATIC, NULL, 1, __LINE__);
	controller->leave();
	reply(DC_EINVAL);
	noticed(NULL, __LINE__);
	locale_is("zh", true);
	CHECK_EQ(controller->enter(), 0);
	dc_exec_run(s_ex);
	dc_reply(s_call, DC_OK, NULL);
	run_for(50);
	listed(page, true, "as_phone", true, __LINE__);

	/* The phone is forgotten with the page open: its row goes, and the mark is on the language
	 * in use, whoever's it was. A tap that comes only now asks for nothing, also where it would
	 * change something: that is the companion's without a phone */
	phone_is(DC_PHONE_NONE);
	listed(page, false, "zh", true, __LINE__);
	locale_is("en", true);
	listed(page, false, "en", false, __LINE__);
	phone_is(DC_PHONE_AWAY);
	locale_is("zh", false);
	listed(page, true, "zh", true, __LINE__);
	phone_is(DC_PHONE_NONE);
	listed(page, false, "zh", true, __LINE__);
	CHECK_EQ(dc_publish(settings_desc.events, &event, sizeof(event)), DC_OK);
	asked_for(0, NULL, 0, __LINE__);
	locale_is("en", true);
	listed(page, false, "en", false, __LINE__);
	/* While a change waits too, and that may still fail */
	phone_is(DC_PHONE_AWAY);
	tap(page, "zh");
	asked_for(LANGUAGE | AUTOMATIC, "zh", 0, __LINE__);
	phone_is(DC_PHONE_NONE);
	listed(page, false, "en", false, __LINE__);
	reply(DC_EINVAL);
	noticed(FAILED_EN, __LINE__);
	CHECK_EQ(test_log_hits, 4);
	test_log_watch(NULL);
	/* From now on a language is a language alone */
	tap(page, "zh");
	asked("zh", __LINE__);
	reply(DC_OK);
	listed(page, false, "zh", true, __LINE__);
	tap(page, "en");
	asked("en", __LINE__);
	reply(DC_OK);
	listed(page, false, "en", false, __LINE__);
}

void test_settings(void)
{
	static const struct dc_system_screen on = { .state = DC_SCREEN_ON };
	uint32_t boxes;
	lv_mem_monitor_t before = { 0 }, after = { 0 };
	size_t used[2];
	lv_obj_t *root, *general, *about, *page;
	struct pm_page *base;

	s_ex = dc_exec_create(kick, NULL);
	CHECK(s_ex != NULL);
	if (s_ex == NULL)
		return;
	refresh();

	publish_language("en");
	phone_is(DC_PHONE_NONE);
	publish_name("Test watch");
	publish_device("1.2.3-0123abc", DC_SYSTEM_UNKNOWN);
	publish_storage(DC_STORAGE_UNKNOWN, 0, 0);
	run_for(10);
	base = pm_page_build(&settings_desc, "root");
	CHECK(base != NULL);
	if (base == NULL)
		return;
	pm_page_show(base);
	run_for(50);
	root = pm_page_host(base);
	boxes = lv_obj_get_child_count(lv_obj_get_parent(root));
	general = open_page(root, "general");
	if (general == NULL)
		return;
	CHECK_EQ(subscribers(), 0);

	about = open_page(general, "about");
	if (about != NULL) {
		CHECK_EQ(subscribers(), 3);
		facts(about);
		in_place(root, general, about);
		go_back(general, about, CLOSED "about.xml");
	}

	/* In front from here on, on a screen that is on, as a notice needs it */
	notice_start();
	CHECK_EQ(dc_publish(&dc_system_screen, &on, sizeof(on)), DC_OK);
	CHECK_EQ(settings_desc.system->enter(), 0);
	dc_exec_run(s_ex);
	dc_reply(s_call, DC_OK, NULL);
	CHECK_EQ(subscribers(), 1);
	page = open_page(general, "language");
	if (page != NULL) {
		lv_obj_t *const under[] = { root, general };

		languages(under, page);
		with_phone(page);
		/* The page closes before the reply: Settings, still in front, says it anyway */
		tap(page, "zh");
		asked("zh", __LINE__);
		go_back(general, page, CLOSED "language.xml");
		reply(DC_EINVAL);
		noticed("Couldn't change language", __LINE__);
		shows(general, "title", "General", __LINE__);
	}
	go_back(root, general, CLOSED "general.xml");
	/* Opened and closed twice more, nothing of it is left: no page, no subscription, and
	 * LVGL's memory after the second as before it */
	for (int round = 0; round < 2; round++) {
		run_for(100);
		lv_mem_monitor(&before);
		general = open_page(root, "general");
		about = open_page(general, "about");
		if (about == NULL)
			break;
		go_back(general, about, CLOSED "about.xml");
		page = open_page(general, "language");
		if (page == NULL)
			break;
		go_back(general, page, CLOSED "language.xml");
		go_back(root, general, CLOSED "general.xml");
		run_for(100);
		lv_mem_monitor(&after);
	}
	CHECK_EQ(lv_obj_get_child_count(lv_obj_get_parent(root)), boxes);
	CHECK_EQ(after.used_cnt, before.used_cnt);
	/* The bytes in use: the free ones also change with the number of free blocks, whose
	 * headers they leave out. A block keeps a tail too small to be one of its own, less than
	 * 16 bytes, so where it lies can change its size */
	used[0] = before.total_size - before.free_size;
	used[1] = after.total_size - after.free_size;
	CHECK(used[1] < used[0] + 16 && used[0] < used[1] + 16);
	settings_desc.system->leave();
	CHECK_EQ(subscribers(), 0);
	pm_unwind();
	pm_page_drop(base);
	CHECK(layer_top() == NULL || strcmp(layer_top()->name, "app") != 0);
}
