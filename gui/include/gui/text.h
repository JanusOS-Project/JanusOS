/* SPDX-License-Identifier: GPL-3.0-only */
/*
 * Copyright (c) 2026 Troy Mitchell <me@troy-y.org>
 */

/**
 * @file
 * @brief Text on the screen: templates filled in from data, and the language packs.
 *
 * A template is literal text with references to values, "{time/clock.hour|hour}:{time/clock.
 * minute:02}": {name[:format][|filter[:arg]]...}, where a name is a subject, bind's
 * "<topic>.<field>" or one of a page's own, the format "02" pads with zeros and "2" with
 * spaces, and "{{", "}}" are literal braces. A template names 8 subjects at most. In XML it is
 * the text of a Label. An argument of a filter has 23 bytes at most, and the rest is cut off. The
 * filters, applied left to right:
 *
 *   weekday        0 to 6 as the entry weekday.<n>, Sunday first
 *   month          1 to 12 as the entry month.<n>
 *   enum:TABLE     the value, a number or a word, as the entry TABLE.<value>
 *   h12            an hour 0 to 23 on the 12 hour clock, 1 to 12
 *   hour           the same on the 12 hour clock, as it is on the 24 hour clock
 *   ampm           "AM" or "PM" on the 12 hour clock (entries time.am, time.pm), nothing on
 *                  the 24 hour clock
 *   clock          a local minute of the day, 0 to 1439, as a clock shows it, "22:00" or
 *                  "10:00 PM": the entry time.clock, in which {n} is the minute
 *   ago            a time in seconds since the epoch as how long ago it was, by time/clock.epoch:
 *                  the entry ago.now, then ago.minutes, ago.hours or ago.days in their plural
 *   div:D:N        divided by D, N decimals, rounded
 *   span:KEY       a length in seconds in the largest unit that leaves nothing over, "90 s" or
 *                  "2 min" (entries span.*); of 0 the entry KEY
 *   floor:D        how many whole D are in it, D above 0
 *   mod:D          what is left after those, 0 to D - 1
 *   bytes          a size in KiB in the largest unit of which there is at least one, 1024 of
 *                  each in the next: "1023 KB", "12.4 MB", "16 MB", "1.5 GB". KB are whole; MB
 *                  and GB have one decimal, rounded, left out when it is 0. The units are the
 *                  entries unit.kb, unit.mb and unit.gb, the decimal separator num.decimal; a
 *                  negative size is 0
 *   group          a whole number with the entry num.group between its thousands: "12,345"
 *   plural:KEY     the entry KEY.one or KEY.other as the language counts the value, itself a
 *                  template in which {n} is the value; KEY.other when the form is missing
 *
 * A new kind of text is a new filter, in gui/text/filter.c, which every package can then use.
 *
 * "@key" stands for the entry key of the language in use, itself a template. The entries are
 * looked up in the watch face's language pack, then the system's (/sys/lang/), then the same two
 * in English; a key none has shows as itself. The language (settings/locale.language) and the 12
 * hour clock (settings/locale.hour12) follow settings/locale: every template is filled in again
 * when they change.
 *
 * A language pack is a file per language, <language>.txt, in /sys/lang/ for the system's and in
 * a face's lang/ for its own: lines of "key = value", the key and the value trimmed of spaces;
 * a line starting with # is a comment, a blank line nothing; in a value a backslash and n is a
 * new line, a backslash and t a tab, a backslash and any other character that character. Each
 * language has its own word order: a sentence is one entry, a template where it needs values.
 *
 * All of it runs on the gui thread.
 */
#ifndef GUI_TEXT_H
#define GUI_TEXT_H

#include "lvgl.h"

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

/**
 * @brief Let a label show a template, filled in again whenever its data or the language
 * changes.
 *
 * The label observes the subjects the template names itself, so bind keeps their topics
 * subscribed to while it lives; deleting the label ends it all. XML's Label is this. Binding
 * a label again replaces what it showed. The label belongs to the binding: set its text again
 * with this function or gui_text_set(), never lv_label_set_text(), which the binding would
 * overwrite on its next update.
 *
 * Every bound text takes one path: emoji sequences become one character each (drawn as U+25A1
 * until an emoji font exists), invisible formatting characters are removed, and when the label
 * wraps and the text has CJK, Hangul or emoji, its lines are broken by Janus's rules: closing
 * punctuation never starts a line, opening punctuation never ends one, U+2014 U+2014 and U+2026
 * U+2026 stay together, Han and Kana break between any two characters, Hangul and Latin at
 * spaces. Other text is broken by LVGL as before. The lines are broken again when the label's
 * width changes.
 *
 * @param label A label.
 * @param text The template, or "@key"; copied.
 * @retval 0 Bound.
 * @retval -1 The template does not compile, names more than 8 subjects, or memory ran out; the
 *	   label shows text as it is.
 */
int gui_text_bind(lv_obj_t *label, const char *text);

/**
 * @brief Let a label show text that is no template, e.g. from the phone, through the same text
 * path as gui_text_bind().
 *
 * @param label A label.
 * @param text The text; copied.
 * @retval 0 Shown.
 * @retval -1 Memory ran out.
 */
int gui_text_set(lv_obj_t *label, const char *text);

/**
 * @brief Fill a template in with the data there is now.
 *
 * @param text The template, or "@key"; only every page's subjects are names here.
 * @param n The value of the name "n", e.g. a count for "plural".
 * @param buf Where to write it, always terminated.
 * @param size Size of buf.
 * @return The length written.
 */
size_t gui_text_render(const char *text, int64_t n, char *buf, size_t size);

/**
 * @brief The entry key of the language in use, as it is, not filled in.
 *
 * @param key The key, without '@'.
 * @return The entry, or key itself if no language pack has it.
 */
const char *gui_tr(const char *key);

/**
 * @brief How often the language in use has changed, as a subject.
 *
 * For whoever keeps a picture drawn from gui_tr(): a bound label follows the language by
 * itself. The count goes up once gui_tr() answers in the new language, so an observer can draw
 * the picture again at once, and a picture kept with the count it was drawn at is out of date
 * when the subject has another.
 *
 * @return An integer subject, kept for good; NULL without the memory for it.
 */
lv_subject_t *gui_language_changes(void);

/**
 * @brief Whether every bound label of a tree shows its text.
 *
 * A text whose glyph outlines are still being read waits for them, and its label shows what it
 * showed before: nothing, when it was just built. For whoever puts a new tree in the place of one
 * on the screen. On the gui thread.
 *
 * @param tree An object; it and all under it count.
 * @return False while a text of the tree waits.
 */
bool gui_text_settled(const lv_obj_t *tree);

#ifdef __cplusplus
}
#endif

#endif /* GUI_TEXT_H */
