// SPDX-License-Identifier: GPL-3.0-only
/*
 * Copyright (c) 2026 Troy Mitchell <me@troy-y.org>
 *
 * Settings tests: the set commands, what reaches storage, and loading back what is stored.
 *
 * The settings service starts with the others in main(), on the empty /user, and loads on the
 * storage thread; the boot group runs first, before the storage thread has had a chance to run,
 * as the runner is above it. The other groups run after storage's own, and flush what they
 * saved before they end, so that storage's counts are left alone.
 */
#include "harness.h"

#include "services/services.h"
#include "settings/settings.h"
#include "storage/storage.h"

#include "datacenter/topics/settings.h"

#include <string.h>

#define BOOT_WAIT_MS CONFIG_JANUS_SVC_BOOT_WAIT_MS
/* Longer than a load of the settings takes on either flash */
#define LOAD_MS 200

/* The defaults in services/settings/table.c */
static const struct dc_settings_display s_display_defaults = {
	.brightness = CONFIG_JANUS_SETTINGS_DEFAULT_BRIGHTNESS,
	.raise_to_wake = 1,
	.timeout_s = 15,
};

/* Calls answered on a queue of the tests' own, above every service, so nothing runs between */
static osal_workq_t s_caller_q;
static dc_exec_t s_caller;

struct reply {
	osal_sem_t sem;
	int status;
};

static void on_reply(int status, const void *result, void *user)
{
	struct reply *r = user;

	(void)result;
	r->status = status;
	osal_sem_post(r->sem);
}

/* Send a command without waiting; wait_reply() collects the outcome */
static void call_start(struct reply *r, const struct dc_topic *c, const void *args, size_t size)
{
	if (s_caller == NULL) {
		s_caller_q = osal_workq_create("caller", STACK_SIZE, 5);
		s_caller = dc_exec_create_workq(s_caller_q);
	}
	r->sem = osal_sem_create(0, 1);
	r->status = 1;
	CHECK_EQ(dc_call(c, args, size, s_caller, on_reply, r, 1000, NULL), DC_OK);
}

static int wait_reply(struct reply *r)
{
	CHECK_EQ(osal_sem_wait(r->sem, 2000), OSAL_OK);
	osal_sem_delete(r->sem);
	return r->status;
}

static int call(const struct dc_topic *c, const void *args, size_t size)
{
	struct reply r;

	call_start(&r, c, args, size);
	return wait_reply(&r);
}

int test_call(const struct dc_topic *c, const void *args, size_t size)
{
	return call(c, args, size);
}

static int set_display(uint32_t mask, const struct dc_settings_display *v)
{
	struct dc_settings_display_set a = { .mask = mask, .v = *v };

	return call(&dc_settings_display_set, &a, sizeof(a));
}

static struct dc_settings_display display_now(void)
{
	struct dc_settings_display d;

	memset(&d, 0xee, sizeof(d));
	CHECK_EQ(dc_read(&dc_settings_display, &d, sizeof(d)), DC_OK);
	return d;
}

#define BIT(f) (1u << (f))

static void provided(const struct dc_topic_info *info, void *user)
{
	int *n = user;

	if ((info->t == &dc_settings_display_set || info->t == &dc_settings_keys_set ||
	     info->t == &dc_settings_time_set || info->t == &dc_settings_locale_set ||
	     info->t == &dc_settings_device_set || info->t == &dc_settings_quiet_set ||
	     info->t == &dc_settings_haptics_set || info->t == &dc_settings_sit_set ||
	     info->t == &dc_settings_heart_set) &&
	    info->provided)
		(*n)++;
}

void test_settings_boot(void)
{
	struct dc_settings_display v = { .brightness = 30 };
	struct dc_settings_display d;
	struct dc_settings_keys k;
	struct dc_settings_time t;
	struct dc_settings_locale l;
	struct dc_settings_device dev;
	struct dc_settings_quiet q;
	struct dc_settings_haptics h;
	struct dc_settings_sit s;
	struct dc_settings_heart heart;
	int n = 0;

	/* Every set command has its handler once services_start() is back */
	dc_foreach(provided, &n);
	CHECK_EQ(n, 9);

	/* The storage thread has not run yet: nothing loaded, nothing to change */
	CHECK_EQ(dc_read(&dc_settings_display, &d, sizeof(d)), DC_ENODATA);
	CHECK_EQ(set_display(BIT(DC_DISPLAY_BRIGHTNESS), &v), DC_ENODATA);
	CHECK_EQ(dc_read(&dc_settings_display, &d, sizeof(d)), DC_ENODATA);

	/* An empty flash: once the wait is over, every setting is there, at its default */
	CHECK_EQ(services_wait_ready(BOOT_WAIT_MS), 0);
	d = display_now();
	CHECK(memcmp(&d, &s_display_defaults, sizeof(d)) == 0);
	CHECK_EQ(dc_read(&dc_settings_keys, &k, sizeof(k)), DC_OK);
	CHECK(strcmp(k.side_app, "workout") == 0 && k.crown_long == DC_CROWN_LONG_NONE);
	CHECK_EQ(dc_read(&dc_settings_time, &t, sizeof(t)), DC_OK);
	CHECK(strcmp(t.zone, CONFIG_JANUS_TIME_DEFAULT_ZONE) == 0);
	/* A phone sets the clock, if there is one */
	CHECK_EQ(t.automatic, 1);
	/* English and the 12-hour clock, the Kconfig defaults */
	CHECK_EQ(dc_read(&dc_settings_locale, &l, sizeof(l)), DC_OK);
	CHECK(strcmp(l.language, "en") == 0 && l.hour12 == 1);
	/* The language is a phone's, if there is one */
	CHECK_EQ(l.automatic, 1);
	/* The name of CONFIG_JANUS_DEVICE_NAME's default */
	CHECK_EQ(dc_read(&dc_settings_device, &dev, sizeof(dev)), DC_OK);
	CHECK(strcmp(dev.name, "Janus Watch") == 0);
	/* A watch that comes from a JanusOS without these has none of them stored, as this one: it
	 * vibrates, nothing is held back, and nobody is told to get up who has not asked for it */
	CHECK_EQ(dc_read(&dc_settings_haptics, &h, sizeof(h)), DC_OK);
	CHECK_EQ(h.on, 1);
	CHECK_EQ(dc_read(&dc_settings_quiet, &q, sizeof(q)), DC_OK);
	CHECK(q.automatic == 0 && q.from_min == 22 * 60 && q.to_min == 7 * 60);
	CHECK_EQ(dc_read(&dc_settings_sit, &s, sizeof(s)), DC_OK);
	CHECK(s.on == 0 && s.interval_min == 60 && s.from_min == 9 * 60 && s.to_min == 21 * 60);
	/* The heart rate is measured until somebody turns that off */
	CHECK_EQ(dc_read(&dc_settings_heart, &heart, sizeof(heart)), DC_OK);
	CHECK_EQ(heart.on, 1);
}

void test_settings_change(void)
{
	struct dc_settings_display v = { .brightness = 70, .timeout_s = 30 };
	struct dc_settings_display d;
	uint32_t saves = be.saves;

	/* The state changes at once; the second call leaves the first one's field alone */
	CHECK_EQ(set_display(BIT(DC_DISPLAY_BRIGHTNESS), &v), DC_OK);
	CHECK_EQ(display_now().brightness, 70);
	CHECK_EQ(set_display(BIT(DC_DISPLAY_TIMEOUT_S), &v), DC_OK);
	d = display_now();
	CHECK(d.brightness == 70 && d.timeout_s == 30 && d.raise_to_wake == 1 && d.glass == 0);

	/* Storage writes later, a field each: brightness and timeout_s */
	CHECK_EQ(be.saves, saves);
	CHECK_EQ(sto_kv_flush(), STO_OK);
	CHECK_EQ(be.saves, saves + 2);
	CHECK(strncmp(be.last_key, "settings/display/", 17) == 0);

	/* Marked but unchanged fields are not saved again; of these two, only glass changed */
	v.glass = 1;
	CHECK_EQ(set_display(BIT(DC_DISPLAY_BRIGHTNESS) | BIT(DC_DISPLAY_GLASS), &v), DC_OK);
	CHECK_EQ(sto_kv_flush(), STO_OK);
	CHECK_EQ(be.saves, saves + 3);
	CHECK(strcmp(be.last_key, "settings/display/glass") == 0);
	v.glass = 0;
	CHECK_EQ(set_display(BIT(DC_DISPLAY_GLASS), &v), DC_OK);
	CHECK_EQ(sto_kv_flush(), STO_OK);
	CHECK_EQ(be.saves, saves + 4);

	/* A bar that is moved tells a value every 50 ms, for longer than a save waits: each counts
	 * at once, and only the last one is written */
	for (int i = 0; i <= 100; i++) {
		v.brightness = (uint8_t)(i & 1 ? 10 + i / 2 : 80);
		CHECK_EQ(set_display(BIT(DC_DISPLAY_BRIGHTNESS), &v), DC_OK);
		CHECK_EQ(display_now().brightness, v.brightness);
		osal_sleep_ms(50);
	}
	CHECK_EQ(be.saves, saves + 4);
	v.brightness = 70;
	CHECK_EQ(set_display(BIT(DC_DISPLAY_BRIGHTNESS), &v), DC_OK);
	osal_sleep_ms(CONFIG_JANUS_STORAGE_SAVE_DELAY_MS + 100);
	CHECK_EQ(be.saves, saves + 5);
	CHECK(strcmp(be.last_key, "settings/display/brightness") == 0);
}

void test_settings_refused(void)
{
	struct dc_settings_display before = display_now();
	struct dc_settings_display v = before;
	struct dc_settings_time_set zone = { .mask = BIT(DC_TIME_ZONE) };
	uint32_t saves = be.saves;

	/* Nothing marked, or a bit past the last field */
	CHECK_EQ(set_display(0, &v), DC_EINVAL);
	CHECK_EQ(set_display(BIT(DC_DISPLAY_TIMEOUT_S + 1), &v), DC_EINVAL);
	CHECK_EQ(set_display(BIT(31) | BIT(DC_DISPLAY_BRIGHTNESS), &v), DC_EINVAL);
	/* Out of range: the whole command fails, the field in range with it */
	v.brightness = 101;
	CHECK_EQ(set_display(BIT(DC_DISPLAY_BRIGHTNESS), &v), DC_EINVAL);
	v.brightness = 50;
	v.timeout_s = 3601;
	CHECK_EQ(set_display(BIT(DC_DISPLAY_TIMEOUT_S), &v), DC_EINVAL);
	v.glass = 2;
	CHECK_EQ(set_display(BIT(DC_DISPLAY_BRIGHTNESS) | BIT(DC_DISPLAY_GLASS), &v), DC_EINVAL);
	/* An empty zone */
	CHECK_EQ(call(&dc_settings_time_set, &zone, sizeof(zone)), DC_EINVAL);
	v = display_now();
	CHECK(memcmp(&v, &before, sizeof(v)) == 0);

	/* What is in unmarked fields does not matter, even out of range */
	v.brightness = 40;
	v.glass = 7;
	v.timeout_s = 9999;
	CHECK_EQ(set_display(BIT(DC_DISPLAY_BRIGHTNESS), &v), DC_OK);
	v = display_now();
	CHECK(v.brightness == 40 && v.glass == before.glass && v.timeout_s == before.timeout_s);

	CHECK_EQ(sto_kv_flush(), STO_OK);
	CHECK_EQ(be.saves, saves + 1);
}

/* Two callers changing different fields at the same time keep both */
void test_settings_interleaved(void)
{
	struct dc_settings_display_set a = { .mask = BIT(DC_DISPLAY_BRIGHTNESS) };
	struct dc_settings_display_set b = { .mask = BIT(DC_DISPLAY_TIMEOUT_S) };
	struct reply ra, rb;
	struct dc_settings_display d;

	/* Each one's v holds the old value of the other field, which must not come back */
	a.v = display_now();
	b.v = a.v;
	a.v.brightness = 80;
	b.v.timeout_s = 45;
	call_start(&ra, &dc_settings_display_set, &a, sizeof(a));
	call_start(&rb, &dc_settings_display_set, &b, sizeof(b));
	CHECK_EQ(wait_reply(&ra), DC_OK);
	CHECK_EQ(wait_reply(&rb), DC_OK);
	d = display_now();
	CHECK(d.brightness == 80 && d.timeout_s == 45);
	CHECK_EQ(sto_kv_flush(), STO_OK);
}

static void wait_reload(void)
{
	CHECK_EQ(settings_reload(), 0);
	osal_sleep_ms(LOAD_MS);
}

/* Starting over on the same flash gives back what was set */
void test_settings_reload(void)
{
	struct dc_settings_keys_set k = {
		.mask = BIT(DC_KEYS_SIDE_APP) | BIT(DC_KEYS_CROWN_LONG),
		.v = { .side_app = "music", .crown_long = DC_CROWN_LONG_FLASHLIGHT },
	};
	struct dc_settings_time_set z = { .mask = BIT(DC_TIME_ZONE), .v = { "Europe/Paris" } };
	struct dc_settings_display junk = { .brightness = 1, .timeout_s = 1 };
	struct dc_settings_keys kn;
	struct dc_settings_time zn;
	struct dc_settings_display d;

	CHECK_EQ(call(&dc_settings_keys_set, &k, sizeof(k)), DC_OK);
	CHECK_EQ(call(&dc_settings_time_set, &z, sizeof(z)), DC_OK);
	CHECK_EQ(sto_kv_flush(), STO_OK);

	/* Something else in the datacenter, so that the load is what brings the values back */
	CHECK_EQ(dc_publish(&dc_settings_display, &junk, sizeof(junk)), DC_OK);
	wait_reload();
	d = display_now();
	CHECK(d.brightness == 80 && d.timeout_s == 45 && d.raise_to_wake == 1 && d.glass == 0);
	CHECK_EQ(dc_read(&dc_settings_keys, &kn, sizeof(kn)), DC_OK);
	CHECK(strcmp(kn.side_app, "music") == 0 && kn.crown_long == DC_CROWN_LONG_FLASHLIGHT);
	CHECK_EQ(dc_read(&dc_settings_time, &zn, sizeof(zn)), DC_OK);
	CHECK(strcmp(zn.zone, "Europe/Paris") == 0);
}

/* What an older or newer firmware may have left: each case falls back on its own */
void test_settings_old_data(void)
{
	struct dc_settings_display v = { .raise_to_wake = 0 };
	uint8_t one = 1, wide[2] = { 50, 0 }, high = 200;
	uint32_t deletes;
	struct dc_settings_display d;
	struct dc_settings_keys k;

	/* Stored off its default, so that losing the key shows */
	CHECK_EQ(set_display(BIT(DC_DISPLAY_RAISE_TO_WAKE), &v), DC_OK);
	CHECK_EQ(sto_kv_flush(), STO_OK);
	deletes = be.deletes;

	/* A field gone from the struct, an item gone from the table */
	CHECK_EQ(sto_kv_save("settings/display/theme", &one, 1), STO_OK);
	CHECK_EQ(sto_kv_save("settings/gone/x", &one, 1), STO_OK);
	/* Fields whose size changed, one grown, one shrunk */
	CHECK_EQ(sto_kv_save("settings/display/brightness", wide, sizeof(wide)), STO_OK);
	CHECK_EQ(sto_kv_save("settings/display/timeout_s", &one, 1), STO_OK);
	/* A field with no key, as one added since */
	CHECK_EQ(sto_kv_delete("settings/display/raise_to_wake"), STO_OK);
	CHECK_EQ(sto_kv_flush(), STO_OK);

	wait_reload();
	/* Those three at their defaults, the stored glass as it was */
	d = display_now();
	CHECK(memcmp(&d, &s_display_defaults, sizeof(d)) == 0);
	/* The keys still kept, untouched */
	CHECK_EQ(dc_read(&dc_settings_keys, &k, sizeof(k)), DC_OK);
	CHECK(strcmp(k.side_app, "music") == 0);
	/* The two unknown keys were deleted through storage, after raise_to_wake above */
	CHECK_EQ(sto_kv_flush(), STO_OK);
	CHECK_EQ(be.deletes, deletes + 2 + 1);

	/* Deleted for good: loading again deletes nothing more */
	wait_reload();
	CHECK_EQ(sto_kv_flush(), STO_OK);
	CHECK_EQ(be.deletes, deletes + 3);

	/* A value out of range, as from a flash gone bad: only that field takes its default */
	CHECK_EQ(sto_kv_save("settings/keys/crown_long", &high, 1), STO_OK);
	CHECK_EQ(sto_kv_flush(), STO_OK);
	wait_reload();
	CHECK_EQ(dc_read(&dc_settings_keys, &k, sizeof(k)), DC_OK);
	CHECK(strcmp(k.side_app, "music") == 0 && k.crown_long == DC_CROWN_LONG_NONE);
}

/* Store the display settings field by field, as they would be on the flash */
static void store_display(uint8_t brightness, uint8_t raise_to_wake, uint8_t glass,
			  uint16_t timeout_s)
{
	CHECK_EQ(sto_kv_save("settings/display/brightness", &brightness, 1), STO_OK);
	CHECK_EQ(sto_kv_save("settings/display/raise_to_wake", &raise_to_wake, 1), STO_OK);
	CHECK_EQ(sto_kv_save("settings/display/glass", &glass, 1), STO_OK);
	CHECK_EQ(sto_kv_save("settings/display/timeout_s", &timeout_s, 2), STO_OK);
	CHECK_EQ(sto_kv_flush(), STO_OK);
}

/* What the flash holds for one key under "settings", read through storage */
struct stored {
	osal_sem_t done;
	const char *key;
	uint8_t val[8];
	size_t len;
};

static void stored_item(const char *key, const void *val, size_t len, void *user)
{
	struct stored *s = user;

	if (strcmp(key, s->key) == 0 && len <= sizeof(s->val)) {
		memcpy(s->val, val, len);
		s->len = len;
	}
}

static void stored_done(int status, void *user)
{
	(void)status;
	osal_sem_post(((struct stored *)user)->done);
}

/* The byte stored for key, e.g. "display/brightness"; -1 if none or not one byte */
static int stored_byte(const char *key)
{
	struct stored s = { .done = osal_sem_create(0, 1), .key = key };

	CHECK_EQ(sto_kv_load("settings", stored_item, stored_done, &s), STO_OK);
	CHECK_EQ(osal_sem_wait(s.done, 2000), OSAL_OK);
	osal_sem_delete(s.done);
	return s.len == 1 ? s.val[0] : -1;
}

/*
 * Fields out of range on the flash take their defaults one by one, the rest as stored; each
 * default is saved over the bad value, and nothing else is written
 */
void test_settings_bad_field(void)
{
	struct dc_settings_display d;
	uint32_t saves;

	/* raise_to_wake, glass and timeout_s off their defaults, so that losing them shows */
	store_display(150, 0, 1, 40);
	saves = be.saves;
	wait_reload();
	d = display_now();
	CHECK(d.brightness == s_display_defaults.brightness && d.raise_to_wake == 0 &&
	      d.glass == 1 && d.timeout_s == 40);
	/* One write, of the brightness's default */
	CHECK_EQ(sto_kv_flush(), STO_OK);
	CHECK_EQ(be.saves, saves + 1);
	CHECK(strcmp(be.last_key, "settings/display/brightness") == 0);
	CHECK_EQ(stored_byte("display/brightness"), s_display_defaults.brightness);
	CHECK_EQ(stored_byte("display/glass"), 1);

	/* Clean now: loading again fixes, and writes, nothing */
	saves = be.saves;
	wait_reload();
	CHECK_EQ(sto_kv_flush(), STO_OK);
	CHECK_EQ(be.saves, saves);
	CHECK_EQ(display_now().glass, 1);

	/* Two fields out of range: both at their defaults and written, the other two as stored */
	store_display(150, 0, 5, 40);
	saves = be.saves;
	wait_reload();
	d = display_now();
	CHECK(d.brightness == s_display_defaults.brightness && d.raise_to_wake == 0 &&
	      d.glass == s_display_defaults.glass && d.timeout_s == 40);
	CHECK_EQ(sto_kv_flush(), STO_OK);
	CHECK_EQ(be.saves, saves + 2);
	CHECK_EQ(stored_byte("display/brightness"), s_display_defaults.brightness);
	CHECK_EQ(stored_byte("display/glass"), s_display_defaults.glass);
	CHECK_EQ(stored_byte("display/raise_to_wake"), 0);

	/* A command still fails whole when a marked field is out of range */
	d.brightness = 30;
	d.raise_to_wake = 2;
	CHECK_EQ(set_display(BIT(DC_DISPLAY_BRIGHTNESS) | BIT(DC_DISPLAY_RAISE_TO_WAKE), &d),
		 DC_EINVAL);
	CHECK_EQ(display_now().brightness, s_display_defaults.brightness);
	CHECK_EQ(sto_kv_flush(), STO_OK);
}

static int set_time(uint32_t mask, const char *zone, uint8_t automatic)
{
	struct dc_settings_time_set a = { .mask = mask, .v = { .automatic = automatic } };

	strncpy(a.v.zone, zone, sizeof(a.v.zone) - 1);
	return call(&dc_settings_time_set, &a, sizeof(a));
}

static struct dc_settings_time time_now(void)
{
	struct dc_settings_time t;

	CHECK_EQ(dc_read(&dc_settings_time, &t, sizeof(t)), DC_OK);
	return t;
}

/*
 * Who sets the clock: on or off, apart from the zone, and kept. A watch that has stored a zone and
 * was given the switch by a later firmware has it on, with its zone as it was
 */
void test_settings_automatic(void)
{
	const uint8_t bad = 2;
	struct dc_settings_time t;
	uint32_t saves;

	CHECK_EQ(set_time(BIT(DC_TIME_ZONE) | BIT(DC_TIME_AUTOMATIC), "Asia/Tokyo", 1), DC_OK);
	CHECK_EQ(sto_kv_flush(), STO_OK);
	saves = be.saves;
	CHECK_EQ(set_time(BIT(DC_TIME_AUTOMATIC), "", 0), DC_OK);
	t = time_now();
	CHECK(strcmp(t.zone, "Asia/Tokyo") == 0 && t.automatic == 0);
	/* Neither on nor off, alone or with a zone that is one; and a zone leaves the switch */
	CHECK_EQ(set_time(BIT(DC_TIME_AUTOMATIC), "", 2), DC_EINVAL);
	CHECK_EQ(set_time(BIT(DC_TIME_AUTOMATIC) | BIT(DC_TIME_ZONE), "Asia/Seoul", 255),
		 DC_EINVAL);
	CHECK_EQ(set_time(BIT(DC_TIME_AUTOMATIC + 1), "", 1), DC_EINVAL);
	t = time_now();
	CHECK(strcmp(t.zone, "Asia/Tokyo") == 0 && t.automatic == 0);
	CHECK_EQ(set_time(BIT(DC_TIME_ZONE), "Asia/Seoul", 1), DC_OK);
	t = time_now();
	CHECK(strcmp(t.zone, "Asia/Seoul") == 0 && t.automatic == 0);

	/* A key of its own, and it comes back from the flash */
	CHECK_EQ(sto_kv_flush(), STO_OK);
	CHECK_EQ(be.saves, saves + 2);
	CHECK_EQ(stored_byte("time/automatic"), 0);
	wait_reload();
	CHECK_EQ(time_now().automatic, 0);

	/* What an older firmware has stored: the zone alone */
	CHECK_EQ(sto_kv_delete("settings/time/automatic"), STO_OK);
	CHECK_EQ(sto_kv_flush(), STO_OK);
	wait_reload();
	t = time_now();
	CHECK(strcmp(t.zone, "Asia/Seoul") == 0 && t.automatic == 1);

	/* Neither on nor off on the flash: the default, written back, and the zone stays */
	CHECK_EQ(sto_kv_save("settings/time/automatic", &bad, 1), STO_OK);
	CHECK_EQ(sto_kv_flush(), STO_OK);
	wait_reload();
	t = time_now();
	CHECK(strcmp(t.zone, "Asia/Seoul") == 0 && t.automatic == 1);
	CHECK_EQ(sto_kv_flush(), STO_OK);
	CHECK_EQ(stored_byte("time/automatic"), 1);
	/* As the groups after this one expect it */
	CHECK_EQ(set_time(BIT(DC_TIME_ZONE), "Europe/Paris", 1), DC_OK);
	CHECK_EQ(sto_kv_flush(), STO_OK);
}

static int set_locale(uint32_t mask, const char *language, uint8_t hour12)
{
	struct dc_settings_locale_set a = { .mask = mask, .v = { .hour12 = hour12 } };

	strncpy(a.v.language, language, sizeof(a.v.language));
	return call(&dc_settings_locale_set, &a, sizeof(a));
}

static struct dc_settings_locale locale_now(void)
{
	struct dc_settings_locale l;

	CHECK_EQ(dc_read(&dc_settings_locale, &l, sizeof(l)), DC_OK);
	return l;
}

/*
 * The locale: what it takes, what it refuses, and a stored language not of a pack name's form
 * going back to the default
 */
void test_settings_locale(void)
{
	struct dc_settings_locale l;
	/* The field's size, as stored: one of another size would take the default anyway */
	char bad[sizeof(l.language)] = "ZH";
	uint32_t saves = be.saves;

	CHECK_EQ(set_locale(BIT(DC_LOCALE_LANGUAGE), "zh", 0), DC_OK);
	l = locale_now();
	CHECK(strcmp(l.language, "zh") == 0 && l.hour12 == 1);
	CHECK_EQ(set_locale(BIT(DC_LOCALE_HOUR12), "", 0), DC_OK);
	CHECK_EQ(locale_now().hour12, 0);
	CHECK_EQ(set_locale(BIT(DC_LOCALE_LANGUAGE), "zh-hans", 0), DC_OK);

	/* Not a pack's name: empty, upper case, a space; the clock format is 0 or 1 */
	CHECK_EQ(set_locale(BIT(DC_LOCALE_LANGUAGE), "", 0), DC_EINVAL);
	CHECK_EQ(set_locale(BIT(DC_LOCALE_LANGUAGE), "EN", 0), DC_EINVAL);
	CHECK_EQ(set_locale(BIT(DC_LOCALE_LANGUAGE), "e n", 0), DC_EINVAL);
	CHECK_EQ(set_locale(BIT(DC_LOCALE_HOUR12), "", 2), DC_EINVAL);
	l = locale_now();
	CHECK(strcmp(l.language, "zh-hans") == 0 && l.hour12 == 0);

	/* language and hour12, a key each */
	CHECK_EQ(sto_kv_flush(), STO_OK);
	CHECK_EQ(be.saves, saves + 2);

	/* All of it comes back from the flash */
	wait_reload();
	l = locale_now();
	CHECK(strcmp(l.language, "zh-hans") == 0 && l.hour12 == 0);

	/* A language stored upper case is not one: the default, written back; hour12 kept */
	CHECK_EQ(sto_kv_save("settings/locale/language", bad, sizeof(bad)), STO_OK);
	CHECK_EQ(sto_kv_flush(), STO_OK);
	wait_reload();
	l = locale_now();
	CHECK(strcmp(l.language, CONFIG_JANUS_SETTINGS_DEFAULT_LANG) == 0 && l.hour12 == 0);
	CHECK_EQ(sto_kv_flush(), STO_OK);
	CHECK(strcmp(be.last_key, "settings/locale/language") == 0);
}

static int set_locale_automatic(uint32_t mask, const char *language, uint8_t automatic)
{
	struct dc_settings_locale_set a = { .mask = BIT(DC_LOCALE_AUTOMATIC) | mask,
					    .v = { .automatic = automatic } };

	strncpy(a.v.language, language, sizeof(a.v.language));
	return call(&dc_settings_locale_set, &a, sizeof(a));
}

static bool locale_is(const char *language, uint8_t hour12, uint8_t automatic)
{
	struct dc_settings_locale l = locale_now();

	return strcmp(l.language, language) == 0 && l.hour12 == hour12 && l.automatic == automatic;
}

/*
 * Whose the language is, the phone's or the user's: changed alone or with a language, never by a
 * language alone. A watch whose firmware did not know the field yet has stored a language and
 * hour12: both stay, and the language is the phone's from then on.
 */
void test_settings_locale_automatic(void)
{
	const uint8_t bad = 2;
	uint32_t saves;

	CHECK(locale_is("en", 0, 1));
	CHECK_EQ(sto_kv_flush(), STO_OK);
	saves = be.saves;
	CHECK_EQ(set_locale_automatic(BIT(DC_LOCALE_LANGUAGE), "zh", 0), DC_OK);
	CHECK(locale_is("zh", 0, 0));
	/* Neither on nor off, alone or with a language that is one */
	CHECK_EQ(set_locale_automatic(0, "", 2), DC_EINVAL);
	CHECK_EQ(set_locale_automatic(BIT(DC_LOCALE_LANGUAGE), "en", 255), DC_EINVAL);
	CHECK_EQ(set_locale(BIT(DC_LOCALE_AUTOMATIC + 1), "", 0), DC_EINVAL);
	CHECK(locale_is("zh", 0, 0));
	/* And a switch that is one does not go on with a language that is none */
	CHECK_EQ(set_locale_automatic(BIT(DC_LOCALE_LANGUAGE), "EN", 1), DC_EINVAL);
	CHECK(locale_is("zh", 0, 0));

	/* A key of its own, and it comes back from the flash */
	CHECK_EQ(sto_kv_flush(), STO_OK);
	CHECK_EQ(be.saves, saves + 2);
	CHECK_EQ(stored_byte("locale/automatic"), 0);
	wait_reload();
	CHECK(locale_is("zh", 0, 0));

	/* What an older firmware has stored: language and hour12 alone */
	CHECK_EQ(sto_kv_delete("settings/locale/automatic"), STO_OK);
	CHECK_EQ(sto_kv_flush(), STO_OK);
	wait_reload();
	CHECK(locale_is("zh", 0, 1));

	/* Neither on nor off on the flash: the default, written back, and the rest stays */
	CHECK_EQ(sto_kv_save("settings/locale/automatic", &bad, 1), STO_OK);
	CHECK_EQ(sto_kv_flush(), STO_OK);
	wait_reload();
	CHECK(locale_is("zh", 0, 1));
	CHECK_EQ(sto_kv_flush(), STO_OK);
	CHECK_EQ(stored_byte("locale/automatic"), 1);

	CHECK_EQ(set_locale(BIT(DC_LOCALE_LANGUAGE), "en", 0), DC_OK);
	CHECK_EQ(sto_kv_flush(), STO_OK);
}

/* Set the name to the size bytes at name, as they are: a NUL among them or not */
static int set_name_bytes(uint32_t mask, const char *name, size_t size)
{
	struct dc_settings_device_set a = { .mask = mask };

	memcpy(a.v.name, name, size);
	return call(&dc_settings_device_set, &a, sizeof(a));
}

static int set_name(const char *name)
{
	return set_name_bytes(BIT(DC_DEVICE_NAME), name, strlen(name) + 1);
}

static struct dc_settings_device device_now(void)
{
	struct dc_settings_device d;

	CHECK_EQ(dc_read(&dc_settings_device, &d, sizeof(d)), DC_OK);
	return d;
}

/*
 * The device's name: UTF-8 in any script, not empty, without control characters. What it
 * refuses changes nothing; what it takes is stored and comes back from the flash; a stored name
 * that is not one goes back to the default.
 */
void test_settings_device(void)
{
	/* "My " and U+624B U+8868, "watch" in Chinese */
	static const char zh[] = "My \xe6\x89\x8b\xe8\xa1\xa8";
	/* U+00A0, just past the C1 controls; U+1F600, four bytes */
	static const char edges[] = "a\xc2\xa0z\xf0\x9f\x98\x80";
	/* 31 bytes and the NUL: the whole field */
	static const char longest[] = "abcdefghijklmnopqrstuvwxyz01234";
	static const char *const bad[] = {
		/* Empty */
		"",
		/* Control characters: C0, U+007F and C1 (U+0085, U+009F) */
		"Janus\x01",
		"Janus\x1f",
		"Janus\tWatch",
		"Janus\nWatch",
		"Janus\x7f",
		"Janus\xc2\x85",
		"Janus\xc2\x9f",
		/* Not UTF-8: a lone continuation byte, sequences cut short by the end or a space */
		"Janus\x80",
		"Janus\xe6\x89",
		"\xe6\x89 A",
		"\xf0\x9f\x98 A",
		/* Overlong '/' and U+0800, a surrogate, past U+10FFFF, five bytes, 0xff */
		"\xc0\xaf",
		"\xe0\x80\xaf",
		"\xf0\x80\xa0\x80",
		"\xed\xa0\x80",
		"\xf4\x90\x80\x80",
		"\xf8\x88\x80\x80\x80",
		"\xff",
	};
	struct dc_settings_device d;
	/* Not terminated within the field */
	char unterminated[sizeof(d.name)];
	/* Stored as the field is, its size: not a name, cut short in the middle of U+624B */
	char stored[sizeof(d.name)] = "Watch \xe6\x89";
	uint32_t saves = be.saves;

	CHECK_EQ(set_name(zh), DC_OK);
	CHECK(strcmp(device_now().name, zh) == 0);
	CHECK_EQ(set_name(edges), DC_OK);
	CHECK(strcmp(device_now().name, edges) == 0);
	CHECK_EQ(set_name(longest), DC_OK);
	CHECK(strcmp(device_now().name, longest) == 0);
	CHECK_EQ(set_name(zh), DC_OK);

	for (size_t i = 0; i < DC_ARRAY_SIZE(bad); i++) {
		if (set_name(bad[i]) != DC_EINVAL)
			printf("  bad name %u taken\n", (unsigned int)i);
		CHECK(strcmp(device_now().name, zh) == 0);
	}
	memset(unterminated, 'a', sizeof(unterminated));
	CHECK_EQ(set_name_bytes(BIT(DC_DEVICE_NAME), unterminated, sizeof(unterminated)),
		 DC_EINVAL);
	/* The mask, as for every set command: nothing marked, a bit past the one field */
	CHECK_EQ(set_name_bytes(0, longest, sizeof(longest)), DC_EINVAL);
	CHECK_EQ(set_name_bytes(BIT(DC_DEVICE_NAME + 1), longest, sizeof(longest)), DC_EINVAL);
	CHECK(strcmp(device_now().name, zh) == 0);

	/* One key, written once with the last name */
	CHECK_EQ(sto_kv_flush(), STO_OK);
	CHECK_EQ(be.saves, saves + 1);
	CHECK(strcmp(be.last_key, "settings/device/name") == 0);

	/* It comes back from the flash */
	wait_reload();
	CHECK(strcmp(device_now().name, zh) == 0);

	/* A stored name that is not one: the default, written back */
	CHECK_EQ(sto_kv_save("settings/device/name", stored, sizeof(stored)), STO_OK);
	CHECK_EQ(sto_kv_flush(), STO_OK);
	saves = be.saves;
	wait_reload();
	CHECK(strcmp(device_now().name, CONFIG_JANUS_DEVICE_NAME) == 0);
	CHECK_EQ(sto_kv_flush(), STO_OK);
	CHECK_EQ(be.saves, saves + 1);
	CHECK(strcmp(be.last_key, "settings/device/name") == 0);
}

static int set_sit(uint32_t mask, uint16_t from_min, uint16_t to_min)
{
	const struct dc_settings_sit_set a = {
		.mask = mask,
		.v = { .on = 1, .interval_min = 90, .from_min = from_min, .to_min = to_min },
	};

	return call(&dc_settings_sit_set, &a, sizeof(a));
}

static bool sit_is(uint8_t on, uint16_t interval_min, uint16_t from_min, uint16_t to_min)
{
	struct dc_settings_sit s;

	return dc_read(&dc_settings_sit, &s, sizeof(s)) == DC_OK && s.on == on &&
	       s.interval_min == interval_min && s.from_min == from_min && s.to_min == to_min;
}

/*
 * The reminder to get up: the two moments of its period differ and lie in a day, whichever of them
 * a command has, and what somebody chose is there after a restart
 */
void test_settings_sit(void)
{
	const uint32_t both = BIT(DC_SIT_FROM_MIN) | BIT(DC_SIT_TO_MIN);
	const uint16_t beyond = 5000, morning = 9 * 60, evening = 21 * 60, hour = 60;
	const uint8_t neither = 2, off = 0;
	struct dc_settings_sit_set a = { .mask = BIT(DC_SIT_INTERVAL_MIN) };

	CHECK(sit_is(0, 60, 9 * 60, 21 * 60));
	CHECK_EQ(set_sit(both, 600, 600), DC_EINVAL);
	CHECK_EQ(set_sit(both, 1440, 600), DC_EINVAL);
	CHECK_EQ(set_sit(both, 600, 1440), DC_EINVAL);
	CHECK_EQ(set_sit(BIT(DC_SIT_FROM_MIN), 21 * 60, 0), DC_EINVAL);
	CHECK_EQ(set_sit(BIT(DC_SIT_TO_MIN), 0, 9 * 60), DC_EINVAL);
	a.v.interval_min = DC_SIT_INTERVAL_LEAST - 1;
	CHECK_EQ(call(&dc_settings_sit_set, &a, sizeof(a)), DC_EINVAL);
	a.v.interval_min = DC_SIT_INTERVAL_MOST + 1;
	CHECK_EQ(call(&dc_settings_sit_set, &a, sizeof(a)), DC_EINVAL);
	CHECK(sit_is(0, 60, 9 * 60, 21 * 60));
	a.v.interval_min = DC_SIT_INTERVAL_MOST;
	CHECK_EQ(call(&dc_settings_sit_set, &a, sizeof(a)), DC_OK);
	CHECK(sit_is(0, DC_SIT_INTERVAL_MOST, 9 * 60, 21 * 60));
	/* The switch alone, a period that goes over midnight, and both after a restart */
	CHECK_EQ(set_sit(BIT(DC_SIT_ON) | BIT(DC_SIT_INTERVAL_MIN), 0, 0), DC_OK);
	CHECK(sit_is(1, 90, 9 * 60, 21 * 60));
	CHECK_EQ(set_sit(both, 1439, 0), DC_OK);
	CHECK_EQ(sto_kv_flush(), STO_OK);
	wait_reload();
	CHECK(sit_is(1, 90, 1439, 0));

	/* One stored out of range takes the other one along: its default alone could equal it. A
	 * switch that says neither is off */
	CHECK_EQ(sto_kv_save("settings/sit/from_min", &beyond, 2), STO_OK);
	CHECK_EQ(sto_kv_save("settings/sit/to_min", &morning, 2), STO_OK);
	CHECK_EQ(sto_kv_save("settings/sit/on", &neither, 1), STO_OK);
	CHECK_EQ(sto_kv_flush(), STO_OK);
	wait_reload();
	CHECK(sit_is(0, 90, 9 * 60, 21 * 60));

	/* As a new watch, for the groups after this one */
	CHECK_EQ(sto_kv_save("settings/sit/on", &off, 1), STO_OK);
	CHECK_EQ(sto_kv_save("settings/sit/interval_min", &hour, 2), STO_OK);
	CHECK_EQ(sto_kv_save("settings/sit/from_min", &morning, 2), STO_OK);
	CHECK_EQ(sto_kv_save("settings/sit/to_min", &evening, 2), STO_OK);
	CHECK_EQ(sto_kv_flush(), STO_OK);
	wait_reload();
	CHECK(sit_is(0, 60, 9 * 60, 21 * 60));
}

/* The heart rate through the day: on until it is turned off, and then off after a restart too */
void test_settings_heart(void)
{
	struct dc_settings_heart_set a = { .mask = BIT(DC_HEART_ON), .v = { .on = 2 } };
	struct dc_settings_heart h;
	const uint8_t neither = 2, on = 1;

	CHECK_EQ(call(&dc_settings_heart_set, &a, sizeof(a)), DC_EINVAL);
	a.v.on = 0;
	CHECK_EQ(call(&dc_settings_heart_set, &a, sizeof(a)), DC_OK);
	CHECK_EQ(sto_kv_flush(), STO_OK);
	wait_reload();
	CHECK(dc_read(&dc_settings_heart, &h, sizeof(h)) == DC_OK && h.on == 0);
	/* One stored that is neither: on, as on a new watch, and for the groups after this one */
	CHECK_EQ(sto_kv_save("settings/heart/on", &neither, 1), STO_OK);
	CHECK_EQ(sto_kv_flush(), STO_OK);
	wait_reload();
	CHECK(dc_read(&dc_settings_heart, &h, sizeof(h)) == DC_OK && h.on == 1);
	CHECK_EQ(sto_kv_save("settings/heart/on", &on, 1), STO_OK);
	CHECK_EQ(sto_kv_flush(), STO_OK);
}

static int set_quiet(uint32_t mask, uint16_t from_min, uint16_t to_min)
{
	const struct dc_settings_quiet_set a = {
		.mask = mask,
		.v = { .automatic = 1, .from_min = from_min, .to_min = to_min },
	};

	return call(&dc_settings_quiet_set, &a, sizeof(a));
}

static bool quiet_is(uint8_t automatic, uint16_t from_min, uint16_t to_min)
{
	struct dc_settings_quiet q;

	return dc_read(&dc_settings_quiet, &q, sizeof(q)) == DC_OK && q.automatic == automatic &&
	       q.from_min == from_min && q.to_min == to_min;
}

/* The two moments of a period differ and lie in a day, whichever of them a command has */
void test_settings_periods(void)
{
	const uint32_t both = BIT(DC_QUIET_FROM_MIN) | BIT(DC_QUIET_TO_MIN);
	const uint16_t beyond = 5000, night = 22 * 60;

	CHECK(quiet_is(0, 22 * 60, 7 * 60));
	CHECK_EQ(set_quiet(both, 600, 600), DC_EINVAL);
	CHECK_EQ(set_quiet(both, 1440, 600), DC_EINVAL);
	CHECK_EQ(set_quiet(both, 600, 1440), DC_EINVAL);
	CHECK_EQ(set_quiet(BIT(DC_QUIET_FROM_MIN), 7 * 60, 0), DC_EINVAL);
	CHECK_EQ(set_quiet(BIT(DC_QUIET_TO_MIN), 0, 22 * 60), DC_EINVAL);
	CHECK(quiet_is(0, 22 * 60, 7 * 60));
	CHECK_EQ(set_quiet(BIT(DC_QUIET_AUTOMATIC), 0, 0), DC_OK);
	CHECK(quiet_is(1, 22 * 60, 7 * 60));
	CHECK_EQ(set_quiet(both, 0, 1439), DC_OK);
	CHECK(quiet_is(1, 0, 1439));

	/* One stored out of range takes the other one along: its default alone could equal it */
	CHECK_EQ(sto_kv_save("settings/quiet/from_min", &beyond, 2), STO_OK);
	CHECK_EQ(sto_kv_save("settings/quiet/to_min", &night, 2), STO_OK);
	CHECK_EQ(sto_kv_flush(), STO_OK);
	wait_reload();
	CHECK(quiet_is(1, 22 * 60, 7 * 60));
}
