// SPDX-License-Identifier: GPL-3.0-only
/*
 * Copyright (c) 2026 Troy Mitchell <me@troy-y.org>
 *
 * What a subsystem of Zephyr's saves with the settings subsystem, as Bluetooth does with its bonds
 * (CONFIG_JANUS_STORAGE_SETTINGS): whoever saves never waits for the flash, only the storage
 * thread touches it, and what was saved comes back when it is restored. Here a handler of the
 * tests' own stands for the subsystem, under "zt".
 */
#include "harness.h"

#include "storage/storage.h"

#include <zephyr/settings/settings.h>

#include <string.h>

#define DELAY_MS CONFIG_JANUS_STORAGE_SAVE_DELAY_MS

/* What the subsystem was given back */
static struct {
	int count;
	uint32_t a;
	bool off_thread;
} s_got;

static int zt_set(const char *name, size_t len, settings_read_cb read_cb, void *cb_arg)
{
	s_got.count++;
	if (!on_thread("storage"))
		s_got.off_thread = true;
	if (strcmp(name, "a") == 0 && len == sizeof(s_got.a))
		(void)read_cb(cb_arg, &s_got.a, len);
	return 0;
}

SETTINGS_STATIC_HANDLER_DEFINE(zt, "zt", NULL, zt_set, NULL, NULL);

struct restored {
	osal_sem_t sem;
	int status;
};

static void on_restored(int status, void *user)
{
	struct restored *r = user;

	r->status = status;
	osal_sem_post(r->sem);
}

/* As the link does before Bluetooth is told to come up; how it went, and s_got filled */
static int restore(void)
{
	struct restored r = { .status = -100 };

	memset(&s_got, 0, sizeof(s_got));
	r.sem = osal_sem_create(0, 1);
	if (sto_settings_restore("zt", on_restored, &r) == STO_OK)
		osal_sem_wait(r.sem, OSAL_WAIT_FOREVER);
	osal_sem_delete(r.sem);
	CHECK(!s_got.off_thread);
	return r.status;
}

static int save_a(uint32_t v)
{
	return settings_save_one("zt/a", &v, sizeof(v));
}

void test_zephyr_settings(void)
{
	uint32_t saves = be.saves, deletes = be.deletes;
	uint32_t t0, own = 5;

	be_write_delay_ms = 200;
	t0 = osal_time_ms();
	CHECK_EQ(save_a(1), 0);
	CHECK(osal_time_ms() - t0 <= 1);
	/* While the storage thread writes: no wait for that either, and the new value is kept */
	osal_sleep_ms(100);
	t0 = osal_time_ms();
	CHECK_EQ(save_a(2), 0);
	CHECK(osal_time_ms() - t0 <= 1);
	/* Written at once, both, not after the delay in which other values wait for more */
	osal_sleep_ms(DELAY_MS / 2);
	CHECK_EQ(be.saves, saves + 2);
	CHECK(strcmp(be.last_key, "/zt/a") == 0);
	be_write_delay_ms = 0;
	CHECK(!be.off_thread);

	/* Beside a value of ours with a key as long: the two do not meet */
	CHECK_EQ(sto_kv_save("zt/a", &own, sizeof(own)), STO_OK);
	CHECK_EQ(sto_kv_flush(), STO_OK);
	CHECK_EQ(restore(), STO_OK);
	CHECK_EQ(s_got.count, 1);
	CHECK_EQ(s_got.a, 2);

	CHECK_EQ(settings_delete("zt/a"), 0);
	osal_sleep_ms(100);
	CHECK_EQ(be.deletes, deletes + 1);
	CHECK_EQ(restore(), STO_OK);
	CHECK_EQ(s_got.count, 0);
	CHECK_EQ(sto_kv_delete("zt/a"), STO_OK);
	CHECK_EQ(sto_kv_flush(), STO_OK);
	CHECK(!be.off_thread);
}

/* What there is no room for is refused to whoever saves, who can say so; the rest is kept */
void test_zephyr_settings_refused(void)
{
	static const uint8_t big[CONFIG_JANUS_STORAGE_VALUE_MAX + 1];
	char name[CONFIG_JANUS_STORAGE_KEY_MAX + 1];
	uint32_t saves = be.saves;
	uint32_t v = 0;
	int rc = 0, taken = 0;

	CHECK(settings_save_one("zt/big", big, sizeof(big)) != 0);
	memset(name, 'x', sizeof(name));
	memcpy(name, "zt/", 3);
	name[sizeof(name) - 1] = '\0';
	CHECK(settings_save_one(name, &v, sizeof(v)) != 0);

	be_fail_writes = UINT32_MAX;
	for (int i = 0; i < 1000 && rc == 0; i++) {
		snprintf(name, sizeof(name), "zt/%d", i);
		rc = settings_save_one(name, &v, sizeof(v));
		if (rc == 0)
			taken++;
		/* The storage thread takes them into its table while that has room */
		osal_sleep_ms(1);
	}
	CHECK(rc != 0);
	CHECK_EQ(taken, CONFIG_JANUS_STORAGE_PENDING_MAX + CONFIG_JANUS_STORAGE_POST_MAX);
	CHECK_EQ(be.saves, saves);
	be_fail_writes = 0;
	CHECK_EQ(sto_kv_flush(), STO_OK);
	CHECK_EQ(restore(), STO_OK);
	CHECK_EQ(s_got.count, taken);
	for (int i = 0; i < taken; i++) {
		snprintf(name, sizeof(name), "zt/%d", i);
		CHECK_EQ(settings_delete(name), 0);
		CHECK_EQ(sto_kv_flush(), STO_OK);
	}
}

/* On a /user left alone: Bluetooth comes up and saves all the same, and nothing is there yet */
void test_trial_zephyr_settings(void)
{
	CHECK_EQ(save_a(7), 0);
	CHECK_EQ(restore(), STO_OK);
	CHECK_EQ(s_got.count, 0);
	CHECK_EQ(be.inits, 0);
	CHECK_EQ(be.saves, 0);
}

/* After the attach: what waited is on the new file system, and so is what is saved now */
void test_trial_zephyr_settings_after(void)
{
	CHECK_EQ(sto_kv_flush(), STO_OK);
	CHECK_EQ(restore(), STO_OK);
	CHECK_EQ(s_got.a, 7);
	CHECK_EQ(save_a(8), 0);
	CHECK_EQ(sto_kv_flush(), STO_OK);
	CHECK_EQ(restore(), STO_OK);
	CHECK_EQ(s_got.a, 8);
}
