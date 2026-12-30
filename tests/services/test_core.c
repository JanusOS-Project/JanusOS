// SPDX-License-Identifier: GPL-3.0-only
/*
 * Copyright (c) 2026 Troy Mitchell <me@troy-y.org>
 *
 * Core tests: the system work queue, and services_wait_ready() with stand-ins for the services
 * that load at boot. Each stand-in is held once and stays in core's list, loaded, so the groups
 * after it do not wait for it.
 */
#include "harness.h"

#include "core/svc.h"
#include "services/services.h"
#include "storage/storage.h"

#include <string.h>

#define BOOT_WAIT_MS CONFIG_JANUS_SVC_BOOT_WAIT_MS

/* A stand-in: what it was asked to publish, in order, "D" for the defaults and "L" for loaded */
struct fake {
	struct svc_boot boot;
	char seq[8];
	osal_work_t load_w;
};

static void fake_note(struct fake *f, char c)
{
	size_t n = strlen(f->seq);

	if (n + 1 < sizeof(f->seq))
		f->seq[n] = c;
}

static struct fake s_fake1, s_fake2, s_fake3;

static void publish_loaded(void *arg)
{
	fake_note(arg, 'L');
}

static void fake1_defaults(void)
{
	fake_note(&s_fake1, 'D');
}

static void fake2_defaults(void)
{
	fake_note(&s_fake2, 'D');
}

static void fake3_defaults(void)
{
	fake_note(&s_fake3, 'D');
}

/* On the system work queue: the stand-in has loaded */
static void fake_load(void *arg)
{
	struct fake *f = arg;

	svc_boot_loaded(&f->boot, publish_loaded, f);
}

/* Hold f, and have it load delay_ms from now */
static void fake_start(struct fake *f, const char *name, void (*defaults)(void), uint32_t delay_ms)
{
	f->boot.name = name;
	f->boot.defaults = defaults;
	svc_boot_hold(&f->boot);
	f->load_w = osal_work_create(svc_system_q(), fake_load, f);
	osal_work_schedule(f->load_w, delay_ms);
}

struct on_system {
	osal_sem_t sem;
	bool on_system;
};

static void on_val(const struct dc_topic *t, const void *data, void *user)
{
	struct on_system *s = user;

	(void)t;
	(void)data;
	s->on_system = on_thread("system");
	osal_sem_post(s->sem);
}

void test_system_queue(void)
{
	struct on_system s = { .sem = osal_sem_create(0, 1) };
	struct test_val v = { 1 };
	dc_sub_t sub;

	CHECK(svc_system_q() != NULL);
	CHECK(svc_system_ex() != NULL);
	sub = dc_subscribe(&t_val, svc_system_ex(), on_val, &s);
	CHECK(sub != NULL);
	CHECK_EQ(dc_publish(&t_val, &v, sizeof(v)), DC_OK);
	CHECK_EQ(osal_sem_wait(s.sem, 1000), OSAL_OK);
	CHECK(s.on_system);
	dc_unsubscribe(sub);
	osal_sem_delete(s.sem);
}

void test_wait_none(void)
{
	uint32_t t0 = test_next_tick();

	CHECK_EQ(services_wait_ready(BOOT_WAIT_MS), 0);
	CHECK_EQ(osal_time_ms() - t0, 0);
}

void test_wait_loaded(void)
{
	uint32_t t0 = test_next_tick();

	fake_start(&s_fake1, "fake1", fake1_defaults, 100);
	CHECK_EQ(services_wait_ready(BOOT_WAIT_MS), 0);
	/* Woken as it loads, not at the timeout */
	CHECK_EQ(osal_time_ms() - t0, 100);
	CHECK(strcmp(s_fake1.seq, "L") == 0);
}

void test_wait_late(void)
{
	uint32_t t0 = test_next_tick();

	/* Loads at 800 ms, after a timeout of 500: defaults first, then the values loaded */
	fake_start(&s_fake2, "fake2", fake2_defaults, 800);
	CHECK_EQ(services_wait_ready(500), -1);
	CHECK_EQ(osal_time_ms() - t0, 500);
	CHECK(strcmp(s_fake2.seq, "D") == 0);
	osal_sleep_ms(400);
	CHECK(strcmp(s_fake2.seq, "DL") == 0);
	CHECK_EQ(services_wait_ready(BOOT_WAIT_MS), 0);

	/* 0 does not wait at all */
	t0 = test_next_tick();
	fake_start(&s_fake3, "fake3", fake3_defaults, 10);
	CHECK_EQ(services_wait_ready(0), -1);
	CHECK_EQ(osal_time_ms() - t0, 0);
	CHECK(strcmp(s_fake3.seq, "D") == 0);
	osal_sleep_ms(20);
	CHECK(strcmp(s_fake3.seq, "DL") == 0);
}

/*
 * A stand-in for a service that keeps a value in storage, like settings: it loads "s<n>"
 * through storage, and publishes the value as t_val, or its default, -1
 */
struct stored {
	struct svc_boot boot;
	const char *prefix;
	struct test_val v;
};

static struct stored s_stored1, s_stored2;

static void stored_item(const char *key, const void *val, size_t len, void *user)
{
	struct stored *s = user;

	if (strcmp(key, "v") == 0 && len == sizeof(s->v.v))
		memcpy(&s->v.v, val, len);
}

static void stored_publish(void *arg)
{
	struct stored *s = arg;

	dc_publish(&t_val, &s->v, sizeof(s->v));
}

static void stored_done(int status, void *user)
{
	struct stored *s = user;

	(void)status;
	svc_boot_loaded(&s->boot, stored_publish, s);
}

static void stored_defaults(void)
{
	struct test_val v = { -1 };

	dc_publish(&t_val, &v, sizeof(v));
}

static void stored_start(struct stored *s, const char *name, const char *prefix)
{
	s->boot.name = name;
	s->boot.defaults = stored_defaults;
	s->prefix = prefix;
	s->v.v = -1;
	svc_boot_hold(&s->boot);
	CHECK_EQ(sto_kv_load(prefix, stored_item, stored_done, s), STO_OK);
}

static int32_t val_now(void)
{
	struct test_val v = { -100 };

	dc_read(&t_val, &v, sizeof(v));
	return v.v;
}

void test_wait_storage(void)
{
	int32_t v = 30;

	CHECK_EQ(sto_kv_save("s1/v", &v, sizeof(v)), STO_OK);
	CHECK_EQ(sto_kv_flush(), STO_OK);
	stored_start(&s_stored1, "stored1", "s1");
	/* Published by the time the wait is over */
	CHECK_EQ(services_wait_ready(BOOT_WAIT_MS), 0);
	CHECK_EQ(val_now(), 30);
}

void test_wait_storage_late(void)
{
	int32_t v = 40;

	CHECK_EQ(sto_kv_save("s2/v", &v, sizeof(v)), STO_OK);
	CHECK_EQ(sto_kv_flush(), STO_OK);
	/* The backend reads slower than the boot waits: defaults first, the value later */
	be_load_delay_ms = BOOT_WAIT_MS + 1000;
	stored_start(&s_stored2, "stored2", "s2");
	CHECK_EQ(services_wait_ready(BOOT_WAIT_MS), -1);
	CHECK_EQ(val_now(), -1);
	osal_sleep_ms(1100);
	be_load_delay_ms = 0;
	CHECK_EQ(services_wait_ready(BOOT_WAIT_MS), 0);
	CHECK_EQ(val_now(), 40);
}
