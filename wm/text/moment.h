/* SPDX-License-Identifier: GPL-3.0-only */
/*
 * Copyright (c) 2026 Troy Mitchell <me@troy-y.org>
 *
 * A time of day, and a moment with its day, as text in the language and with the clock of the
 * watch, for whatever window management shows by itself: Settings, the control center, an alert.
 * On the gui thread.
 *
 * What is made here is right for the language and the clock format there are now. Whoever keeps it
 * on the screen makes it again when "settings/locale" is published. The text engine hears of
 * that first, so a subscription on gui_dc_exec() made after the gui has started is late enough. A
 * page that shows a minute of a topic needs none of this: {settings/quiet.from_min|clock} follows
 * by itself (gui/text.h).
 */
#ifndef JANUS_WM_TEXT_MOMENT_H
#define JANUS_WM_TEXT_MOMENT_H

#include <stddef.h>
#include <stdint.h>

/* Room for any time of day, and for any sentence of the system's packs with a moment in it */
#define MOMENT_TIME_MAX 32
#define MOMENT_TEXT_MAX 96

/*
 * A local minute of the day, 0 to 1439: "22:00" or "10:00 PM", in Chinese the AM or PM first.
 * Returns the length written; buf is always terminated.
 */
size_t moment_time(uint16_t minute, char *buf, size_t size);

/*
 * A sentence with a moment in it. key names a family of entries of the language packs, and the
 * day, an enum dc_quiet_day as "quiet/now" and "quiet/choices" have it, chooses the one of them:
 *
 *   <key>.never     there is no such moment
 *   <key>.morning   today before noon; a family without it has <key>.today for that as well
 *   <key>.today     today
 *   <key>.tomorrow  tomorrow
 *   <key>.after     the day after tomorrow
 *
 * An entry is a template in which {n|clock} is the time, "Until {n|clock} tomorrow", so each
 * language has its own order of words. The system's packs have the families
 *
 *   quiet.until     when Do Not Disturb ends, for DC_QUIET_ON and for a choice's end
 *   quiet.from      when it turns itself on, for DC_QUIET_LATER; never is that it is off
 *
 * Returns the length written; buf is always terminated.
 */
size_t moment_text(const char *key, uint8_t day, uint16_t minute, char *buf, size_t size);

#endif /* JANUS_WM_TEXT_MOMENT_H */
