// SPDX-License-Identifier: GPL-3.0-only
/*
 * Copyright (c) 2026 Troy Mitchell <me@troy-y.org>
 *
 * Runtime tests: apps' topics and events. An app has only topics named after it, of the right
 * kind, and is subscribed to its event topic from being created until it ends.
 */
#include "harness.h"

#include "runtime/app.h"

#include <string.h>

struct subs_seen {
	const struct dc_topic *t;
	unsigned int n;
};

static void count_subs(const struct dc_topic_info *info, void *user)
{
	struct subs_seen *seen = user;

	if (info->t == seen->t)
		seen->n = info->subscribers;
}

static unsigned int subscribers(const struct dc_topic *t)
{
	struct subs_seen seen = { t, 0 };

	dc_foreach(count_subs, &seen);
	return seen.n;
}

static void app_return(void *arg)
{
	(void)arg;
}

static rtm_app_t make(const char *name, const struct dc_topic *const *topics, size_t ntopics,
		      const struct dc_topic *events)
{
	struct rtm_app_config cfg = {
		.name = name,
		.entry = app_return,
		.topics = topics,
		.ntopics = ntopics,
		.events = events,
	};

	return rtm_app_create(&cfg);
}

static void check_refused(void)
{
	static const struct dc_topic *const others[] = { &t_other };
	static const struct dc_topic *const event[] = { &t_ui };
	static const struct dc_topic *const nested[] = { &t_nested };
	static const struct dc_topic *const none[] = { NULL };
	static const struct dc_topic *const mine[] = { &t_main };

	/* Another app's, an event topic for a state one, a '/' in the short name, a hole */
	CHECK(make("tapp", others, 1, &t_ui) == NULL);
	CHECK(make("tapp", event, 1, &t_ui) == NULL);
	CHECK(make("tapp", nested, 1, &t_ui) == NULL);
	CHECK(make("tapp", none, 1, &t_ui) == NULL);
	CHECK(make("tapp", NULL, 1, &t_ui) == NULL);
	/* A state topic for the event one, another size than struct rtm_event, another app's */
	CHECK(make("tapp", mine, 1, &t_main) == NULL);
	CHECK(make("tapp", mine, 1, &t_raw) == NULL);
	CHECK(make("tapp", mine, 1, &t_other_ui) == NULL);
	/* "tap" is not "tapp" */
	CHECK(make("tap", mine, 1, NULL) == NULL);
	CHECK_EQ(subscribers(&t_ui), 0);
	CHECK_EQ(subscribers(&t_other_ui), 0);
}

void test_app_topics(void)
{
	static const struct dc_topic *const mine[] = { &t_main };
	struct rtm_event ev = { .code = RTM_EVENT_CLICKED };
	rtm_app_t app;
	size_t base;

	rtm_init();
	check_refused();

	/* Created, it is subscribed to its event topic; deleted, no more */
	app = make("tapp", mine, 1, &t_ui);
	CHECK(app != NULL);
	if (app == NULL)
		return;
	CHECK_EQ(subscribers(&t_ui), 1);
	CHECK_EQ(rtm_app_delete(app), RTM_OK);
	CHECK_EQ(subscribers(&t_ui), 0);

	/* No topics and no events is fine */
	app = make("plain", NULL, 0, NULL);
	CHECK(app != NULL);
	if (app != NULL)
		CHECK_EQ(rtm_app_delete(app), RTM_OK);

	/*
	 * Nobody takes the events of an app that never waits for them: the topic's queue keeps
	 * CONFIG_JANUS_APP_EVENT_QUEUE_LEN, and the rest are lost. Once the app ends, nothing is
	 * subscribed to its topic, and what it lost is still known.
	 */
	app = make("tapp", mine, 1, &t_ui);
	CHECK(app != NULL);
	if (app == NULL)
		return;
	strcpy(ev.callback, "tap");
	for (int i = 0; i < CONFIG_JANUS_APP_EVENT_QUEUE_LEN + 3; i++)
		CHECK_EQ(dc_publish(&t_ui, &ev, sizeof(ev)), DC_OK);
	CHECK_EQ(rtm_app_events_dropped(app), 3);
	CHECK_EQ(rtm_app_start(app), RTM_OK);
	CHECK_EQ(rtm_app_wait(app, OSAL_WAIT_FOREVER), RTM_OK);
	CHECK_EQ(subscribers(&t_ui), 0);
	CHECK_EQ(rtm_app_events_dropped(app), 3);
	CHECK_EQ(rtm_app_delete(app), RTM_OK);

	/*
	 * Apps come and go many times, some never started; all they had goes with them, their
	 * executors too. The last thread is reclaimed just after its app has ended.
	 */
	osal_sleep_ms(1);
	base = osal_heap_used();
	for (int i = 0; i < 40; i++) {
		app = make("tapp", mine, 1, &t_ui);
		CHECK(app != NULL);
		if (app == NULL)
			return;
		if (i % 4 == 0) {
			CHECK_EQ(rtm_app_start(app), RTM_OK);
			CHECK_EQ(rtm_app_wait(app, OSAL_WAIT_FOREVER), RTM_OK);
		}
		CHECK_EQ(rtm_app_delete(app), RTM_OK);
	}
	osal_sleep_ms(1);
	CHECK_EQ(osal_heap_used(), base);
	CHECK_EQ(subscribers(&t_ui), 0);
}
