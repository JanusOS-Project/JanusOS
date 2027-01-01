// SPDX-License-Identifier: GPL-3.0-only
/*
 * Copyright (c) 2026 Troy Mitchell <me@troy-y.org>
 *
 * Data center tests use a private topic table and QEMU instruction-count time.
 *
 * Executors come in two flavours here: "manual" ones whose callbacks only run when the test
 * calls dc_exec_run(), the way the GUI drives its own, and ones bound to work queues.
 */
#include "datacenter/datacenter.h"
#include "datacenter/fields.h"
#include "datacenter/topics/topics.h"
#include "osal/osal.h"

#include <stddef.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define RUNNER_PRIO 10
#define HIGH_PRIO   5
#define LOW_PRIO    20
#define STACK_SIZE  (8 * 1024)

static int s_failures;

#define CHECK(cond)                                                              \
	do {                                                                     \
		if (!(cond)) {                                                   \
			printf("  FAIL %s:%d: %s\n", __FILE__, __LINE__, #cond); \
			s_failures++;                                            \
		}                                                                \
	} while (0)

#define CHECK_EQ(a, b)                                                                            \
	do {                                                                                      \
		long long a_ = (long long)(a), b_ = (long long)(b);                               \
		if (a_ != b_) {                                                                   \
			printf("  FAIL %s:%d: %s == %s (%lld != %lld)\n", __FILE__, __LINE__, #a, \
			       #b, a_, b_);                                                       \
			s_failures++;                                                             \
		}                                                                                 \
	} while (0)

/* ---------------------------------------------------------------- test topics */

struct t_val {
	uint32_t a;
	int16_t b;
	uint8_t flag;
	char s[8];
};

static const struct dc_field val_fields[] = {
	DC_FIELD(struct t_val, a, DC_U32),
	DC_FIELD(struct t_val, b, DC_S16),
	DC_FIELD(struct t_val, flag, DC_BOOL),
	DC_FIELD(struct t_val, s, DC_STR),
};

struct t_ev {
	uint16_t n;
};

static const struct dc_field ev_fields[] = {
	DC_FIELD(struct t_ev, n, DC_U16),
};

DC_STATE_DEFINE(t_state, "test/state", struct t_val, val_fields);
DC_STATE_DEFINE(t_state2, "test/state2", struct t_val, val_fields);
DC_EVENT_DEFINE(t_event, "test/event", struct t_ev, 3, ev_fields);
DC_QUERY_DEFINE(t_query, "test/query", sizeof(uint32_t));
DC_QUERY_DEFINE(t_query_nokey, "test/query_nokey", 0);
/* Doubles its argument */
DC_COMMAND_DEFINE(t_cmd, "test/cmd", sizeof(uint32_t), sizeof(uint32_t));
/* Replies after as many milliseconds as its argument says */
DC_COMMAND_DEFINE(t_cmd_slow, "test/cmd_slow", sizeof(uint32_t), 0);
/* Nobody handles it */
DC_COMMAND_DEFINE(t_cmd_none, "test/cmd_none", 0, 0);

struct t_args {
	uint32_t id;
	uint8_t on;
};

static const struct dc_field args_fields[] = {
	DC_FIELD(struct t_args, id, DC_U32),
	DC_FIELD(struct t_args, on, DC_BOOL),
};

/* Arguments described by a field table; nobody handles it either */
DC_COMMAND_DEFINE_FIELDS(t_cmd_fields, "test/cmd_fields", struct t_args, 0, args_fields);

/* Changes the marked fields of test/state; nobody handles it */
DC_SET_DEFINE(t_set, "test/state_set", struct t_val, val_fields);

struct t_val_set {
	uint32_t mask;
	struct t_val v;
};

/* 2 bytes of value, padded to 8 with the mask */
struct t_ev_set {
	uint32_t mask;
	struct t_ev v;
};

static const struct dc_topic *const s_table[] = {
	&t_state, &t_state2,   &t_event,    &t_query,	   &t_query_nokey,
	&t_cmd,	  &t_cmd_slow, &t_cmd_none, &t_cmd_fields, &t_set,
};

/* Topics the table check must reject; never given to dc_init() */
DC_STATE_DEFINE(bad_dup_a, "bad/dup", struct t_val, val_fields);
DC_STATE_DEFINE(bad_dup_b, "bad/dup", struct t_val, val_fields);
DC_EVENT_DEFINE(bad_no_queue, "bad/no_queue", struct t_ev, 0, ev_fields);

static const struct dc_field bad_size_fields[] = {
	{ .name = "a", .type = DC_U16, .offset = 0, .size = 4 },
};
static const struct dc_field bad_offset_fields[] = {
	{ .name = "a", .type = DC_U32, .offset = 2, .size = 4 },
};
static const struct dc_field bad_twice_fields[] = {
	DC_FIELD(struct t_val, a, DC_U32),
	{ .name = "a", .type = DC_U8, .offset = 4, .size = 1 },
};

DC_STATE_DEFINE(bad_size, "bad/size", uint32_t, bad_size_fields);
DC_STATE_DEFINE(bad_offset, "bad/offset", uint32_t, bad_offset_fields);
DC_STATE_DEFINE(bad_twice, "bad/twice", struct t_val, bad_twice_fields);
/* A command's field table gets the same checks as a state's */
DC_COMMAND_DEFINE_FIELDS(bad_cmd_offset, "bad/cmd_offset", uint32_t, 0, bad_offset_fields);
DC_COMMAND_DEFINE_FIELDS(bad_cmd_twice, "bad/cmd_twice", struct t_val, 0, bad_twice_fields);

/*
 * A set command's offsets are into the value after the mask: this field fits the 8 bytes of
 * arguments, but not the 4 bytes of value
 */
static const struct dc_field past_value_fields[] = {
	{ .name = "a", .type = DC_U32, .offset = 4, .size = 4 },
};

DC_SET_DEFINE(bad_set_past, "bad/set_past", uint32_t, past_value_fields);

/* One field per byte: 32 fit the mask, 33 do not */
struct t_wide {
	uint8_t b[36];
};

#define WIDE(i) { .name = #i, .type = DC_U8, .offset = (i), .size = 1 }
static const struct dc_field wide32_fields[] = {
	WIDE(0),  WIDE(1),  WIDE(2),  WIDE(3),	WIDE(4),  WIDE(5),  WIDE(6),  WIDE(7),
	WIDE(8),  WIDE(9),  WIDE(10), WIDE(11), WIDE(12), WIDE(13), WIDE(14), WIDE(15),
	WIDE(16), WIDE(17), WIDE(18), WIDE(19), WIDE(20), WIDE(21), WIDE(22), WIDE(23),
	WIDE(24), WIDE(25), WIDE(26), WIDE(27), WIDE(28), WIDE(29), WIDE(30), WIDE(31),
};
static const struct dc_field wide33_fields[] = {
	WIDE(0),  WIDE(1),  WIDE(2),  WIDE(3),	WIDE(4),  WIDE(5),  WIDE(6),  WIDE(7),	WIDE(8),
	WIDE(9),  WIDE(10), WIDE(11), WIDE(12), WIDE(13), WIDE(14), WIDE(15), WIDE(16), WIDE(17),
	WIDE(18), WIDE(19), WIDE(20), WIDE(21), WIDE(22), WIDE(23), WIDE(24), WIDE(25), WIDE(26),
	WIDE(27), WIDE(28), WIDE(29), WIDE(30), WIDE(31), WIDE(32),
};

DC_SET_DEFINE(t_set_wide32, "test/wide32_set", struct t_wide, wide32_fields);
DC_SET_DEFINE(bad_set_wide33, "bad/wide33_set", struct t_wide, wide33_fields);

static struct dc_topic_rt *bad_nofields_rt;
static const struct dc_topic bad_nofields = {
	.name = "bad/nofields", .kind = DC_STATE, .size = 4, .rt = &bad_nofields_rt
};
static const struct dc_topic bad_by_hand = { .name = "bad/by_hand", .kind = DC_QUERY };

/* ---------------------------------------------------------------- helpers */

/* An executor the test drives itself with dc_exec_run(); kicks are only counted */
struct manual {
	dc_exec_t ex;
	int kicks;
};

static void manual_kick(void *user)
{
	((struct manual *)user)->kicks++;
}

static void manual_init(struct manual *m)
{
	m->kicks = 0;
	m->ex = dc_exec_create(manual_kick, m);
	CHECK(m->ex != NULL);
}

static void find_current(const char *name, bool is_current, void *user)
{
	if (is_current)
		*(const char **)user = name;
}

/* Name of the thread we are on, for checking where callbacks run */
static const char *current_thread(void)
{
	const char *name = NULL;

	osal_thread_foreach(find_current, &name);
	return name;
}

static osal_workq_t s_low_q, s_high_q;
static dc_exec_t s_low, s_high;

/* A subscriber that remembers what it saw */
struct rec {
	int calls;
	struct t_val last;
	const char *thread;
	uint16_t events[16];
	int nev;
	char tag;
	dc_sub_t self;
	bool unsubscribe_self;
};

/* Tags of the subscribers in the order they were called, to see them take turns */
static char s_log[32];
static int s_log_len;

static void on_value(const struct dc_topic *t, const void *data, void *user)
{
	struct rec *r = user;

	CHECK(t == &t_state || t == &t_state2);
	r->calls++;
	memcpy(&r->last, data, sizeof(r->last));
	r->thread = current_thread();
}

static void on_event(const struct dc_topic *t, const void *data, void *user)
{
	const struct t_ev *ev = data;
	struct rec *r = user;

	CHECK(t == &t_event);
	r->calls++;
	if (r->nev < 16)
		r->events[r->nev++] = ev->n;
	if (r->tag && s_log_len < (int)sizeof(s_log) - 1)
		s_log[s_log_len++] = r->tag;
	if (r->unsubscribe_self)
		dc_unsubscribe(r->self);
}

static void publish_val(const struct dc_topic *t, uint32_t a)
{
	struct t_val v = { .a = a };

	CHECK_EQ(dc_publish(t, &v, sizeof(v)), DC_OK);
}

static void publish_ev(uint16_t n)
{
	struct t_ev ev = { .n = n };

	CHECK_EQ(dc_publish(&t_event, &ev, sizeof(ev)), DC_OK);
}

/* ---------------------------------------------------------------- setup */

static void kick_nothing(void *user)
{
	(void)user;
}

static void test_before_init(void)
{
	struct t_val v = { 0 };

	CHECK(dc_exec_create(kick_nothing, NULL) == NULL);
	CHECK(dc_topic_find("test/state") == NULL);
	CHECK_EQ(dc_publish(&t_state, &v, sizeof(v)), DC_EINVAL);
}

static void test_table(void)
{
	const struct dc_topic *dup[] = { &bad_dup_a, &bad_dup_b };
	const struct dc_topic *one[1];
	const struct dc_topic *with_null[] = { &t_state, NULL };

	CHECK_EQ(dc_table_check(dup, 2), DC_EINVAL);
	CHECK_EQ(dc_table_check(with_null, 2), DC_EINVAL);
	CHECK_EQ(dc_table_check(NULL, 0), DC_EINVAL);
	one[0] = &bad_no_queue;
	CHECK_EQ(dc_table_check(one, 1), DC_EINVAL);
	one[0] = &bad_size;
	CHECK_EQ(dc_table_check(one, 1), DC_EINVAL);
	one[0] = &bad_offset;
	CHECK_EQ(dc_table_check(one, 1), DC_EINVAL);
	one[0] = &bad_twice;
	CHECK_EQ(dc_table_check(one, 1), DC_EINVAL);
	one[0] = &bad_nofields;
	CHECK_EQ(dc_table_check(one, 1), DC_EINVAL);
	one[0] = &bad_by_hand;
	CHECK_EQ(dc_table_check(one, 1), DC_EINVAL);
	one[0] = &bad_cmd_offset;
	CHECK_EQ(dc_table_check(one, 1), DC_EINVAL);
	one[0] = &bad_cmd_twice;
	CHECK_EQ(dc_table_check(one, 1), DC_EINVAL);
	one[0] = &bad_set_past;
	CHECK_EQ(dc_table_check(one, 1), DC_EINVAL);
	one[0] = &bad_set_wide33;
	CHECK_EQ(dc_table_check(one, 1), DC_EINVAL);
	one[0] = &t_set_wide32;
	CHECK_EQ(dc_table_check(one, 1), DC_OK);

	/* A set command takes the mask and then a whole value, and describes it with its fields */
	CHECK_EQ(t_set.size, sizeof(uint32_t) + sizeof(struct t_val));
	CHECK_EQ(t_set.size, sizeof(struct t_val_set));
	CHECK_EQ(DC_SET_ARGS_SIZE(struct t_ev), sizeof(struct t_ev_set));
	CHECK(t_set.masked && t_set.fields == val_fields && t_set.nfields == 4);
	CHECK(!t_cmd_fields.masked && !t_cmd.masked);

	/* The test's own table must pass, and so must the system's */
	CHECK_EQ(dc_table_check(s_table, DC_ARRAY_SIZE(s_table)), DC_OK);
	CHECK_EQ(dc_table_check(dc_topics, dc_topic_count), DC_OK);

	CHECK_EQ(dc_init(s_table, DC_ARRAY_SIZE(s_table)), DC_OK);
	CHECK_EQ(dc_init(s_table, DC_ARRAY_SIZE(s_table)), DC_EINVAL);

	CHECK(dc_exec_create(NULL, NULL) == NULL);
	CHECK(dc_exec_create_workq(NULL) == NULL);
	s_low_q = osal_workq_create("dc_low", STACK_SIZE, LOW_PRIO);
	s_high_q = osal_workq_create("dc_high", STACK_SIZE, HIGH_PRIO);
	s_low = dc_exec_create_workq(s_low_q);
	s_high = dc_exec_create_workq(s_high_q);
	CHECK(s_low != NULL && s_high != NULL);
}

static void test_lookup(void)
{
	for (size_t i = 0; i < DC_ARRAY_SIZE(s_table); i++)
		CHECK(dc_topic_find(s_table[i]->name) == s_table[i]);
	CHECK(dc_topic_find("test/nope") == NULL);
	CHECK(dc_topic_find("test") == NULL);
	CHECK(dc_topic_find(NULL) == NULL);
	/* Only the table given to dc_init() is known */
	CHECK(dc_topic_find("health/hr") == NULL);
}

/* ---------------------------------------------------------------- state */

static void test_state(void)
{
	struct t_val v = { .a = 7, .b = -3, .flag = 1, .s = "hi" }, out;
	struct t_ev ev = { 0 };

	CHECK_EQ(dc_read(&t_state, &out, sizeof(out)), DC_ENODATA);
	CHECK(!dc_has_value(&t_state) && !dc_has_value(NULL));
	CHECK_EQ(dc_read(&t_state, &out, sizeof(out) - 1), DC_EINVAL);
	CHECK_EQ(dc_read(&t_event, &ev, sizeof(ev)), DC_EINVAL);
	CHECK_EQ(dc_read(NULL, &out, sizeof(out)), DC_EINVAL);
	CHECK_EQ(dc_publish(&t_state, &v, sizeof(v) + 1), DC_EINVAL);
	CHECK_EQ(dc_publish(&t_state, NULL, sizeof(v)), DC_EINVAL);
	CHECK_EQ(dc_publish(&t_query, &v, sizeof(uint32_t)), DC_EINVAL);
	CHECK_EQ(dc_publish(&t_cmd, &v, sizeof(uint32_t)), DC_EINVAL);

	CHECK_EQ(dc_publish(&t_state, &v, sizeof(v)), DC_OK);
	CHECK(dc_has_value(&t_state));
	/* Of states alone, of the table */
	CHECK_EQ(dc_publish(&t_event, &ev, sizeof(ev)), DC_OK);
	CHECK(!dc_has_value(&t_event) && !dc_has_value(&t_query) && !dc_has_value(&dc_health_hr));
	memset(&out, 0, sizeof(out));
	CHECK_EQ(dc_read(&t_state, &out, sizeof(out)), DC_OK);
	CHECK(memcmp(&out, &v, sizeof(v)) == 0);

	/* The data center keeps its own copy */
	v.a = 8;
	CHECK_EQ(dc_read(&t_state, &out, sizeof(out)), DC_OK);
	CHECK_EQ(out.a, 7);
}

static void test_state_subscribe(void)
{
	struct rec r1 = { 0 }, r2 = { 0 }, r3 = { 0 };
	struct manual m, m2;
	dc_sub_t s1, s2, s3;

	manual_init(&m);
	manual_init(&m2);
	CHECK(dc_subscribe(&t_state2, NULL, on_value, &r1) == NULL);
	CHECK(dc_subscribe(&t_state2, m.ex, NULL, &r1) == NULL);
	CHECK(dc_subscribe(&t_query, m.ex, on_value, &r1) == NULL);

	/* No value yet: nothing to deliver */
	s1 = dc_subscribe(&t_state2, m.ex, on_value, &r1);
	CHECK(s1 != NULL);
	CHECK_EQ(m.kicks, 0);
	CHECK_EQ(dc_sub_dropped(s1), 0);

	/* Values published before the subscriber runs coalesce into the newest, one kick */
	publish_val(&t_state2, 1);
	CHECK_EQ(m.kicks, 1);
	publish_val(&t_state2, 2);
	publish_val(&t_state2, 3);
	CHECK_EQ(m.kicks, 1);
	CHECK_EQ(r1.calls, 0);
	dc_exec_run(m.ex);
	CHECK_EQ(r1.calls, 1);
	CHECK_EQ(r1.last.a, 3);
	CHECK(r1.thread != NULL && strcmp(r1.thread, "runner") == 0);
	dc_exec_run(m.ex);
	CHECK_EQ(r1.calls, 1);

	publish_val(&t_state2, 4);
	CHECK_EQ(m.kicks, 2);
	dc_exec_run(m.ex);
	CHECK_EQ(r1.calls, 2);
	CHECK_EQ(r1.last.a, 4);

	/* A new subscriber gets the current value at once; the old one is not disturbed */
	s2 = dc_subscribe(&t_state2, m.ex, on_value, &r2);
	CHECK_EQ(m.kicks, 3);
	dc_exec_run(m.ex);
	CHECK_EQ(r2.calls, 1);
	CHECK_EQ(r2.last.a, 4);
	CHECK_EQ(r1.calls, 2);

	/* Subscribers on different executors each get the value */
	s3 = dc_subscribe(&t_state2, m2.ex, on_value, &r3);
	dc_exec_run(m2.ex);
	CHECK_EQ(r3.calls, 1);
	publish_val(&t_state2, 5);
	dc_exec_run(m.ex);
	dc_exec_run(m2.ex);
	CHECK_EQ(r1.last.a, 5);
	CHECK_EQ(r2.last.a, 5);
	CHECK_EQ(r3.last.a, 5);

	/* Unsubscribing drops a pending delivery */
	publish_val(&t_state2, 6);
	dc_unsubscribe(s1);
	dc_exec_run(m.ex);
	CHECK_EQ(r1.calls, 3);
	CHECK_EQ(r2.last.a, 6);

	dc_unsubscribe(s2);
	dc_unsubscribe(s3);
	dc_unsubscribe(NULL);
}

static void test_state_workq(void)
{
	struct rec hi = { 0 }, lo = { 0 };
	dc_sub_t sh, sl;

	/* The value from test_state is delivered on subscribing */
	sh = dc_subscribe(&t_state, s_high, on_value, &hi);
	CHECK_EQ(hi.calls, 1);
	CHECK(hi.thread != NULL && strcmp(hi.thread, "dc_high") == 0);

	/* A higher priority executor runs the callback before publish returns */
	publish_val(&t_state, 10);
	CHECK_EQ(hi.calls, 2);
	CHECK_EQ(hi.last.a, 10);

	/* A lower priority one when the publisher blocks */
	sl = dc_subscribe(&t_state, s_low, on_value, &lo);
	publish_val(&t_state, 11);
	CHECK_EQ(lo.calls, 0);
	osal_sleep_ms(1);
	CHECK_EQ(lo.calls, 1);
	CHECK_EQ(lo.last.a, 11);
	CHECK(lo.thread != NULL && strcmp(lo.thread, "dc_low") == 0);

	dc_unsubscribe(sh);
	dc_unsubscribe(sl);
}

/* ---------------------------------------------------------------- events */

static void test_events(void)
{
	struct rec a = { .tag = 'a' }, b = { .tag = 'b' }, late = { 0 }, once = { 0 };
	struct manual m;
	dc_sub_t sa, sb, sl, so;

	manual_init(&m);
	sa = dc_subscribe(&t_event, m.ex, on_event, &a);
	CHECK(sa != NULL);
	CHECK_EQ(m.kicks, 0);

	/* Every event, in order */
	publish_ev(1);
	publish_ev(2);
	CHECK_EQ(m.kicks, 1);
	dc_exec_run(m.ex);
	CHECK_EQ(a.nev, 2);
	CHECK(a.events[0] == 1 && a.events[1] == 2);

	/* A full queue drops the oldest */
	for (uint16_t n = 3; n <= 7; n++)
		publish_ev(n);
	dc_exec_run(m.ex);
	CHECK_EQ(a.nev, 5);
	CHECK(a.events[2] == 5 && a.events[3] == 6 && a.events[4] == 7);
	CHECK_EQ(dc_sub_dropped(sa), 2);

	/* A late subscriber sees no old events */
	sl = dc_subscribe(&t_event, m.ex, on_event, &late);
	dc_exec_run(m.ex);
	CHECK_EQ(late.calls, 0);
	dc_unsubscribe(sl);

	/* Two subscribers on one executor take turns */
	sb = dc_subscribe(&t_event, m.ex, on_event, &b);
	s_log_len = 0;
	publish_ev(8);
	publish_ev(9);
	dc_exec_run(m.ex);
	s_log[s_log_len] = '\0';
	CHECK(strcmp(s_log, "abab") == 0);
	CHECK_EQ(b.nev, 2);

	/* A callback may end its own subscription; the rest of its queue is dropped */
	dc_unsubscribe(sa);
	dc_unsubscribe(sb);
	so = dc_subscribe(&t_event, m.ex, on_event, &once);
	once.self = so;
	once.unsubscribe_self = true;
	publish_ev(10);
	publish_ev(11);
	dc_exec_run(m.ex);
	CHECK_EQ(once.calls, 1);
	CHECK_EQ(once.events[0], 10);
}

/* ---------------------------------------------------------------- queries */

static int item_provider(const void *key, void *buf, size_t size, size_t *len, void *user)
{
	uint32_t id;
	int n;

	(void)user;
	memcpy(&id, key, sizeof(id));
	if (id == 0)
		return DC_ENODATA;
	n = snprintf(buf, size, "item %u", (unsigned int)id);
	/* The full length even when cut short, which dc_query() must cap */
	*len = (size_t)n + 1;
	return DC_OK;
}

static int nokey_provider(const void *key, void *buf, size_t size, size_t *len, void *user)
{
	CHECK(key == NULL);
	CHECK(user == &s_failures);
	if (size < 2)
		return DC_EINVAL;
	memcpy(buf, "k", 2);
	*len = 2;
	return DC_OK;
}

static void test_query(void)
{
	uint32_t id = 5;
	char buf[16];
	size_t len = 99;

	CHECK_EQ(dc_query(&t_query, &id, sizeof(id), buf, sizeof(buf), &len), DC_ENOENT);
	CHECK_EQ(len, 0);
	CHECK_EQ(dc_query_provide(&t_query, NULL, NULL), DC_EINVAL);
	CHECK_EQ(dc_query_provide(&t_state, item_provider, NULL), DC_EINVAL);
	CHECK_EQ(dc_query_provide(&t_query, item_provider, NULL), DC_OK);
	CHECK_EQ(dc_query_provide(&t_query, item_provider, NULL), DC_EBUSY);
	CHECK_EQ(dc_query_provide(&t_query_nokey, nokey_provider, &s_failures), DC_OK);

	CHECK_EQ(dc_query(&t_query, &id, 2, buf, sizeof(buf), &len), DC_EINVAL);
	CHECK_EQ(dc_query(&t_query, NULL, sizeof(id), buf, sizeof(buf), &len), DC_EINVAL);
	CHECK_EQ(dc_query(&t_state, &id, sizeof(id), buf, sizeof(buf), &len), DC_EINVAL);

	CHECK_EQ(dc_query(&t_query, &id, sizeof(id), buf, sizeof(buf), &len), DC_OK);
	CHECK(strcmp(buf, "item 5") == 0);
	CHECK_EQ(len, 7);
	/* A provider's error comes back as it is */
	id = 0;
	CHECK_EQ(dc_query(&t_query, &id, sizeof(id), buf, sizeof(buf), &len), DC_ENODATA);
	CHECK_EQ(len, 0);
	/* len never exceeds the buffer, even if the provider claims more */
	id = 123456;
	CHECK_EQ(dc_query(&t_query, &id, sizeof(id), buf, 4, &len), DC_OK);
	CHECK_EQ(len, 4);

	CHECK_EQ(dc_query(&t_query_nokey, NULL, 0, buf, sizeof(buf), NULL), DC_OK);
	CHECK(strcmp(buf, "k") == 0);
}

/* ---------------------------------------------------------------- commands */

struct done_rec {
	int calls;
	int status;
	uint32_t result;
	bool had_result;
	uint32_t at;
};

static void on_done(int status, const void *result, void *user)
{
	struct done_rec *d = user;

	d->calls++;
	d->status = status;
	d->had_result = result != NULL;
	if (result != NULL)
		memcpy(&d->result, result, sizeof(d->result));
	d->at = osal_time_ms();
}

static int s_handled;
static const char *s_handler_thread;
static int s_null_result_rc;

static void double_handler(dc_call_t call, const void *args, void *user)
{
	uint32_t v;

	(void)user;
	s_handled++;
	s_handler_thread = current_thread();
	memcpy(&v, args, sizeof(v));
	if (v == 0) {
		dc_reply(call, DC_ENODATA, NULL);
		return;
	}
	/* Must be refused, and not count as the reply: DC_OK needs a result for this command */
	s_null_result_rc = dc_reply(call, DC_OK, NULL);
	v *= 2;
	CHECK_EQ(dc_reply(call, DC_OK, &v), DC_OK);
}

/* The slow handler answers from a work item, after the delay its argument asks for */
struct slow {
	osal_work_t work;
	dc_call_t call;
	int replies;
};

static struct slow s_slow;

static void slow_reply(void *arg)
{
	struct slow *sl = arg;

	sl->replies++;
	CHECK_EQ(dc_reply(sl->call, DC_OK, NULL), DC_OK);
}

static void slow_handler(dc_call_t call, const void *args, void *user)
{
	struct slow *sl = user;
	uint32_t delay;

	memcpy(&delay, args, sizeof(delay));
	sl->call = call;
	osal_work_schedule(sl->work, delay);
}

static void test_command(void)
{
	struct done_rec d = { 0 };
	struct manual m;
	dc_call_t call;
	uint32_t arg;
	uint32_t t0;

	manual_init(&m);
	s_slow.work = osal_work_create(s_low_q, slow_reply, &s_slow);

	CHECK_EQ(dc_call(&t_cmd_none, NULL, 0, m.ex, on_done, &d, DC_NO_TIMEOUT, NULL), DC_ENOENT);
	CHECK_EQ(dc_command_handle(&t_cmd, s_low, NULL, NULL), DC_EINVAL);
	CHECK_EQ(dc_command_handle(&t_query, s_low, double_handler, NULL), DC_EINVAL);
	CHECK_EQ(dc_command_handle(&t_cmd, s_low, double_handler, NULL), DC_OK);
	CHECK_EQ(dc_command_handle(&t_cmd, s_low, double_handler, NULL), DC_EBUSY);
	CHECK_EQ(dc_command_handle(&t_cmd_slow, s_low, slow_handler, &s_slow), DC_OK);

	arg = 21;
	CHECK_EQ(dc_call(&t_cmd, &arg, 2, m.ex, on_done, &d, 100, NULL), DC_EINVAL);
	CHECK_EQ(dc_call(&t_cmd, NULL, sizeof(arg), m.ex, on_done, &d, 100, NULL), DC_EINVAL);
	CHECK_EQ(dc_call(&t_cmd, &arg, sizeof(arg), NULL, on_done, &d, 100, NULL), DC_EINVAL);
	CHECK_EQ(dc_call(&t_cmd, &arg, sizeof(arg), m.ex, on_done, &d, 0, NULL), DC_EINVAL);
	CHECK_EQ(dc_call(&t_state, &arg, sizeof(arg), m.ex, on_done, &d, 100, NULL), DC_EINVAL);

	/* The handler runs on its executor with a copy of the arguments; done on the caller's */
	CHECK_EQ(dc_call(&t_cmd, &arg, sizeof(arg), m.ex, on_done, &d, 100, NULL), DC_OK);
	arg = 1000;
	CHECK_EQ(s_handled, 0);
	osal_sleep_ms(1);
	CHECK_EQ(s_handled, 1);
	CHECK(s_handler_thread != NULL && strcmp(s_handler_thread, "dc_low") == 0);
	CHECK_EQ(s_null_result_rc, DC_EINVAL);
	CHECK_EQ(m.kicks, 1);
	CHECK_EQ(d.calls, 0);
	dc_exec_run(m.ex);
	CHECK_EQ(d.calls, 1);
	CHECK_EQ(d.status, DC_OK);
	CHECK(d.had_result);
	CHECK_EQ(d.result, 42);

	/* An error from the handler, with no result */
	d = (struct done_rec){ 0 };
	arg = 0;
	CHECK_EQ(dc_call(&t_cmd, &arg, sizeof(arg), m.ex, on_done, &d, 100, NULL), DC_OK);
	osal_sleep_ms(1);
	dc_exec_run(m.ex);
	CHECK_EQ(d.calls, 1);
	CHECK_EQ(d.status, DC_ENODATA);
	CHECK(!d.had_result);

	/* Nobody waiting for the outcome */
	arg = 3;
	CHECK_EQ(dc_call(&t_cmd, &arg, sizeof(arg), NULL, NULL, NULL, DC_NO_TIMEOUT, NULL), DC_OK);
	osal_sleep_ms(1);
	CHECK_EQ(s_handled, 3);

	/* A reply in time wins, and no timeout follows */
	d = (struct done_rec){ 0 };
	arg = 10;
	t0 = osal_time_ms();
	CHECK_EQ(dc_call(&t_cmd_slow, &arg, sizeof(arg), s_high, on_done, &d, 30, NULL), DC_OK);
	osal_sleep_ms(50);
	CHECK_EQ(d.calls, 1);
	CHECK_EQ(d.status, DC_OK);
	CHECK(!d.had_result);
	CHECK_EQ(d.at - t0, 10);

	/* A timeout comes on time; the late reply is dropped */
	d = (struct done_rec){ 0 };
	arg = 50;
	t0 = osal_time_ms();
	CHECK_EQ(dc_call(&t_cmd_slow, &arg, sizeof(arg), s_high, on_done, &d, 20, NULL), DC_OK);
	osal_sleep_ms(100);
	CHECK_EQ(d.calls, 1);
	CHECK_EQ(d.status, DC_ETIMEOUT);
	CHECK_EQ(d.at - t0, 20);
	/* The late reply was still made: the slow handler's second so far */
	CHECK_EQ(s_slow.replies, 2);

	/* Without a timeout the caller waits as long as it takes */
	d = (struct done_rec){ 0 };
	arg = 200;
	t0 = osal_time_ms();
	CHECK_EQ(dc_call(&t_cmd_slow, &arg, sizeof(arg), s_high, on_done, &d, DC_NO_TIMEOUT, NULL),
		 DC_OK);
	osal_sleep_ms(300);
	CHECK_EQ(d.calls, 1);
	CHECK_EQ(d.status, DC_OK);
	CHECK_EQ(d.at - t0, 200);

	/* Cancelled before the reply: done never runs, the handler still does its job */
	d = (struct done_rec){ 0 };
	m.kicks = 0;
	arg = 10;
	CHECK_EQ(dc_call(&t_cmd_slow, &arg, sizeof(arg), m.ex, on_done, &d, 30, &call), DC_OK);
	dc_call_cancel(call);
	osal_sleep_ms(50);
	dc_exec_run(m.ex);
	CHECK_EQ(d.calls, 0);
	/* Its fourth reply, after the one without a timeout */
	CHECK_EQ(s_slow.replies, 4);
	CHECK_EQ(m.kicks, 0);

	/* Cancelled with the outcome already queued */
	arg = 4;
	CHECK_EQ(dc_call(&t_cmd, &arg, sizeof(arg), m.ex, on_done, &d, 30, &call), DC_OK);
	osal_sleep_ms(1);
	CHECK_EQ(m.kicks, 1);
	dc_call_cancel(call);
	dc_exec_run(m.ex);
	CHECK_EQ(d.calls, 0);
	/* Past the 30 ms timeout, which the reply stopped, so it cannot bring done back */
	osal_sleep_ms(50);
	dc_exec_run(m.ex);
	CHECK_EQ(d.calls, 0);

	CHECK_EQ(dc_reply(NULL, DC_OK, NULL), DC_EINVAL);
	dc_call_cancel(NULL);
}

/* ---------------------------------------------------------------- fields */

/* ---------------------------------------------------------------- deleting executors */

/* A subscriber that, on its own executor's thread, leaves and tries to delete the executor */
struct self_delete {
	dc_sub_t sub;
	dc_exec_t ex;
	int rc;
};

static void on_value_delete(const struct dc_topic *t, const void *data, void *user)
{
	struct self_delete *sd = user;

	(void)t;
	(void)data;
	dc_unsubscribe(sd->sub);
	sd->rc = dc_exec_delete(sd->ex);
}

/* What the deleter thread tries while the runner is still kicking the executor */
static osal_sem_t s_kicked;
static dc_exec_t s_kicked_ex;
static dc_sub_t s_kicked_sub;
static int s_kicked_rc;

static void post_kick(void *user)
{
	osal_sem_post(user);
}

/* Above the runner: runs inside the runner's kick, as soon as it posts */
static void deleter(void *arg)
{
	(void)arg;
	osal_sem_wait(s_kicked, OSAL_WAIT_FOREVER);
	dc_unsubscribe(s_kicked_sub);
	s_kicked_rc = dc_exec_delete(s_kicked_ex);
}

/*
 * Two kicks of one executor at once: the first, from the holder thread, stays in its kick until
 * s_held is posted, while the test thread's kick comes and goes
 */
static osal_sem_t s_held;
static uint32_t s_held_kicks;

static void hold_kick(void *user)
{
	(void)user;
	if (s_held_kicks++ == 0)
		osal_sem_wait(s_held, OSAL_WAIT_FOREVER);
}

/* Above the test thread: runs as soon as it is made, until its kick waits on s_held */
static void holder(void *arg)
{
	(void)arg;
	publish_ev(4);
}

static void test_exec_delete(void)
{
	struct self_delete sd = { 0 };
	struct done_rec d = { 0 };
	struct rec r = { 0 };
	struct manual m;
	dc_exec_t ex;
	size_t base;
	uint32_t arg;
	dc_sub_t sub;

	CHECK_EQ(dc_exec_delete(NULL), DC_EINVAL);
	/* It handles a command, and handlers are never removed */
	CHECK_EQ(dc_exec_delete(s_low), DC_EBUSY);

	/* In use while subscribed to, even with nothing pending; then all of it goes */
	base = osal_heap_used();
	manual_init(&m);
	sub = dc_subscribe(&t_event, m.ex, on_event, &r);
	CHECK(sub != NULL);
	CHECK_EQ(dc_exec_delete(m.ex), DC_EBUSY);
	/* A callback is pending: unsubscribing takes it off the queue */
	publish_ev(1);
	dc_unsubscribe(sub);
	CHECK_EQ(dc_exec_delete(m.ex), DC_OK);
	CHECK_EQ(osal_heap_used(), base);
	CHECK_EQ(r.calls, 0);

	/* In use while a completion is to run on it, until it has */
	base = osal_heap_used();
	manual_init(&m);
	/* Not t_cmd, whose calls test_foreach counts */
	arg = 1;
	CHECK_EQ(dc_call(&t_cmd_slow, &arg, sizeof(arg), m.ex, on_done, &d, DC_NO_TIMEOUT, NULL),
		 DC_OK);
	CHECK_EQ(dc_exec_delete(m.ex), DC_EBUSY);
	/* Replied: the completion is queued on m.ex, and still to run */
	osal_sleep_ms(5);
	CHECK_EQ(dc_exec_delete(m.ex), DC_EBUSY);
	dc_exec_run(m.ex);
	CHECK_EQ(d.calls, 1);
	CHECK_EQ(dc_exec_delete(m.ex), DC_OK);
	CHECK_EQ(osal_heap_used(), base);

	/* Or until the call is cancelled */
	base = osal_heap_used();
	manual_init(&m);
	{
		dc_call_t call;

		arg = 5;
		CHECK_EQ(dc_call(&t_cmd_slow, &arg, sizeof(arg), m.ex, on_done, &d, DC_NO_TIMEOUT,
				 &call),
			 DC_OK);
		CHECK_EQ(dc_exec_delete(m.ex), DC_EBUSY);
		dc_call_cancel(call);
	}
	CHECK_EQ(dc_exec_delete(m.ex), DC_OK);
	/* The handler still holds the call until it replies */
	osal_sleep_ms(10);
	CHECK_EQ(osal_heap_used(), base);

	/* Not from its own callback, which is running on it */
	manual_init(&m);
	sd.ex = m.ex;
	sd.rc = DC_OK;
	sd.sub = dc_subscribe(&t_state, m.ex, on_value_delete, &sd);
	CHECK(sd.sub != NULL);
	dc_exec_run(m.ex);
	CHECK_EQ(sd.rc, DC_EBUSY);
	CHECK_EQ(dc_exec_delete(m.ex), DC_OK);

	/* Not while a publish on another thread is still kicking it */
	base = osal_heap_used();
	s_kicked = osal_sem_create(0, 1);
	CHECK(s_kicked != NULL);
	s_kicked_ex = dc_exec_create(post_kick, s_kicked);
	CHECK(s_kicked_ex != NULL);
	s_kicked_sub = dc_subscribe(&t_event, s_kicked_ex, on_event, &r);
	CHECK(osal_thread_create("deleter", deleter, NULL, STACK_SIZE, HIGH_PRIO) != NULL);
	publish_ev(2);
	CHECK_EQ(s_kicked_rc, DC_EBUSY);
	CHECK_EQ(dc_exec_delete(s_kicked_ex), DC_OK);
	osal_sem_delete(s_kicked);
	/* The deleter thread has ended; once it is reclaimed everything is back */
	osal_sleep_ms(1);
	CHECK_EQ(osal_heap_used(), base);

	/* Nor while one kick is still under way when another, on top of it, has returned */
	base = osal_heap_used();
	s_held = osal_sem_create(0, 1);
	CHECK(s_held != NULL);
	ex = dc_exec_create(hold_kick, NULL);
	CHECK(ex != NULL);
	sub = dc_subscribe(&t_event, ex, on_event, &r);
	CHECK(osal_thread_create("holder", holder, NULL, STACK_SIZE, HIGH_PRIO) != NULL);
	CHECK_EQ(s_held_kicks, 1);
	/* An executor with jobs queued is not kicked again: empty its queue first */
	dc_unsubscribe(sub);
	sub = dc_subscribe(&t_event, ex, on_event, &r);
	publish_ev(5);
	CHECK_EQ(s_held_kicks, 2);
	dc_unsubscribe(sub);
	CHECK_EQ(dc_exec_delete(ex), DC_EBUSY);
	/* The holder's kick returns at once, above this thread, and the holder ends */
	osal_sem_post(s_held);
	CHECK_EQ(dc_exec_delete(ex), DC_OK);
	osal_sem_delete(s_held);
	osal_sleep_ms(1);
	CHECK_EQ(osal_heap_used(), base);
	CHECK_EQ(r.calls, 0);

	/* On a work queue: not while its work item is pending; then the item goes too */
	base = osal_heap_used();
	ex = dc_exec_create_workq(s_low_q);
	CHECK(ex != NULL);
	sub = dc_subscribe(&t_event, ex, on_event, &r);
	publish_ev(3);
	dc_unsubscribe(sub);
	CHECK_EQ(dc_exec_delete(ex), DC_EBUSY);
	osal_sleep_ms(1);
	CHECK_EQ(dc_exec_delete(ex), DC_OK);
	CHECK_EQ(osal_heap_used(), base);
	CHECK_EQ(r.calls, 0);
}

static void test_series(void)
{
	struct row {
		uint8_t first;
		uint16_t days[3];
	} v = { .days = { 0, 65535, 7 } };
	struct dc_field f = DC_FIELD(struct row, days, DC_U16S);
	const struct dc_topic *table[1];
	struct dc_topic t = t_state;
	char text[16];
	int64_t i;

	CHECK_EQ(dc_field_format(&f, &v, text, sizeof(text)), DC_OK);
	CHECK(strcmp(text, "0,65535,7") == 0);
	/* The text and its terminator fit exactly, and one less does not */
	CHECK_EQ(dc_field_format(&f, &v, text, 10), DC_OK);
	CHECK_EQ(dc_field_format(&f, &v, text, 9), DC_ENOMEM);
	CHECK(strcmp(text, "0,65535,") == 0);
	CHECK_EQ(dc_field_format(&f, &v, text, 3), DC_ENOMEM);
	CHECK(strcmp(text, "0,") == 0);
	CHECK_EQ(dc_field_get_int(&f, &v, &i), DC_EINVAL);
	CHECK_EQ(dc_field_set_int(&f, &v, 1), DC_EINVAL);
	CHECK_EQ(dc_field_set_str(&f, &v, "1"), DC_EINVAL);
	CHECK_EQ(dc_field_parse(&f, &v, "1"), DC_EINVAL);
	CHECK(v.days[0] == 0 && v.days[1] == 65535 && v.days[2] == 7);

	/* A topic takes one of whole values only */
	t.size = sizeof(v);
	t.fields = &f;
	t.nfields = 1;
	table[0] = &t;
	CHECK_EQ(dc_table_check(table, 1), DC_OK);
	f.size = 5;
	CHECK_EQ(dc_table_check(table, 1), DC_EINVAL);
	f.size = 0;
	CHECK_EQ(dc_table_check(table, 1), DC_EINVAL);
}

static void test_fields(void)
{
	struct t_val v = { 0 };
	const struct dc_field *a, *b, *flag, *s;
	char text[64];
	int64_t i;

	a = dc_field_find(&t_state, "a");
	b = dc_field_find(&t_state, "b");
	flag = dc_field_find(&t_state, "flag");
	s = dc_field_find(&t_state, "s");
	CHECK(a != NULL && b != NULL && flag != NULL && s != NULL);
	CHECK(dc_field_find(&t_state, "zz") == NULL);
	CHECK(dc_field_find(&t_query, "a") == NULL);
	/* A command with a field table has fields too; one without has none */
	CHECK(dc_field_find(&t_cmd_fields, "on") == &args_fields[1]);
	CHECK(dc_field_find(&t_cmd, "a") == NULL);

	CHECK_EQ(dc_field_set_int(a, &v, 4000000000LL), DC_OK);
	CHECK_EQ(v.a, 4000000000u);
	CHECK_EQ(dc_field_get_int(a, &v, &i), DC_OK);
	CHECK_EQ(i, 4000000000LL);
	CHECK_EQ(dc_field_set_int(a, &v, -1), DC_EINVAL);
	CHECK_EQ(dc_field_set_int(b, &v, -40000), DC_EINVAL);
	CHECK_EQ(dc_field_set_int(b, &v, -300), DC_OK);
	CHECK_EQ(v.b, -300);
	CHECK_EQ(dc_field_set_int(flag, &v, 2), DC_EINVAL);
	CHECK_EQ(dc_field_set_int(s, &v, 1), DC_EINVAL);
	CHECK_EQ(dc_field_get_int(s, &v, &i), DC_EINVAL);

	/* Strings are cut to fit and always terminated */
	CHECK_EQ(dc_field_set_str(s, &v, "abcdefghij"), DC_OK);
	CHECK(strcmp(v.s, "abcdefg") == 0);
	CHECK_EQ(dc_field_set_str(a, &v, "x"), DC_EINVAL);

	CHECK_EQ(dc_field_parse(flag, &v, "true"), DC_OK);
	CHECK_EQ(v.flag, 1);
	CHECK_EQ(dc_field_parse(flag, &v, "0"), DC_OK);
	CHECK_EQ(v.flag, 0);
	CHECK_EQ(dc_field_parse(b, &v, "-5"), DC_OK);
	CHECK_EQ(v.b, -5);
	CHECK_EQ(dc_field_parse(b, &v, "12x"), DC_EINVAL);
	CHECK_EQ(dc_field_parse(b, &v, ""), DC_EINVAL);
	CHECK_EQ(dc_field_parse(s, &v, "ok"), DC_OK);

	CHECK_EQ(dc_field_format(b, &v, text, sizeof(text)), DC_OK);
	CHECK(strcmp(text, "-5") == 0);
	CHECK_EQ(dc_format(&t_state, &v, text, sizeof(text)), DC_OK);
	CHECK(strcmp(text, "a=4000000000 b=-5 flag=0 s=ok") == 0);
	CHECK_EQ(dc_format(&t_state, &v, text, 10), DC_ENOMEM);
	CHECK_EQ(strlen(text) < 10, 1);
	CHECK_EQ(dc_format(&t_query, &v, text, sizeof(text)), DC_EINVAL);
}

/* ---------------------------------------------------------------- foreach */

struct seen {
	size_t topics;
	bool state_ok;
	bool cmd_ok;
	bool query_ok;
};

static void on_info(const struct dc_topic_info *info, void *user)
{
	struct seen *seen = user;

	seen->topics++;
	/* Published once in test_state and twice in test_state_workq */
	if (info->t == &t_state)
		seen->state_ok = info->has_value && info->count == 3 && info->subscribers == 0;
	/* The four calls test_command got through, with arguments 21, 0, 3 and 4 */
	if (info->t == &t_cmd)
		seen->cmd_ok = info->provided && info->count == 4;
	if (info->t == &t_query_nokey)
		seen->query_ok = info->provided && info->count == 1;
}

static void test_foreach(void)
{
	struct seen seen = { 0 };

	dc_foreach(on_info, &seen);
	CHECK_EQ(seen.topics, DC_ARRAY_SIZE(s_table));
	CHECK(seen.state_ok);
	CHECK(seen.cmd_ok);
	CHECK(seen.query_ok);
}

/* ---------------------------------------------------------------- runner */

static void run(const char *name, void (*fn)(void))
{
	int before = s_failures;
	uint32_t t0 = osal_time_ms();

	fn();
	printf("%s - %s (at %u ms, took %u ms)\n", s_failures == before ? "ok" : "not ok", name,
	       (unsigned int)t0, (unsigned int)(osal_time_ms() - t0));
}

static void runner(void *arg)
{
	(void)arg;

	run("before init", test_before_init);
	run("table", test_table);
	run("lookup", test_lookup);
	run("state", test_state);
	run("state subscribe", test_state_subscribe);
	run("state on work queues", test_state_workq);
	run("events", test_events);
	run("query", test_query);
	run("command", test_command);
	run("deleting executors", test_exec_delete);
	run("fields", test_fields);
	run("series", test_series);
	run("foreach", test_foreach);

	printf("%d failure(s)\n", s_failures);
	exit(s_failures == 0 ? 0 : 1);
}

int main(void)
{
	osal_kernel_init();
	if (osal_thread_create("runner", runner, NULL, STACK_SIZE, RUNNER_PRIO) == NULL) {
		printf("cannot create the runner thread\n");
		return 1;
	}
	osal_kernel_start();
	return 1;
}
