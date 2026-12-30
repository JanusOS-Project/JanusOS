// SPDX-License-Identifier: GPL-3.0-only
/*
 * Copyright (c) 2026 Troy Mitchell <me@troy-y.org>
 *
 * The settings service: the user's settings as states, changed by their set commands and kept
 * in storage, one key per field. It knows no setting by name: table.c lists them, and the
 * field tables of their topics say what is in each.
 *
 * Changes run on the system work queue: merge the marked fields into the current value, check
 * it, publish it, and hand storage the fields that changed. At boot, storage loads every key
 * under "settings" on its own thread, over the defaults; once done the settings are published
 * and services_wait_ready() lets the UI start.
 */
#include "settings/settings.h"

#include "core/svc.h"
#include "settings/table.h"
#include "storage/storage.h"

#include "datacenter/datacenter.h"
#include "datacenter/fields.h"
#include "osal/log.h"

#include <stdbool.h>
#include <stdio.h>
#include <string.h>

LOG_MODULE_DECLARE(svc_settings, CONFIG_JANUS_SVC_SETTINGS_LOG_LEVEL);

#define PREFIX "settings"

static void publish_defaults(void);

static struct svc_boot s_hold = { .name = PREFIX, .defaults = publish_defaults };

/*
 * What a load has read so far, over the defaults, item by item as stg_items. Only touched on
 * the storage thread while a load runs, so it needs no lock.
 */
static union stg_value s_load[STG_ITEM_MAX];

/* The key of field f of it, "settings/<item>/<field>"; 0, or -1 if longer than storage takes */
static int key_of(const struct stg_item *it, const struct dc_field *f, char *buf, size_t size)
{
	int n = snprintf(buf, size, PREFIX "/%s/%s", it->key, f->name);

	return n < 0 || (size_t)n >= size || n > CONFIG_JANUS_STORAGE_KEY_MAX ? -1 : 0;
}

/*
 * A set command of it, on the system work queue. Only the fields marked in the mask change, so
 * two callers changing different fields do not undo each other; a field out of range, marked
 * or not, fails the whole command, and nothing changes. Only the fields that changed are saved.
 */
static void on_set(dc_call_t call, const void *args, void *user)
{
	const struct stg_item *it = user;
	const struct dc_topic *st = it->state;
	const uint8_t *v = (const uint8_t *)args + sizeof(uint32_t);
	char key[CONFIG_JANUS_STORAGE_KEY_MAX + 1];
	union stg_value old, now;
	uint32_t mask;

	memcpy(&mask, args, sizeof(mask));
	/* Nothing to change, or bits past the fields: the caller got it wrong */
	if (mask == 0 || (st->nfields < 32 && mask >> st->nfields)) {
		dc_reply(call, DC_EINVAL, NULL);
		return;
	}
	/* Not loaded at boot yet; there is no current value to change */
	if (dc_read(st, old.b, st->size) != DC_OK) {
		dc_reply(call, DC_ENODATA, NULL);
		return;
	}

	now = old;
	for (size_t k = 0; k < st->nfields; k++) {
		const struct dc_field *f = &st->fields[k];

		if (mask & (1u << k))
			memcpy(now.b + f->offset, v + f->offset, f->size);
	}
	if (it->check != NULL && it->check(now.b) != 0) {
		dc_reply(call, DC_EINVAL, NULL);
		return;
	}

	dc_publish(st, now.b, st->size);
	for (size_t k = 0; k < st->nfields; k++) {
		const struct dc_field *f = &st->fields[k];

		if (!memcmp(now.b + f->offset, old.b + f->offset, f->size))
			continue;
		/* Copied by storage; the value is in the datacenter already if the write fails */
		if (key_of(it, f, key, sizeof(key)) != 0 ||
		    sto_kv_save(key, now.b + f->offset, f->size) != STO_OK)
			LOG_ERR("cannot save %s/%s", it->key, f->name);
	}
	dc_reply(call, DC_OK, NULL);
}

/* "display/brightness": which item, and which of its fields; 0, or -1 for none */
static int find_field(const char *key, size_t *item, const struct dc_field **f)
{
	const char *slash = strchr(key, '/');

	if (slash == NULL)
		return -1;
	for (size_t i = 0; i < stg_item_count; i++) {
		const char *name = stg_items[i].key;

		if (strlen(name) != (size_t)(slash - key) || strncmp(name, key, slash - key) != 0)
			continue;
		*f = dc_field_find(stg_items[i].state, slash + 1);
		*item = i;
		return *f != NULL ? 0 : -1;
	}
	return -1;
}

/*
 * A key loaded, on the storage thread. Stored by field name, so the structs may change: a key
 * no field has any more is deleted, a value whose size no longer fits its field is left out,
 * the field keeping its default, and a field with no key keeps its default too.
 */
static void on_item(const char *key, const void *val, size_t len, void *user)
{
	char full[CONFIG_JANUS_STORAGE_KEY_MAX + 1];
	const struct dc_field *f;
	size_t i;

	(void)user;
	if (find_field(key, &i, &f) != 0) {
		snprintf(full, sizeof(full), PREFIX "/%s", key);
		LOG_INF("dropping %s", full);
		sto_kv_delete(full);
		return;
	}
	if (len != f->size) {
		LOG_INF("%s has %zu bytes, not %u: default", key, len, (unsigned int)f->size);
		return;
	}
	memcpy(s_load[i].b + f->offset, val, len);
}

static void publish_loaded(void *arg)
{
	(void)arg;
	for (size_t i = 0; i < stg_item_count; i++)
		dc_publish(stg_items[i].state, s_load[i].b, stg_items[i].state->size);
}

/* What services_wait_ready() publishes when the load is late, on its thread */
static void publish_defaults(void)
{
	for (size_t i = 0; i < stg_item_count; i++)
		dc_publish(stg_items[i].state, stg_items[i].defaults, stg_items[i].state->size);
}

/*
 * Put back the default of every field of item i that is out of range, as from a flash gone bad
 * or an older firmware that took more, and save it over the bad value, so that the next load
 * finds it clean; the other fields keep what was read, and are not written. On the storage
 * thread, in the load's done callback, where saving is allowed.
 */
static void fix_range(size_t i)
{
	const struct stg_item *it = &stg_items[i];
	const struct dc_topic *st = it->state;
	char key[CONFIG_JANUS_STORAGE_KEY_MAX + 1];
	char text[40];
	uint32_t bad;

	if (it->check == NULL)
		return;
	bad = it->check(s_load[i].b);
	for (size_t k = 0; k < st->nfields && bad != 0; k++) {
		const struct dc_field *f = &st->fields[k];

		if (!(bad & (1u << k)))
			continue;
		dc_field_format(f, s_load[i].b, text, sizeof(text));
		/* A bad string may hold any byte: the log shows only printable ASCII of it */
		for (char *c = text; *c != '\0'; c++)
			if ((unsigned char)*c < 0x20 || (unsigned char)*c > 0x7e)
				*c = '?';
		LOG_INF("%s/%s is %s, out of range: default", it->key, f->name, text);
		memcpy(s_load[i].b + f->offset, (const uint8_t *)it->defaults + f->offset, f->size);
		/* table_ok() saw that every key fits */
		key_of(it, f, key, sizeof(key));
		if (sto_kv_save(key, s_load[i].b + f->offset, f->size) != STO_OK)
			LOG_ERR("cannot save %s/%s", it->key, f->name);
	}
}

/*
 * The load is over, on the storage thread. A broken backend still gives settings: what it
 * could read, the rest defaults. A field out of range takes its default, which is saved
 * back. user is &s_hold at boot.
 */
static void on_done(int status, void *user)
{
	if (status != STO_OK)
		LOG_ERR("storage failed, some settings are defaults");
	for (size_t i = 0; i < stg_item_count; i++)
		fix_range(i);
	if (user != NULL)
		svc_boot_loaded(user, publish_loaded, NULL);
	else
		publish_loaded(NULL);
}

/* Load every setting over the defaults and publish them; at boot, hold is &s_hold */
static int load(struct svc_boot *hold)
{
	for (size_t i = 0; i < stg_item_count; i++) {
		memset(&s_load[i], 0, sizeof(s_load[i]));
		memcpy(s_load[i].b, stg_items[i].defaults, stg_items[i].state->size);
	}
	return sto_kv_load(PREFIX, on_item, on_done, hold) == STO_OK ? 0 : -1;
}

int settings_reload(void)
{
	return load(NULL);
}

/* Whether the table holds together: each set command made for its state, every key short enough */
static int table_ok(void)
{
	char key[CONFIG_JANUS_STORAGE_KEY_MAX + 1];

	for (size_t i = 0; i < stg_item_count; i++) {
		const struct stg_item *it = &stg_items[i];

		if (!it->set->masked || it->set->fields != it->state->fields ||
		    it->state->size > sizeof(union stg_value)) {
			LOG_INF("%s: %s does not set it", it->state->name, it->set->name);
			return -1;
		}
		for (size_t k = 0; k < it->state->nfields; k++) {
			if (key_of(it, &it->state->fields[k], key, sizeof(key)) != 0) {
				LOG_WRN("%s.%s: key too long", it->state->name,
					it->state->fields[k].name);
				return -1;
			}
		}
	}
	return 0;
}

int settings_start(void)
{
	if (table_ok() != 0)
		return -1;
	for (size_t i = 0; i < stg_item_count; i++) {
		if (dc_command_handle(stg_items[i].set, svc_system_ex(), on_set,
				      (void *)&stg_items[i]) != DC_OK) {
			LOG_ERR("cannot handle %s", stg_items[i].set->name);
			return -1;
		}
	}
	/* Held before the load is asked for, so the boot waits even if it ends at once */
	svc_boot_hold(&s_hold);
	if (load(&s_hold) != 0) {
		LOG_ERR("cannot load");
		return -1;
	}
	return 0;
}
