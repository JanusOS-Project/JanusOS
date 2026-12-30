// SPDX-License-Identifier: GPL-3.0-only
/*
 * Copyright (c) 2026 Troy Mitchell <me@troy-y.org>
 *
 * The watch's language (docs/architecture/system-surfaces.md): made from the phone there is and
 * from settings/locale into one value, by which the page has one mark, on the phone's row or on a
 * language's. The mark follows the settings service and not the finger: the whole watch changes its
 * texts with it, once the service has the new language.
 */

#include "language.h"

#include "../overlay/notice.h"
#include "datacenter/fields.h"
#include "datacenter/topics/phone.h"
#include "datacenter/topics/settings.h"
#include "gui/gui.h"
#include "osal/log.h"
#include "phone.h"

#include <stdbool.h>
#include <stdint.h>
#include <string.h>

LOG_MODULE_DECLARE(wm, CONFIG_JANUS_WM_LOG_LEVEL);

/* How long the settings service may take to reply */
#define REPLY_MS 2000

#define LANGUAGE  (1u << DC_LOCALE_LANGUAGE)
#define AUTOMATIC (1u << DC_LOCALE_AUTOMATIC)

struct language {
	/* An enum language_mode */
	uint8_t mode;
	/* The language with the mark; empty while the phone's row has it */
	char code[sizeof(((struct dc_settings_locale *)0)->language)];
};

static const struct dc_field language_fields[] = {
	DC_FIELD(struct language, mode, DC_U8),
	DC_FIELD(struct language, code, DC_STR),
};

DC_STATE_DEFINE(preferences_language, "preferences/language", struct language, language_fields);

static dc_sub_t link_sub, locale_sub;
/* The change that has no reply yet, and what it asks for */
static dc_call_t changing;
static struct dc_settings_locale_set wanted;

static void show(void)
{
	struct dc_settings_locale locale = { .automatic = 1 };
	struct language now = { .mode = LANGUAGE_NO_PHONE }, shown;

	dc_read(&dc_settings_locale, &locale, sizeof(locale));
	if (phone_known())
		now.mode = locale.automatic ? LANGUAGE_OF_PHONE : LANGUAGE_CHOSEN;
	if (now.mode != LANGUAGE_OF_PHONE)
		memcpy(now.code, locale.language, sizeof(now.code));
	/* Not for each change of the clock's format or of the phone's name */
	if (dc_read(&preferences_language, &shown, sizeof(shown)) != DC_OK ||
	    memcmp(&shown, &now, sizeof(now)) != 0)
		dc_publish(&preferences_language, &now, sizeof(now));
}

static void on_topic(const struct dc_topic *topic, const void *data, void *user)
{
	(void)topic;
	(void)data;
	(void)user;
	show();
}

static void refused(const char *code, int status)
{
	LOG_WRN("settings: language %s not set: %d", code, status);
	notice_show("@settings.language_failed");
}

static void on_changed(int status, const void *result, void *user)
{
	(void)result;
	(void)user;
	changing = NULL;
	if (status != DC_OK)
		refused(wanted.mask & LANGUAGE ? wanted.v.language : "of the phone", status);
}

static void drop(void)
{
	if (changing)
		dc_call_cancel(changing);
	changing = NULL;
}

/* Whether now is what change asks for */
static bool is_so(const struct dc_settings_locale_set *change, const struct dc_settings_locale *now)
{
	return (!(change->mask & LANGUAGE) || !strcmp(change->v.language, now->language)) &&
	       (!(change->mask & AUTOMATIC) || change->v.automatic == now->automatic);
}

/*
 * One change at a time, the newest: a tap while the one before it has no reply yet takes its
 * place. The service may have got that one already, so a tap back on the row the page still marks
 * is sent too; it handles the two in order, and the last one stays.
 */
static void ask(const struct dc_settings_locale_set *change)
{
	struct dc_settings_locale now;
	bool same;
	int rc;

	if (changing)
		same = change->mask == wanted.mask && is_so(change, &wanted.v);
	else
		same = dc_read(&dc_settings_locale, &now, sizeof(now)) == DC_OK &&
		       is_so(change, &now);
	if (same)
		return;
	drop();
	wanted = *change;
	rc = dc_call(&dc_settings_locale_set, change, sizeof(*change), gui_dc_exec(), on_changed,
		     NULL, REPLY_MS, &changing);
	if (rc != DC_OK)
		on_changed(rc, NULL, NULL);
}

/*
 * Who chooses a language takes it from the phone, in the same command: nobody hears of the one
 * without the other. Without a phone there is nothing to take, and the next phone is to set its own
 */
void language_choose(const char *code)
{
	struct dc_settings_locale_set change = { .mask = LANGUAGE };

	if (strlen(code) >= sizeof(change.v.language)) {
		refused(code, DC_EINVAL);
		return;
	}
	strcpy(change.v.language, code);
	if (phone_known())
		change.mask |= AUTOMATIC;
	ask(&change);
}

/* The language stays what it is until the phone sends its own */
void language_follow_phone(void)
{
	const struct dc_settings_locale_set change = { .mask = AUTOMATIC, .v.automatic = 1 };

	/* A tap can come here after the phone has gone, and the row with it */
	if (phone_known())
		ask(&change);
}

int language_enter(void)
{
	link_sub = dc_subscribe(&dc_phone_link, gui_dc_exec(), on_topic, NULL);
	locale_sub = dc_subscribe(&dc_settings_locale, gui_dc_exec(), on_topic, NULL);
	if (!link_sub || !locale_sub) {
		LOG_ERR("settings: no memory for %s", preferences_language.name);
		language_leave();
		return -1;
	}
	show();
	return 0;
}

/* A change on its way goes on without anybody here who waits for it */
void language_leave(void)
{
	drop();
	if (link_sub)
		dc_unsubscribe(link_sub);
	if (locale_sub)
		dc_unsubscribe(locale_sub);
	link_sub = NULL;
	locale_sub = NULL;
}
