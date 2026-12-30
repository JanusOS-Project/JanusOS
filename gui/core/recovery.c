// SPDX-License-Identifier: GPL-3.0-only
/*
 * Copyright (c) 2026 Troy Mitchell <me@troy-y.org>
 *
 * The recovery screen, for when the UI cannot come up from /sys: built in C with what the
 * firmware has in itself, LVGL's Montserrat and the icon in recovery_icon.c, so that it shows
 * whatever is wrong with /sys.
 *
 * The icon, a title and a line under it are one block, centred both ways on the screen, which
 * gui_init() made black, the line wrapped in the width left by 40 px on each side.
 */
#include "core/core.h"
#include "gui/gui.h"

#include "lvgl.h"
#include "osal/log.h"

LOG_MODULE_DECLARE(gui, CONFIG_JANUS_GUI_LOG_LEVEL);

#if !LV_FONT_MONTSERRAT_16 || !LV_FONT_MONTSERRAT_24
#error "the recovery screen needs CONFIG_LV_FONT_MONTSERRAT_16 and LV_FONT_MONTSERRAT_24"
#endif

#define SIDE_PX	  40
#define ICON_GAP  20
#define TITLE_GAP 12
/* 16 px Montserrat on 22 px lines */
#define LINE_SPACE 6
/* The design's secondary text */
#define BODY_COLOR 0x8e8e93

static lv_obj_t *add_label(lv_obj_t *parent, const char *text, const lv_font_t *font,
			   lv_color_t color)
{
	lv_obj_t *l = lv_label_create(parent);

	lv_label_set_text_static(l, text);
	lv_obj_set_style_text_font(l, font, 0);
	lv_obj_set_style_text_color(l, color, 0);
	lv_obj_set_style_text_align(l, LV_TEXT_ALIGN_CENTER, 0);
	return l;
}

void gui_recovery_show(enum gui_recovery_why why)
{
	lv_obj_t *scr = lv_screen_active();
	lv_obj_t *box, *img, *title, *body;

	LOG_INF("%s, showing the recovery screen", why == GUI_RECOVERY_NO_SYS ?
							   "/sys is not mounted" :
							   "the watch face page does not load");
	lv_obj_clean(scr);
	lv_obj_set_clickable(scr, false);
	lv_obj_set_scrollable(scr, false);

	box = lv_obj_create(scr);
	lv_obj_remove_style_all(box);
	lv_obj_set_clickable(box, false);
	lv_obj_set_size(box, lv_pct(100), LV_SIZE_CONTENT);
	lv_obj_set_style_pad_hor(box, SIDE_PX, 0);
	lv_obj_set_flex_flow(box, LV_FLEX_FLOW_COLUMN);
	lv_obj_set_flex_align(box, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
	lv_obj_center(box);

	img = lv_image_create(box);
	lv_image_set_src(img, &recovery_icon);
	lv_obj_set_style_margin_bottom(img, ICON_GAP, 0);

	title = add_label(box, "System files damaged", &lv_font_montserrat_24, lv_color_white());
	lv_obj_set_style_margin_bottom(title, TITLE_GAP, 0);

	body = add_label(box, "The /sys partition cannot be read. Please reflash the watch.",
			 &lv_font_montserrat_16, lv_color_hex(BODY_COLOR));
	lv_obj_set_width(body, lv_pct(100));
	lv_label_set_long_mode(body, LV_LABEL_LONG_WRAP);
	lv_obj_set_style_text_line_space(body, LINE_SPACE, 0);
}
