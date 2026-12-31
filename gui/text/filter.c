// SPDX-License-Identifier: GPL-3.0-only
/*
 * Copyright (c) 2026 Troy Mitchell <me@troy-y.org>
 *
 * Template filters. Each turns the value on its way through a template into another: a number
 * into a word from the language packs, a time into "3 minutes ago", metres into kilometres.
 * Adding a filter here makes it available to every package.
 */
#include "gui/text.h"
#include "loader/loader.h"
#include "text/text.h"

#include <stdlib.h>
#include <string.h>

lv_subject_t *text_now_subject(void)
{
	return loader_subject_find(NULL, "time/clock.epoch");
}

lv_subject_t *text_hour12_subject(void)
{
	return loader_subject_find(NULL, "settings/locale.hour12");
}

static bool hour12(void)
{
	lv_subject_t *s = text_hour12_subject();

	return s && lv_subject_get_int(s) != 0;
}

/* The language pack entry "prefix.<value>": a number, or a word such as an app id */
static void word(struct tval *v, const char *prefix)
{
	char key[64];

	if (v->str)
		lv_snprintf(key, sizeof(key), "%s.%s", prefix, v->s);
	else
		lv_snprintf(key, sizeof(key), "%s.%lld", prefix, (long long)v->i);
	lv_snprintf(v->s, sizeof(v->s), "%s", gui_tr(key));
	v->str = true;
}

/* The plural form of entry key for n, itself rendered with {n} = n */
static void plural(struct tval *v, const char *key, int64_t n, int depth)
{
	char full[64];
	const char *entry;

	lv_snprintf(full, sizeof(full), "%s.%s", key, lang_plural(text_language(), n));
	entry = text_lookup(full);
	if (entry == NULL) {
		lv_snprintf(full, sizeof(full), "%s.other", key);
		entry = gui_tr(full);
	}
	tpl_render_string(entry, n, v->s, sizeof(v->s), depth);
	v->str = true;
}

static void f_weekday(struct tval *v, const struct tpl_filter *f, int depth)
{
	LV_UNUSED(f);
	LV_UNUSED(depth);
	word(v, "weekday");
}

static void f_month(struct tval *v, const struct tpl_filter *f, int depth)
{
	LV_UNUSED(f);
	LV_UNUSED(depth);
	word(v, "month");
}

static void f_enum(struct tval *v, const struct tpl_filter *f, int depth)
{
	LV_UNUSED(depth);
	word(v, f->arg[0]);
}

static int64_t to_h12(int64_t h)
{
	return h % 12 == 0 ? 12 : h % 12;
}

static void f_h12(struct tval *v, const struct tpl_filter *f, int depth)
{
	LV_UNUSED(f);
	LV_UNUSED(depth);
	v->i = to_h12(v->i);
}

/* The hour as the user wants it, 12 or 24 hour */
static void f_hour(struct tval *v, const struct tpl_filter *f, int depth)
{
	LV_UNUSED(f);
	LV_UNUSED(depth);
	if (hour12())
		v->i = to_h12(v->i);
}

/* "AM" or "PM" on the 12 hour clock, nothing on the 24 hour clock */
static void f_ampm(struct tval *v, const struct tpl_filter *f, int depth)
{
	LV_UNUSED(f);
	LV_UNUSED(depth);
	v->str = true;
	if (!hour12()) {
		v->s[0] = '\0';
		return;
	}
	lv_snprintf(v->s, sizeof(v->s), "%s", gui_tr(v->i < 12 ? "time.am" : "time.pm"));
}

/* How long ago a time in seconds since the epoch was, from the clock */
static void f_ago(struct tval *v, const struct tpl_filter *f, int depth)
{
	lv_subject_t *now = text_now_subject();
	int64_t d = now ? lv_subject_get_int(now) - v->i : 0;

	LV_UNUSED(f);
	if (d < 0)
		d = 0;
	if (d < 60) {
		lv_snprintf(v->s, sizeof(v->s), "%s", gui_tr("ago.now"));
		v->str = true;
	} else if (d < 3600) {
		plural(v, "ago.minutes", d / 60, depth);
	} else if (d < 86400) {
		plural(v, "ago.hours", d / 3600, depth);
	} else {
		plural(v, "ago.days", d / 86400, depth);
	}
}

/* "div:1000:1": divide, keeping that many decimals, rounded */
static void f_div(struct tval *v, const struct tpl_filter *f, int depth)
{
	int64_t d = strtoll(f->arg[0], NULL, 10);
	int dec = atoi(f->arg[1]);
	int64_t scale = 1, q, mag;

	LV_UNUSED(depth);
	if (d == 0 || dec < 0 || dec > 4) {
		lv_snprintf(v->s, sizeof(v->s), "?");
		v->str = true;
		return;
	}
	for (int i = 0; i < dec; i++)
		scale *= 10;
	/* Round half away from zero */
	q = v->i * scale;
	q = (q >= 0) == (d > 0) ? (q + llabs(d) / 2) / d : (q - llabs(d) / 2) / d;
	mag = llabs(q);
	if (dec == 0)
		lv_snprintf(v->s, sizeof(v->s), "%lld", (long long)q);
	else
		lv_snprintf(v->s, sizeof(v->s), "%s%lld.%0*lld", q < 0 ? "-" : "",
			    (long long)(mag / scale), dec, (long long)(mag % scale));
	v->str = true;
}

/* Whole parts of D below v, and what is left: of a minute of the day its hour and its minute */
static int64_t floor_by(int64_t v, const struct tpl_filter *f, int64_t *left)
{
	int64_t d = strtoll(f->arg[0], NULL, 10);
	int64_t q;

	if (d <= 0) {
		*left = 0;
		return 0;
	}
	q = v / d - (v % d < 0);
	*left = v - q * d;
	return q;
}

static void f_floor(struct tval *v, const struct tpl_filter *f, int depth)
{
	int64_t left;

	LV_UNUSED(depth);
	v->i = floor_by(v->i, f, &left);
}

static void f_mod(struct tval *v, const struct tpl_filter *f, int depth)
{
	LV_UNUSED(depth);
	(void)floor_by(v->i, f, &v->i);
}

/*
 * A local minute of the day as a clock shows it, "22:00" or "10:00 PM". Where the AM goes is the
 * language's to say, in the entry time.clock; the space beside it goes with it on the 24 hour
 * clock. An entry for Chinese has a space before the time, for its figures, and is without that
 * where the time begins with a word
 */
static void f_clock(struct tval *v, const struct tpl_filter *f, int depth)
{
	size_t n;

	LV_UNUSED(f);
	tpl_render_string(gui_tr("time.clock"), v->i, v->s, sizeof(v->s), depth);
	n = strlen(v->s);
	while (n > 0 && v->s[n - 1] == ' ')
		v->s[--n] = '\0';
	v->str = true;
}

/*
 * "span:KEY": a length in seconds in the largest unit that leaves nothing over, "90 s" and "2 min".
 * None at all is what the entry KEY says of it
 */
static void f_span(struct tval *v, const struct tpl_filter *f, int depth)
{
	const char *key = "span.s";
	int64_t n = v->i;

	if (n == 0) {
		key = f->arg[0];
	} else if (n % 3600 == 0) {
		key = "span.h";
		n /= 3600;
	} else if (n % 60 == 0) {
		key = "span.min";
		n /= 60;
	}
	tpl_render_string(gui_tr(key), n, v->s, sizeof(v->s), depth);
	v->str = true;
}

/*
 * A size in KiB in the largest unit of which there is at least one: whole KB, and MB or GB to one
 * decimal, rounded, a decimal of 0 left out. Each unit is worked out from the KiB, so nothing is
 * rounded twice, and a size that rounds up to 1024 MB is 1 GB. A negative size is 0.
 */
static void f_bytes(struct tval *v, const struct tpl_filter *f, int depth)
{
	static const char *const units[] = { "unit.kb", "unit.mb", "unit.gb" };
	int64_t kib = v->i > 0 ? v->i : 0;
	int64_t tenths = kib * 10, scale = 1;
	size_t unit = 0;

	LV_UNUSED(f);
	LV_UNUSED(depth);
	while (tenths >= 1024 * 10 && unit + 1 < ARRAY_LEN(units)) {
		unit++;
		scale *= 1024;
		tenths = (kib * 10 + scale / 2) / scale;
	}
	if (tenths % 10)
		lv_snprintf(v->s, sizeof(v->s), "%lld%s%lld %s", (long long)(tenths / 10),
			    gui_tr("num.decimal"), (long long)(tenths % 10), gui_tr(units[unit]));
	else
		lv_snprintf(v->s, sizeof(v->s), "%lld %s", (long long)(tenths / 10),
			    gui_tr(units[unit]));
	v->str = true;
}

/* A whole number with num.group between its thousands: "12,345" */
static void f_group(struct tval *v, const struct tpl_filter *f, int depth)
{
	const char *sep = gui_tr("num.group");
	char digits[24];
	size_t n, len = 0;

	LV_UNUSED(f);
	LV_UNUSED(depth);
	if (v->str)
		return;
	n = (size_t)lv_snprintf(digits, sizeof(digits), "%lld", llabs(v->i));
	v->s[0] = '\0';
	for (size_t i = 0; i < n; i++) {
		const char *before = i == 0 ? (v->i < 0 ? "-" : "") : (n - i) % 3 ? "" : sep;

		len += (size_t)lv_snprintf(&v->s[len], sizeof(v->s) - len, "%s%c", before,
					   digits[i]);
		if (len >= sizeof(v->s))
			break;
	}
	v->str = true;
}

static void f_plural(struct tval *v, const struct tpl_filter *f, int depth)
{
	plural(v, f->arg[0], v->i, depth);
}

static const struct text_filter s_filters[] = {
	{ "weekday", 0, 0, f_weekday },
	{ "month", 0, 0, f_month },
	{ "enum", 1, 0, f_enum },
	{ "h12", 0, 0, f_h12 },
	{ "hour", 0, TPL_DEP_HOUR12, f_hour },
	{ "ampm", 0, TPL_DEP_HOUR12, f_ampm },
	{ "ago", 0, TPL_DEP_NOW, f_ago },
	{ "clock", 0, TPL_DEP_HOUR12 | TPL_JOINS, f_clock },
	{ "div", 2, 0, f_div },
	{ "floor", 1, 0, f_floor },
	{ "mod", 1, 0, f_mod },
	{ "span", 1, 0, f_span },
	{ "bytes", 0, 0, f_bytes },
	{ "group", 0, 0, f_group },
	{ "plural", 1, 0, f_plural },
};

const struct text_filter *text_filter_find(const char *name)
{
	for (size_t i = 0; i < ARRAY_LEN(s_filters); i++) {
		if (strcmp(s_filters[i].name, name) == 0)
			return &s_filters[i];
	}
	return NULL;
}
