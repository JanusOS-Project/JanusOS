// SPDX-License-Identifier: GPL-3.0-only
/*
 * Copyright (c) 2026 Troy Mitchell <me@troy-y.org>
 *
 * A time of day and a moment with its day as text. The words and their order are the language
 * packs'; what is decided here is only which of a family's sentences the moment is for.
 */

#include "moment.h"

#include "datacenter/topics/quiet.h"
#include "datacenter/topics/settings.h"
#include "gui/text.h"
#include "lvgl.h"

#define NOON (DC_DAY_MIN / 2)

size_t moment_time(uint16_t minute, char *buf, size_t size)
{
	return gui_text_render("{n|clock}", minute, buf, size);
}

/* The entry of a family, or NULL if no pack has it: gui_tr() then gives the key back */
static const char *entry(const char *key, const char *word, char *full, size_t size)
{
	const char *text;

	lv_snprintf(full, size, "%s.%s", key, word);
	text = gui_tr(full);
	return text == full ? NULL : text;
}

size_t moment_text(const char *key, uint8_t day, uint16_t minute, char *buf, size_t size)
{
	const char *word = "after", *text = NULL;
	char full[64];

	if (day == DC_QUIET_NEVER)
		word = "never";
	else if (day == DC_QUIET_TODAY)
		word = "today";
	else if (day == DC_QUIET_TOMORROW)
		word = "tomorrow";
	if (day == DC_QUIET_TODAY && minute < NOON)
		text = entry(key, "morning", full, sizeof(full));
	if (text == NULL)
		text = entry(key, word, full, sizeof(full));
	/* The key itself, which shows what the packs lack */
	return gui_text_render(text ? text : full, minute, buf, size);
}
