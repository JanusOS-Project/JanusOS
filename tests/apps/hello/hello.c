// SPDX-License-Identifier: GPL-3.0-only
/*
 * Copyright (c) 2026 Troy Mitchell <me@troy-y.org>
 *
 * The hello apps, hello0 to hello3, as the kernel sees them: each its pages, in a directory of its
 * own, its code, and its topics, which the firmware's topic table lists. Each has a home page and
 * a second one; hello3, the sample app for the crown, has its pickers page as well.
 */
#include "hello.h"

#include "apps/apps.h"
#include "runtime/app.h"

#include "datacenter/fields.h"

static const struct dc_field main_fields[] = {
	DC_FIELD(struct hello_main, count, DC_S32),
};

/* App hello<n>: its topics, in kernel memory as all of this file, its pages and itself. The
 * arguments after the glyph are the pages it has besides main and second, each in its own
 * directory as those are */
#define HELLO(n, glyph, ...)                                                                  \
	DC_STATE_DEFINE(hello##n##_topic_main, "hello" #n "/main", struct hello_main,         \
			main_fields);                                                         \
	RTM_APP_EVENTS_DEFINE(hello##n##_topic_ui, "hello" #n);                               \
	static const struct dc_topic *const hello##n##_topics[] = { &hello##n##_topic_main }; \
	static const struct apps_page hello##n##_pages[] = {                                  \
		{ "main", "S:apps/hello" #n "/main.xml" },                                    \
		{ "second", "S:apps/hello" #n "/second.xml" },                                \
		__VA_ARGS__                                                                   \
	};                                                                                    \
	const struct apps_desc hello##n##_desc = {                                            \
		.flags = APP_RESTARTABLE,                                                     \
		.title = "Hello " #n,                                                         \
		.home = "main",                                                               \
		.root_page = "main",                                                          \
		.icon = glyph,                                                                \
		.name = "hello" #n,                                                           \
		.pages = hello##n##_pages,                                                    \
		.npages = DC_ARRAY_SIZE(hello##n##_pages),                                    \
		.entry = hello##n##_run,                                                      \
		.topics = hello##n##_topics,                                                  \
		.ntopics = DC_ARRAY_SIZE(hello##n##_topics),                                  \
		.events = &hello##n##_topic_ui,                                               \
	}

HELLO(0, "wave");
HELLO(1, "music");
HELLO(2, "chat");
HELLO(3, "clock", { "pickers", "S:apps/hello3/pickers.xml" });
