// SPDX-License-Identifier: GPL-3.0-only
/*
 * Copyright (c) 2026 Troy Mitchell <me@troy-y.org>
 *
 * The companion's tests: the runner. Data center and services start as in the firmware, on an
 * erased /user, then the companion on endpoints in memory. Time is virtual on QEMU, so times are
 * checked as they are meant to be, and every run prints the same.
 */
#include "harness.h"
#include "link.h"
#include "phone.h"

#include "companion/companion.h"
#include "companion/protocol.h"
#include "datacenter/topics/phone.h"
#include "datacenter/topics/topics.h"
#include "resources/path.h"
#include "services/services.h"

#include <zephyr/kernel.h>
#include <zephyr/storage/flash_map.h>

#include <errno.h>
#include <stdlib.h>

#define RUNNER_PRIO  10
#define RUNNER_STACK (16 * 1024)

int test_failures;

/* ---------------------------------------------------------------- commands */

static osal_sem_t s_replied;
static dc_exec_t s_caller;
static int s_status;

static void on_reply(int status, const void *result, void *user)
{
	(void)result;
	(void)user;
	s_status = status;
	osal_sem_post(s_replied);
}

int test_command(const struct dc_topic *c, const void *args, size_t size)
{
	CHECK_EQ(dc_call(c, args, size, s_caller, on_reply, NULL, 12000, NULL), DC_OK);
	CHECK_EQ(osal_sem_wait(s_replied, 13000), OSAL_OK);
	return s_status;
}

/* ---------------------------------------------------------------- the runner */

static void run(const char *name, void (*fn)(void))
{
	int before = test_failures;
	uint32_t t0 = osal_time_ms();

	phone_defaults();
	fn();
	printf("%s - %s (at %u ms, took %u ms)\n", test_failures == before ? "ok" : "not ok", name,
	       (unsigned int)t0, (unsigned int)(osal_time_ms() - t0));
}

static void runner(void *arg)
{
	(void)arg;
	CHECK_EQ(services_wait_ready(2000), 0);

#ifdef CONFIG_JANUS_HEART
	run("heart: measured", test_heart_measured);
	printf("%d failure(s)\n", test_failures);
	exit(test_failures != 0);
#endif
	if (!resource_overrides()) {
		run("settings: languages on /user", test_settings_languages_passed_over);
		printf("%d failure(s)\n", test_failures);
		exit(test_failures != 0);
	}

	/* Before any group that has a phone */
	run("automatic: start", test_automatic_start);
	run("vectors: receive", test_vectors_receive);
	run("vectors: send", test_vectors_send);
	run("vectors: messages", test_vectors_messages);
	run("vectors: odd payloads", test_vectors_odd);
	run("packets: every size", test_packets_sizes);
	/* Before anybody has said which JBM is beside the watch, and before any other phone */
	run("hello: boot manager", test_hello_boot_manager);
	run("hello", test_hello);
	/* Before any group that sets the clock */
	run("history: none", test_history_none);
	run("hello: first", test_hello_first);
	run("hello: bad", test_hello_bad);
	run("hello: late", test_hello_late);
	run("limits", test_limits);
	run("packet: grows", test_packet_grows);
	run("messages: unknown", test_messages_unknown);
	run("messages: many", test_messages_many);
	run("messages: order", test_messages_order);
	run("end: by watch", test_end_by_watch);
	run("end: by phone", test_end_by_phone);
	run("end: anywhere", test_end_anywhere);
	run("end: flood", test_end_flood);
	run("end: quick", test_end_quick);
	run("time", test_time);
	run("time: refused", test_time_refused);
	run("time: denied", test_time_denied);
	run("time: denied late", test_time_denied_late);
	run("automatic: forgotten", test_automatic_forgotten);
	run("battery", test_battery);
	run("locate", test_locate);
	run("today", test_today);
	run("history", test_history);
	run("heart: no sensor", test_heart_none);
	run("settings: languages", test_settings_languages);
	run("settings", test_settings);
	run("settings: refused", test_settings_refused);
	run("language: denied", test_language_denied);
	run("language: forgotten", test_language_forgotten);
	run("language: start", test_language_start);
	run("ring", test_ring);
	run("features: listed", test_features_listed);
	run("features: table", test_features_table);
	run("features: vectors", test_features_vectors);
	run("features: states", test_features_states);
	run("features: gate", test_features_gate);
	run("media: state", test_media_state);
	run("media: command", test_media_command);
	run("media: volume", test_media_volume);
	run("media: follow", test_media_follow);
	run("media: cover", test_media_cover);
	run("media: bad cover", test_media_cover_bad);
	run("media: a user passes a cover", test_media_passes);
	run("media: ends", test_media_ends);
	run("media: nobody looks", test_media_unseen);
	run("media: too long", test_media_too_long);
	run("media: answers for nobody", test_media_answers);
	run("forget", test_forget);
	run("update", test_update);
	run("events: asked", test_events_asked);
	run("events: together", test_events_together);
	run("events: waiting", test_events_waiting);
	run("events: values", test_events_values);
	run("events: locate", test_events_locate);
	run("events: automatic", test_events_automatic);
	run("events: language", test_events_language);
	/* From here on the watch has a heart rate sensor */
	run("heart: history", test_heart_history);
	run("heart: today", test_heart_today);
	run("heart: setting", test_heart_setting);
	run("heart: a phone of version 1", test_heart_old_phone);
	run("lines: start", test_lines_start);
	run("lines", test_lines);
	run("features: sessions", test_features_sessions);
	run("hostile: bytes", test_hostile_bytes);
	run("hostile: messages", test_hostile_messages);
	run("hostile: answers", test_hostile_answers);
	run("hostile: bits", test_hostile_bits);
	run("hostile: silent", test_hostile_silent);
	run("hostile: stuck", test_hostile_stuck);
	run("stack", test_stack);

	printf("%d failure(s)\n", test_failures);
	exit(test_failures != 0);
}

static int erase_user(void)
{
	const struct flash_area *fa;
	int rc;

	if (flash_area_open(PARTITION_ID(user_partition), &fa) != 0)
		return -1;
	rc = flash_area_erase(fa, 0, fa->fa_size);
	flash_area_close(fa);
	return rc;
}

int main(void)
{
	struct dc_phone_link link = { .state = 77 };
	struct dc_phone_features features = { .ring = 77, .media = 77, .update = 77 };
	osal_workq_t caller;

	osal_kernel_init();
	if (erase_user() != 0 || dc_init(dc_topics, dc_topic_count) != DC_OK) {
		printf("cannot start the data center\n");
		return 1;
	}
	caller = osal_workq_create("caller", 4096, 5);
	s_caller = dc_exec_create_workq(caller);
	s_replied = osal_sem_create(0, 1);
	link_init();
	/* An endpoint that does not start leaves the watch without a phone */
	link_janus.start_rc = -EIO;
	CHECK_EQ(companion_start(&companion_janus, &link_janus.endpoint), -EIO);
	CHECK_EQ(dc_read(&dc_phone_link, &link, sizeof(link)), DC_OK);
	CHECK_EQ(link.state, DC_PHONE_UNAVAILABLE);
	CHECK_EQ(dc_read(&dc_phone_features, &features, sizeof(features)), DC_OK);
	CHECK_EQ(features.ring, DC_FEATURE_UNKNOWN);
	CHECK_EQ(features.media, DC_FEATURE_UNKNOWN);
	CHECK_EQ(features.update, 0);
	link_janus.start_rc = 0;
	if (services_start(false) != 0 ||
	    companion_start(&companion_janus, &link_janus.endpoint) != 0 ||
	    osal_thread_create("runner", runner, NULL, RUNNER_STACK, RUNNER_PRIO) == NULL) {
		printf("cannot start\n");
		return 1;
	}
	osal_kernel_start();
	return 1;
}
