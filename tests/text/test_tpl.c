// SPDX-License-Identifier: GPL-3.0-only
/*
 * Copyright (c) 2026 Troy Mitchell <me@troy-y.org>
 *
 * Templates: references, formats, braces, broken templates; and the filters.
 */
#include "harness.h"

#include "gui/text.h"
#include "text/text.h"

void test_tpl(void)
{
	struct tpl t;
	char err[96];

	text_set_language("en");
	lv_subject_set_int(s_num, 7);
	lv_subject_set_string(s_str, "abc");

	CHECK_STR(render("n={t.num}"), "n=7");
	/* Strings are padded like numbers, on the left, counting characters rather than bytes */
	CHECK_STR(render("{t.num:02}|{t.num:3}|{t.str:5}|"), "07|  7|  abc|");
	lv_subject_set_string(s_str, "心率");
	CHECK_STR(render("{t.str:3}"), " 心率");
	lv_subject_set_string(s_str, "abc");
	CHECK_STR(render("{{literal}} {t.str}"), "{literal} abc");
	CHECK_STR(render("no references"), "no references");
	CHECK_STR(render(""), "");
	/* The local value */
	{
		char buf[16];

		CHECK_EQ(gui_text_render("{n}/{n:03}", 42, buf, sizeof(buf)), 6);
		CHECK_STR(buf, "42/042");
	}

	/* A template names each subject once, however often it refers to it */
	CHECK_EQ(tpl_compile(&t, "{t.num} {t.str} {t.num|h12} {n}", NULL, err, sizeof(err)), 0);
	{
		lv_subject_t *subj[4];

		CHECK_EQ(tpl_subjects(&t, subj, 4), 2);
		CHECK(subj[0] == s_num && subj[1] == s_str);
	}
	tpl_free(&t);

	/* What it is filled in again for besides: the 12 hour setting */
	CHECK_EQ(tpl_compile(&t, "{t.num|clock}", NULL, err, sizeof(err)), 0);
	CHECK_EQ(t.deps, TPL_DEP_HOUR12);
	tpl_free(&t);
	CHECK_EQ(tpl_compile(&t, "{t.num|floor:60|mod:24}", NULL, err, sizeof(err)), 0);
	CHECK_EQ(t.deps, 0);
	tpl_free(&t);

	CHECK_EQ(tpl_compile(&t, "{no.such.name}", NULL, err, sizeof(err)), -1);
	CHECK(strstr(err, "unknown name") != NULL);
	CHECK_EQ(tpl_compile(&t, "{t.num|nofilter}", NULL, err, sizeof(err)), -1);
	CHECK(strstr(err, "unknown filter") != NULL);
	CHECK_EQ(tpl_compile(&t, "{t.num|div}", NULL, err, sizeof(err)), -1);
	CHECK(strstr(err, "wrong number of arguments") != NULL);
	CHECK_EQ(tpl_compile(&t, "{t.num|weekday:1}", NULL, err, sizeof(err)), -1);
	CHECK(strstr(err, "wrong number of arguments") != NULL);
	CHECK_EQ(tpl_compile(&t, "{t.num|h12|h12|h12|h12}", NULL, err, sizeof(err)), -1);
	CHECK(strstr(err, "too many filters") != NULL);
	CHECK_EQ(tpl_compile(&t, "{t.num:x}", NULL, err, sizeof(err)), -1);
	CHECK(strstr(err, "bad format") != NULL);
	CHECK_EQ(tpl_compile(&t, "{}", NULL, err, sizeof(err)), -1);
	CHECK_EQ(tpl_compile(&t, "{t.num", NULL, err, sizeof(err)), -1);
	CHECK(strstr(err, "unterminated") != NULL);
	CHECK_EQ(tpl_compile(&t, "a } b", NULL, err, sizeof(err)), -1);
	CHECK(strstr(err, "unmatched") != NULL);
	/* What does not compile renders as it is */
	CHECK_STR(render("{t.num"), "{t.num");

	/* Literal text longer than the compiler's buffer for it is not cut */
	{
		char src[400], out[512];

		memset(src, 'x', sizeof(src) - 1);
		src[sizeof(src) - 1] = '\0';
		CHECK_EQ(tpl_compile(&t, src, NULL, err, sizeof(err)), 0);
		CHECK_EQ(tpl_render(&t, 0, out, sizeof(out), 0), sizeof(src) - 1);
		tpl_free(&t);
		/* and rendering stops at the end of the buffer */
		CHECK_EQ(gui_text_render(src, 0, out, 100), 99);
	}
}

void test_filters(void)
{
	char buf[64];

	text_set_face_dir("S:test/face/");
	text_set_language("en");
	lv_subject_set_int(s_wday, 3);
	CHECK_STR(render("{t.wday|weekday}"), "Wed");
	/* The watch face's word wins */
	lv_subject_set_int(s_wday, 2);
	CHECK_STR(render("{t.wday|weekday}"), "Tuesday");
	lv_subject_set_int(s_num, 11);
	CHECK_STR(render("{t.num|month}"), "Nov");
	text_set_language("zh");
	CHECK_STR(render("{t.wday|weekday}"), "星期二");
	CHECK_STR(render("{t.num|month}"), "11月");
	text_set_face_dir(NULL);
	CHECK_STR(render("{t.wday|weekday}"), "周二");

	/* enum looks a number, or a word, up under a prefix */
	lv_subject_set_int(s_num, 1);
	CHECK_STR(render("{t.num|enum:month}"), "1月");
	lv_subject_set_string(s_str, "title");
	text_set_face_dir("S:test/face/");
	CHECK_STR(render("{t.str|enum:face}"), "测试表盘");
	text_set_face_dir(NULL);

	/* The 12 hour clock: hour and ampm follow the setting, h12 does not */
	lv_subject_set_int(s_num, 15);
	lv_subject_set_int(s_hour12, 0);
	CHECK_STR(render("{t.num|hour}{t.num|ampm}"), "15");
	CHECK_STR(render("{t.num|h12}"), "3");
	lv_subject_set_int(s_hour12, 1);
	CHECK_STR(render("{t.num|hour} {t.num|ampm}"), "3 下午");
	lv_subject_set_int(s_num, 0);
	CHECK_STR(render("{t.num|hour} {t.num|ampm}"), "12 上午");
	lv_subject_set_int(s_num, 12);
	CHECK_STR(render("{t.num:02|hour} {t.num|ampm}"), "12 下午");
	text_set_language("en");
	lv_subject_set_int(s_num, 22);
	CHECK_STR(render("{t.num|hour}:{t.num|h12} {t.num|ampm}"), "10:10 PM");
	lv_subject_set_int(s_hour12, 0);
	CHECK_STR(render("{t.num|hour}:{t.num|h12}"), "22:10");

	/* A minute of the day: as the clock shows it, and in its parts. The space before an AM that
	 * is not there goes with it, and what is around the filter stays */
	lv_subject_set_int(s_num, 1325);
	CHECK_STR(render("{t.num|clock}"), "22:05");
	CHECK_STR(render("{t.num|clock} "), "22:05 ");
	CHECK_STR(render("{t.num:6|clock}"), " 22:05");
	CHECK_STR(render("{t.num|floor:60}:{t.num:02|mod:60}"), "22:05");
	lv_subject_set_int(s_hour12, 1);
	CHECK_STR(render("{t.num|clock}"), "10:05 PM");
	text_set_language("zh");
	CHECK_STR(render("{t.num|clock}"), "下午10:05");
	/* The space before a time goes between two words of Chinese, and only there */
	CHECK_STR(render("到明天 {t.num|clock} 开启"), "到明天下午10:05 开启");
	CHECK_STR(render("a {t.num|clock}"), "a 下午10:05");
	CHECK_STR(render(" {t.num|clock}"), " 下午10:05");
	CHECK_STR(render("到 {t.num|ampm}"), "到 下午");
	lv_subject_set_int(s_hour12, 0);
	CHECK_STR(render("到明天 {t.num|clock} 开启"), "到明天 22:05 开启");
	lv_subject_set_int(s_hour12, 1);
	text_set_language("en");
	lv_subject_set_int(s_num, 0);
	CHECK_STR(render("{t.num|clock}"), "12:00 AM");
	lv_subject_set_int(s_hour12, 0);
	CHECK_STR(render("{t.num|clock}"), "0:00");
	/* Rounded down, also below 0, and never divided by nothing */
	lv_subject_set_int(s_num, -61);
	CHECK_STR(render("{t.num|floor:60} {t.num|mod:60}"), "-2 59");
	CHECK_STR(render("{t.num|floor:0} {t.num|mod:0}"), "0 0");
	lv_subject_set_int(s_num, 45);
	CHECK_STR(render("{t.num|span:ago.now}"), "45 s");
	lv_subject_set_int(s_num, 90);
	CHECK_STR(render("{t.num|span:ago.now}"), "90 s");
	lv_subject_set_int(s_num, 120);
	CHECK_STR(render("{t.num|span:ago.now}"), "2 min");
	lv_subject_set_int(s_num, 5400);
	CHECK_STR(render("{t.num|span:ago.now}"), "90 min");
	lv_subject_set_int(s_num, 7200);
	CHECK_STR(render("{t.num|span:ago.now}"), "2 h");
	lv_subject_set_int(s_num, 0);
	CHECK_STR(render("{t.num|span:ago.now}"), "now");

	/* Fixed point division, rounded half away from zero */
	lv_subject_set_int(s_num, 6149);
	CHECK_STR(render("{t.num|div:1000:1}"), "6.1");
	lv_subject_set_int(s_num, 6150);
	CHECK_STR(render("{t.num|div:1000:1}"), "6.2");
	lv_subject_set_int(s_num, -1250);
	CHECK_STR(render("{t.num|div:1000:2}"), "-1.25");
	CHECK_STR(render("{t.num|div:1000:0}"), "-1");
	CHECK_STR(render("{t.num|div:0:1}"), "?");

	/* Sizes in KiB: whole KB; MB and GB to one decimal, rounded, a 0 left out */
	{
		static const struct {
			int64_t kib;
			const char *text;
		} sizes[] = {
			{ 0, "0 KB" },
			{ 1, "1 KB" },
			{ 1023, "1023 KB" },
			{ 1024, "1 MB" },
			{ 1536, "1.5 MB" },
			/* 1.0498 and 1.0508 */
			{ 1075, "1 MB" },
			{ 1076, "1.1 MB" },
			/* 1.25: a half goes up */
			{ 1280, "1.3 MB" },
			{ 12698, "12.4 MB" },
			{ 16384, "16 MB" },
			/* 1023.949, then 1023.950, which rounds up into the next unit */
			{ 1048524, "1023.9 MB" },
			{ 1048525, "1 GB" },
			{ 1048575, "1 GB" },
			{ 1048576, "1 GB" },
			{ 1572864, "1.5 GB" },
			/* 9.95: rounds up to a whole number */
			{ 10433332, "10 GB" },
			/* There is no larger unit */
			{ INT32_MAX, "2048 GB" },
			{ -5, "0 KB" },
		};

		for (size_t i = 0; i < ARRAY_LEN(sizes); i++) {
			gui_text_render("{n|bytes}", sizes[i].kib, buf, sizeof(buf));
			CHECK_STR(buf, sizes[i].text);
		}
	}
	lv_subject_set_int(s_num, 12698);
	CHECK_STR(render("{t.num|bytes} / {t.num:10|bytes}"), "12.4 MB /    12.4 MB");
	text_set_language("zh");
	CHECK_STR(render("{t.num|bytes}"), "12.4 MB");
	/* The unit and the separator are the packs', the watch face's first */
	text_set_face_dir("S:test/face/");
	CHECK_STR(render("{t.num|bytes}"), "12,4 MB");
	lv_subject_set_int(s_num, 1023);
	CHECK_STR(render("{t.num|bytes}"), "1023 千");
	text_set_face_dir(NULL);
	text_set_language("en");

	/* Thousands set apart, from the first four digits on */
	{
		static const struct {
			int32_t n;
			const char *text;
		} numbers[] = {
			{ 0, "0" },	     { 999, "999" },	    { 1000, "1,000" },
			{ 12345, "12,345" }, { 100000, "100,000" }, { INT32_MAX, "2,147,483,647" },
			{ -999, "-999" },    { -1000, "-1,000" },
		};

		for (size_t i = 0; i < ARRAY_LEN(numbers); i++) {
			gui_text_render("{n|group}", numbers[i].n, buf, sizeof(buf));
			CHECK_STR(buf, numbers[i].text);
		}
	}
	lv_subject_set_int(s_num, 8000);
	CHECK_STR(render("{t.num:7|group}"), "  8,000");
	text_set_language("zh");
	CHECK_STR(render("{t.num|group}"), "8,000");
	text_set_face_dir("S:test/face/");
	CHECK_STR(render("{t.num|group}"), "8.000");
	text_set_face_dir(NULL);
	text_set_language("en");

	/* Plurals: English has one and other, Chinese only other */
	lv_subject_set_int(s_epoch, 1000000);
	gui_text_render("{n|ago}", 1000000 - 59, buf, sizeof(buf));
	CHECK_STR(buf, "now");
	gui_text_render("{n|ago}", 1000000 - 60, buf, sizeof(buf));
	CHECK_STR(buf, "1 minute ago");
	gui_text_render("{n|ago}", 1000000 - 150, buf, sizeof(buf));
	CHECK_STR(buf, "2 minutes ago");
	gui_text_render("{n|ago}", 1000000 - 7200, buf, sizeof(buf));
	CHECK_STR(buf, "2 hours ago");
	gui_text_render("{n|ago}", 1000000 - 86400, buf, sizeof(buf));
	CHECK_STR(buf, "yesterday");
	text_set_language("zh");
	gui_text_render("{n|ago}", 1000000 - 60, buf, sizeof(buf));
	CHECK_STR(buf, "1 分钟前");
	/* A time in the future is now */
	gui_text_render("{n|ago}", 1000000 + 500, buf, sizeof(buf));
	CHECK_STR(buf, "刚刚");
	lv_subject_set_int(s_num, 1);
	text_set_language("en");
	CHECK_STR(render("{t.num|plural:ago.hours}"), "1 hour ago");
	lv_subject_set_int(s_num, 3);
	CHECK_STR(render("{t.num|plural:ago.hours}"), "3 hours ago");

	/* An entry of the system's: the time, 12 hour or not */
	lv_subject_set_int(s_hour, 22);
	lv_subject_set_int(s_minute, 9);
	lv_subject_set_int(s_hour12, 1);
	CHECK_STR(render("@time.hm"), "10:09");
	lv_subject_set_int(s_hour12, 0);
	CHECK_STR(render("@time.hm"), "22:09");
}
