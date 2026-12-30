// SPDX-License-Identifier: GPL-3.0-only
/*
 * Copyright (c) 2026 Troy Mitchell <me@troy-y.org>
 *
 * gui tests: repeated rows and string When, built by the GUI. A Repeat's rows are a fixed tree
 * by the time the GUI builds the page; a When on the app's string field follows its text, one on
 * its integer field its number as before, and a When that compares the integer with text fails
 * the page it is in. Two labels in one place take turns by the opacity their Whens attach. An
 * element with Whens that hide it is gone while any of them matches, and its place with it.
 */
#include "harness.h"

#include "gui/gui.h"
#include "gui/preload.h"
#include "loader/fonts.h"
#include "loader/loader.h"
#include "src/stdlib/builtin/lv_tlsf.h"

#include <string.h>

#define LIT  0x66dd00
#define BASE 0xfedcba

static const struct dc_topic *const s_topics[] = { &tapp_main };

static struct gui_app_page page(const char *path)
{
	return (struct gui_app_page){
		.path = path,
		.app = "tapp",
		.topics = s_topics,
		.ntopics = 1,
		.events = &tapp_ui,
	};
}

/* Whether the label named name in root has the color of the style its When attaches */
static bool lit(lv_obj_t *root, const char *name)
{
	lv_obj_t *label = lv_obj_find_by_name(root, name);

	CHECK(label != NULL);
	return label && lv_color_eq(lv_obj_get_style_text_color(label, 0), lv_color_hex(LIT));
}

/* Whether it has the color of its own style alone */
static bool plain(lv_obj_t *root, const char *name)
{
	lv_obj_t *label = lv_obj_find_by_name(root, name);

	CHECK(label != NULL);
	return label && lv_color_eq(lv_obj_get_style_text_color(label, 0), lv_color_hex(BASE));
}

/* Whether the label at_23 is drawn as it is and the label other not at all, or the reverse, both
 * in the same place */
static bool takes_turn(lv_obj_t *root, bool at_23)
{
	lv_obj_t *a = lv_obj_find_by_name(root, "at_23"), *b = lv_obj_find_by_name(root, "other");
	lv_area_t at_a, at_b;

	CHECK(a && b);
	if (!a || !b)
		return false;
	lv_obj_update_layout(root);
	lv_obj_get_coords(a, &at_a);
	lv_obj_get_coords(b, &at_b);
	CHECK_EQ(at_a.x1, at_b.x1);
	CHECK_EQ(at_a.y1, at_b.y1);
	return lv_obj_get_style_opa_recursive(a, LV_PART_MAIN) ==
		       (at_23 ? LV_OPA_COVER : LV_OPA_TRANSP) &&
	       lv_obj_get_style_opa_recursive(b, LV_PART_MAIN) ==
		       (at_23 ? LV_OPA_TRANSP : LV_OPA_COVER);
}

/* Whether the entry goes is there, and the one after it below it or in its place */
static bool there(lv_obj_t *root)
{
	lv_obj_t *goes = lv_obj_find_by_name(root, "goes"),
		 *stays = lv_obj_find_by_name(root, "stays");
	lv_area_t at, list;
	bool hidden;

	CHECK(goes && stays);
	if (!goes || !stays)
		return false;
	hidden = lv_obj_is_hidden(goes);
	lv_obj_update_layout(root);
	lv_obj_get_coords(stays, &at);
	lv_obj_get_coords(lv_obj_get_parent(stays), &list);
	CHECK_EQ(at.y1 - list.y1, hidden ? 0 : lv_obj_get_height(goes));
	return !hidden;
}

/* The rows of apps/tapp/repeat/languages.txt, and the Whens of the page as its subjects change */
static void rows_and_whens(void)
{
	struct gui_app_page p = page("S:test/xml/repeat.xml");
	lv_subject_t *label, *count;
	lv_obj_t *root;

	CHECK_EQ(wait_ready(&p, p.path), GUI_READY);
	root = gui_page_create(lv_screen_active(), &p);
	gui_preload_release(&p);
	CHECK(root != NULL);
	if (!root)
		return;
	/* The rows, in the source's order, each with the item's name and code; then the labels
	 * written after the Repeat */
	CHECK_EQ(lv_obj_get_child_count(root), 6);
	CHECK_STR(lv_obj_get_name(lv_obj_get_child(root, 0)), "row_en");
	CHECK_STR(lv_obj_get_name(lv_obj_get_child(root, 1)), "row_zh");
	CHECK_STR(lv_obj_get_name(lv_obj_get_child(root, 2)), "digits");
	CHECK_STR(text_of(root, "name_en"), "English");
	CHECK_STR(text_of(root, "name_zh"), "\xe4\xb8\xad\xe6\x96\x87");
	label = loader_subject_find(p.path, "main.label");
	count = loader_subject_find(p.path, "main.count");
	CHECK(label && label->type == LV_SUBJECT_TYPE_STRING);
	CHECK(count && count->type == LV_SUBJECT_TYPE_INT);
	if (!label || !count)
		goto done;

	/* A string When: lit while the text is its equals, and only then */
	lv_subject_set_string(label, "zh");
	CHECK(lit(root, "name_zh"));
	CHECK(plain(root, "name_en"));
	CHECK(plain(root, "digits"));
	lv_subject_set_string(label, "en");
	CHECK(lit(root, "name_en"));
	CHECK(plain(root, "name_zh"));
	/* The text whole: a prefix, a longer text and another case are no match */
	lv_subject_set_string(label, "e");
	CHECK(plain(root, "name_en"));
	lv_subject_set_string(label, "enx");
	CHECK(plain(root, "name_en"));
	lv_subject_set_string(label, "EN");
	CHECK(plain(root, "name_en"));
	/* Digits on a string field are text */
	lv_subject_set_string(label, "42");
	CHECK(lit(root, "digits"));
	CHECK(plain(root, "name_en") && plain(root, "name_zh"));
	lv_subject_set_string(label, "042");
	CHECK(plain(root, "digits"));
	lv_subject_set_string(label, "");
	CHECK(plain(root, "digits") && plain(root, "name_en") && plain(root, "name_zh"));

	/* An integer When as before */
	CHECK(plain(root, "count"));
	CHECK(takes_turn(root, false));
	lv_subject_set_int(count, 23);
	CHECK(lit(root, "count"));
	CHECK(takes_turn(root, true));
	lv_subject_set_int(count, 2);
	CHECK(plain(root, "count"));
	CHECK(takes_turn(root, false));
	/* The string Whens did not follow the integer */
	CHECK(plain(root, "name_en") && plain(root, "digits"));

	/* Hidden by any of three Whens on two subjects, and back once none matches */
	CHECK(!there(root));
	lv_subject_set_int(count, 3);
	CHECK(there(root));
	lv_subject_set_int(count, 1);
	CHECK(!there(root));
	lv_subject_set_string(label, "away");
	CHECK(!there(root));
	lv_subject_set_int(count, 0);
	CHECK(!there(root));
	lv_subject_set_string(label, "awa");
	CHECK(there(root));
done:
	gui_page_delete(root, &p);
	CHECK_EQ(lv_obj_get_child_count(lv_screen_active()), 0);
}

/* An equals that is no integer on the integer field: the page reads, and does not build */
static void integer_with_text(void)
{
	struct gui_app_page p = page("S:test/xml/when_int_text.xml");
	lv_obj_t *root;

	CHECK_EQ(wait_ready(&p, p.path), GUI_READY);
	root = gui_page_create(lv_screen_active(), &p);
	gui_preload_release(&p);
	CHECK(root == NULL);
	if (root)
		gui_page_delete(root, &p);
	CHECK_EQ(lv_obj_get_child_count(lv_screen_active()), 0);
}

/* A page with a Repeat, built and deleted twice, gives back what it took the second time: the
 * string Whens' copies of their text go with their labels */
static void memory(void)
{
	struct gui_app_page p = page("S:test/xml/repeat.xml");
	size_t split = lv_tlsf_block_size_min() + lv_tlsf_alloc_overhead();
	lv_mem_monitor_t before, after;
	lv_obj_t *root;

	for (int pass = 0; pass < 2; pass++) {
		lv_mem_monitor(&before);
		CHECK_EQ(wait_ready(&p, p.path), GUI_READY);
		root = gui_page_create(lv_screen_active(), &p);
		gui_preload_release(&p);
		CHECK(root != NULL);
		gui_page_delete(root, &p);
		lv_mem_monitor(&after);
	}
	/* As test_transition.c: the same number of allocations, and no block of the page left */
	CHECK_EQ(after.used_cnt, before.used_cnt);
	CHECK(before.free_size < after.free_size + split);
}

void test_repeat(void)
{
	rows_and_whens();
	integer_with_text();
	memory();
	/* Leave no idle face behind for the memory checks of the next groups */
	font_trim();
}
