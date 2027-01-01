// SPDX-License-Identifier: GPL-3.0-only
/*
 * Copyright (c) 2026 Troy Mitchell <me@troy-y.org>
 *
 * JBM's screen: a view of the session (jbm/session/view.h), redrawn when it changes. Only
 * English and LVGL's built-in font, compiled in: nothing is read from the flash, which still
 * holds the watch's own firmware. Runs on the gui thread.
 */
#include "jbm/front/ui.h"

#include "jbm/front/rest.h"
#include "jbm/front/screen_power.h"
#include "jbm/session/view.h"

#include "osal/log.h"
#include "osal/time.h"
#include "screen/screen.h"

#include <errno.h>

#include <stdio.h>
#include <string.h>

LOG_MODULE_DECLARE(jbm, CONFIG_JBM_LOG_LEVEL);

#define POLL_MS	   50
#define MARGIN	   28
#define BUTTON_H   62
#define COLOR_BG   0x000000
#define COLOR_TEXT 0xffffff
#define COLOR_DIM  0xb7bdcb
#define COLOR_WARN 0xffb020
#define COLOR_BAR  0x2d6cf6
#define COLOR_BTN  0x1d222c
#define GROUP_GAP  26
#define MENU_GAP   12
/* On a client's question: its gaps, its taller buttons, and the seconds left from which the way
 * without the screen is shown, and the time in the warning colour */
#define ASK_GAP	       18
#define ASK_BUTTON_H   74
#define ASK_KEYS_S     20
#define ASK_FEW_S      10
#define COLOR_CHARGING 0x30d158
#define COLOR_BATTERY  0xffd60a

/* What a screen says, and the answers of its two buttons, if it has them */
struct screen_text {
	const char *title;
	const char *body;
	/* Shown in the warning colour, under the body */
	const char *warn;
	bool bar;
	const char *left, *right;
	enum jbm_answer left_a, right_a;
};

static const char *const DONT_TURN_OFF = "Do not turn the watch off.";

static const struct screen_text s_text[] = {
	[JBM_CHECKING] = { "Janus Boot Manager", "Checking the watch..." },
	[JBM_BACKING_UP] = { "Backing up", "Keep the web page open on your phone.", NULL, true },
	[JBM_PREPARING] = { "Preparing", "Getting ready to install JanusOS.", NULL },
	[JBM_WAITING] = { "Waiting for JanusOS", NULL, NULL },
	[JBM_RECEIVING] = { "Installing JanusOS", "Keep the web page open on your phone.", NULL,
			    true },
	[JBM_VERIFYING] = { "Checking JanusOS", "Verifying the update...", NULL },
	[JBM_TRYING] = { "Starting JanusOS", "The watch will restart into JanusOS.", NULL },
	[JBM_TRYING_SELF] = { "Starting the new JBM", "JBM will check itself before continuing.",
			      NULL },
	[JBM_MENU] = { "Janus Boot Manager" },
	[JBM_POWER_OFF] = { "Turning off", "Turn the watch on to continue.", NULL },
	[JBM_ERROR] = { "Something went wrong", NULL, NULL, false, NULL, "Restart", JBM_REBOOT,
			JBM_REBOOT },
	[JBM_ERASING] = { "Erasing", "Making room for the update.", NULL, true },
	[JBM_RESTORE_ASK] = { "Restore vendor firmware?",
			      "The watch will restart with its original firmware.",
			      "JanusOS will be removed.", false, "Cancel", "Restore", JBM_CANCEL,
			      JBM_RESTORE },
	[JBM_RESTORING] = { "Restoring", "The watch will restart with its original firmware." },
	[JBM_RESTORE_REFUSED] = { "Not restored", "Nothing was changed.", NULL, false, NULL, "OK",
				  JBM_CANCEL, JBM_CANCEL },
	[JBM_RESTORE_FAILED] = { "Restoring failed", NULL, NULL, false, NULL, "Restart", JBM_REBOOT,
				 JBM_REBOOT },
	[JBM_RECEIVING_SELF] = { "Updating JBM", "Keep the web page open on your phone.", NULL,
				 true },
	[JBM_CLIENT_ASK] = { "Allow this connection?",
			     "Allow only if the other screen shows the same number",
			     "Crown + lower key = Allow", false, "Don't allow", "Allow", JBM_REFUSE,
			     JBM_ALLOW },
};

/* The screens the watch must not be turned off on */
static bool keep_on(const struct jbm_view *v)
{
	enum jbm_screen s = v->screen;

	return s == JBM_PREPARING || s == JBM_RECEIVING || s == JBM_RECEIVING_SELF ||
	       s == JBM_VERIFYING || s == JBM_TRYING || s == JBM_TRYING_SELF ||
	       s == JBM_RESTORING || s == JBM_ERASING;
}

/* The menu's items, top to bottom */
enum menu_item {
	ITEM_BOOT,
	ITEM_RESTORE,
	ITEM_REBOOT,
	ITEM_POWER_OFF,
	ITEM_COUNT,
};

static const struct {
	const char *text;
	enum jbm_answer a;
} s_items[ITEM_COUNT] = {
	/* CHECKING_JANUS until it is read back whole */
	[ITEM_BOOT] = { "Start JanusOS", JBM_BOOT },
	[ITEM_RESTORE] = { "Restore vendor firmware", JBM_CANCEL },
	[ITEM_REBOOT] = { "Restart", JBM_REBOOT },
	[ITEM_POWER_OFF] = { "Power off", JBM_SHUT_DOWN },
};

static const char *const CHECKING_JANUS = "Checking JanusOS...";

static struct {
	lv_obj_t *battery, *title, *body, *warn, *bar, *left, *right;
	lv_obj_t *progress, *value, *spinner;
	lv_obj_t *col, *row, *menu, *menu_why, *menu_battery, *items[ITEM_COUNT];
	lv_obj_t *ask, *number, *seconds, *keys;
	uint32_t seq;
	bool drawn;
	enum jbm_answer left_a, right_a;
} s_ui;

/* Somebody at the watch, from the input's thread, for the next poll() */
static volatile bool s_touched;

static void on_item(lv_event_t *e)
{
	lv_obj_t *b = lv_event_get_current_target_obj(e);
	enum menu_item i = (enum menu_item)(uintptr_t)lv_obj_get_user_data(b);

	/* Restoring asks to confirm, over the menu */
	if (i == ITEM_RESTORE)
		session_restore_ask();
	else
		session_answer(s_items[i].a);
}

static void on_left(lv_event_t *e)
{
	LV_UNUSED(e);
	session_answer(s_ui.left_a);
}

static void on_right(lv_event_t *e)
{
	LV_UNUSED(e);
	session_answer(s_ui.right_a);
}

static lv_obj_t *label(lv_obj_t *parent, const lv_font_t *font, uint32_t color)
{
	lv_obj_t *l = lv_label_create(parent);

	lv_obj_set_width(l, lv_pct(100));
	lv_label_set_long_mode(l, LV_LABEL_LONG_MODE_WRAP);
	lv_obj_set_style_text_font(l, font, 0);
	lv_obj_set_style_text_color(l, lv_color_hex(color), 0);
	lv_obj_set_style_text_align(l, LV_TEXT_ALIGN_CENTER, 0);
	return l;
}

static lv_obj_t *button(lv_obj_t *parent, lv_event_cb_t cb)
{
	lv_obj_t *b = lv_button_create(parent);
	lv_obj_t *l = lv_label_create(b);

	lv_obj_set_height(b, BUTTON_H);
	lv_obj_set_flex_grow(b, 1);
	lv_obj_set_style_bg_color(b, lv_color_hex(COLOR_BTN), 0);
	lv_obj_set_style_radius(b, 12, 0);
	lv_obj_set_style_shadow_width(b, 0, 0);
	lv_obj_set_style_text_font(l, &lv_font_montserrat_26, 0);
	lv_obj_center(l);
	lv_obj_add_event_cb(b, cb, LV_EVENT_CLICKED, NULL);
	return b;
}

static void set_button(lv_obj_t *b, const char *text)
{
	if (text == NULL) {
		lv_obj_set_hidden(b, true);
		return;
	}
	lv_label_set_text(lv_obj_get_child(b, 0), text);
	lv_obj_set_hidden(b, false);
}

/* The menu has its own title and body above the stack of actions */
static void draw_menu(const struct jbm_view *v)
{
	bool on = v->screen == JBM_MENU;
	bool restore = !v->no_backup && !v->taken_over;
	/* In its place from the first, not taking a press until JanusOS is known to be whole */
	bool boot = v->can_boot || v->checking;

	lv_obj_set_hidden(s_ui.col, on);
	lv_obj_set_hidden(s_ui.menu, !on);
	if (!on)
		return;
	lv_label_set_text(s_ui.menu_why, v->why);
	lv_obj_set_hidden(s_ui.menu_why, !v->why[0]);
	set_button(s_ui.items[ITEM_BOOT], v->can_boot ? s_items[ITEM_BOOT].text :
					  boot	      ? CHECKING_JANUS :
							NULL);
	lv_obj_set_state(s_ui.items[ITEM_BOOT], LV_STATE_DISABLED, !v->can_boot);
	lv_obj_set_style_text_color(lv_obj_get_child(s_ui.items[ITEM_BOOT], 0),
				    lv_color_hex(v->can_boot ? COLOR_TEXT : COLOR_DIM), 0);
	set_button(s_ui.items[ITEM_RESTORE], restore ? s_items[ITEM_RESTORE].text : NULL);
	/* Without it Restart has the row to itself */
	set_button(s_ui.items[ITEM_POWER_OFF],
		   v->can_power_off ? s_items[ITEM_POWER_OFF].text : NULL);
	/* A fourth action adds a row, so tighten the two gaps between groups. */
	lv_obj_set_style_pad_row(s_ui.menu, boot && restore ? 14 : GROUP_GAP, 0);
}

/* The seconds a client's question has left, which change by themselves */
static void draw_left(const struct jbm_view *v)
{
	int32_t ms = (int32_t)(v->until_ms - osal_time_ms());
	int s = ms > 0 ? (int)((ms + 999) / 1000) : 0;
	char text[24];

	snprintf(text, sizeof(text), "%d s left", s);
	if (strcmp(text, lv_label_get_text(s_ui.seconds)) == 0)
		return;
	lv_label_set_text(s_ui.seconds, text);
	lv_obj_set_style_text_color(s_ui.seconds,
				    lv_color_hex(s <= ASK_FEW_S ? COLOR_WARN : COLOR_DIM), 0);
	/* In its place from the first: nothing moves under a finger */
	lv_obj_set_style_text_opa(s_ui.keys, s <= ASK_KEYS_S ? LV_OPA_COVER : LV_OPA_TRANSP, 0);
}

/* A client's question has a column of its own as well, over whatever is shown */
static void draw_ask(const struct jbm_view *v)
{
	bool on = v->screen == JBM_CLIENT_ASK;

	lv_obj_set_hidden(s_ui.ask, !on);
	if (!on)
		return;
	lv_obj_set_hidden(s_ui.col, true);
	lv_label_set_text_fmt(s_ui.number, "%03u %03u", (unsigned int)(v->number / 1000 % 1000),
			      (unsigned int)(v->number % 1000));
	draw_left(v);
}

/* The view's screen, as its texts say, with what changes on it filled in */
static void draw(const struct jbm_view *v)
{
	const struct screen_text *t = &s_text[v->screen];
	const char *title = t->title;
	const char *warning = keep_on(v) ? DONT_TURN_OFF : t->warn;
	bool progress = t->bar && (v->screen != JBM_BACKING_UP || v->started);
	/* Checking with a why: nothing under way, the web page waited for */
	bool busy = (v->screen == JBM_CHECKING && !v->why[0]) || v->screen == JBM_PREPARING ||
		    v->screen == JBM_VERIFYING || v->screen == JBM_TRYING ||
		    v->screen == JBM_TRYING_SELF || v->screen == JBM_RESTORING ||
		    v->screen == JBM_POWER_OFF;
	char body[320];

	lv_obj_t *battery = v->screen == JBM_MENU ? s_ui.menu_battery : s_ui.battery;

	if (v->battery < 0) {
		lv_label_set_text(battery, "Battery unknown");
		lv_obj_set_style_text_color(battery, lv_color_hex(COLOR_DIM), 0);
	} else {
		lv_label_set_text_fmt(battery,
				      v->charging ? LV_SYMBOL_CHARGE " %d%% Charging" : "%d%%",
				      v->battery);
		lv_obj_set_style_text_color(
			battery, lv_color_hex(v->charging ? COLOR_CHARGING : COLOR_BATTERY), 0);
	}

	switch (v->screen) {
	case JBM_CHECKING:
		snprintf(body, sizeof(body), "%s", v->why[0] ? v->why : t->body);
		break;
	case JBM_WAITING:
		/*
		 * After a package refused, why, and another is sent. Only the page or a takeover
		 * cut short brings the watch here: not linked, it is the takeover's, the page to
		 * connect
		 */
		snprintf(body, sizeof(body), "%s%s%s", v->why, v->why[0] != '\0' ? " " : "",
			 v->linked ? "Send JanusOS from the web page on your phone." :
				     "Connect to the watch from the web page on your phone.");
		break;
	case JBM_BACKING_UP:
		if (!v->started) {
			title = "Back up the flash";
			snprintf(body, sizeof(body),
				 "Start the backup on your phone. Keep the web page open.");
		} else {
			snprintf(body, sizeof(body), "%s", t->body);
		}
		break;
	default:
		if (v->screen == JBM_RECEIVING && v->installed)
			title = "Updating JanusOS";
		snprintf(body, sizeof(body), "%s%s%s", v->why, v->why[0] && t->body ? " " : "",
			 t->body ? t->body : "");
		break;
	}
	lv_label_set_text(s_ui.title, title);
	lv_label_set_text(s_ui.body, body);
	lv_obj_set_hidden(s_ui.body, !body[0]);
	lv_label_set_text(s_ui.warn, warning ? warning : "");
	lv_obj_set_hidden(s_ui.warn, !warning);
	lv_obj_set_hidden(s_ui.progress, !progress);
	lv_obj_set_hidden(s_ui.spinner, !busy);
	if (progress) {
		int percent = v->percent;

		if (v->screen == JBM_ERASING) {
			lv_label_set_text_fmt(s_ui.value, "%u of %u blocks", v->done, v->total);
			percent = v->total ? (int)(v->done * 100u / v->total) : 0;
		} else {
			lv_label_set_text_fmt(s_ui.value, "%d%%", percent);
		}
		lv_bar_set_value(s_ui.bar, percent, LV_ANIM_OFF);
	}

	draw_menu(v);
	draw_ask(v);
	set_button(s_ui.left, t->left);
	set_button(s_ui.right, t->right);
	lv_obj_set_hidden(s_ui.row, !t->right);
	s_ui.left_a = t->left_a;
	s_ui.right_a = t->right_a;
}

void ui_touched(void)
{
	s_touched = true;
}

/*
 * The screen dark while nobody is there and nothing changes on it (rest.h), and lit again, the
 * charger's current with it. One that did not come up is left alone
 */
static void rest(const struct jbm_view *v)
{
	static struct rest r;
	static bool dark;
	bool touched = s_touched;
	int rc;

	if (touched)
		s_touched = false;
	if (!dark && !screen_power_on())
		return;
	if (rest_dark(&r, v, keep_on(v) || v->screen == JBM_CLIENT_ASK, touched, osal_time_ms(),
		      CONFIG_JBM_SCREEN_REST_S * 1000u) == dark)
		return;
	rc = screen_blank(lv_display_get_default(), !dark);
	/* No panel that can go dark: the rest of it goes on as with one */
	if (rc != 0 && rc != -ENODEV) {
		LOG_WRN("the screen does not go %s (%d)", dark ? "on" : "off", rc);
		/* Tried again after as long */
		r.begun = false;
		return;
	}
	dark = !dark;
	power_screen(!dark);
}

static void poll(lv_timer_t *timer)
{
	struct jbm_view v;

	LV_UNUSED(timer);
	session_view(&v);
	rest(&v);
	if (s_ui.drawn && v.seq == s_ui.seq) {
		if (v.screen == JBM_CLIENT_ASK)
			draw_left(&v);
		return;
	}
	s_ui.seq = v.seq;
	s_ui.drawn = true;
	draw(&v);
}

/* Each group takes only the height of its visible children. */
static lv_obj_t *group_column(lv_obj_t *parent, int gap)
{
	lv_obj_t *group = lv_obj_create(parent);

	lv_obj_remove_style_all(group);
	lv_obj_set_size(group, lv_pct(100), LV_SIZE_CONTENT);
	lv_obj_set_flex_flow(group, LV_FLEX_FLOW_COLUMN);
	lv_obj_set_style_pad_row(group, gap, 0);
	return group;
}

/* Two buttons beside each other */
static lv_obj_t *button_row(lv_obj_t *parent, int height)
{
	lv_obj_t *row = lv_obj_create(parent);

	lv_obj_remove_style_all(row);
	lv_obj_set_size(row, lv_pct(100), height);
	lv_obj_set_flex_flow(row, LV_FLEX_FLOW_ROW);
	lv_obj_set_style_pad_column(row, MENU_GAP, 0);
	return row;
}

static void menu_start(lv_obj_t *scr)
{
	lv_obj_t *menu = s_ui.menu = group_column(scr, GROUP_GAP);
	lv_obj_t *header, *actions, *power;

	lv_obj_set_style_pad_hor(menu, MARGIN, 0);
	lv_obj_center(menu);
	header = group_column(menu, 8);
	lv_label_set_text(label(header, &lv_font_montserrat_32, COLOR_TEXT),
			  s_text[JBM_MENU].title);
	s_ui.menu_why = label(header, &lv_font_montserrat_24, COLOR_DIM);
	actions = group_column(menu, MENU_GAP);
	power = button_row(actions, BUTTON_H);
	for (int i = 0; i < ITEM_COUNT; i++) {
		bool paired = i == ITEM_REBOOT || i == ITEM_POWER_OFF;
		lv_obj_t *b = button(paired ? power : actions, on_item);
		lv_obj_t *caption = lv_obj_get_child(b, 0);

		if (!paired) {
			lv_obj_set_flex_grow(b, 0);
			lv_obj_set_width(b, lv_pct(100));
		}
		lv_obj_set_style_radius(b, 12, 0);
		if (i == ITEM_BOOT) {
			lv_obj_set_style_bg_color(b, lv_color_hex(COLOR_BAR), 0);
			lv_obj_set_style_bg_color(b, lv_color_hex(COLOR_BTN), LV_STATE_DISABLED);
		}
		lv_obj_set_style_text_font(caption, &lv_font_montserrat_26, 0);
		lv_label_set_text(caption, s_items[i].text);
		lv_obj_set_user_data(b, (void *)(uintptr_t)i);
		s_ui.items[i] = b;
	}
	lv_obj_move_to_index(power, -1);
	s_ui.menu_battery = label(menu, &lv_font_montserrat_24, COLOR_DIM);
	lv_obj_set_hidden(menu, true);
}

static void ask_start(lv_obj_t *scr)
{
	const struct screen_text *t = &s_text[JBM_CLIENT_ASK];
	lv_obj_t *ask = s_ui.ask = group_column(scr, ASK_GAP);
	lv_obj_t *header, *row, *no, *yes;

	lv_obj_set_style_pad_hor(ask, MARGIN, 0);
	lv_obj_center(ask);
	header = group_column(ask, 8);
	lv_label_set_text(label(header, &lv_font_montserrat_26, COLOR_TEXT), t->title);
	lv_label_set_text(label(header, &lv_font_montserrat_20, COLOR_DIM), t->body);
	s_ui.number = label(ask, &lv_font_montserrat_32, COLOR_TEXT);
	lv_obj_set_style_text_letter_space(s_ui.number, 5, 0);
	row = button_row(ask, ASK_BUTTON_H);
	no = button(row, on_left);
	yes = button(row, on_right);
	lv_obj_set_height(no, ASK_BUTTON_H);
	lv_obj_set_height(yes, ASK_BUTTON_H);
	lv_obj_set_style_bg_color(yes, lv_color_hex(COLOR_BAR), 0);
	set_button(no, t->left);
	set_button(yes, t->right);
	s_ui.seconds = label(ask, &lv_font_montserrat_24, COLOR_DIM);
	s_ui.keys = label(ask, &lv_font_montserrat_20, COLOR_WARN);
	lv_label_set_text(s_ui.keys, t->warn);
	lv_obj_set_hidden(ask, true);
}

void ui_start(lv_display_t *disp)
{
	lv_obj_t *scr = lv_display_get_screen_active(disp);
	lv_obj_t *col, *header, *row;

	lv_obj_set_style_bg_color(scr, lv_color_hex(COLOR_BG), 0);
	lv_obj_set_style_bg_opa(scr, LV_OPA_COVER, 0);
	lv_obj_set_scrollable(scr, false);

	col = s_ui.col = group_column(scr, GROUP_GAP);
	lv_obj_set_style_pad_hor(col, MARGIN, 0);
	lv_obj_set_flex_align(col, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
	lv_obj_center(col);
	header = group_column(col, 8);
	s_ui.title = label(header, &lv_font_montserrat_32, COLOR_TEXT);
	s_ui.body = label(header, &lv_font_montserrat_24, COLOR_DIM);

	s_ui.spinner = lv_spinner_create(col);
	lv_obj_set_size(s_ui.spinner, 44, 44);
	lv_spinner_set_anim_params(s_ui.spinner, 1350, 180);
	lv_obj_set_style_arc_width(s_ui.spinner, 5, 0);
	lv_obj_set_style_arc_width(s_ui.spinner, 5, LV_PART_INDICATOR);
	lv_obj_set_style_arc_color(s_ui.spinner, lv_color_hex(COLOR_BTN), 0);
	lv_obj_set_style_arc_color(s_ui.spinner, lv_color_hex(COLOR_BAR), LV_PART_INDICATOR);

	s_ui.progress = group_column(col, 13);
	s_ui.value = label(s_ui.progress, &lv_font_montserrat_32, COLOR_TEXT);
	s_ui.bar = lv_bar_create(s_ui.progress);
	lv_obj_set_size(s_ui.bar, lv_pct(100), 12);
	lv_obj_set_style_bg_color(s_ui.bar, lv_color_hex(COLOR_BTN), 0);
	lv_obj_set_style_bg_opa(s_ui.bar, LV_OPA_COVER, 0);
	lv_obj_set_style_bg_color(s_ui.bar, lv_color_hex(COLOR_BAR), LV_PART_INDICATOR);
	lv_bar_set_range(s_ui.bar, 0, 100);

	s_ui.warn = label(col, &lv_font_montserrat_20, COLOR_WARN);
	row = s_ui.row = button_row(col, BUTTON_H);
	s_ui.left = button(row, on_left);
	s_ui.right = button(row, on_right);

	s_ui.battery = label(col, &lv_font_montserrat_24, COLOR_DIM);
	menu_start(scr);
	ask_start(scr);

	lv_timer_create(poll, POLL_MS, NULL);
	poll(NULL);
}
