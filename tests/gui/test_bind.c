// SPDX-License-Identifier: GPL-3.0-only
/*
 * Copyright (c) 2026 Troy Mitchell <me@troy-y.org>
 *
 * gui tests: the data bridge. A page bound to power/battery and phone/music
 * (sys/test/xml/bind.xml) shows what is published, the latest only, and only the topics it binds
 * to are subscribed to while it is there.
 */
#include "harness.h"

#include "bind/bind.h"
#include "gui/gui.h"
#include "loader/loader.h"

#include "datacenter/topics/topics.h"
#include "lvgl.h"

#include <string.h>

static unsigned int s_notified;

static void on_percent(lv_observer_t *o, lv_subject_t *s)
{
	LV_UNUSED(o);
	LV_UNUSED(s);
	s_notified++;
}

static void publish_percent(uint8_t percent)
{
	struct dc_power_battery b = { .percent = percent, .millivolts = 3900 };

	CHECK_EQ(dc_publish(&dc_power_battery, &b, sizeof(b)), DC_OK);
}

static void check_strings(lv_obj_t *page)
{
	struct dc_phone_music m = { 0 };

	strncpy(m.title, "Song", sizeof(m.title) - 1);
	CHECK_EQ(dc_publish(&dc_phone_music, &m, sizeof(m)), DC_OK);
	gui_step();
	CHECK(strcmp(text_of(page, "title"), "Song") == 0);

	/* A value need not hold a terminator: the field is shown whole, and no more */
	memset(m.title, 'x', sizeof(m.title));
	CHECK_EQ(dc_publish(&dc_phone_music, &m, sizeof(m)), DC_OK);
	gui_step();
	CHECK_EQ(strlen(text_of(page, "title")), sizeof(m.title));
}

void test_bind(void)
{
	lv_obj_t *scr = lv_screen_active();
	lv_observer_t *watch;
	lv_obj_t *page;

	/* Nothing is bound yet, so nothing is subscribed to */
	bind_sync();
	CHECK_EQ(subscribers(&dc_power_battery), 0);
	CHECK_EQ(subscribers(&dc_phone_music), 0);

	/* Published before the page is there: it shows at once, before any delivery */
	publish_percent(50);
	CHECK_EQ(test_component("t_bind", "S:test/xml/bind.xml"), 0);
	page = loader_create(scr, "t_bind");
	CHECK(page != NULL);
	if (page == NULL)
		return;
	bind_sync();
	CHECK(strcmp(text_of(page, "pct"), "battery 50%") == 0);
	CHECK_EQ(subscribers(&dc_power_battery), 1);
	CHECK_EQ(subscribers(&dc_phone_music), 1);
	CHECK_EQ(subscribers(&dc_health_hr), 0);
	CHECK_EQ(subscribers(&dc_time_clock), 0);
	/* Once more changes nothing */
	bind_sync();
	CHECK_EQ(subscribers(&dc_power_battery), 1);

	/* Three values before the gui's turn: the subject changes once, to the latest */
	watch = lv_subject_add_observer(loader_subject_find(NULL, "power/battery.percent"),
					on_percent, NULL);
	gui_step();
	s_notified = 0;
	publish_percent(60);
	publish_percent(61);
	publish_percent(62);
	CHECK(strcmp(text_of(page, "pct"), "battery 50%") == 0);
	gui_step();
	CHECK(strcmp(text_of(page, "pct"), "battery 62%") == 0);
	CHECK_EQ(s_notified, 1);
	lv_observer_remove(watch);

	check_strings(page);

	/* The page goes, and with it the subscriptions */
	lv_obj_delete(page);
	bind_sync();
	CHECK_EQ(subscribers(&dc_power_battery), 0);
	CHECK_EQ(subscribers(&dc_phone_music), 0);
	publish_percent(70);
	gui_step();
	loader_component_drop("t_bind");
}
