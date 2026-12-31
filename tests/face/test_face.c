// SPDX-License-Identifier: GPL-3.0-only
/*
 * Copyright (c) 2026 Troy Mitchell <me@troy-y.org>
 *
 * Face tests: the engine on the test's faces (sys/faces/). The default face, tdefault, is used
 * while no other was put on; its options and slots are changed through face/watchface_set,
 * checked against its face.txt; its elements show the things in its slots in the colours it
 * gives them, their amounts following the data, or say that there is none; the firmware's own
 * default face has a note and a bar as well, and room for the longest of all; faces that do not
 * load or build leave the default in use; the faces are listed and drawn small, the one in use
 * live; the second goes on while a face is built, and only then; another face is switched to
 * through gui_face_on_change(), as face/watchface_set names it or as the picker puts it on; and
 * each face keeps its own options and slots. Built without the services, the engine stores
 * nothing: what it keeps is in memory.
 *
 * time/clock, power/battery and the health topics are published here, as their services would.
 */
#include "harness.h"

#include "gui/face.h"
#include "gui/gui.h"
#include "gui/measure.h"
#include "gui/motion.h"
#include "gui/preload.h"
#include "loader/fonts.h"
#include "loader/loader.h"
#include "resources/path.h"
#include "text/text.h"
#include "watchface/check.h"
#include "watchface/watchface.h"

#include "datacenter/topics/topics.h"
#include "lvgl.h"

#include <zephyr/devicetree.h>
#include <zephyr/fs/fs.h>
#include <zephyr/storage/flash_map.h>

#include <string.h>

FS_FSTAB_DECLARE_ENTRY(DT_NODELABEL(user_fs));

static lv_obj_t *s_face;
static unsigned int s_changes;

static void set_done(int status, const void *result, void *user)
{
	LV_UNUSED(result);
	*(int *)user = status;
}

/* face/watchface_set a, as the gui runs: what the engine replies */
static int call_set(const struct dc_face_watchface_set *a)
{
	int status = 1;

	CHECK_EQ(dc_call(&dc_face_watchface_set, a, sizeof(*a), gui_dc_exec(), set_done, &status,
			 1000, NULL),
		 DC_OK);
	for (int i = 0; i < 500 && status == 1; i++) {
		gui_step();
		osal_sleep_ms(1);
	}
	return status;
}

/*
 * face/watchface_set every option and slot, the last two of each 0, of the face called name, or
 * of the face in use if name is ""; the engine's reply
 */
static int set_face(const char *name, uint8_t opt0, uint8_t opt1, uint8_t slot0, uint8_t slot1)
{
	struct dc_face_watchface_set a = {
		.mask = ((1u << (DC_FACE_WATCHFACE_SLOT3 + 1)) - 1) &
			~(1u << DC_FACE_WATCHFACE_NAME),
		.v = { .opt0 = opt0, .opt1 = opt1, .slot0 = slot0, .slot1 = slot1 },
	};

	if (name[0]) {
		a.mask |= 1u << DC_FACE_WATCHFACE_NAME;
		strncpy(a.v.name, name, sizeof(a.v.name) - 1);
	}
	return call_set(&a);
}

/* face/watchface as the engine published it last */
static struct dc_face_watchface published(void)
{
	struct dc_face_watchface w = { 0 };

	CHECK_EQ(dc_read(&dc_face_watchface, &w, sizeof(w)), DC_OK);
	return w;
}

static void set_battery_mv(uint8_t percent, uint8_t charging, uint16_t millivolts)
{
	struct dc_power_battery b = { .percent = percent,
				      .charging = charging,
				      .millivolts = millivolts };

	CHECK_EQ(dc_publish(&dc_power_battery, &b, sizeof(b)), DC_OK);
	gui_step();
}

static void set_battery(uint8_t percent, uint8_t charging)
{
	set_battery_mv(percent, charging, 3900);
}

static void set_hr(uint16_t bpm)
{
	struct dc_health_hr hr = { .bpm = bpm, .confidence = 90 };

	CHECK_EQ(dc_publish(&dc_health_hr, &hr, sizeof(hr)), DC_OK);
	gui_step();
}

static void set_steps(uint32_t steps, uint32_t goal)
{
	struct dc_health_steps st = { .steps = steps, .goal = goal };

	CHECK_EQ(dc_publish(&dc_health_steps, &st, sizeof(st)), DC_OK);
	gui_step();
}

static lv_obj_t *part(const char *name)
{
	lv_obj_t *obj = lv_obj_find_by_name(s_face, name);

	CHECK(obj != NULL);
	return obj;
}

static uint32_t text_color(const char *name)
{
	lv_obj_t *obj = part(name);

	return obj ? lv_color_to_u32(lv_obj_get_style_text_color(obj, 0)) & 0xFFFFFF : 0;
}

static const char *text(const char *name)
{
	lv_obj_t *obj = part(name);

	return obj ? lv_label_get_text(obj) : "";
}

static int32_t fill(const char *name, uint32_t *color)
{
	lv_obj_t *obj = part(name);
	lv_color_t c = lv_color_black();
	int32_t deg = obj ? complication_ring_fill(obj, &c) : -1;

	*color = lv_color_to_u32(c) & 0xFFFFFF;
	return deg;
}

/* One of the face in use's subjects, which are in its component's scope */
static int32_t subject(const char *name)
{
	lv_subject_t *s = loader_subject_find(watchface_component(), name);

	CHECK(s != NULL);
	return s ? lv_subject_get_int(s) : -1;
}

/* What the window management does: the old face goes, the new one is built in its place */
static void on_change(void *user)
{
	lv_obj_t *parent = user;

	s_changes++;
	gui_face_delete(s_face);
	s_face = gui_face_create(parent);
}

/* Builds, and does not leave anything behind: building a component of the engine's */
static bool component_builds(const char *name)
{
	lv_obj_t *obj = loader_create(lv_screen_active(), name);

	if (obj)
		lv_obj_delete(obj);
	return obj != NULL;
}

/* How many of the engine's components are registered, face0 to face3 */
static int registered(void)
{
	static const char *const comps[] = { "face0", "face1", "face2", "face3" };
	int n = 0;

	for (size_t i = 0; i < sizeof(comps) / sizeof(comps[0]); i++)
		n += component_builds(comps[i]);
	return n;
}

static void check_options(void)
{
	CHECK_EQ(subject("face.opt0"), 0);
	set_face("", 2, 0, 0, 0);
	CHECK_EQ(subject("face.opt0"), 2);
	/* Option 0 has three values: a fourth is out of range, and so is any of option 1's */
	set_face("", 3, 1, 0, 0);
	CHECK_EQ(subject("face.opt0"), 0);
	CHECK_EQ(subject("face.opt1"), 0);
}

static void check_slots(void)
{
	/* The defaults of face.txt; slot 3 is not in it */
	CHECK_EQ(subject("face.slot0"), complication_thing("hr"));
	CHECK_EQ(subject("face.slot1"), complication_thing("battery"));
	CHECK_EQ(subject("face.slot2"), complication_thing("date"));
	CHECK_EQ(subject("face.slot3"), complication_thing("none"));

	/* Slot 0 may show steps, battery, hr, none: the setting k is the k-th of them */
	set_face("", 0, 0, 1, 0);
	CHECK_EQ(subject("face.slot0"), complication_thing("steps"));
	CHECK(strcmp(text("icon0"), "\uE536") == 0);
	set_face("", 0, 0, 4, 0);
	CHECK_EQ(subject("face.slot0"), complication_thing("none"));
	CHECK(lv_obj_is_hidden(part("icon0")));
	/* Past its things: the default */
	set_face("", 0, 0, 5, 0);
	CHECK_EQ(subject("face.slot0"), complication_thing("hr"));
	CHECK(!lv_obj_is_hidden(part("icon0")));
	/* Slot 1 says no things: any of them, in the order of the things */
	set_face("", 0, 0, 0, 2);
	CHECK_EQ(subject("face.slot1"), complication_thing("hr"));
	set_face("", 0, 0, 0, 0);
	CHECK_EQ(subject("face.slot1"), complication_thing("battery"));
}

static unsigned int s_damage;

static void count_damage(lv_event_t *e)
{
	LV_UNUSED(e);
	s_damage++;
}

/*
 * Nothing was published yet: a dash and an empty amount for each thing, in its own colour, not
 * that of a low value; and none, which has no word
 */
static void check_no_data(void)
{
	static const uint32_t colors[] = { 0xFFD60A, 0x30D158, 0xFF375F };
	uint32_t color;

	for (uint8_t k = 1; k <= 3; k++) {
		set_face("", 0, 0, k, 0);
		CHECK_STR(text("value0"), "\u2014");
		CHECK_EQ(text_color("icon0"), colors[k - 1]);
		CHECK_EQ(fill("ring0", &color), 0);
		CHECK_EQ(color, colors[k - 1]);
	}
	set_face("", 0, 0, 4, 0);
	CHECK_STR(text("value0"), "");
	set_face("", 0, 0, 0, 0);
}

/* What is published and shows nowhere is not drawn: the battery's voltage, a step in the amount */
static void check_no_redraw(void)
{
	lv_display_t *disp = lv_display_get_default();

	set_face("", 0, 0, 1, 0);
	set_battery_mv(50, DC_CHARGE_NONE, 3900);
	set_steps(4000, 8000);
	/* The seconds go on by themselves */
	lv_obj_set_hidden(part("sec"), true);
	gui_step();
	CHECK(lv_display_add_event_cb(disp, count_damage, LV_EVENT_INVALIDATE_AREA, NULL));
	s_damage = 0;
	set_battery_mv(50, DC_CHARGE_NONE, 3901);
	CHECK_EQ(s_damage, 0);
	set_battery_mv(51, DC_CHARGE_NONE, 3901);
	CHECK(s_damage > 0);
	/* One step more is the number's alone; 100 are more than a 360th of the goal */
	lv_obj_set_hidden(part("value0"), true);
	s_damage = 0;
	set_steps(4001, 8000);
	CHECK_EQ(s_damage, 0);
	set_steps(4100, 8000);
	CHECK(s_damage > 0);
	lv_obj_set_hidden(part("value0"), false);
	s_damage = 0;
	set_steps(4101, 8000);
	CHECK(s_damage > 0);
	lv_display_remove_event_cb_with_user_data(disp, count_damage, NULL);
	lv_obj_set_hidden(part("sec"), false);
	set_face("", 0, 0, 0, 0);
}

static void check_colors(void)
{
	uint32_t color;

	/* color="thing": the face's colour of the thing, white where it gives none */
	CHECK_EQ(text_color("icon0"), 0xFF375F);
	CHECK_EQ(text_color("value0"), 0xFF375F);
	CHECK_EQ(text_color("hr"), 0xFF375F);
	CHECK_EQ(text_color("icon2"), 0xFFFFFF);
	/* A fixed colour, and the label's own, whatever the thing */
	CHECK_EQ(text_color("icon1"), 0xFFFFFF);
	CHECK_EQ(text_color("own1"), 0x123456);
	set_face("", 0, 0, 1, 0);
	CHECK_EQ(text_color("icon0"), 0xFFD60A);
	CHECK_EQ(text_color("own1"), 0x123456);

	/* The battery in slot 0: green, yellow below 20, red below 10, blue while it charges */
	set_face("", 0, 0, 2, 0);
	set_battery(20, DC_CHARGE_NONE);
	CHECK_EQ(text_color("icon0"), 0x30D158);
	fill("ring0", &color);
	CHECK_EQ(color, 0x30D158);
	set_battery(19, DC_CHARGE_NONE);
	CHECK_EQ(text_color("icon0"), 0xFFD60A);
	CHECK_EQ(text_color("value0"), 0xFFD60A);
	fill("ring0", &color);
	CHECK_EQ(color, 0xFFD60A);
	set_battery(10, DC_CHARGE_NONE);
	CHECK_EQ(text_color("icon0"), 0xFFD60A);
	set_battery(9, DC_CHARGE_NONE);
	CHECK_EQ(text_color("icon0"), 0xFF453A);
	set_battery(9, DC_CHARGE_CHARGING);
	CHECK_EQ(text_color("icon0"), 0x0A84FF);
	fill("ring0", &color);
	CHECK_EQ(color, 0x0A84FF);
	/* Full on the charger is not charging */
	set_battery(9, DC_CHARGE_FULL);
	CHECK_EQ(text_color("icon0"), 0xFF453A);
	/* The battery in slot 1, in fixed white: never another colour */
	CHECK_EQ(text_color("icon1"), 0xFFFFFF);
	fill("ring1", &color);
	CHECK_EQ(color, 0xFFFFFF);
	set_face("", 0, 0, 0, 0);
}

/* The battery's icon: bars by the nearest sixth, with a bolt while it charges */
static void check_battery_icon(void)
{
	static const struct {
		uint8_t percent;
		uint8_t charging;
		const char *glyph;
	} icons[] = {
		{ 8, DC_CHARGE_NONE, "\uEBDC" },      { 9, DC_CHARGE_NONE, "\uF09C" },
		{ 24, DC_CHARGE_NONE, "\uF09C" },     { 25, DC_CHARGE_NONE, "\uF09D" },
		{ 41, DC_CHARGE_NONE, "\uF09D" },     { 42, DC_CHARGE_NONE, "\uF09E" },
		{ 58, DC_CHARGE_NONE, "\uF09E" },     { 59, DC_CHARGE_NONE, "\uF09F" },
		{ 74, DC_CHARGE_NONE, "\uF09F" },     { 75, DC_CHARGE_NONE, "\uF0A0" },
		{ 91, DC_CHARGE_NONE, "\uF0A0" },     { 92, DC_CHARGE_NONE, "\uF0A1" },
		{ 100, DC_CHARGE_NONE, "\uF0A1" },    { 0, DC_CHARGE_CHARGING, "\uF0A2" },
		{ 19, DC_CHARGE_CHARGING, "\uF0A2" }, { 25, DC_CHARGE_CHARGING, "\uF0A3" },
		{ 42, DC_CHARGE_CHARGING, "\uF0A4" }, { 59, DC_CHARGE_CHARGING, "\uF0A5" },
		{ 75, DC_CHARGE_CHARGING, "\uF0A6" }, { 92, DC_CHARGE_CHARGING, "\uF0A7" },
		{ 100, DC_CHARGE_FULL, "\uE1A3" },
	};

	/* Slot 1 shows the battery */
	for (size_t i = 0; i < sizeof(icons) / sizeof(icons[0]); i++) {
		set_battery(icons[i].percent, icons[i].charging);
		if (strcmp(text("icon1"), icons[i].glyph) != 0) {
			printf("  battery %u%%, charging %u\n", icons[i].percent,
			       icons[i].charging);
			CHECK(strcmp(text("icon1"), icons[i].glyph) == 0);
		}
	}
	set_battery(50, DC_CHARGE_NONE);
}

static void check_rings(void)
{
	uint32_t color;

	/* Heart rate, 40 to 140 bpm */
	set_hr(40);
	CHECK_EQ(fill("ring0", &color), 0);
	set_hr(140);
	CHECK_EQ(fill("ring0", &color), 360);
	set_hr(90);
	CHECK_EQ(fill("ring0", &color), 180);
	set_hr(200);
	CHECK_EQ(fill("ring0", &color), 360);

	/* Steps up to the goal, a field of their own: the ring follows either */
	set_face("", 0, 0, 1, 0);
	set_steps(5000, 10000);
	CHECK_EQ(fill("ring0", &color), 180);
	set_steps(5000, 20000);
	CHECK_EQ(fill("ring0", &color), 90);
	set_steps(5000, 2500);
	CHECK_EQ(fill("ring0", &color), 360);
	/* No goal: nothing to fill up to */
	set_steps(5000, 0);
	CHECK_EQ(fill("ring0", &color), 0);

	/* The battery in slot 1 */
	set_battery(50, DC_CHARGE_NONE);
	CHECK_EQ(fill("ring1", &color), 180);
	set_face("", 0, 0, 0, 0);
}

/* Where the face called name is in faces[0..n), or -1 */
static int index_of(const struct gui_face_info *faces, size_t n, const char *name)
{
	for (size_t i = 0; i < n; i++) {
		if (strcmp(faces[i].name, name) == 0)
			return (int)i;
	}
	return -1;
}

/* Pump asynchronous catalog loading until ready or stopped. */
static int load_faces(void)
{
	int rc = -1;

	for (int i = 0; i < 1000 && rc < 0; i++) {
		rc = gui_faces_load();
		if (rc < 0)
			osal_sleep_ms(2);
	}
	return rc;
}

/* Wait for worker-side preload cancellation/reap and glyph collection jobs to drain. */
static void wait_preload_idle(struct gui_preload_stats *out)
{
	for (int i = 0; i < 500; i++) {
		gui_step();
		gui_preload_stats(out);
		if (out->pending == 0)
			return;
		osal_sleep_ms(2);
	}
}

/* Wait for preload slots (including any in-flight glyph outline transfers) to drop to target. */
static void wait_preload_live(struct gui_preload_stats *out, unsigned int expected_live)
{
	for (int i = 0; i < 500; i++) {
		gui_step();
		gui_preload_stats(out);
		if (out->pending == 0 && out->live == expected_live)
			return;
		osal_sleep_ms(2);
	}
}

static bool write_user_file(const char *path, const char *text)
{
	struct fs_file_t f;
	ssize_t n;

	fs_file_t_init(&f);
	if (fs_open(&f, path, FS_O_CREATE | FS_O_WRITE | FS_O_TRUNC) != 0)
		return false;
	n = fs_write(&f, text, strlen(text));
	fs_close(&f);
	return n == (ssize_t)strlen(text);
}

static void check_user_override(size_t base_count)
{
	struct fs_mount_t *mp = &FS_FSTAB_ENTRY(DT_NODELABEL(user_fs));
	const struct flash_area *fa;
	struct gui_face_info faces[12];
	int rc, other, def, seen = 0;
	size_t n;

	if (flash_area_open(PARTITION_ID(user_partition), &fa) != 0) {
		CHECK(false);
		return;
	}
	rc = flash_area_erase(fa, 0, fa->fa_size);
	flash_area_close(fa);
	CHECK_EQ(rc, 0);
	CHECK_EQ(fs_mount(mp), 0);
	CHECK_EQ(fs_mkdir("/user/faces"), 0);
	CHECK_EQ(fs_mkdir("/user/faces/other"), 0);
	CHECK_EQ(fs_mkdir("/user/faces/.hidden"), 0);
	CHECK(write_user_file("/user/faces/other/face.txt", "name = UserOther\norder = 0\n"));
	CHECK(write_user_file("/user/faces/.hidden/face.txt", "name = Hidden\norder = 0\n"));

	resource_changed();
	CHECK(load_faces() >= 0);
	n = gui_faces(faces, 12);
	CHECK_EQ(n, base_count);
	for (size_t i = 0; i < n; i++) {
		if (strcmp(faces[i].name, "other") == 0)
			seen++;
	}
	CHECK_EQ(seen, 1);
	CHECK_EQ(index_of(faces, n, ".hidden"), -1);
	other = index_of(faces, n, "other");
	def = index_of(faces, n, "tdefault");
	CHECK(other >= 0 && def >= 0 && other < def);
	if (other >= 0)
		CHECK(strcmp(faces[other].title, "UserOther") == 0);

	/* Incompatible /user XML overrides must fail with the exact diagnostic
	 * and must NOT silently fall back to /sys/faces/other/face.xml. */
	{
		uint32_t line = 0;
		int owner = 0;
		enum gui_load r;

		CHECK(write_user_file("/user/faces/other/face.xml",
				      "<component><view/></component>\n"));
		resource_changed();
		r = GUI_LOADING;
		for (int i = 0; i < 500 && r == GUI_LOADING; i++) {
			r = gui_preload(&owner, "S:faces/other/face.xml");
			if (r == GUI_LOADING)
				osal_sleep_ms(2);
		}
		CHECK_EQ(r, GUI_LOAD_FAILED);
		CHECK(gui_preload_error(&owner, &line) != NULL &&
		      strcmp(gui_preload_error(&owner, &line), "expected Janus Page version 2") ==
			      0);
		CHECK_EQ(line, 1);
		gui_preload_release(&owner);

		CHECK(write_user_file("/user/faces/other/face.xml", "<Page version='1'/>\n"));
		resource_changed();
		r = GUI_LOADING;
		for (int i = 0; i < 500 && r == GUI_LOADING; i++) {
			r = gui_preload(&owner, "S:faces/other/face.xml");
			if (r == GUI_LOADING)
				osal_sleep_ms(2);
		}
		CHECK_EQ(r, GUI_LOAD_FAILED);
		CHECK(gui_preload_error(&owner, &line) != NULL &&
		      strcmp(gui_preload_error(&owner, &line), "expected Janus Page version 2") ==
			      0);
		CHECK_EQ(line, 1);
		gui_preload_release(&owner);
		CHECK_EQ(fs_unlink("/user/faces/other/face.xml"), 0);
	}

	CHECK_EQ(fs_unlink("/user/faces/other/face.txt"), 0);
	CHECK_EQ(fs_unlink("/user/faces/other"), 0);
	CHECK_EQ(fs_unlink("/user/faces/.hidden/face.txt"), 0);
	CHECK_EQ(fs_unlink("/user/faces/.hidden"), 0);
	CHECK_EQ(fs_unlink("/user/faces"), 0);
	CHECK_EQ(fs_unmount(mp), 0);

	resource_changed();
	CHECK(load_faces() >= 0);
	n = gui_faces(faces, 12);
	other = index_of(faces, n, "other");
	CHECK(other >= 0 && strcmp(faces[other].title, "Other") == 0);
}

static void check_slot_retry(size_t expected_n)
{
	static int blockers[12];
	struct gui_preload_stats st;
	size_t held = 0;

	/* Fill all remaining preload slots until submission reports no free slot. */
	for (size_t i = 0; i < 12; i++) {
		enum gui_load r = gui_preload(&blockers[i], "S:faces/tdefault/face.txt");

		if (r == GUI_LOAD_FAILED && !gui_preload_error(&blockers[i], NULL))
			break;
		for (int t = 0; t < 500 && r == GUI_LOADING; t++) {
			osal_sleep_ms(2);
			r = gui_preload(&blockers[i], "S:faces/tdefault/face.txt");
		}
		CHECK_EQ(r, GUI_READY);
		held++;
	}
	CHECK(held > 0);
	resource_changed();
	/* No free slot: must stay loading (-1) and keep the previous list. */
	CHECK_EQ(gui_faces_load(), -1);
	CHECK_EQ(gui_faces(NULL, 0), expected_n);

	/* Free two slots (one for directory, one for face.txt) and retry. */
	for (size_t i = 0; i < 2 && i < held; i++)
		gui_preload_release(&blockers[i]);
	wait_preload_idle(&st);
	CHECK_EQ(load_faces(), (int)expected_n);
	CHECK_EQ(gui_faces(NULL, 0), expected_n);

	for (size_t i = 2; i < held; i++)
		gui_preload_release(&blockers[i]);
	wait_preload_idle(&st);
}

static void check_oom_keeps_list(const char *orig_lang, size_t expected_n)
{
	static void *chunks[512];
	struct gui_face_info faces[12];
	size_t nchunks = 0, n;
	int other;

	text_set_language("zh");

	/* Exhaust the LVGL heap after the language switch (which frees old packs),
	 * while leaving Zephyr's OSAL heap intact for worker staging. */
	for (size_t sz = 32768; sz >= 16; sz /= 2) {
		while (nchunks < 512) {
			void *p = lv_malloc(sz);

			if (!p)
				break;
			chunks[nchunks++] = p;
		}
	}
	CHECK(nchunks > 0);
	CHECK(lv_malloc(32) == NULL);

	CHECK(load_faces() >= 0);
	/* Previous English list must remain intact after allocation failure. */
	n = gui_faces(faces, 12);
	CHECK_EQ(n, expected_n);
	other = index_of(faces, n, "other");
	CHECK(other >= 0 && strcmp(faces[other].title, "Other") == 0);

	for (size_t i = 0; i < nchunks; i++)
		lv_free(chunks[i]);

	/* Retry now that memory is available: Chinese titles must publish. */
	CHECK_EQ(load_faces(), (int)expected_n);
	n = gui_faces(faces, 12);
	other = index_of(faces, n, "other");
	CHECK(other >= 0 && strcmp(faces[other].title, "另一个") == 0);

	text_set_language(orig_lang);
	CHECK_EQ(load_faces(), (int)expected_n);
}

/*
 * The faces whose face.txt reads, by order, those without one last by name. The firmware's own
 * faces are in the test's /sys too, as every build's: only the test's are checked.
 */
static void check_list(void)
{
	struct gui_face_info faces[12], first;
	struct gui_preload_stats before, after;
	unsigned int reads;
	size_t n;
	int def, other;
	char lang[16];

	/* Non-blocking before first load: empty catalog, unknown faces, no reads. */
	CHECK_EQ(gui_faces(NULL, 0), 0);
	CHECK(!watchface_known("tdefault"));
	CHECK_EQ(watchface_list_reads(), 0);

	/* Cancel mid-listing on first load: no partial list, no leaked preload leases. */
	wait_preload_idle(&before);
	CHECK_EQ(gui_faces_load(), -1);
	gui_faces_load_cancel();
	wait_preload_idle(&after);
	CHECK_EQ(after.live, before.live);
	CHECK_EQ(gui_faces(NULL, 0), 0);

	/* First complete load. */
	CHECK(load_faces() > 0);
	n = gui_faces(faces, 12);
	def = index_of(faces, n, "tdefault");
	other = index_of(faces, n, "other");
	reads = watchface_list_reads();

	CHECK(def >= 0 && other > def);
	CHECK_EQ(index_of(faces, n, "broken_build"), (int)n - 2);
	CHECK_EQ(index_of(faces, n, "broken_xml"), (int)n - 1);
	CHECK_EQ(index_of(faces, n, "no_txt"), -1);
	CHECK_EQ(index_of(faces, n, "bad_txt"), -1);
	CHECK(watchface_known("tdefault"));
	CHECK(watchface_known("other"));
	CHECK(!watchface_known("no_txt"));
	CHECK(!watchface_known("bad_txt"));
	CHECK(!watchface_known("missing"));
	if (def >= 0 && other >= 0) {
		CHECK(strcmp(faces[def].title, "Test") == 0);
		CHECK(strcmp(faces[other].title, "Other") == 0);
	}
	/* As many as fit, the first ones */
	CHECK_EQ(gui_faces(&first, 1), 1);
	CHECK(n > 0 && strcmp(first.name, faces[0].name) == 0);
	/* Counted, with no room for them: as many as there are */
	CHECK_EQ(gui_faces(NULL, 0), n);
	CHECK_EQ(gui_faces(NULL, 1), n);
	CHECK_EQ(gui_faces(faces, 0), 0);
	/* Repeated open/close without language or revision change does not re-read. */
	CHECK_EQ(gui_faces_load(), (int)n);
	gui_faces_load_cancel();
	CHECK_EQ(gui_faces(NULL, 0), n);
	CHECK_EQ(watchface_list_reads(), reads);
	CHECK(reads > 0);

	/* Cancel mid-reload on language switch: previous English titles stay visible. */
	lv_snprintf(lang, sizeof(lang), "%s", text_language());
	text_set_language("zh");
	CHECK_EQ(gui_faces_load(), -1);
	gui_faces_load_cancel();
	wait_preload_idle(&after);
	CHECK_EQ(after.live, before.live);
	CHECK_EQ(gui_faces(faces, 12), n);
	other = index_of(faces, n, "other");
	CHECK(other >= 0 && strcmp(faces[other].title, "Other") == 0);

	/* Another language: read again, once, for the titles in it */
	CHECK_EQ(load_faces(), (int)n);
	n = gui_faces(faces, 12);
	other = index_of(faces, n, "other");
	CHECK(other >= 0 && strcmp(faces[other].title, "另一个") == 0);
	CHECK_EQ(gui_faces(NULL, 0), n);
	CHECK_EQ(watchface_list_reads(), reads + 1);
	text_set_language(lang);
	CHECK_EQ(load_faces(), (int)n);
	CHECK_EQ(gui_faces(NULL, 0), n);
	CHECK_EQ(watchface_list_reads(), reads + 2);

	/* Same-named /user override, deduplication and hidden directory filtering. */
	check_user_override(n);
	/* Worker slot exhaustion retries without marking faces bad. */
	check_slot_retry(n);
	/* Allocation failure preserves the previous published list and retries later. */
	check_oom_keeps_list(lang, n);

	wait_preload_idle(&after);
	CHECK_EQ(after.live, before.live);
	CHECK_EQ(after.pending, 0);
	CHECK_EQ(after.used, before.used);

	/* Re-stage the boot face at the new resource revision after resource_changed(). */
	gui_face_boot_release();
	for (int i = 0; i < 500 && !gui_face_boot_ready(); i++)
		osal_sleep_ms(2);
	CHECK(gui_face_boot_ready());
}

/*
 * Advance gui_face_check() until a face component is actively registered and
 * mid-build (registered() == 2), returning the number of -1 turns taken.
 */
static int step_into_build(void)
{
	int steps = 0;

	for (int i = 0; i < 1000; i++) {
		int rc = gui_face_check();

		CHECK_EQ(rc, -1);
		if (rc >= 0)
			break;
		steps++;
		if (watchface_check_active() && registered() >= 2) {
			/* Advance one view_step() so partial widgets exist off-screen. */
			rc = gui_face_check();
			if (rc < 0)
				steps++;
			break;
		}
		osal_sleep_ms(2);
	}
	return steps;
}

/*
 * face/watchface_set on untried faces: validates incrementally across multiple
 * GUI turns rather than building the whole tree synchronously in one turn.
 */
static void check_set_async(lv_obj_t *scr)
{
	struct dc_face_watchface_set a = { 0 };
	struct dc_face_watchface_set b = { 0 };
	struct gui_preload_stats pre_before, pre_after;
	int status = 1, busy = 1, steps = 0;

	gui_face_on_change(on_change, scr);
	gui_step();
	wait_preload_idle(&pre_before);
	CHECK_EQ(registered(), 1);

	/* 1. Untried good face ("other"): takes multiple GUI turns and wins over bg check. */
	CHECK(!watchface_tried("other"));
	CHECK(step_into_build() >= 2);
	CHECK(watchface_check_active());

	a.mask = 1u << DC_FACE_WATCHFACE_NAME;
	strncpy(a.v.name, "other", sizeof(a.v.name) - 1);
	CHECK_EQ(dc_call(&dc_face_watchface_set, &a, sizeof(a), gui_dc_exec(), set_done, &status,
			 1000, NULL),
		 DC_OK);
	/* First GUI turn dispatches on_set and starts staging/validation, not complete yet. */
	gui_step();
	CHECK_EQ(status, 1);

	/* Second concurrent set while pending must reply DC_EBUSY. */
	b.mask = 1u << DC_FACE_WATCHFACE_NAME;
	strncpy(b.v.name, "tdefault", sizeof(b.v.name) - 1);
	CHECK_EQ(dc_call(&dc_face_watchface_set, &b, sizeof(b), gui_dc_exec(), set_done, &busy,
			 1000, NULL),
		 DC_OK);

	for (int i = 0; i < 500 && status == 1; i++) {
		gui_step();
		steps++;
		osal_sleep_ms(1);
	}
	CHECK_EQ(status, DC_OK);
	CHECK_EQ(busy, DC_EBUSY);
	CHECK(steps > 1);
	CHECK(!watchface_check_active());
	CHECK(watchface_tried("other"));
	CHECK(strcmp(gui_face_current(), "other") == 0);
	CHECK(strcmp(published().name, "other") == 0);
	gui_step();
	CHECK_EQ(registered(), 1);
	wait_preload_live(&pre_after, pre_before.live);
	CHECK_EQ(pre_after.live, pre_before.live);
	CHECK_EQ(pre_after.pending, 0);

	/* 2. Untried broken face ("broken_build"): replies DC_EINVAL, leaves current face. */
	CHECK(!watchface_tried("broken_build"));
	status = 1;
	steps = 0;
	memset(&a, 0, sizeof(a));
	a.mask = 1u << DC_FACE_WATCHFACE_NAME;
	strncpy(a.v.name, "broken_build", sizeof(a.v.name) - 1);
	CHECK_EQ(dc_call(&dc_face_watchface_set, &a, sizeof(a), gui_dc_exec(), set_done, &status,
			 1000, NULL),
		 DC_OK);
	for (int i = 0; i < 500 && status == 1; i++) {
		gui_step();
		steps++;
		osal_sleep_ms(1);
	}
	CHECK_EQ(status, DC_EINVAL);
	CHECK(steps > 1);
	CHECK(watchface_tried("broken_build"));
	CHECK(strcmp(gui_face_current(), "other") == 0);
	gui_step();
	CHECK_EQ(registered(), 1);
	wait_preload_live(&pre_after, pre_before.live);
	CHECK_EQ(pre_after.live, pre_before.live);
	CHECK_EQ(pre_after.pending, 0);

	/* Restore tdefault before testing component slot exhaustion. */
	CHECK_EQ(set_face("tdefault", 0, 0, 0, 0), DC_OK);
	gui_step();
	CHECK_EQ(registered(), 1);
	wait_preload_live(&pre_after, pre_before.live);
	CHECK_EQ(pre_after.live, pre_before.live);
	CHECK_EQ(pre_after.pending, 0);

	/* 3. All component slots held: watchface_check_begin() returns -2 -> DC_EBUSY, untried. */
	{
		static const char *const paths[3] = {
			"S:faces/other/face.xml",
			"S:faces/modular/face.xml",
			"S:faces/broken_build/face.xml",
		};
		int owners[3] = { 0 };
		lv_obj_t *hold0, *hold1;

		CHECK(!watchface_tried("minimal"));
		for (size_t i = 0; i < 3; i++) {
			for (int t = 0; t < 500 && gui_preload(&owners[i], paths[i]) == GUI_LOADING;
			     t++)
				osal_sleep_ms(2);
			CHECK_EQ(gui_preload(&owners[i], paths[i]), GUI_READY);
		}
		hold0 = watchface_build(scr, "other");
		hold1 = watchface_build(scr, "modular");
		CHECK(hold0 != NULL);
		CHECK(hold1 != NULL);
		CHECK_EQ(gui_face_prepare("broken_build"), 0);

		status = 1;
		memset(&a, 0, sizeof(a));
		a.mask = 1u << DC_FACE_WATCHFACE_NAME;
		strncpy(a.v.name, "minimal", sizeof(a.v.name) - 1);
		CHECK_EQ(dc_call(&dc_face_watchface_set, &a, sizeof(a), gui_dc_exec(), set_done,
				 &status, 1000, NULL),
			 DC_OK);
		for (int i = 0; i < 500 && status == 1; i++) {
			gui_step();
			osal_sleep_ms(1);
		}
		CHECK_EQ(status, DC_EBUSY);
		CHECK(!watchface_tried("minimal"));
		CHECK(strcmp(gui_face_current(), "tdefault") == 0);

		CHECK_EQ(gui_face_prepare(NULL), 0);
		if (hold0)
			lv_obj_delete(hold0);
		if (hold1)
			lv_obj_delete(hold1);
		for (size_t i = 0; i < 3; i++)
			gui_preload_release(&owners[i]);
		gui_step();
		CHECK_EQ(registered(), 1);
		wait_preload_live(&pre_after, pre_before.live);
		CHECK_EQ(pre_after.live, pre_before.live);
		CHECK_EQ(pre_after.pending, 0);
	}

	gui_face_on_change(NULL, NULL);
	s_changes = 0;
}

/*
 * Every face but the one in use tried incrementally, once: the two whose face.xml does not build
 * are left out of the list from then on; those whose face.txt is wrong, out of it anyway, are not
 * built. Tried again, there is nothing to try.
 */
static void check_tried(void)
{
	struct gui_face_info faces[12];
	struct gui_preload_stats pre_before, pre_after;
	lv_mem_monitor_t mem_before, mem_after;
	size_t before = gui_faces(NULL, 0), n;
	unsigned int reads = watchface_list_reads();
	unsigned int file_reads;
	char orig_icon[16], orig_val[32], orig_sec[16], orig_lang[16];
	int checked = -1, neg_calls = 0, build_steps = 0;
	lv_obj_t *box, *live = NULL;

	lv_snprintf(orig_icon, sizeof(orig_icon), "%s", text("icon0"));
	lv_snprintf(orig_val, sizeof(orig_val), "%s", text("value0"));
	lv_snprintf(orig_sec, sizeof(orig_sec), "%s", text("sec"));
	lv_snprintf(orig_lang, sizeof(orig_lang), "%s", text_language());

	/* Cancel mid-build: releases component, preload leases, and LVGL allocations. Faces
	 * left idle for reuse by earlier builds keep their caches and staged fonts on purpose;
	 * drop them on both sides of each comparison. */
	font_trim();
	gui_step();
	wait_preload_idle(&pre_before);
	file_reads = text_file_reads();
	lv_mem_monitor(&mem_before);

	neg_calls = step_into_build();
	CHECK(neg_calls >= 2);
	CHECK(watchface_check_active());
	CHECK_EQ(registered(), 2);
	/* Visible face text and language context must be untouched mid-validation. */
	CHECK(strcmp(gui_face_current(), "tdefault") == 0);
	CHECK(strcmp(text("icon0"), orig_icon) == 0);
	CHECK(strcmp(text("value0"), orig_val) == 0);
	CHECK(strcmp(text("sec"), orig_sec) == 0);
	/* Registering a catalogued face for validation must do no text_read_file(). */
	CHECK_EQ(text_file_reads(), file_reads);

	gui_face_check_cancel();
	gui_step();
	CHECK(!watchface_check_active());
	CHECK_EQ(registered(), 1);
	/* The outlines a request uses are idle, too, once it has gone */
	wait_preload_live(&pre_after, pre_before.live);
	font_trim();
	wait_preload_live(&pre_after, pre_before.live);
	CHECK_EQ(pre_after.live, pre_before.live);
	CHECK_EQ(pre_after.pending, 0);
	CHECK_EQ(pre_after.used, pre_before.used);
	lv_mem_monitor(&mem_after);
	CHECK_EQ(mem_after.used_cnt, mem_before.used_cnt);
	CHECK(mem_before.free_size <= mem_after.free_size + 64);

	/* Repeated open/close cycles while validating leave no leaked state. */
	for (int round = 0; round < 4; round++) {
		CHECK(step_into_build() >= 2);
		gui_face_check_cancel();
		gui_step();
		CHECK(!watchface_check_active());
		CHECK_EQ(registered(), 1);
		wait_preload_idle(&pre_after);
		CHECK_EQ(pre_after.live, pre_before.live);
		CHECK_EQ(pre_after.pending, 0);
	}

	/* Foreground card build yields an in-progress validation cleanly. */
	CHECK(step_into_build() >= 2);
	CHECK(watchface_check_active());
	box = lv_obj_create(lv_screen_active());
	lv_obj_remove_style_all(box);
	lv_obj_set_size(box, 60, 72);
	CHECK_EQ(gui_face_live_step(box, NULL, &live), 0);
	CHECK_EQ(gui_face_live_step(box, NULL, &live), 0);
	CHECK(!watchface_check_active());
	lv_obj_delete(box);
	gui_step();
	CHECK_EQ(registered(), 1);

	/* Language switch mid-validation aborts stale build and reloads catalog cleanly. */
	CHECK(step_into_build() >= 2);
	text_set_language("zh");
	CHECK_EQ(gui_face_check(), -1);
	CHECK_EQ(registered(), 1);
	text_set_language(orig_lang);
	CHECK(load_faces() >= 0);
	reads = watchface_list_reads();

	/* Temporarily no worker slot available: must retry later without marking broken. */
	{
		static int blockers[12];
		size_t held = 0;

		for (size_t i = 0; i < 12; i++) {
			enum gui_load r = gui_preload(&blockers[i], "S:faces/tdefault/face.txt");

			if (r == GUI_LOAD_FAILED && !gui_preload_error(&blockers[i], NULL))
				break;
			for (int t = 0; t < 500 && r == GUI_LOADING; t++) {
				osal_sleep_ms(2);
				r = gui_preload(&blockers[i], "S:faces/tdefault/face.txt");
			}
			CHECK_EQ(r, GUI_READY);
			held++;
		}
		CHECK(held > 0);
		CHECK_EQ(gui_face_check(), 0);
		CHECK_EQ(gui_faces(NULL, 0), before);
		CHECK(!watchface_tried("minimal"));
		for (size_t i = 0; i < held; i++)
			gui_preload_release(&blockers[i]);
		wait_preload_live(&pre_after, pre_before.live);
	}

	/* Full retry after cancellations completes across multiple turns with no file reads. */
	file_reads = text_file_reads();
	neg_calls = 0;
	for (int i = 0; i < 1000 && checked < 0; i++) {
		checked = gui_face_check();
		if (checked < 0) {
			neg_calls++;
			if (registered() >= 2)
				build_steps++;
			CHECK(strcmp(text("icon0"), orig_icon) == 0);
			CHECK(strcmp(text("value0"), orig_val) == 0);
			osal_sleep_ms(2);
		}
	}
	/* Remaining three: minimal, modular and broken_xml (other and broken_build tried above) */
	CHECK_EQ(checked, 3);
	CHECK(neg_calls >= 3);
	CHECK(build_steps >= 2);
	CHECK_EQ(text_file_reads(), file_reads);
	CHECK(!watchface_check_active());
	CHECK_EQ(registered(), 1);
	font_trim();
	wait_preload_live(&pre_after, pre_before.live);
	CHECK_EQ(pre_after.live, pre_before.live);
	CHECK_EQ(pre_after.pending, 0);
	CHECK_EQ(pre_after.used, pre_before.used);

	n = gui_faces(faces, 12);
	CHECK_EQ(n, before - 1);
	CHECK(index_of(faces, n, "tdefault") >= 0);
	CHECK(index_of(faces, n, "other") >= 0);
	CHECK_EQ(index_of(faces, n, "broken_xml"), -1);
	CHECK_EQ(index_of(faces, n, "broken_build"), -1);
	CHECK_EQ(gui_faces(NULL, 0), n);
	CHECK_EQ(gui_face_check(), 0);
	/* Trying them read no list of its own */
	CHECK_EQ(watchface_list_reads(), reads);
}

/* Whether any pixel of img's picture is not black */
static bool drawn(lv_obj_t *img)
{
	const lv_draw_buf_t *b = lv_image_get_src(img);

	if (b == NULL)
		return false;
	for (uint32_t y = 0; y < b->header.h; y++) {
		const uint16_t *row = (const uint16_t *)(b->data + y * b->header.stride);

		for (uint32_t x = 0; x < b->header.w; x++) {
			if (row[x] != 0)
				return true;
		}
	}
	return false;
}

static unsigned int s_refreshed;

static void count_refresh(lv_event_t *e)
{
	LV_UNUSED(e);
	s_refreshed++;
}

static uint32_t displays(void)
{
	uint32_t n = 0;

	for (lv_display_t *d = lv_display_get_next(NULL); d; d = lv_display_get_next(d))
		n++;
	return n;
}

/* The screen of the display a live face is drawn on: the one that is not the default */
static lv_obj_t *live_screen(void)
{
	for (lv_display_t *d = lv_display_get_next(NULL); d; d = lv_display_get_next(d)) {
		if (d != lv_display_get_default())
			return lv_display_get_screen_active(d);
	}
	return NULL;
}

static lv_obj_t *live_find(const char *name)
{
	lv_obj_t *scr = live_screen();

	return scr ? lv_obj_find_by_name(scr, name) : NULL;
}

/* Pixel (x, y) of img's picture, RGB565 */
static uint16_t pixel(lv_obj_t *img, uint32_t x, uint32_t y)
{
	const lv_draw_buf_t *b = lv_image_get_src(img);

	if (b == NULL || x >= b->header.w || y >= b->header.h)
		return 0xffff;
	return ((const uint16_t *)(b->data + y * b->header.stride))[x];
}

/* Pump gui_step() until a preview image receives its buffer; return steps taken. */
static int wait_preview(lv_obj_t *img)
{
	int steps = 0;

	for (int i = 0; i < 200 && lv_image_get_src(img) == NULL; i++) {
		gui_step();
		steps++;
		if (lv_image_get_src(img) == NULL)
			osal_sleep_ms(1);
	}
	return steps;
}

/* Whether two RGB565 draw buffers have identical dimensions and pixels. */
static bool same_pixels(const lv_draw_buf_t *a, const lv_draw_buf_t *b)
{
	if (!a || !b || a->header.w != b->header.w || a->header.h != b->header.h)
		return false;
	for (uint32_t y = 0; y < a->header.h; y++) {
		const uint8_t *ra = a->data + y * a->header.stride;
		const uint8_t *rb = b->data + y * b->header.stride;

		if (memcmp(ra, rb, a->header.w * sizeof(uint16_t)) != 0)
			return false;
	}
	return true;
}

static void moves(void *data, int32_t value, bool final)
{
	LV_UNUSED(data);
	LV_UNUSED(value);
	LV_UNUSED(final);
}

static void check_pictures(void)
{
	/* While something moves, a turn runs one step: what a test stops in the middle */
	struct gui_motion motion = { 0 };
	lv_obj_t *scr = lv_screen_active();
	struct gui_preload_stats pre_before, pre_after;
	uint32_t before = text_color("icon0");
	int32_t slot = subject("face.slot0");
	lv_obj_t *img, *box, *live;
	int rc = 0, steps;
	lv_color_t c;

	/* Another face, drawn incrementally and shrunk */
	img = gui_face_preview(scr, "other", 60, 72);
	CHECK(img != NULL);
	if (img) {
		CHECK(lv_image_get_src(img) == NULL);
		wait_preview(img);
		lv_obj_update_layout(img);
		CHECK_EQ(lv_obj_get_width(img), 60);
		CHECK_EQ(lv_obj_get_height(img), 72);
		CHECK(drawn(img));
		lv_obj_delete(img);
	}
	/* The face in use is shown its own again, and the other is let go */
	CHECK(strcmp(gui_face_current(), "tdefault") == 0);
	CHECK_EQ(subject("face.slot0"), slot);
	CHECK_EQ(text_color("icon0"), before);
	/* Left registered ahead, beside the face in use */
	CHECK_EQ(registered(), 2);

	/* Cancel mid-render: leaves no extra component and balanced preload leases. */
	CHECK_EQ(gui_face_prepare(NULL), 0);
	gui_step();
	CHECK_EQ(registered(), 1);
	wait_preload_idle(&pre_before);
	img = gui_face_preview(scr, "other", 60, 72);
	CHECK(img != NULL && lv_image_get_src(img) == NULL);
	if (img)
		lv_obj_delete(img);
	gui_step();
	CHECK_EQ(registered(), 1);
	wait_preload_live(&pre_after, pre_before.live);
	CHECK_EQ(pre_after.live, pre_before.live);
	CHECK_EQ(pre_after.pending, 0);

	/* Cancel mid-build after one step on a multi-step face. */
	CHECK(gui_motion_run(&motion, moves, NULL));
	img = gui_face_preview(scr, "tdefault", 60, 72);
	CHECK(img != NULL && lv_image_get_src(img) == NULL);
	gui_step();
	if (img) {
		CHECK(lv_image_get_src(img) == NULL);
		lv_obj_delete(img);
	}
	gui_motion_stop(&motion);
	gui_step();
	CHECK_EQ(registered(), 1);
	wait_preload_live(&pre_after, pre_before.live);
	CHECK_EQ(pre_after.live, pre_before.live);
	CHECK_EQ(pre_after.pending, 0);

	/*
	 * One that does not build has an empty picture; one that is not there or does not read none
	 */
	{
		int broken_owner = 0;

		for (int i = 0;
		     i < 500 &&
		     gui_preload(&broken_owner, "S:faces/broken_build/face.xml") == GUI_LOADING;
		     i++)
			osal_sleep_ms(2);
		CHECK_EQ(gui_preload(&broken_owner, "S:faces/broken_build/face.xml"), GUI_READY);
		img = gui_face_preview(scr, "broken_build", 60, 72);
		CHECK(img != NULL);
		for (int i = 0; i < 10; i++) {
			gui_step();
			osal_sleep_ms(1);
		}
		CHECK(img != NULL && lv_image_get_src(img) == NULL);
		if (img)
			lv_obj_delete(img);
		gui_preload_release(&broken_owner);
		gui_step();
		CHECK_EQ(registered(), 1);
		wait_preload_live(&pre_after, pre_before.live);
		CHECK_EQ(pre_after.live, pre_before.live);
		CHECK_EQ(pre_after.pending, 0);
	}
	CHECK(gui_face_preview(scr, "missing", 60, 72) == NULL);
	CHECK(gui_face_preview(scr, "no_txt", 60, 72) == NULL);
	CHECK(gui_face_preview(scr, "../tdefault", 60, 72) == NULL);

	/* The face in use: completes in > 1 step with pixels matching a sync snapshot. */
	CHECK(gui_motion_run(&motion, moves, NULL));
	img = gui_face_preview(scr, "tdefault", 60, 72);
	CHECK(img != NULL && lv_image_get_src(img) == NULL);
	if (img) {
		lv_obj_t *ref_scr, *ref_view;
		lv_draw_buf_t *ref_full = NULL, *ref_small = NULL;

		steps = wait_preview(img);
		gui_motion_stop(&motion);
		CHECK(steps > 1);
		CHECK(drawn(img));

		ref_scr = lv_obj_create(NULL);
		CHECK(ref_scr != NULL);
		if (ref_scr) {
			lv_obj_remove_style_all(ref_scr);
			lv_obj_set_style_bg_color(ref_scr, lv_color_black(), 0);
			lv_obj_set_style_bg_opa(ref_scr, LV_OPA_COVER, 0);
			ref_view = loader_create(ref_scr, watchface_component());
			CHECK(ref_view != NULL);
			if (ref_view) {
				gui_layout(ref_scr);
				ref_full = gui_snapshot(ref_scr, LV_COLOR_FORMAT_RGB565);
			}
			lv_obj_delete(ref_scr);
		}
		CHECK(ref_full != NULL);
		if (ref_full) {
			ref_small = gui_face_thumbnail(ref_full, 60, 72);
			lv_draw_buf_destroy(ref_full);
		}
		CHECK(same_pixels(lv_image_get_src(img), ref_small));
		if (ref_small)
			lv_draw_buf_destroy(ref_small);
		lv_obj_delete(img);
	}

	/*
	 * Live: an image filling the box's content, inside its border and padding, the face in use
	 * drawn into it on a display of its own, at the size of the screen and scaled to the
	 * content's width, its top left at the picture's (a pixel either way, rounding), the opaque
	 * frame round it outside
	 */
	box = lv_obj_create(scr);
	lv_obj_remove_style_all(box);
	lv_obj_set_size(box, 136, 136);
	lv_obj_set_style_border_width(box, 4, 0);
	lv_obj_set_style_pad_all(box, 4, 0);
	lv_obj_set_style_radius(box, 28, 0);
	live = NULL;
	CHECK_EQ(gui_face_live_step(box, NULL, &live), 0);
	CHECK_EQ(gui_face_live_step(box, NULL, &live), 0);
	CHECK_EQ(gui_face_live_step(box, NULL, &live), 0);
	lv_refr_now(NULL);
	CHECK(live && lv_image_get_src(live) == NULL);
	if (live)
		lv_obj_delete(live);
	CHECK_EQ(displays(), 1);
	live = NULL;
	for (unsigned n = 0; !rc && n < 100; n++)
		rc = gui_face_live_step(box, NULL, &live);
	CHECK_EQ(rc, 1);
	if (live) {
		lv_refr_now(NULL);
		CHECK(drawn(live));
		lv_obj_delete(live);
	}
	CHECK_EQ(displays(), 1);
	live = gui_face_live(box, NULL);
	CHECK(live != NULL && lv_obj_check_type(live, &lv_image_class));
	CHECK_EQ(displays(), 2);
	if (live) {
		lv_obj_t *holder = lv_obj_get_child(live_screen(), 0);
		lv_area_t f;

		s_refreshed = 0;
		lv_obj_add_event_cb(live, count_refresh, LV_EVENT_REFRESH, NULL);
		lv_obj_update_layout(box);
		CHECK_EQ(lv_obj_get_width(live), 120);
		CHECK_EQ(lv_obj_get_height(live), 120);
		CHECK(!lv_obj_is_clickable(live));
		/* Built, not drawn: hidden, with no picture, till its display refreshes */
		CHECK(lv_obj_is_hidden(live));
		CHECK(lv_image_get_src(live) == NULL);
		CHECK_EQ(s_refreshed, 0);
		lv_refr_now(NULL);
		CHECK(!lv_obj_is_hidden(live));
		CHECK_EQ(s_refreshed, 1);
		CHECK(drawn(live));
		CHECK(holder != NULL);
		if (holder) {
			/*
			 * Rounded as the box's content is, by 20, the box's 28 less its border and
			 * padding: with the face's own background white, black at the picture's
			 * corners only, not along its edges, nor at (7, 7), which rounding by 28
			 * would leave black
			 */
			lv_obj_set_style_bg_color(holder, lv_color_white(), 0);
			lv_refr_now(NULL);
			CHECK_EQ(pixel(live, 0, 0), 0);
			CHECK_EQ(pixel(live, 119, 119), 0);
			CHECK(pixel(live, 60, 0) != 0);
			CHECK(pixel(live, 0, 60) != 0);
			CHECK(pixel(live, 7, 7) != 0);
			lv_obj_set_style_bg_color(holder, lv_color_black(), 0);
			CHECK_EQ(lv_obj_get_style_transform_scale_x(holder, 0),
				 120 * LV_SCALE_NONE /
					 lv_display_get_horizontal_resolution(
						 lv_display_get_default()));
			/*
			 * It maps the area it is given, the face's own, through the scaling above
			 * it
			 */
			lv_obj_get_coords(lv_obj_get_child(holder, 0), &f);
			lv_obj_get_transformed_area(lv_obj_get_child(holder, 0), &f,
						    LV_OBJ_POINT_TRANSFORM_FLAG_RECURSIVE);
			CHECK(LV_ABS(f.x1) <= 1 && LV_ABS(f.y1) <= 1);
		}
		CHECK(live_find("icon0") != NULL);
		/* None of it is on the screen: only the picture is */
		CHECK(lv_obj_find_by_name(box, "icon0") == NULL);
		/* Its data follow, and the picture is drawn again for them */
		set_hr(140);
		CHECK_EQ(complication_ring_fill(live_find("ring0"), &c), 360);
		lv_refr_now(NULL);
		CHECK(s_refreshed > 0);
		/* Let go of: the picture stays, and nothing draws into it any more */
		gui_face_still(live);
		CHECK_EQ(displays(), 1);
		CHECK(drawn(live));
		s_refreshed = 0;
		set_hr(60);
		lv_refr_now(NULL);
		CHECK_EQ(s_refreshed, 0);
		/* Anything else is left as it is */
		gui_face_still(box);
		gui_face_still(NULL);
	}
	lv_obj_delete(box);
	gui_step();
	CHECK_EQ(displays(), 1);
	CHECK(s_face != NULL && lv_obj_find_by_name(s_face, "icon0") != NULL);
	CHECK(gui_face_live(NULL, NULL) == NULL);

	/*
	 * Another face live beside the face in use: its own slot, the battery, in its own colours,
	 * which have no blue for charging; the face in use as it was. With one set of subjects for
	 * both, it would show the heart rate in the face in use's red.
	 */
	box = lv_obj_create(scr);
	lv_obj_remove_style_all(box);
	lv_obj_set_size(box, 120, 120);
	live = gui_face_live(box, "other");
	CHECK(live != NULL);
	if (live) {
		lv_obj_t *o = live_find("other0");

		set_battery(19, DC_CHARGE_CHARGING);
		CHECK(o != NULL);
		if (o)
			CHECK_EQ(lv_color_to_u32(lv_obj_get_style_text_color(o, 0)) & 0xFFFFFF,
				 0xFFD60A);
		CHECK_EQ(text_color("icon0"), before);
		set_battery(86, DC_CHARGE_NONE);
	}
	CHECK(strcmp(gui_face_current(), "tdefault") == 0);
	CHECK_EQ(subject("face.slot0"), slot);
	CHECK(gui_face_live(box, "missing") == NULL);
	/* Deleted with its box, display and all */
	lv_obj_delete(box);
	gui_step();
	CHECK_EQ(displays(), 1);
	/* Let go of with its last face; broken_build, registered ahead by its picture, too */
	CHECK_EQ(gui_face_prepare(NULL), 0);
	CHECK_EQ(registered(), 1);
}

static unsigned int s_seconds;

static void count_second(const struct dc_topic *t, const void *data, void *user)
{
	LV_UNUSED(t);
	LV_UNUSED(data);
	LV_UNUSED(user);
	s_seconds++;
}

/* The gui running for ms, a step every 5 ms, as its loop would */
static void run_for(uint32_t ms)
{
	for (uint32_t t = 0; t < ms; t += 5) {
		osal_sleep_ms(5);
		gui_step();
	}
}

/* time/clock, as the time service publishes it, with the minute begun ago_ms before now */
static void set_clock(uint8_t minute, uint32_t ago_ms)
{
	struct dc_time_clock c = { .hour = 10, .minute = minute };

	c.minute_uptime_ms = osal_time_ms() - ago_ms;
	CHECK_EQ(dc_publish(&dc_time_clock, &c, sizeof(c)), DC_OK);
	gui_step();
	/* Deliver all the publish causes before the counters are read, whatever a step's budget */
	dc_exec_run(gui_dc_exec());
}

static int second(void)
{
	struct dc_face_clock f;

	if (dc_read(&dc_face_clock, &f, sizeof(f)) != DC_OK)
		return -1;
	return f.second;
}

/*
 * The second, from time/clock: a face is built, so face/clock is published, once a second, on
 * the second; past the end of the minute it stays 59 until the next minute's time/clock
 */
static void check_second(void)
{
	dc_sub_t sub = dc_subscribe(&dc_face_clock, gui_dc_exec(), count_second, NULL);
	unsigned int n;

	gui_step();
	/* 10:09:30.250 */
	set_clock(9, 30250);
	CHECK_EQ(second(), 30);
	n = s_seconds;
	/* 30.995: still 30, published once */
	run_for(745);
	CHECK_EQ(second(), 30);
	CHECK_EQ(s_seconds, n);
	/* 31.005: 31, within a step of the second */
	run_for(10);
	CHECK_EQ(second(), 31);
	CHECK_EQ(s_seconds, n + 1);
	/* Two seconds on, two more */
	run_for(2000);
	CHECK_EQ(second(), 33);
	CHECK_EQ(s_seconds, n + 3);

	/* 59.990, and on past the minute with no new time/clock: 59 */
	set_clock(9, 59990);
	CHECK_EQ(second(), 59);
	run_for(1500);
	CHECK_EQ(second(), 59);
	/* The next minute's time/clock: 0 at once */
	set_clock(10, 0);
	gui_step();
	CHECK_EQ(second(), 0);
	/* The time set back: the second follows at once */
	set_clock(10, 42000);
	gui_step();
	CHECK_EQ(second(), 42);
	dc_unsubscribe(sub);
}

/* With no face built there is no second: face/clock is not published */
static void check_no_second(void)
{
	dc_sub_t sub = dc_subscribe(&dc_face_clock, gui_dc_exec(), count_second, NULL);
	unsigned int n;

	/* The subscription's first call, for the value there is, comes at once */
	gui_step();
	n = s_seconds;
	run_for(3000);
	CHECK_EQ(s_seconds, n);
	dc_unsubscribe(sub);
}

static void check_broken(void)
{
	static const char *const broken[] = {
		"no_txt",
		"bad_txt",
		"missing",
		"../tdefault",
	};

	struct dc_face_watchface_set a = { 0 };

	/* None of them is found or reads right: refused, the default stays, nothing is switched */
	for (size_t i = 0; i < sizeof(broken) / sizeof(broken[0]); i++) {
		CHECK_EQ(set_face(broken[i], 0, 0, 0, 0), DC_EINVAL);
		CHECK(strcmp(gui_face_current(), "tdefault") == 0);
		CHECK_EQ(s_changes, 0);
		CHECK(s_face != NULL && lv_obj_find_by_name(s_face, "icon0") != NULL);
	}
	/* Nothing to change, a field there is none of, an empty name */
	CHECK_EQ(call_set(&a), DC_EINVAL);
	a.mask = 1u << (DC_FACE_WATCHFACE_SLOT3 + 1);
	CHECK_EQ(call_set(&a), DC_EINVAL);
	a.mask = 1u << DC_FACE_WATCHFACE_NAME;
	CHECK_EQ(call_set(&a), DC_EINVAL);
	CHECK_EQ(s_changes, 0);
	CHECK(strcmp(published().name, "tdefault") == 0);
}

static void check_switch(void)
{
	/* Another face: built in place of the old, whose component goes */
	CHECK_EQ(set_face("other", 0, 0, 0, 0), DC_OK);
	CHECK_EQ(s_changes, 1);
	CHECK(strcmp(published().name, "other") == 0);
	CHECK(strcmp(gui_face_current(), "other") == 0);
	CHECK(s_face != NULL && lv_obj_find_by_name(s_face, "other0") != NULL);
	CHECK_EQ(subject("face.slot0"), complication_thing("battery"));
	/* Without a colour for charging, the bands go on while it charges */
	set_battery(19, DC_CHARGE_CHARGING);
	CHECK_EQ(text_color("other0"), 0xFFD60A);
	set_battery(21, DC_CHARGE_CHARGING);
	CHECK_EQ(text_color("other0"), 0x30D158);
	gui_step();
	CHECK_EQ(registered(), 1);

	/*
	 * Ones that register but do not build, an element or a subject there is none of, which
	 * LVGL only finds as it builds them, tried already: refused, the face in use stays
	 */
	CHECK_EQ(set_face("broken_build", 0, 0, 0, 0), DC_EINVAL);
	CHECK_EQ(set_face("broken_xml", 0, 0, 0, 0), DC_EINVAL);
	CHECK_EQ(s_changes, 1);
	CHECK(strcmp(gui_face_current(), "other") == 0);
	CHECK(s_face != NULL && lv_obj_find_by_name(s_face, "other0") != NULL);
	gui_step();
	CHECK_EQ(registered(), 1);
	/* Back to the default, for what follows */
	CHECK_EQ(set_face("tdefault", 0, 0, 0, 0), DC_OK);
	CHECK_EQ(s_changes, 2);
	gui_step();
	CHECK_EQ(registered(), 1);
}

/*
 * Each face keeps its own options and slots: changed on one, they stay with it while another is
 * in use, and it has them again when it is put back on; a face built live beside it, as the
 * picker's cards are, shows its own
 */
static void check_kept(void)
{
	struct dc_face_watchface_set a = { .mask = 1u << DC_FACE_WATCHFACE_SLOT0, .v.slot0 = 1 };
	lv_obj_t *other;

	CHECK(strcmp(gui_face_current(), "tdefault") == 0);
	/* The face in use, its slot 0 to steps */
	CHECK_EQ(call_set(&a), DC_OK);
	CHECK_EQ(subject("face.slot0"), complication_thing("steps"));
	CHECK_EQ(published().slot0, 1);
	/* Another, named with no fields of its own: put on, at what it had */
	a.mask = 1u << DC_FACE_WATCHFACE_NAME;
	snprintf(a.v.name, sizeof(a.v.name), "other");
	CHECK_EQ(call_set(&a), DC_OK);
	CHECK(strcmp(gui_face_current(), "other") == 0);
	CHECK_EQ(subject("face.slot0"), complication_thing("battery"));
	CHECK_EQ(published().slot0, 0);
	/* tdefault, live beside it, as it was set */
	other = watchface_build(lv_screen_active(), "tdefault");
	CHECK(other != NULL);
	if (other) {
		lv_obj_t *icon = lv_obj_find_by_name(other, "icon0");

		CHECK(icon != NULL && strcmp(lv_label_get_text(icon), "\uE536") == 0);
		lv_obj_delete(other);
	}
	gui_step();
	/* And back on: as it was set */
	snprintf(a.v.name, sizeof(a.v.name), "tdefault");
	CHECK_EQ(call_set(&a), DC_OK);
	CHECK(strcmp(gui_face_current(), "tdefault") == 0);
	CHECK_EQ(subject("face.slot0"), complication_thing("steps"));
	CHECK(strcmp(text("icon0"), "\uE536") == 0);
	CHECK_EQ(published().slot0, 1);
	/* Its defaults again, for what follows */
	CHECK_EQ(set_face("", 0, 0, 0, 0), DC_OK);
	gui_step();
	CHECK_EQ(registered(), 1);
}

/* The label called name shows want: text in another language waits for its outlines to be read */
static bool shows(const char *name, const char *want)
{
	for (int i = 0; i < 500 && strcmp(text(name), want) != 0; i++) {
		gui_step();
		osal_sleep_ms(2);
	}
	return strcmp(text(name), want) == 0;
}

/* The note and the amount of the steps, from none to past the goal, and nothing that counts them */
static void check_notes(void)
{
	uint32_t color;

	set_steps(0, 8000);
	CHECK_STR(text("slot0"), "0");
	CHECK_STR(text("note0"), "Goal 8,000");
	CHECK_EQ(fill("bar0", &color), 0);
	set_steps(6432, 8000);
	CHECK_STR(text("slot0"), "6,432");
	CHECK_EQ(fill("bar0", &color), 289);
	CHECK_EQ(color, 0xFFD60A);
	/* One short of the goal, and the goal */
	set_steps(7999, 8000);
	CHECK_STR(text("note0"), "Goal 8,000");
	CHECK_EQ(text_color("note0"), 0xA4A4A4);
	set_steps(8000, 8000);
	CHECK_STR(text("note0"), "Goal reached");
	CHECK_EQ(text_color("note0"), 0xFFD60A);
	CHECK_EQ(fill("bar0", &color), 360);
	/* Both follow the language where they are */
	text_set_language("zh");
	CHECK(shows("note0", "目标达成"));
	set_steps(12345, 20000);
	CHECK_STR(text("slot0"), "12,345");
	CHECK(shows("note0", "目标 20,000"));
	CHECK_EQ(text_color("note0"), 0xA4A4A4);
	text_set_language("en");
	CHECK(shows("note0", "Goal 20,000"));
	/* A new day */
	set_steps(20000, 20000);
	set_steps(0, 20000);
	CHECK_STR(text("note0"), "Goal 20,000");
	CHECK_EQ(text_color("note0"), 0xA4A4A4);
	CHECK_EQ(fill("bar0", &color), 0);
	/* Something that counts has a goal */
	set_steps(0, 0);
	CHECK_STR(text("slot0"), "\u2014");
	CHECK_STR(text("note0"), "Steps");
	/* A thing with nothing more to say has its name */
	set_battery(50, DC_CHARGE_NONE);
	set_face("", 0, 0, 2, 0);
	CHECK_STR(text("slot0"), "50");
	CHECK_STR(text("note0"), "Battery");
	CHECK_EQ(fill("bar0", &color), 180);
	set_face("", 0, 0, 0, 0);
}

static lv_area_t box(const char *name)
{
	lv_obj_t *obj = part(name);
	lv_area_t a = { 0 };

	if (obj)
		lv_obj_get_coords(obj, &a);
	return a;
}

/* What a slot of the firmware's default face shows is in its card or ring, and nothing meets */
static void check_room(const char *what)
{
	lv_area_t card, num, note, icon, bar, ring, value;
	int32_t dx, dy, r;
	int before = test_failures;

	gui_step();
	lv_obj_update_layout(s_face);
	card = box("spot0");
	icon = box("icon0");
	num = box("slot0");
	note = box("note0");
	bar = box("bar0");
	CHECK(icon.x1 >= card.x1 && icon.x2 < num.x1);
	CHECK(num.x2 <= bar.x2);
	CHECK(note.x1 == bar.x1 && note.x2 <= bar.x2);
	CHECK(note.y2 < bar.y2 && bar.y2 < card.y2);
	/* The middle of a digit's top and bottom edge on the outer side, in the ring's inside */
	ring = box("ring1");
	value = box("slot1");
	r = lv_area_get_width(&ring) / 2 - 8;
	dx = lv_area_get_width(&value) / 2;
	dy = (value.y1 + value.y2) / 2 - (ring.y1 + ring.y2) / 2 + 11;
	CHECK(dx * dx + dy * dy <= r * r);
	if (test_failures != before)
		printf("  %s in %s: \"%s\", \"%s\", \"%s\"\n", what, text_language(), text("slot0"),
		       text("note0"), text("slot1"));
}

/* The firmware's default face: steps and the battery, whatever they are, in both languages */
static void check_modular(void)
{
	static const struct {
		const char *lang, *steps, *goal, *reached;
	} langs[] = {
		{ "zh", "步数", "目标 100,000", "目标达成" },
		{ "en", "Steps", "Goal 100,000", "Goal reached" },
	};
	uint32_t color;

	CHECK_EQ(set_face("modular", 0, 0, 0, 0), DC_OK);
	CHECK_STR(gui_face_current(), "modular");
	CHECK_EQ(subject("face.slot0"), complication_thing("steps"));
	CHECK_EQ(subject("face.slot1"), complication_thing("battery"));
	check_notes();
	for (size_t i = 0; i < 2; i++) {
		text_set_language(langs[i].lang);
		set_steps(0, 0);
		set_battery(100, DC_CHARGE_FULL);
		CHECK(shows("note0", langs[i].steps));
		CHECK_STR(text("slot0"), "\u2014");
		CHECK_EQ(fill("bar0", &color), 0);
		CHECK_STR(text("slot1"), "100");
		CHECK_EQ(fill("ring1", &color), 360);
		check_room("no steps");
		set_steps(99999, 100000);
		CHECK(shows("note0", langs[i].goal));
		CHECK_STR(text("slot0"), "99,999");
		check_room("the longest goal");
		set_steps(100000, 100000);
		CHECK(shows("note0", langs[i].reached));
		check_room("reached");
		CHECK_EQ(text_color("note0"), 0xFFD60A);
		set_battery(9, DC_CHARGE_NONE);
		CHECK_EQ(text_color("icon1"), 0xFF453A);
		set_battery(9, DC_CHARGE_CHARGING);
		CHECK_EQ(text_color("icon1"), 0xFF453A);
	}
	/* Every thing it offers in its card has something to say there */
	for (uint8_t k = 1; k <= 3; k++) {
		CHECK_EQ(set_face("", 0, 0, k, 0), DC_OK);
		CHECK(text("note0")[0] != '\0');
		CHECK(text("icon0")[0] != '\0');
		check_room("each thing");
	}
	set_face("", 0, 0, 0, 0);
	CHECK_EQ(set_face("tdefault", 0, 0, 0, 0), DC_OK);
	gui_step();
	CHECK_EQ(registered(), 1);
}

/*
 * Three faces live on cards, as the picker's middle and those beside it, the face in use among
 * them; the cards deleted, as the picker closes: only the face in use is registered after
 */
static void check_cards_gone(void)
{
	static const char *const names[] = { "other", "tdefault", "minimal" };
	lv_obj_t *box[3];

	CHECK(strcmp(gui_face_current(), "tdefault") == 0);
	for (int i = 0; i < 500 && gui_preload(box, "S:faces/minimal/face.xml") == GUI_LOADING; i++)
		osal_sleep_ms(2);
	CHECK_EQ(gui_preload(box, "S:faces/minimal/face.xml"), GUI_READY);
	for (size_t i = 0; i < 3; i++) {
		box[i] = lv_obj_create(lv_screen_active());
		lv_obj_set_size(box[i], 60, 72);
		CHECK(gui_face_live(box[i], names[i]) != NULL);
	}
	gui_preload_release(box);
	CHECK_EQ(registered(), 3);
	for (size_t i = 0; i < 3; i++)
		lv_obj_delete(box[i]);
	gui_step();
	CHECK_EQ(registered(), 1);
}

/*
 * Faces put on as the picker does: registered ahead, by a picture of the face or by name, then
 * put on at once, and published; face/watchface_set naming the face in use then changes nothing
 */
static void check_put_on(void)
{
	unsigned int n = s_changes;
	lv_obj_t *img;

	CHECK(strcmp(gui_face_current(), "tdefault") == 0);
	/* A picture of a face leaves it registered ahead, beside the face in use */
	img = gui_face_preview(lv_screen_active(), "other", 60, 72);
	CHECK(img != NULL);
	if (img) {
		wait_preview(img);
		CHECK(drawn(img));
		lv_obj_delete(img);
	}
	CHECK_EQ(registered(), 2);
	/* Let go of; the face in use, and the one registered ahead already, need nothing */
	CHECK_EQ(gui_face_prepare("tdefault"), 0);
	CHECK_EQ(gui_face_prepare(NULL), 0);
	CHECK_EQ(registered(), 1);
	/* One that does not load is not registered ahead */
	CHECK_EQ(gui_face_prepare("bad_txt"), -1);
	CHECK_EQ(registered(), 1);
	{
		unsigned int reads = text_file_reads();

		CHECK_EQ(gui_face_prepare("other"), 0);
		CHECK_EQ(text_file_reads(), reads);
	}
	CHECK_EQ(gui_face_prepare("other"), 0);
	CHECK_EQ(registered(), 2);

	/* Put on: the one registered ahead, built through gui_face_on_change() before it returns */
	CHECK_EQ(gui_face_put_on("other"), 0);
	CHECK_EQ(s_changes, n + 1);
	CHECK(strcmp(gui_face_current(), "other") == 0);
	CHECK(s_face != NULL && lv_obj_find_by_name(s_face, "other0") != NULL);
	gui_step();
	CHECK_EQ(registered(), 1);
	CHECK(strcmp(published().name, "other") == 0);
	/* Named afterwards, it changes nothing */
	CHECK_EQ(set_face("other", 0, 0, 0, 0), DC_OK);
	CHECK_EQ(s_changes, n + 1);
	/*
	 * The face in use: nothing; ones that do not load or are not there: the face in use stays
	 */
	CHECK_EQ(gui_face_put_on("other"), 0);
	CHECK_EQ(gui_face_put_on("bad_txt"), -1);
	CHECK_EQ(gui_face_put_on("missing"), -1);
	CHECK_EQ(s_changes, n + 1);
	CHECK(strcmp(gui_face_current(), "other") == 0);
	/* Put on without being registered ahead */
	CHECK_EQ(gui_face_put_on("tdefault"), 0);
	CHECK_EQ(s_changes, n + 2);
	CHECK(strcmp(gui_face_current(), "tdefault") == 0);
	gui_step();
	CHECK_EQ(registered(), 1);

	gui_face_on_change(NULL, NULL);
	gui_face_delete(s_face);
	s_face = NULL;
}

void test_face(void)
{
	lv_obj_t *scr = lv_screen_active();

	CHECK_EQ(gui_face_init(), 0);
	for (int i = 0; i < 500 && !gui_face_boot_ready(); i++)
		osal_sleep_ms(2);
	CHECK(gui_face_boot_ready());
	CHECK(strcmp(gui_face_current(), "") == 0);
	/* No face was put on: the default */
	s_face = gui_face_create(scr);
	CHECK(s_face != NULL);
	if (s_face == NULL)
		return;
	CHECK(strcmp(gui_face_current(), "tdefault") == 0);

	check_options();
	check_slots();
	check_no_data();
	check_no_redraw();
	check_colors();
	check_rings();
	check_battery_icon();
	check_list();
	check_set_async(scr);
	check_tried();
	/* Hold the second fixture for the synchronous preview and selection
	 * calls, just as the picker does while a card is centered. */
	for (int i = 0; i < 500 && gui_preload(&s_face, "S:faces/other/face.xml") == GUI_LOADING;
	     i++)
		osal_sleep_ms(2);
	CHECK_EQ(gui_preload(&s_face, "S:faces/other/face.xml"), GUI_READY);
	check_pictures();
	check_second();
	gui_face_on_change(on_change, scr);
	check_broken();
	check_switch();
	check_kept();
	check_modular();
	check_cards_gone();
	check_put_on();
	gui_preload_release(&s_face);
	gui_face_boot_release();
	check_no_second();
	{
		const char *comp = watchface_component();
		struct gui_preload_stats st;

		if (comp)
			loader_component_drop(comp);
		/* With the faces and the outlines kept for reuse, nothing is staged */
		wait_preload_idle(&st);
		font_trim();
		wait_preload_idle(&st);
		CHECK_EQ(st.live, 0);
		CHECK_EQ(st.pending, 0);
		CHECK_EQ(st.used, 0);
	}
}
