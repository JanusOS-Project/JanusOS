/* SPDX-License-Identifier: GPL-3.0-only */
/*
 * Copyright (c) 2026 Troy Mitchell <me@troy-y.org>
 *
 * What the files of the companion's tests share: the checks, the watch's services, and one function
 * per group.
 */
#ifndef TESTS_COMPANION_HARNESS_H
#define TESTS_COMPANION_HARNESS_H

#include "../common/check.h"
#include "../common/tick.h"

#include "datacenter/datacenter.h"
#include "osal/osal.h"

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

/* Send a command from a thread of the tests' own and wait for its reply: its status */
int test_command(const struct dc_topic *c, const void *args, size_t size);

void test_vectors_receive(void);
void test_vectors_send(void);
void test_vectors_messages(void);
void test_vectors_odd(void);
void test_packets_sizes(void);

void test_hello_boot_manager(void);
void test_hello(void);
void test_hello_first(void);
void test_hello_bad(void);
void test_hello_late(void);
void test_limits(void);
void test_packet_grows(void);
void test_messages_unknown(void);
void test_messages_many(void);
void test_messages_order(void);
void test_end_by_watch(void);
void test_end_by_phone(void);
void test_end_anywhere(void);
void test_end_flood(void);
void test_end_quick(void);
void test_history_none(void);
void test_time(void);
void test_time_refused(void);
void test_automatic_start(void);
void test_automatic_forgotten(void);
void test_time_denied(void);
void test_time_denied_late(void);
void test_battery(void);
void test_locate(void);
void test_today(void);
void test_history(void);
/* In this order: the second makes this a watch with a heart rate sensor */
void test_heart_none(void);
void test_heart_history(void);
void test_heart_today(void);
void test_heart_setting(void);
void test_heart_old_phone(void);
#ifdef CONFIG_JANUS_HEART
void test_heart_measured(void);
#endif
void test_settings_languages(void);
/* Alone in a build that does not read the resources of /user */
void test_settings_languages_passed_over(void);
void test_settings(void);
void test_settings_refused(void);
void test_language_denied(void);
void test_language_forgotten(void);
void test_language_start(void);
void test_ring(void);
void test_features_listed(void);
void test_features_table(void);
void test_features_vectors(void);
void test_features_states(void);
void test_features_gate(void);
void test_media_state(void);
void test_media_command(void);
void test_media_volume(void);
void test_media_follow(void);
void test_media_cover(void);
void test_media_cover_bad(void);
void test_media_passes(void);
void test_media_ends(void);
void test_media_unseen(void);
void test_media_too_long(void);
void test_media_answers(void);
void test_forget(void);
void test_update(void);
void test_events_asked(void);
void test_events_together(void);
void test_events_waiting(void);
void test_events_values(void);
void test_events_locate(void);
void test_events_automatic(void);
void test_events_language(void);
void test_lines_start(void);
void test_lines(void);
void test_features_sessions(void);
void test_hostile_bytes(void);
void test_hostile_messages(void);
void test_hostile_answers(void);
void test_hostile_bits(void);
void test_hostile_silent(void);
void test_hostile_stuck(void);
void test_stack(void);

#endif /* TESTS_COMPANION_HARNESS_H */
