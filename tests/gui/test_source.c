// SPDX-License-Identifier: GPL-3.0-only
/*
 * Copyright (c) 2026 Troy Mitchell <me@troy-y.org>
 *
 * Exercise the Janus page grammar, allocation failures and staged views.
 */

#include "harness.h"
#include "fonts/fonts.h"
#include "gui/preload.h"
#include "loader/fonts.h"
#include "loader/loader.h"
#include "loader/plan.h"
#include "loader/source/ui.h"
#include "resources/path.h"
#include "text/text.h"
#include "zephyr/preload.h"

#include <stdio.h>
#include <string.h>
#include <zephyr/devicetree.h>
#include <zephyr/fs/fs.h>
#include <zephyr/storage/flash_map.h>
#include <zephyr/sys/util.h>
#include <stdlib.h>

static unsigned live;
static unsigned fail_at;
static unsigned calls;

static void *claim(size_t size)
{
	void *p;

	if (++calls == fail_at)
		return NULL;
	p = malloc(size);
	if (p)
		live++;
	return p;
}

static void *grow(void *p, size_t size)
{
	if (!p)
		return claim(size);
	return ++calls == fail_at ? NULL : realloc(p, size);
}

static void drop(void *p)
{
	if (p)
		live--;
	free(p);
}

static const struct ui_memory memory = { claim, grow, drop };

static bool cancel(void *owner)
{
	unsigned *steps = owner;

	return ++*steps == 3;
}

static void reject(const char *xml, enum ui_error reason)
{
	struct ui_diagnostic diagnostic;
	struct ui_document *doc = ui_parse(xml, strlen(xml), &memory, NULL, NULL, &diagnostic);

	CHECK(!doc);
	CHECK_EQ(diagnostic.error, reason);
	CHECK(diagnostic.line > 0);
	ui_destroy(doc);
	CHECK_EQ(live, 0);
}

/* A page parses cleanly and leaves nothing behind */
static void admit(const char *xml)
{
	struct ui_diagnostic diagnostic;
	struct ui_document *doc = ui_parse(xml, strlen(xml), &memory, NULL, NULL, &diagnostic);

	CHECK(doc);
	if (doc) {
		CHECK_EQ(diagnostic.error, UI_OK);
		ui_destroy(doc);
	}
	CHECK_EQ(live, 0);
}

/* A page the reader rejects for one reason, at the line of the element at fault */
static void reject_at(const char *xml, enum ui_error reason, uint32_t line)
{
	struct ui_diagnostic diagnostic;
	struct ui_document *doc = ui_parse(xml, strlen(xml), &memory, NULL, NULL, &diagnostic);

	CHECK(!doc);
	CHECK_EQ(diagnostic.error, reason);
	CHECK_EQ(diagnostic.line, line);
	ui_destroy(doc);
	CHECK_EQ(live, 0);
}

static void negative(void)
{
	static char text[4096];
	size_t n;

	CHECK_STR(ui_message(UI_INCOMPATIBLE), "expected Janus Page version 2");
	reject("<component><view/></component>", UI_INCOMPATIBLE);
	reject("<Page/>", UI_INCOMPATIBLE);
	reject("<Page version='3'/>", UI_INCOMPATIBLE);
	reject("<!DOCTYPE Page SYSTEM 'x'><Page version='2'/>", UI_SYNTAX);
	reject("<?xml version='1.0' encoding='ISO-8859-1'?><Page version='2'/>", UI_SYNTAX);
	reject("<?run task?><Page version='2'/>", UI_SYNTAX);
	reject("<Page version='2'><Label text='\xff'/></Page>", UI_SYNTAX);
	reject("<Page version='2'>oops</Page>", UI_SYNTAX);
	reject("<Page version='2' version='2'/>", UI_SYNTAX);
	reject("<Page version='2'><Label></Page>", UI_SYNTAX);
	reject("<Page version='2'><Unknown/></Page>", UI_ELEMENT);
	reject("<Page version='2'><Label/><Resources/></Page>", UI_ELEMENT);
	reject("<Page version='2'><Label><Label/></Label></Page>", UI_ELEMENT);
	reject("<Page version='2'><Number id='n' value='3'/></Page>", UI_ELEMENT);
	reject("<Page version='2' id='dup'><Label id='dup'/></Page>", UI_DUPLICATE);
	reject("<Page version='2'><Resources><ImageSource id='i' src='images/../x'/>"
	       "</Resources></Page>",
	       UI_RANGE);
	reject("<Page version='2' width='12abc'/>", UI_RANGE);
	reject("<Page version='2' width='101%'/>", UI_RANGE);
	reject("<Page version='2' backgroundOpacity='256'/>", UI_RANGE);
	reject("<Page version='2' opacity='256'/>", UI_RANGE);
	reject("<Page version='2' opacity='-1'/>", UI_RANGE);
	reject("<Page version='2' opacity='50%'/>", UI_RANGE);
	reject("<Page version='2' checkedBackground='0xffz000'/>", UI_RANGE);
	reject("<Page version='2' x='9999999999999999'/>", UI_RANGE);
	reject("<Page version='2' width='#bad'/>", UI_REFERENCE);
	reject("<Page version='2' bar='x'/>", UI_ATTRIBUTE);
	reject("<Page version='2'><Label text='a' bind='a.b'/></Page>", UI_CONFLICT);
	reject("<Page version='2'><Label bind='a.b' format='%s'/></Page>", UI_RANGE);
	reject("<Page version='2'><Label bind='a.b' format='%d%d'/></Page>", UI_RANGE);
	reject("<Page version='2'><Button onTap='a' page='b'/></Page>", UI_CONFLICT);
	reject("<Page version='2'><Picker options='a&#10;b' selected='2'/></Page>", UI_RANGE);
	n = snprintf(text, sizeof(text), "<Page version='2'>");
	for (unsigned i = 0; i < UI_DEPTH; i++)
		n += snprintf(text + n, sizeof(text) - n, "<Stack>");
	reject(text, UI_LIMIT);
	n = snprintf(text, sizeof(text), "<Page version='2'>");
	for (unsigned i = 0; i < UI_NODES; i++)
		n += snprintf(text + n, sizeof(text) - n, "<Label/>");
	reject(text, UI_LIMIT);
}

/* close="true" (docs/architecture/ui-format.md): a Button's, a Row's or a NavigationRow's alone,
 * a NavigationRow's in place of its page, never with page on the same control; each rejection at
 * the line of the control */
static void page_close(void)
{
	static const char ok[] = "<Page version='2'>\n"
				 "<Button close='true'/>\n"
				 "<Row close='true' onTap='a'/>\n"
				 "<NavigationRow text='Back' close='true'/>\n"
				 "<Button close='false' onTap='b'/>\n"
				 "<NavigationRow text='Next' page='next'/>"
				 "</Page>";
	/* Each fails on close before what it lacks */
	static const char *const others[] = {
		"Label",   "Image",  "Container", "Stack",    "Scroll", "List",
		"Section", "Spacer", "Header",	  "ValueRow", "Switch", "Picker",
	};
	struct ui_diagnostic diagnostic;
	struct ui_document *doc = ui_parse(ok, strlen(ok), &memory, NULL, NULL, &diagnostic);
	const struct ui_node *n;
	static char xml[256];

	CHECK(doc);
	if (doc) {
		n = ui_first(doc)->next;
		CHECK_EQ(n->kind, UI_BUTTON);
		CHECK_EQ(ui_field(n, UI_CLOSE)->number, 1);
		CHECK_EQ(n->next->kind, UI_ROW);
		CHECK_EQ(ui_field(n->next, UI_CLOSE)->number, 1);
		CHECK_EQ(n->next->next->kind, UI_NAVIGATION_ROW);
		CHECK_EQ(ui_field(n->next->next, UI_CLOSE)->number, 1);
		CHECK_EQ(ui_field(n->next->next->next, UI_CLOSE)->number, 0);
		ui_destroy(doc);
	}
	CHECK_EQ(live, 0);
	/* close with page, whatever close says, on each of the three */
	reject_at("<Page version='2'>\n<Button close='true'/>\n<Button page='p' close='true'/>"
		  "</Page>",
		  UI_CONFLICT, 3);
	reject_at("<Page version='2'>\n<Button page='p' close='false'/></Page>", UI_CONFLICT, 2);
	reject_at("<Page version='2'>\n<Row page='p' close='true'/></Page>", UI_CONFLICT, 2);
	reject_at("<Page version='2'>\n<NavigationRow text='x' page='p' close='true'/></Page>",
		  UI_CONFLICT, 2);
	/* A NavigationRow without a page needs close="true" */
	reject_at("<Page version='2'>\n<NavigationRow text='x' close='false'/></Page>",
		  UI_ATTRIBUTE, 2);
	reject_at("<Page version='2'>\n<NavigationRow text='x'/></Page>", UI_ATTRIBUTE, 2);
	/* A boolean */
	reject_at("<Page version='2'>\n<Button close='yes'/></Page>", UI_RANGE, 2);
	/* Any other element, the root among them */
	for (size_t i = 0; i < DC_ARRAY_SIZE(others); i++) {
		snprintf(xml, sizeof(xml), "<Page version='2'>\n<Row/>\n<%s close='true'/></Page>",
			 others[i]);
		reject_at(xml, UI_ATTRIBUTE, 3);
	}
	reject_at("<Page version='2' close='true'/>", UI_ATTRIBUTE, 1);
	reject_at("<Page version='2'>\n<Resources>\n<Style id='s' close='true'/></Resources>"
		  "</Page>",
		  UI_ATTRIBUTE, 3);
}

/* scrollbar (docs/architecture/ui-format.md): off, on any element, and nothing else, as every
 * element that scrolls by design has the indicator without being asked */
static void scrollbar(void)
{
	static const char *const values[] = { "on", "auto", "active", "", "OFF", "false" };
	static char xml[128];

	admit("<Page version='2' as='Scroll' scrollbar='off'><List scrollbar='off'/>"
	      "<Container scrollable='true' scrollbar='off'/></Page>");
	for (size_t i = 0; i < DC_ARRAY_SIZE(values); i++) {
		snprintf(xml, sizeof(xml),
			 "<Page version='2'>\n<Scroll/>\n<Scroll scrollbar='%s'/></Page>",
			 values[i]);
		reject_at(xml, UI_RANGE, 3);
	}
	/* The look of the indicator is the system's: an attribute of it is unknown */
	reject_at("<Page version='2'>\n<Scroll scrollbarInset='30'/></Page>", UI_ATTRIBUTE, 2);
	reject_at("<Page version='2'>\n<Resources>\n<Style id='s' scrollbar='off'/>"
		  "</Resources></Page>",
		  UI_ATTRIBUTE, 3);
}

static void allocations(void)
{
	static const char xml[] = "<Page version='2' id='main' width='100%' x='#left'>"
				  "<Resources><Number id='left' value='-8'/></Resources>"
				  "<Stack><Label text='&#x65f6; &amp; Time'/></Stack></Page>";
	struct ui_document *doc;
	struct ui_diagnostic diag;
	unsigned steps = 0;
	bool success = false;

	doc = ui_parse(xml, sizeof(xml) - 1, &memory, cancel, &steps, &diag);
	CHECK(!doc);
	CHECK_EQ(diag.error, UI_CANCELLED);
	CHECK_EQ(live, 0);
	doc = ui_parse(xml, sizeof(xml), &memory, NULL, NULL, &diag);
	CHECK(!doc);
	CHECK_EQ(diag.error, UI_SYNTAX);
	doc = ui_parse(xml, UI_BYTES + 1, &memory, NULL, NULL, &diag);
	CHECK(!doc);
	CHECK_EQ(diag.error, UI_LIMIT);
	for (fail_at = 1; fail_at < 128; fail_at++) {
		calls = 0;
		doc = ui_parse(xml, sizeof(xml) - 1, &memory, NULL, NULL, &diag);
		if (doc) {
			const struct ui_node *root = ui_first(doc);

			CHECK_EQ(ui_field(root, UI_WIDTH)->unit, UI_PERCENT);
			CHECK_EQ(ui_field(root, UI_X)->number, -8);
			CHECK_STR(ui_text(root->next->next->next->next, UI_CAPTION), "时 & Time");
			ui_destroy(doc);
			CHECK_EQ(live, 0);
			success = true;
			break;
		}
		CHECK_EQ(diag.error, UI_MEMORY);
		CHECK_EQ(live, 0);
	}
	fail_at = 0;
	CHECK(success);
}

static enum gui_load ready(const void *owner, const char *path)
{
	for (unsigned i = 0; i < 500; i++) {
		enum gui_load state = gui_preload(owner, path);

		if (state != GUI_LOADING)
			return state;
		osal_sleep_ms(2);
	}
	CHECK(false);
	return GUI_LOAD_FAILED;
}

static void staged(void)
{
	const char *path = "S:test/xml/sample.xml";
	struct staged_file *lease;
	const struct ui_document *doc;
	struct gui_preload_stats before, after;
	uint32_t line;
	int owner;

	gui_preload_stats(&before);
	CHECK_EQ(ready(&owner, "S:test/xml/bad_reference.xml"), GUI_LOAD_FAILED);
	CHECK_STR(gui_preload_error(&owner, &line), ui_message(UI_REFERENCE));
	CHECK_EQ(line, 4);
	/* A page of version 1 fails at its Page, whatever it declares after it */
	CHECK_EQ(ready(&owner, "S:test/xml/v1.xml"), GUI_LOAD_FAILED);
	CHECK_STR(gui_preload_error(&owner, &line), ui_message(UI_INCOMPATIBLE));
	CHECK_EQ(line, 7);
	CHECK_EQ(ready(&owner, path), GUI_READY);
	CHECK(!gui_preload_error(&owner, &line));
	doc = stage_document(path + 2, resource_revision(), &lease);
	gui_preload_release(&owner);
	CHECK(doc);
	if (doc) {
		const struct ui_node *style = ui_resource(doc, UI_STYLE, "body");
		const struct ui_node *stack = style ? style->next : NULL;

		CHECK_EQ(ui_field(style, UI_TEXT_COLOR)->number, 0xffbb44);
		CHECK_EQ(ui_field(stack, UI_GAP)->number, 12);
		CHECK_EQ(ui_first(doc)->kind, UI_CONTAINER);
		stage_close(lease);
	}
	for (int i = 0; i < 200; i++) {
		gui_preload_stats(&after);
		if (after.used == before.used)
			break;
		osal_sleep_ms(2);
	}
	CHECK_EQ(after.used, before.used);
}

/* Wait, bounded, until the worker owes nothing: no request loading or being reclaimed and no
 * staged file waiting for its final release. */
static void worker_done(struct gui_preload_stats *out)
{
	for (unsigned i = 0; i < 500; i++) {
		gui_preload_stats(out);
		if (!out->pending)
			return;
		osal_sleep_ms(2);
	}
	CHECK_EQ(out->pending, 0);
}

/* The same, and nothing is left of what is kept for the next page either */
static void settle(struct gui_preload_stats *out)
{
	worker_done(out);
	stage_trim();
	worker_done(out);
}

/* A plan's document in the language it was staged for. Same path, same revision. */
static const struct ui_document *acquire(const char *path, unsigned rev, struct staged_file **lease,
					 uint32_t *hits)
{
	struct gui_preload_stats before, after;
	const struct ui_document *doc;

	gui_preload_stats(&before);
	doc = stage_document(path + 2, rev, lease);
	gui_preload_stats(&after);
	/* Neither a hit nor a miss stages anything */
	CHECK_EQ(after.queued, before.queued);
	*hits = after.hits - before.hits;
	return doc;
}

/*
 * A new plan takes its document from a request staged in the current language. Language packs and
 * streamed font outlines differ between languages at the same revision, and a language change does
 * not bump the revision. An English request whose owner has gone lives on through its lease. Once
 * the language is Chinese, stage_document() must miss cleanly, then find the Chinese request
 * although the English one sits in an earlier slot. Both leases stay readable throughout.
 */
static void language(void)
{
	static const char path[] = "S:test/xml/sample.xml";
	static const char name[] = "t_source_lang";
	struct staged_file *en_lease = NULL, *zh_lease = NULL, *lease;
	const struct ui_document *en_doc, *zh_doc = NULL, *doc;
	const struct page_plan *plan;
	struct gui_preload_stats base, after;
	unsigned rev = resource_revision();
	char saved[8], head[5];
	uint32_t hits;
	int en, zh;

	snprintf(saved, sizeof(saved), "%s", text_language());
	text_set_language("en");
	/* Nothing is reclaimed meanwhile, so the English request takes an earlier slot */
	settle(&base);

	CHECK_EQ(ready(&en, path), GUI_READY);
	en_doc = acquire(path, rev, &en_lease, &hits);
	CHECK_EQ(hits, 1);
	gui_preload_release(&en);
	CHECK(en_doc && en_lease);
	if (!en_doc || !en_lease)
		goto restore;

	text_set_language("zh");
	/* Only the English request is staged: a clean miss that leaves no lease behind */
	lease = en_lease;
	doc = acquire(path, rev, &lease, &hits);
	CHECK(!doc);
	CHECK(!lease);
	CHECK_EQ(hits, 0);
	if (doc && lease)
		stage_close(lease);
	CHECK_EQ(loader_component(name, path), -1);
	CHECK(!plan_find(name));
	/* and the old lease still reads its bytes and its document */
	CHECK_EQ(stage_read(en_lease, 0, head, sizeof(head)), sizeof(head));
	CHECK(!memcmp(head, "<!-- ", sizeof(head)));
	CHECK_EQ(ui_first(en_doc)->kind, UI_CONTAINER);

	/* The same page staged in Chinese while the English lease remains */
	CHECK_EQ(ready(&zh, path), GUI_READY);
	lease = NULL;
	zh_doc = acquire(path, rev, &lease, &hits);
	zh_lease = lease;
	gui_preload_release(&zh);
	CHECK(zh_doc && zh_lease);
	CHECK_EQ(hits, 1);
	CHECK(zh_doc != en_doc);
	CHECK(zh_lease != en_lease);
	CHECK(stage_entry(zh_lease) != stage_entry(en_lease));
	CHECK_EQ(loader_component(name, path), 0);
	plan = plan_find(name);
	CHECK(plan && plan_source(plan) == zh_doc);
	lease = en_lease;
	CHECK(!acquire(path, rev + 1, &lease, &hits));
	CHECK(!lease);
	CHECK_EQ(hits, 0);

	/* Back in English with both held: the original document and lease */
	text_set_language("en");
	lease = NULL;
	doc = acquire(path, rev, &lease, &hits);
	CHECK(doc == en_doc);
	CHECK(lease == en_lease);
	CHECK_EQ(hits, 1);
	if (lease)
		stage_close(lease);
	CHECK_EQ(loader_component(name, path), 0);
	plan = plan_find(name);
	CHECK(plan && plan_source(plan) == en_doc);
	lease = en_lease;
	CHECK(!acquire(path, rev + 1, &lease, &hits));
	CHECK(!lease);
	CHECK_EQ(hits, 0);
	CHECK_EQ(stage_read(zh_lease, 0, head, sizeof(head)), sizeof(head));
	CHECK(!memcmp(head, "<!-- ", sizeof(head)));

	loader_component_drop(name);
	CHECK(!plan_find(name));
	if (zh_lease)
		stage_close(zh_lease);
	stage_close(en_lease);
restore:
	text_set_language(saved);
	for (unsigned i = 0; i < 500; i++) {
		gui_preload_stats(&after);
		if (after.used == base.used && after.live == base.live &&
		    after.pending == base.pending)
			break;
		osal_sleep_ms(2);
	}
	CHECK_EQ(after.used, base.used);
	CHECK_EQ(after.live, base.live);
	CHECK_EQ(after.pending, base.pending);
}

/* A custom element of this file's own: the reader takes textStyle on it as it takes font */
static const char *const source_attrs[] = { "s_value", NULL };

/* Page version 2: text styles and families in the reader, each with its diagnostic */
static void version2(void)
{
	/* The Resources of a version 2 page that the reader rejects, and its diagnostic */
	static const struct {
		const char *resources;
		enum ui_error error;
	} bad[] = {
		{ "<Font id='f' size='12' src='fonts/a.ttf'/>", UI_ATTRIBUTE },
		/* A Font names no file, even with a family */
		{ "<Font id='f' family='a' size='12' src='fonts/a.ttf'/>", UI_ATTRIBUTE },
		/* nor any other attribute of its own */
		{ "<Font id='f' family='a' size='12' storage='memory'/>", UI_ATTRIBUTE },
		{ "<Font id='f' size='12'/>", UI_ATTRIBUTE },
		{ "<Font id='f' textStyle='body' family='a' size='12'/>", UI_CONFLICT },
		{ "<Font id='f' textStyle='body' size='12' weight='600'/>", UI_CONFLICT },
		{ "<Font id='f' textStyle='body' size='12' tnum='true'/>", UI_CONFLICT },
		{ "<Font id='f' family='a'/>", UI_ATTRIBUTE },
		{ "<Font id='f' family='a' size='12' weight='99'/>", UI_RANGE },
		{ "<Font id='f' family='a' size='12' weight='901'/>", UI_RANGE },
		{ "<Number id='w' value='99'/>"
		  "<Font id='f' family='a' size='12' weight='#w'/>",
		  UI_RANGE },
		{ "<Font id='f' family='a' size='12' tnum='yes'/>", UI_RANGE },
		{ "<Number id='n' value='3'/>"
		  "<Font id='f' family='a' size='12' tnum='#n'/>",
		  UI_RANGE },
		/* A '#' in textStyle, family or tnum is no Number reference: an unknown one is no
		 * name (a reference reader says UI_REFERENCE), and a known one resolves to a digit,
		 * which is a family name (a reference reader accepts family='#n') */
		{ "<Font id='f' textStyle='#missing' size='12'/>", UI_RANGE },
		{ "<Number id='n' value='3'/>"
		  "<Font id='f' family='#n' size='12'/>",
		  UI_RANGE },
		{ "<Font id='f' family='#missing' size='12'/>", UI_RANGE },
		{ "<Font id='f' family='a' size='12' tnum='#missing'/>", UI_RANGE },
		{ "<Font id='f' textStyle='Body' size='12'/>", UI_RANGE },
		{ "<Font id='f' textStyle='1x' size='12'/>", UI_RANGE },
		{ "<Font id='f' textStyle='a-b' size='12'/>", UI_RANGE },
		{ "<Font id='f' family='Instrument' size='12'/>", UI_RANGE },
		{ "<Font id='f' family='-x' size='12'/>", UI_RANGE },
		{ "<Font id='f' family='a_b' size='12'/>", UI_RANGE },
		{ "<Style id='s' textStyle='body' font='montserrat_16'/>", UI_CONFLICT },
		{ "<Color id='c' value='0x000000' textStyle='body'/>", UI_ATTRIBUTE },
		{ "<Number id='n' textStyle='body' value='3'/>", UI_ATTRIBUTE },
		{ "<ImageSource id='i' textStyle='body' src='images/a.png'/>", UI_ATTRIBUTE },
	};
	/* Whole pages that the reader rejects, those of other versions among them */
	static const struct {
		const char *xml;
		enum ui_error error;
	} pages[] = {
		{ "<Page version='1'><Label text='one'/></Page>", UI_INCOMPATIBLE },
		{ "<Page version='1'><Resources><Font id='f' src='fonts/x.ttf' size='12'/>"
		  "</Resources></Page>",
		  UI_INCOMPATIBLE },
		{ "<Page version='3'/>", UI_INCOMPATIBLE },
		{ "<Page version='02'/>", UI_INCOMPATIBLE },
		{ "<Page version='2.0'/>", UI_INCOMPATIBLE },
		{ "<Page version=' 2'/>", UI_INCOMPATIBLE },
		{ "<Page version='2'><Resources><Number id='n' value='3'/></Resources>"
		  "<Label textStyle='#n'/></Page>",
		  UI_RANGE },
		{ "<Page version='2'><Label textStyle='#missing'/></Page>", UI_RANGE },
		{ "<Page version='2'><Label textStyle='body' font='montserrat_16'/></Page>",
		  UI_CONFLICT },
		{ "<Page version='2'><Resources><Style id='s'/></Resources>"
		  "<When textStyle='body' bind='a.b' equals='1' style='s'/></Page>",
		  UI_ATTRIBUTE },
		{ "<Page version='2'><Resources textStyle='body'/></Page>", UI_ATTRIBUTE },
		{ "<Page version='2'><Label family='a'/></Page>", UI_ATTRIBUTE },
		{ "<Page version='2'><Label weight='600'/></Page>", UI_ATTRIBUTE },
		{ "<Page version='2'><Label tnum='true'/></Page>", UI_ATTRIBUTE },
		/* A Font names a text style or a family, never a file */
		{ "<Page version='2'><Resources><Font id='f' src='fonts/x.ttf' size='12'/>"
		  "</Resources></Page>",
		  UI_ATTRIBUTE },
	};
	static const char xml[] = "<Page version='2' id='main' textStyle='body'>"
				  "<Resources><Number id='w' value='700'/>"
				  "<Font id='hero' textStyle='numeralLarge'/>"
				  "<Font id='big' textStyle='numeralLarge' size='84'/>"
				  "<Font id='time' family='instrument-sans' size='136'/>"
				  "<Font id='tab' family='instrument-sans' size='24' "
				  "weight='#w' tnum='true'/>"
				  "<Font id='off' family='material-symbols' size='12' "
				  "weight='400' tnum='false'/>"
				  "<Style id='s' textStyle='caption'/></Resources>"
				  "<t_source id='c' s_value='7' textStyle='title'/>"
				  "<Label textStyle='footnote' text='ok'/></Page>";
	static char text[256], name[40];
	struct ui_document *doc;
	struct ui_diagnostic diagnostic;
	const struct ui_node *font, *root;

	CHECK(ui_register("t_source", source_attrs));
	for (size_t i = 0; i < sizeof(bad) / sizeof(*bad); i++) {
		snprintf(text, sizeof(text), "<Page version='2'><Resources>%s</Resources></Page>",
			 bad[i].resources);
		reject(text, bad[i].error);
	}
	for (size_t i = 0; i < sizeof(pages) / sizeof(*pages); i++)
		reject(pages[i].xml, pages[i].error);
	/* A style name and a family name are each under FONTS_NAME bytes with their NUL:
	 * 31 bytes pass and 32 do not */
	for (unsigned n = 31; n <= 32; n++) {
		memset(name, 'b', n);
		name[0] = 'a';
		name[n] = 0;
		snprintf(text, sizeof(text),
			 "<Page version='2'><Resources>"
			 "<Font id='f' textStyle='%s' size='12'/></Resources></Page>",
			 name);
		if (n == 31)
			admit(text);
		else
			reject(text, UI_RANGE);
		name[1] = '-';
		snprintf(text, sizeof(text),
			 "<Page version='2'><Resources>"
			 "<Font id='f' family='%s' size='12'/></Resources></Page>",
			 name);
		if (n == 31)
			admit(text);
		else
			reject(text, UI_RANGE);
	}
	doc = ui_parse(xml, sizeof(xml) - 1, &memory, NULL, NULL, &diagnostic);
	CHECK(doc);
	if (!doc)
		return;
	root = ui_first(doc);
	CHECK_STR(ui_text(root, UI_TEXT_STYLE), "body");
	font = ui_resource(doc, UI_FONT, "hero");
	CHECK_STR(ui_text(font, UI_TEXT_STYLE), "numeralLarge");
	CHECK(!ui_field(font, UI_SIZE));
	font = ui_resource(doc, UI_FONT, "big");
	if (font)
		CHECK_EQ(ui_field(font, UI_SIZE)->number, 84);
	font = ui_resource(doc, UI_FONT, "time");
	CHECK_STR(ui_text(font, UI_FAMILY), "instrument-sans");
	if (font)
		CHECK_EQ(ui_field(font, UI_SIZE)->number, 136);
	CHECK(!ui_field(font, UI_WEIGHT));
	font = ui_resource(doc, UI_FONT, "tab");
	if (font) {
		CHECK_EQ(ui_field(font, UI_WEIGHT)->number, 700);
		CHECK_EQ(ui_field(font, UI_WEIGHT)->unit, UI_INTEGER);
		CHECK_EQ(ui_field(font, UI_TNUM)->number, 1);
		CHECK_EQ(ui_field(font, UI_SIZE)->number, 24);
	}
	font = ui_resource(doc, UI_FONT, "off");
	if (font) {
		CHECK_EQ(ui_field(font, UI_WEIGHT)->number, 400);
		CHECK_EQ(ui_field(font, UI_TNUM)->number, 0);
	}
	font = ui_resource(doc, UI_STYLE, "s");
	CHECK_STR(ui_text(font, UI_TEXT_STYLE), "caption");
	/* After the Resources: the custom element, then the Label */
	for (font = root->next->next; font && font->depth > 1; font = font->next)
		;
	CHECK(font && font->kind == UI_CUSTOM);
	if (font && font->kind == UI_CUSTOM) {
		CHECK_STR(font->custom, "t_source");
		CHECK_STR(ui_text(font, UI_TEXT_STYLE), "title");
		CHECK_STR(ui_text(font, UI_EXTENSION), "7");
	}
	font = font ? font->next : NULL;
	CHECK(font && font->kind == UI_LABEL);
	if (font)
		CHECK_STR(ui_text(font, UI_TEXT_STYLE), "footnote");
	ui_destroy(doc);
	CHECK_EQ(live, 0);
}

/* One version 2 document through allocation failures and cancellation */
static void version2_allocations(void)
{
	static const char xml[] = "<Page version='2' id='main' textStyle='body' x='#left'>"
				  "<Resources><Number id='left' value='-8'/>"
				  "<Number id='w' value='700'/>"
				  "<Font id='hero' textStyle='numeralLarge' size='84'/>"
				  "<Font id='time' family='instrument-sans' size='136' "
				  "weight='#w' tnum='true'/></Resources>"
				  "<Stack><Label textStyle='title' text='&#x65f6; &amp; Time'/>"
				  "</Stack></Page>";
	struct ui_document *doc;
	struct ui_diagnostic diag;
	unsigned steps = 0;
	bool success = false;

	doc = ui_parse(xml, sizeof(xml) - 1, &memory, cancel, &steps, &diag);
	CHECK(!doc);
	CHECK_EQ(diag.error, UI_CANCELLED);
	CHECK_EQ(live, 0);
	for (fail_at = 1; fail_at < 128; fail_at++) {
		calls = 0;
		doc = ui_parse(xml, sizeof(xml) - 1, &memory, NULL, NULL, &diag);
		if (doc) {
			const struct ui_node *time = ui_resource(doc, UI_FONT, "time");

			CHECK_STR(ui_text(ui_first(doc), UI_TEXT_STYLE), "body");
			if (time) {
				CHECK_EQ(ui_field(time, UI_WEIGHT)->number, 700);
				CHECK_EQ(ui_field(time, UI_TNUM)->number, 1);
				CHECK_EQ(ui_field(time, UI_SIZE)->number, 136);
				CHECK_STR(ui_text(time, UI_FAMILY), "instrument-sans");
			}
			ui_destroy(doc);
			CHECK_EQ(live, 0);
			success = true;
			break;
		}
		CHECK_EQ(diag.error, UI_MEMORY);
		CHECK_EQ(live, 0);
	}
	fail_at = 0;
	CHECK(success);
	/* Every failure released its document: a valid retry succeeds */
	doc = ui_parse(xml, sizeof(xml) - 1, &memory, NULL, NULL, &diag);
	CHECK(doc);
	CHECK_EQ(diag.error, UI_OK);
	ui_destroy(doc);
	CHECK_EQ(live, 0);
}

/* ------------------------------------------------------------------ crown targets */

static const char *const crown_attrs[] = { "c_value", NULL };

/* A page with one element on its third line */
#define IN_STACK(e)	"<Page version='2'>\n<Stack>\n" e "\n</Stack></Page>"
#define IN_RESOURCES(e) "<Page version='2'>\n<Resources>\n" e "\n</Resources></Page>"

/* The element of a kind and an id anywhere in a page, where ui_resource() finds only the
 * entries of Resources: NULL when the page has none */
static const struct ui_node *node_of(const struct ui_document *doc, enum ui_kind kind,
				     const char *id)
{
	for (const struct ui_node *n = ui_first(doc); n; n = n->next) {
		const char *name = ui_text(n, UI_ID);

		if (n->kind == kind && name && !strcmp(name, id))
			return n;
	}
	return NULL;
}

/* Crown targets and the focused state in the reader: what it admits, and each rejection at
 * the line of its element. A Scroll and a Picker take the crown and its feedback, a Scroll
 * alone its step and snap, and a page names one default once it declares several targets */
static void crown_targets(void)
{
	/* The element is on line 3 of its page */
	static const struct {
		const char *element;
		enum ui_error error;
	} elements[] = {
		/* A crown attribute anywhere but a Scroll, a Picker or a Slider is unknown */
		{ "<Stack crown='true'/>", UI_ATTRIBUTE },
		{ "<Label text='a' crown='true'/>", UI_ATTRIBUTE },
		{ "<Label text='a' crownDefault='true'/>", UI_ATTRIBUTE },
		{ "<Label text='a' crownHaptic='none'/>", UI_ATTRIBUTE },
		{ "<Label text='a' crownHapticEvery='2'/>", UI_ATTRIBUTE },
		{ "<t_crown c_value='1' crown='true'/>", UI_ATTRIBUTE },
		{ "<t_crown c_value='1' crownHapticEvery='2'/>", UI_ATTRIBUTE },
		{ "<Use component='x' crown='true'/>", UI_ATTRIBUTE },
		{ "<Use component='x' crownHaptic='none'/>", UI_ATTRIBUTE },
		/* A Picker takes neither a step nor a snap */
		{ "<Picker options='a&#10;b' crown='true' crownStep='56'/>", UI_ATTRIBUTE },
		{ "<Picker options='a&#10;b' crown='true' crownSnap='item'/>", UI_ATTRIBUTE },
		/* The feedback needs crown=\"true\" */
		{ "<Scroll crownHaptic='none'/>", UI_CONFLICT },
		{ "<Scroll crownHaptic='detent'/>", UI_CONFLICT },
		{ "<Scroll crownHapticEvery='2'/>", UI_CONFLICT },
		{ "<Scroll crown='false' crownHaptic='none'/>", UI_CONFLICT },
		{ "<Scroll crown='false' crownHapticEvery='2'/>", UI_CONFLICT },
		{ "<Picker options='a&#10;b' crownHapticEvery='2'/>", UI_CONFLICT },
		/* Feedback off has no detents to count, whatever their number */
		{ "<Scroll crown='true' crownHaptic='none' crownHapticEvery='1'/>", UI_CONFLICT },
		{ "<Scroll crown='true' crownHaptic='none' crownHapticEvery='3'/>", UI_CONFLICT },
		{ "<Picker options='a&#10;b' crown='true' "
		  "crownHaptic='none' crownHapticEvery='2'/>",
		  UI_CONFLICT },
		/* A default, a step and a snap need crown=\"true\" too */
		{ "<Scroll crownDefault='true'/>", UI_CONFLICT },
		{ "<Scroll crown='false' crownDefault='true'/>", UI_CONFLICT },
		{ "<Scroll crownStep='56'/>", UI_CONFLICT },
		{ "<Scroll crownSnap='none'/>", UI_CONFLICT },
		/* An item snap takes no step: the item size is the step */
		{ "<Scroll crown='true' crownStep='56' crownSnap='item'/>", UI_CONFLICT },
		{ "<Scroll crown='true' crownStep='1' crownSnap='item'/>", UI_CONFLICT },
		/* Out of range */
		{ "<Scroll crown='yes'/>", UI_RANGE },
		{ "<Scroll crown='true' crownDefault='yes'/>", UI_RANGE },
		{ "<Scroll crown='true' crownSnap='page'/>", UI_RANGE },
		{ "<Scroll crown='true' crownStep='0'/>", UI_RANGE },
		{ "<Scroll crown='true' crownStep='4097'/>", UI_RANGE },
		{ "<Scroll crown='true' crownStep='-56'/>", UI_RANGE },
		{ "<Scroll crown='true' crownStep='56px'/>", UI_RANGE },
		/* The feedback's values: none or detent, and a whole number of detents, 1 to 16.
		 * Neither takes a Number: a '#' in them is no name */
		{ "<Scroll crown='true' crownHaptic='yes'/>", UI_RANGE },
		{ "<Scroll crown='true' crownHaptic='Detent'/>", UI_RANGE },
		{ "<Scroll crown='true' crownHaptic=''/>", UI_RANGE },
		{ "<Scroll crown='true' crownHaptic='none detent'/>", UI_RANGE },
		{ "<Scroll crown='true' crownHapticEvery='0'/>", UI_RANGE },
		{ "<Scroll crown='true' crownHapticEvery='17'/>", UI_RANGE },
		{ "<Scroll crown='true' crownHapticEvery='-1'/>", UI_RANGE },
		{ "<Scroll crown='true' crownHapticEvery='2.5'/>", UI_RANGE },
		{ "<Scroll crown='true' crownHapticEvery='2detents'/>", UI_RANGE },
		{ "<Scroll crown='true' crownHapticEvery=''/>", UI_RANGE },
		{ "<Scroll crown='true' crownHapticEvery='9999999999999999'/>", UI_RANGE },
		{ "<Picker options='a&#10;b' crown='true' crownHapticEvery='16px'/>", UI_RANGE },
	};
	static const struct {
		const char *resource;
		enum ui_error error;
	} resources[] = {
		{ "<Style id='s' crown='true'/>", UI_ATTRIBUTE },
		{ "<Style id='s' crownDefault='true'/>", UI_ATTRIBUTE },
		{ "<Style id='s' crownHaptic='none'/>", UI_ATTRIBUTE },
		{ "<Color id='c' value='0x000000' crown='true'/>", UI_ATTRIBUTE },
		{ "<Number id='n' value='1' crownStep='56'/>", UI_ATTRIBUTE },
		{ "<Number id='n' value='1' crownHapticEvery='2'/>", UI_ATTRIBUTE },
		{ "<Font id='f' family='a' size='12' crown='true'/>", UI_ATTRIBUTE },
	};
	static const char *const admitted[] = {
		"<Scroll crown='true'/>",
		"<Scroll crown='false'/>",
		"<Scroll crown='true' crownDefault='false'/>",
		"<Scroll crown='true' crownDefault='true'/>",
		"<Scroll crown='true' crownStep='1'/>",
		"<Scroll crown='true' crownStep='4096'/>",
		"<Scroll crown='true' crownStep='56' crownSnap='none'/>",
		"<Scroll crown='true' crownSnap='item'/>",
		"<Picker options='a&#10;b' crown='true'/>",
		"<Picker options='a&#10;b' crown='true' crownDefault='true'/>",
		"<Scroll crown='true' crownHaptic='none'/>",
		"<Scroll crown='true' crownHaptic='detent'/>",
		"<Scroll crown='true' crownHaptic='detent' crownHapticEvery='1'/>",
		"<Scroll crown='true' crownHapticEvery='16'/>",
		"<Picker options='a&#10;b' crown='true' crownHaptic='none'/>",
		"<Picker options='a&#10;b' crown='true' crownHapticEvery='4'/>",
	};
	/* Whole pages, with the line of the element at fault */
	static const struct {
		const char *xml;
		enum ui_error error;
		uint32_t line;
	} pages[] = {
		/* Several targets and no default: at the second target */
		{ "<Page version='2'>\n<Scroll crown='true'/>\n<Scroll crown='true'/>\n"
		  "</Page>",
		  UI_ATTRIBUTE, 3 },
		{ "<Page version='2'>\n<Scroll crown='true'/>\n"
		  "<Picker options='a&#10;b' crown='true'/>\n</Page>",
		  UI_ATTRIBUTE, 3 },
		/* The line is the second target's, not the first's */
		{ "<Page version='2'>\n<Stack>\n<Scroll crown='true'/>\n</Stack>\n"
		  "<Scroll crown='true'/>\n</Page>",
		  UI_ATTRIBUTE, 5 },
		/* A root whose as is a Scroll or a Picker is a target */
		{ "<Page version='2' as='Scroll' crown='true'>\n<Scroll crown='true'/>\n</Page>",
		  UI_ATTRIBUTE, 2 },
		{ "<Page version='2' as='Scroll' crownDefault='true'>\n</Page>", UI_CONFLICT, 1 },
		{ "<Page version='2' as='Picker' crown='true' options='a' crownStep='56'>\n</Page>",
		  UI_ATTRIBUTE, 1 },
		/* The feedback of a root target follows the same rules, at the root's line */
		{ "<Page version='2' as='Scroll' crownHaptic='none'>\n</Page>", UI_CONFLICT, 1 },
		{ "<Page version='2' as='Picker' options='a' crownHapticEvery='2'>\n</Page>",
		  UI_CONFLICT, 1 },
		{ "<Page version='2' as='Scroll' crown='true' "
		  "crownHaptic='none' crownHapticEvery='2'>\n</Page>",
		  UI_CONFLICT, 1 },
		{ "<Page version='2'>\n<Picker options='a' crown='true' "
		  "crownHaptic='none' crownHapticEvery='2'/>\n</Page>",
		  UI_CONFLICT, 2 },
		/* A second default: at the second one */
		{ "<Page version='2'>\n<Scroll crown='true' crownDefault='true'/>\n"
		  "<Scroll crown='true'/>\n<Scroll crown='true' crownDefault='true'/>\n</Page>",
		  UI_DUPLICATE, 4 },
		/* crownStep takes a Number, not a Color */
		{ "<Page version='2'>\n<Resources><Color id='c' value='0x10281a'/></Resources>\n"
		  "<Scroll crown='true' crownStep='#c'/>\n</Page>",
		  UI_RANGE, 3 },
		{ "<Page version='2'>\n<Resources><Number id='n' value='5000'/></Resources>\n"
		  "<Scroll crown='true' crownStep='#n'/>\n</Page>",
		  UI_RANGE, 3 },
		{ "<Page version='2'>\n<Scroll crown='true' crownStep='#missing'/>\n</Page>",
		  UI_REFERENCE, 2 },
		/* crownHapticEvery takes a Number within its range, not a Color; crownHaptic takes
		 * no Number at all */
		{ "<Page version='2'>\n<Resources><Color id='c' value='0x10281a'/></Resources>\n"
		  "<Scroll crown='true' crownHapticEvery='#c'/>\n</Page>",
		  UI_RANGE, 3 },
		{ "<Page version='2'>\n<Resources><Number id='n' value='5000'/></Resources>\n"
		  "<Scroll crown='true' crownHapticEvery='#n'/>\n</Page>",
		  UI_RANGE, 3 },
		{ "<Page version='2'>\n<Resources><Number id='n' value='0'/></Resources>\n"
		  "<Picker options='a&#10;b' crown='true' crownHapticEvery='#n'/>\n</Page>",
		  UI_RANGE, 3 },
		{ "<Page version='2'>\n<Scroll crown='true' crownHapticEvery='#missing'/>\n</Page>",
		  UI_REFERENCE, 2 },
		{ "<Page version='2'>\n<Resources><Number id='n' value='1'/></Resources>\n"
		  "<Scroll crown='true' crownHaptic='#n'/>\n</Page>",
		  UI_RANGE, 3 },
		/* A When and a Use are no targets either */
		{ "<Page version='2'>\n<Resources><Style id='s'/></Resources>\n"
		  "<When style='s' bind='a.b' equals='1' crown='true'/>\n</Page>",
		  UI_ATTRIBUTE, 3 },
		/* The focused colors are colors */
		{ "<Page version='2'>\n<Resources><Number id='n' value='3'/></Resources>\n"
		  "<Label focusedBackground='#n'/>\n</Page>",
		  UI_RANGE, 3 },
		{ "<Page version='2'>\n<Label focusedTextColor='0x12345'/>\n</Page>", UI_RANGE, 2 },
		{ "<Page version='2'>\n<Label focusedBorderColor='#missing'/>\n</Page>",
		  UI_REFERENCE, 2 },
	};
	static const char xml[] =
		"<Page version='2' as='Scroll' crown='true' crownStep='#step' "
		"crownHapticEvery='#every'>"
		"<Resources><Number id='step' value='56'/>"
		"<Number id='every' value='3'/></Resources>"
		"<Picker id='p' crown='true' crownDefault='true' crownHaptic='none' "
		"options='a&#10;b'/>"
		"</Page>";
	static const char styled[] =
		"<Page version='2'><Resources><Color id='ink' value='0xffffff'/>"
		"<Style id='s' focusedBackground='#ink' focusedBorderColor='0x30d158'"
		" focusedTextColor='#ink'/></Resources>"
		"<Label style='s' focusedTextColor='0x101010'/></Page>";
	static char text[1024];
	struct ui_document *doc;
	struct ui_diagnostic diagnostic;
	const struct ui_node *style, *label;
	const struct ui_field *f;
	size_t n;

	CHECK(ui_register("t_crown", crown_attrs));
	for (size_t i = 0; i < sizeof(elements) / sizeof(*elements); i++) {
		snprintf(text, sizeof(text), IN_STACK("%s"), elements[i].element);
		reject_at(text, elements[i].error, 3);
	}
	for (size_t i = 0; i < sizeof(resources) / sizeof(*resources); i++) {
		snprintf(text, sizeof(text), IN_RESOURCES("%s"), resources[i].resource);
		reject_at(text, resources[i].error, 3);
	}
	for (size_t i = 0; i < sizeof(admitted) / sizeof(*admitted); i++) {
		snprintf(text, sizeof(text), IN_STACK("%s"), admitted[i]);
		admit(text);
	}
	for (size_t i = 0; i < sizeof(pages) / sizeof(*pages); i++)
		reject_at(pages[i].xml, pages[i].error, pages[i].line);

	/* At most UI_CROWN_TARGETS targets, each on a line of its own: eight with their default
	 * are admitted, and the ninth is one too many at its own line, with or without a default. A
	 * page of nine without one stops there, before the default is missed */
	for (unsigned count = UI_CROWN_TARGETS; count <= UI_CROWN_TARGETS + 1; count++) {
		for (unsigned named = 0; named < 2; named++) {
			/* The first target carries the default, or none does */
			n = snprintf(text, sizeof(text), "<Page version='2'>\n");
			n += snprintf(text + n, sizeof(text) - n, "%s",
				      named ? "<Scroll crown='true' crownDefault='true'/>\n" :
					      "<Scroll crown='true'/>\n");
			for (unsigned i = 1; i < count; i++)
				n += snprintf(text + n, sizeof(text) - n,
					      "<Scroll crown='true'/>\n");
			snprintf(text + n, sizeof(text) - n, "</Page>");
			if (count == UI_CROWN_TARGETS && named)
				admit(text);
			else
				reject_at(text, count == UI_CROWN_TARGETS ? UI_ATTRIBUTE : UI_LIMIT,
					  count == UI_CROWN_TARGETS ? 3 : 1 + count);
		}
	}
	/* In document order: a second default on line 3 comes before a ninth target on line 10 */
	n = snprintf(text, sizeof(text), "<Page version='2'>\n");
	for (unsigned i = 0; i < UI_CROWN_TARGETS + 1; i++)
		n += snprintf(text + n, sizeof(text) - n,
			      i < 2 ? "<Scroll crown='true' crownDefault='true'/>\n" :
				      "<Scroll crown='true'/>\n");
	snprintf(text + n, sizeof(text) - n, "</Page>");
	reject_at(text, UI_DUPLICATE, 3);

	/* What the reader keeps of an admitted page: the root, its Resources and their Numbers,
	 * then the Picker */
	doc = ui_parse(xml, sizeof(xml) - 1, &memory, NULL, NULL, &diagnostic);
	CHECK(doc);
	if (doc) {
		const struct ui_node *root = ui_first(doc);
		const struct ui_node *picker = node_of(doc, UI_PICKER, "p");

		CHECK_EQ(diagnostic.error, UI_OK);
		CHECK(root);
		CHECK(picker);
		f = ui_field(root, UI_CROWN);
		CHECK(f);
		if (f)
			CHECK_EQ(f->number, 1);
		f = ui_field(root, UI_CROWN_STEP);
		CHECK(f);
		if (f) {
			CHECK_EQ(f->number, 56);
			CHECK_EQ(f->unit, UI_INTEGER);
		}
		/* The feedback the root names: a Number stands for crownHapticEvery */
		f = ui_field(root, UI_CROWN_HAPTIC_EVERY);
		CHECK(f);
		if (f) {
			CHECK_EQ(f->number, 3);
			CHECK_EQ(f->unit, UI_INTEGER);
		}
		/* The root names no crownHaptic: the feedback is on */
		CHECK(!ui_field(root, UI_CROWN_HAPTIC));
		if (picker) {
			f = ui_field(picker, UI_CROWN);
			CHECK(f);
			if (f)
				CHECK_EQ(f->number, 1);
			f = ui_field(picker, UI_CROWN_DEFAULT);
			CHECK(f);
			if (f)
				CHECK_EQ(f->number, 1);
			/* crownHaptic=\"none\" is the choice's first; no cadence is named */
			f = ui_field(picker, UI_CROWN_HAPTIC);
			CHECK(f);
			if (f) {
				CHECK_EQ(f->number, 0);
				CHECK_EQ(f->unit, UI_INTEGER);
			}
			CHECK(!ui_field(picker, UI_CROWN_HAPTIC_EVERY));
		}
		ui_destroy(doc);
	}
	CHECK_EQ(live, 0);
	doc = ui_parse(styled, sizeof(styled) - 1, &memory, NULL, NULL, &diagnostic);
	CHECK(doc);
	if (doc) {
		style = ui_resource(doc, UI_STYLE, "s");
		/* The root, its Resources, the Color and the Style, then the Label */
		label = ui_first(doc)->next->next->next->next;

		CHECK(style);
		if (style) {
			f = ui_field(style, UI_FOCUSED_BACKGROUND);
			CHECK(f);
			if (f) {
				CHECK_EQ(f->number, 0xffffff);
				CHECK_EQ(f->unit, UI_RGB);
			}
			f = ui_field(style, UI_FOCUSED_BORDER_COLOR);
			CHECK(f);
			if (f)
				CHECK_EQ(f->number, 0x30d158);
			f = ui_field(style, UI_FOCUSED_TEXT_COLOR);
			CHECK(f);
			if (f)
				CHECK_EQ(f->number, 0xffffff);
		}
		CHECK_STR(ui_text(label, UI_STYLES), "s");
		f = ui_field(label, UI_FOCUSED_TEXT_COLOR);
		CHECK(f);
		if (f)
			CHECK_EQ(f->number, 0x101010);
		ui_destroy(doc);
	}
	CHECK_EQ(live, 0);
}

/* One document of crown targets and focused colors through allocation failures and
 * cancellation */
static void crown_allocations(void)
{
	static const char xml[] =
		"<Page version='2' id='main' font='montserrat_16'>"
		"<Resources><Color id='ink' value='0xffffff'/>"
		"<Number id='step' value='56'/><Number id='every' value='3'/>"
		"<Style id='field' background='0x1c1c1e' focusedBackground='#ink'"
		" focusedBorderColor='0x30d158' focusedTextColor='0xffffff'/></Resources>"
		"<Scroll id='a' crown='true' crownDefault='true' crownStep='#step' "
		"crownHapticEvery='#every'>"
		"<Label id='la' style='field' text='a' focusedTextColor='#ink'/></Scroll>"
		"<Picker id='b' crown='true' crownHaptic='none' options='x&#10;y' selected='0'/>"
		"</Page>";
	struct ui_document *doc;
	struct ui_diagnostic diag;
	unsigned steps = 0;
	bool success = false;

	doc = ui_parse(xml, sizeof(xml) - 1, &memory, cancel, &steps, &diag);
	CHECK(!doc);
	CHECK_EQ(diag.error, UI_CANCELLED);
	CHECK_EQ(live, 0);
	for (fail_at = 1; fail_at < 256; fail_at++) {
		calls = 0;
		doc = ui_parse(xml, sizeof(xml) - 1, &memory, NULL, NULL, &diag);
		if (doc) {
			const struct ui_node *scroll = node_of(doc, UI_SCROLL, "a");
			const struct ui_node *picker = node_of(doc, UI_PICKER, "b");
			const struct ui_node *style = ui_resource(doc, UI_STYLE, "field");
			const struct ui_field *f;

			CHECK_EQ(diag.error, UI_OK);
			CHECK(scroll);
			CHECK(picker);
			CHECK(style);
			f = ui_field(scroll, UI_CROWN_STEP);
			CHECK(f);
			if (f)
				CHECK_EQ(f->number, 56);
			f = ui_field(scroll, UI_CROWN_HAPTIC_EVERY);
			CHECK(f);
			if (f)
				CHECK_EQ(f->number, 3);
			f = ui_field(picker, UI_CROWN_HAPTIC);
			CHECK(f);
			if (f)
				CHECK_EQ(f->number, 0);
			f = ui_field(style, UI_FOCUSED_BACKGROUND);
			CHECK(f);
			if (f)
				CHECK_EQ(f->number, 0xffffff);
			ui_destroy(doc);
			CHECK_EQ(live, 0);
			success = true;
			break;
		}
		CHECK_EQ(diag.error, UI_MEMORY);
		CHECK_EQ(live, 0);
	}
	fail_at = 0;
	CHECK(success);
}

/* The range and wrapping attributes of a Picker, as the reader sees them (docs/architecture/
 * input.md): wrap, min, max and maxBind are a Picker's alone; a Picker has options or both
 * bounds; a format and a maxBind belong to a range; the bounds, the selected and the count
 * of values are within their limits; and a Number stands for a bound or the selected */
static void picker_ranges(void)
{ /* The element is on line 3 of its page */
	static const struct {
		const char *element;
		enum ui_error error;
	} elements[] = {
		/* A range attribute anywhere but a Picker is unknown */
		{ "<Scroll wrap='true'/>", UI_ATTRIBUTE },
		{ "<Label text='a' wrap='true'/>", UI_ATTRIBUTE },
		{ "<Label text='a' min='0'/>", UI_ATTRIBUTE },
		{ "<Label text='a' max='31'/>", UI_ATTRIBUTE },
		{ "<Label text='a' maxBind='a.b'/>", UI_ATTRIBUTE },
		{ "<Scroll crown='true' maxBind='a.b'/>", UI_ATTRIBUTE },
		{ "<Use component='x' wrap='true'/>", UI_ATTRIBUTE },
		{ "<t_crown c_value='1' min='0'/>", UI_ATTRIBUTE },
		/* A Picker has options or both bounds */
		{ "<Picker/>", UI_ATTRIBUTE },
		{ "<Picker min='1'/>", UI_ATTRIBUTE },
		{ "<Picker max='31'/>", UI_ATTRIBUTE },
		{ "<Picker min='1' bind='a.b'/>", UI_ATTRIBUTE },
		{ "<Picker max='31' selected='1'/>", UI_ATTRIBUTE },
		/* A format and a maxBind are a range's, and a bound is no option's */
		{ "<Picker options='a&#10;b' format='%02d'/>", UI_CONFLICT },
		{ "<Picker options='a&#10;b' maxBind='a.b'/>", UI_CONFLICT },
		{ "<Picker options='a&#10;b' min='1' max='31'/>", UI_CONFLICT },
		{ "<Picker options='a&#10;b' min='1'/>", UI_CONFLICT },
		{ "<Picker options='a&#10;b' max='31'/>", UI_CONFLICT },
		/* Out of range: a bound beyond what a Number holds, min above max, selected
		 * outside the range, a bound or the selected not an integer, a wrap that is
		 * neither of its choices */
		{ "<Picker min='-10000' max='0'/>", UI_RANGE },
		{ "<Picker min='0' max='32768'/>", UI_RANGE },
		{ "<Picker min='32' max='31'/>", UI_RANGE },
		{ "<Picker min='1' max='31' selected='0'/>", UI_RANGE },
		{ "<Picker min='1' max='31' selected='32'/>", UI_RANGE },
		{ "<Picker min='1.5' max='31'/>", UI_RANGE },
		{ "<Picker min='1' max='31' selected='1.5'/>", UI_RANGE },
		{ "<Picker min='1' max='31' wrap='yes'/>", UI_RANGE },
		/* The format is of one integer, as a Label's */
		{ "<Picker min='1' max='31' format='%s'/>", UI_RANGE },
		{ "<Picker min='1' max='31' format='%d%d'/>", UI_RANGE },
		{ "<Picker min='1' max='31' format='x'/>", UI_RANGE },
		/* A maxBind is a subject's name, as a bind is */
		{ "<Picker min='1' max='31' maxBind=''/>", UI_RANGE },
		/* More values than a Picker generates: 129 from 0 to 128, and a Number's
		 * whole span */
		{ "<Picker min='0' max='128'/>", UI_LIMIT },
		{ "<Picker min='-9999' max='-9871'/>", UI_LIMIT },
		{ "<Picker min='-9999' max='32767'/>", UI_LIMIT },
	};
	static const char *const admitted[] = {
		"<Picker min='2000' max='2099'/>",
		"<Picker min='-9999' max='-9872'/>",
		"<Picker min='1' max='128'/>",
		"<Picker min='2000' max='2099' selected='2000'/>",
		"<Picker min='2000' max='2099' selected='2099'/>",
		"<Picker min='2000' max='2099' selected='2026'/>",
		"<Picker min='-9999' max='-9872' selected='-9998'/>",
		"<Picker min='2000' max='2099' format='%02d'/>",
		"<Picker min='2000' max='2099' format='%d'/>",
		"<Picker min='2000' max='2099' format='%d' bind='a.b'/>",
		"<Picker min='2000' max='2099' maxBind='a.b'/>",
		"<Picker min='1' max='31' maxBind='a.b' bind='c.d' selected='31'/>",
		"<Picker min='0' max='59' wrap='true' crown='true'/>",
		"<Picker min='0' max='59' wrap='false'/>",
		"<Picker options='a&#10;b' wrap='true'/>",
		"<Picker options='a&#10;b' wrap='false' selected='1'/>",
		"<Picker options='a&#10;b' selected='1'/>",
	};
	/* Whole pages, with the line of the element at fault */
	static const struct {
		const char *xml;
		enum ui_error error;
		uint32_t line;
	} pages[] = {
		/* One bound alone: at the Picker's line */
		{ "<Page version='2'>\n<Stack>\n<Picker min='1'/>\n</Stack>\n</Page>", UI_ATTRIBUTE,
		  3 },
		{ "<Page version='2'>\n<Stack>\n<Picker max='31'/>\n</Stack>\n</Page>",
		  UI_ATTRIBUTE, 3 },
		/* Neither options nor bounds */
		{ "<Page version='2'>\n<Stack>\n<Picker wrap='true'/>\n</Stack>\n</Page>",
		  UI_ATTRIBUTE, 3 },
		/* min above max, and a selected outside the range */
		{ "<Page version='2'>\n<Stack>\n<Picker min='32' max='31'/>\n</Stack>\n</Page>",
		  UI_RANGE, 3 },
		{ "<Page version='2'>\n<Stack>\n<Picker min='1' max='31' selected='32'/>\n"
		  "</Stack>\n</Page>",
		  UI_RANGE, 3 },
		/* 129 values */
		{ "<Page version='2'>\n<Stack>\n<Picker min='0' max='128'/>\n</Stack>\n</Page>",
		  UI_LIMIT, 3 },
		/* A bound takes a Number, not a Color, and a Number the page has */
		{ "<Page version='2'>\n<Resources><Color id='c' value='0x10281a'/></Resources>\n"
		  "<Picker min='#c' max='31'/>\n</Page>",
		  UI_RANGE, 3 },
		{ "<Page version='2'>\n<Stack>\n<Picker min='1' max='#missing'/>\n"
		  "</Stack>\n</Page>",
		  UI_REFERENCE, 3 },
		{ "<Page version='2'>\n<Stack>\n<Picker min='1' max='31' "
		  "selected='#missing'/>\n</Stack>\n</Page>",
		  UI_REFERENCE, 3 },
		/* A Number outside the range, and one beyond what a bound may be */
		{ "<Page version='2'>\n<Resources><Number id='n' value='99'/></Resources>\n"
		  "<Picker min='1' max='31' selected='#n'/>\n</Page>",
		  UI_RANGE, 3 },
		{ "<Page version='2'>\n<Resources><Number id='n' value='-20000'/></Resources>\n"
		  "<Picker min='#n' max='31'/>\n</Page>",
		  UI_RANGE, 3 },
		/* A range Picker's format needs no bind; a Label's still does */
		{ "<Page version='2'>\n<Stack>\n<Label format='%d'/>\n</Stack>\n</Page>",
		  UI_CONFLICT, 3 },
		/* A wrap that is no choice of it */
		{ "<Page version='2'>\n<Stack>\n<Picker min='0' max='59' wrap='1'/>\n"
		  "</Stack>\n</Page>",
		  UI_RANGE, 3 },
	};
	static char text[1024];

	for (size_t i = 0; i < sizeof(elements) / sizeof(*elements); i++) {
		snprintf(text, sizeof(text), IN_STACK("%s"), elements[i].element);
		reject_at(text, elements[i].error, 3);
	}
	for (size_t i = 0; i < sizeof(admitted) / sizeof(*admitted); i++) {
		snprintf(text, sizeof(text), IN_STACK("%s"), admitted[i]);
		admit(text);
	}
	for (size_t i = 0; i < sizeof(pages) / sizeof(*pages); i++)
		reject_at(pages[i].xml, pages[i].error, pages[i].line);
	/* The Numbers a range takes resolve to the bounds, the selected and the wrap */
	admit("<Page version='2'><Resources><Number id='lo' value='2000'/></Resources>\n"
	      "<Picker min='#lo' max='2099' selected='#lo' wrap='true'/></Page>");
}

/* Values as shapes, and what a finger does to an element, as the reader sees them (docs/
 * architecture/ui-format.md): which element takes which attribute, that each shape has a value,
 * one maximum and one mark at most, that its ends leave something between them, and that a size
 * under a finger is for what takes one */
static void shapes(void)
{
#define G "<Gauge bind='a.b' "
#define S "<Slider bind='a.b' "
#define B "<Bars bind='a.b' "
	static const struct {
		const char *element;
		enum ui_error error;
	} elements[] = {
		/* On anything else they are unknown */
		{ "<Label text='a' color='0xffffff'/>", UI_ATTRIBUTE },
		{ "<Label text='a' kind='ring'/>", UI_ATTRIBUTE },
		{ "<Label text='a' trackColor='0xffffff'/>", UI_ATTRIBUTE },
		{ "<Label text='a' mark='1'/>", UI_ATTRIBUTE },
		{ "<Label text='a' fromBind='a.b'/>", UI_ATTRIBUTE },
		{ "<Picker options='a&#10;b' step='2'/>", UI_ATTRIBUTE },
		{ "<Container min='1'/>", UI_ATTRIBUTE },
		{ "<Use component='x' animated='false'/>", UI_ATTRIBUTE },
		/* And one shape has not what another has */
		{ G "step='2'/>", UI_ATTRIBUTE },
		{ G "mark='2'/>", UI_ATTRIBUTE },
		{ G "emptyColor='0x101010'/>", UI_ATTRIBUTE },
		{ G "crown='true'/>", UI_ATTRIBUTE },
		{ G "onChange='x'/>", UI_ATTRIBUTE },
		{ S "kind='ring'/>", UI_ATTRIBUTE },
		{ S "thickness='4'/>", UI_ATTRIBUTE },
		{ S "markBind='a.b'/>", UI_ATTRIBUTE },
		{ G "fromBind='a.b'/>", UI_ATTRIBUTE },
		{ S "crown='true' crownStep='4'/>", UI_ATTRIBUTE },
		{ S "crown='true' crownSnap='item'/>", UI_ATTRIBUTE },
		{ B "min='0'/>", UI_ATTRIBUTE },
		{ B "trackColor='0x101010'/>", UI_ATTRIBUTE },
		{ B "animated='false'/>", UI_ATTRIBUTE },
		{ B "direction='column'/>", UI_ATTRIBUTE },
		{ B "kind='bar'/>", UI_ATTRIBUTE },
		{ B "crown='true'/>", UI_ATTRIBUTE },
		{ B "onChange='x'/>", UI_ATTRIBUTE },
		/* Nor text or children */
		{ G "text='a'/>", UI_ATTRIBUTE },
		{ G "format='%d'/>", UI_ATTRIBUTE },
		{ G "><Label text='a'/></Gauge>", UI_ELEMENT },
		{ S "><Label text='a'/></Slider>", UI_ELEMENT },
		{ B "><Label text='a'/></Bars>", UI_ELEMENT },
		/* A shape of no value */
		{ "<Gauge/>", UI_ATTRIBUTE },
		{ "<Slider max='5' crown='true'/>", UI_ATTRIBUTE },
		{ "<Bars max='5'/>", UI_ATTRIBUTE },
		{ "<Gauge bind=''/>", UI_RANGE },
		/* Two maxima, two marks */
		{ G "max='5' maxBind='c.d'/>", UI_CONFLICT },
		{ S "max='5' maxBind='c.d'/>", UI_CONFLICT },
		{ B "max='5' maxBind='c.d'/>", UI_CONFLICT },
		{ B "mark='5' markBind='c.d'/>", UI_CONFLICT },
		/* A bar is as thick as its element, a ring goes round */
		{ G "thickness='8'/>", UI_CONFLICT },
		{ G "kind='bar' thickness='8'/>", UI_CONFLICT },
		{ G "kind='ring' direction='column'/>", UI_CONFLICT },
		/* The step is the crown's, and so is what is felt */
		{ S "step='5'/>", UI_CONFLICT },
		{ S "crown='false' step='5'/>", UI_CONFLICT },
		{ S "crownHaptic='none'/>", UI_CONFLICT },
		{ S "crownDefault='true'/>", UI_CONFLICT },
		{ S "crown='true' crownHaptic='none' crownHapticEvery='2'/>", UI_CONFLICT },
		/* Nothing between the ends the page has written, by itself or by default */
		{ G "min='5' max='5'/>", UI_RANGE },
		{ G "min='6' max='5'/>", UI_RANGE },
		{ G "min='100'/>", UI_RANGE },
		{ G "max='0'/>", UI_RANGE },
		{ S "max='-1'/>", UI_RANGE },
		{ B "max='0'/>", UI_RANGE },
		{ B "max='-5'/>", UI_RANGE },
		/* No such number, choice or color */
		{ G "min='-10000'/>", UI_RANGE },
		{ G "max='32768'/>", UI_RANGE },
		{ G "max='1.5'/>", UI_RANGE },
		{ G "maxBind=''/>", UI_RANGE },
		{ G "kind='arc'/>", UI_RANGE },
		{ G "kind=''/>", UI_RANGE },
		{ G "kind='ring' thickness='0'/>", UI_RANGE },
		{ G "kind='ring' thickness='257'/>", UI_RANGE },
		{ G "animated='no'/>", UI_RANGE },
		{ G "color='red'/>", UI_RANGE },
		{ G "trackColor='0x12345'/>", UI_RANGE },
		{ G "color='#missing'/>", UI_REFERENCE },
		{ G "direction='up'/>", UI_RANGE },
		{ S "crown='true' step='0'/>", UI_RANGE },
		{ S "crown='true' step='-5'/>", UI_RANGE },
		{ S "crown='true' step='32768'/>", UI_RANGE },
		{ S "crown='true' step='5%'/>", UI_RANGE },
		{ S "crown='true' step='#missing'/>", UI_REFERENCE },
		{ B "mark='-1'/>", UI_RANGE },
		{ B "mark='32768'/>", UI_RANGE },
		{ B "markBind=''/>", UI_RANGE },
		{ B "fromBind=''/>", UI_RANGE },
		/* A size under a finger, where there is one, and not on what has its own answer */
		{ "<Container pressedScale='94'/>", UI_CONFLICT },
		{ "<Container clickable='false' pressedScale='94'/>", UI_CONFLICT },
		{ G "pressedScale='94'/>", UI_CONFLICT },
		{ S "pressedScale='94'/>", UI_ATTRIBUTE },
		{ "<Picker options='a&#10;b' pressedScale='94'/>", UI_ATTRIBUTE },
		{ "<Switch pressedScale='94'/>", UI_ATTRIBUTE },
		{ "<Button pressedScale='49'/>", UI_RANGE },
		{ "<Button pressedScale='101'/>", UI_RANGE },
		{ "<Button pressedScale='.94'/>", UI_RANGE },
		{ "<Button pressedScale='94%'/>", UI_RANGE },
		{ "<Button pressedScale='#missing'/>", UI_REFERENCE },
		/* Where a finger leaves what scrolls down */
		{ "<Scroll snapY='item'/>", UI_RANGE },
		{ "<Scroll snapY=''/>", UI_RANGE },
	};
	static const struct {
		const char *resource;
		enum ui_error error;
	} resources[] = {
		{ "<Style id='s' color='0xffffff'/>", UI_ATTRIBUTE },
		{ "<Style id='s' trackColor='0xffffff'/>", UI_ATTRIBUTE },
		{ "<Style id='s' thickness='3'/>", UI_ATTRIBUTE },
		{ "<Style id='s' pressedScale='94'/>", UI_ATTRIBUTE },
	};
	static const char *const admitted[] = {
		"<Gauge bind='a.b'/>",
		G "kind='bar' direction='column' min='-9999' max='32767'/>",
		G "kind='bar' direction='row' max='1'/>",
		G "kind='ring' thickness='1' animated='true'/>",
		G "kind='ring' thickness='256' animated='false'/>",
		G "min='101' max='102' color='0xffd60a' trackColor='0x2c2c2e' radius='4'/>",
		/* What another subject says is not known here */
		G "min='500' maxBind='c.d'/>",
		G "onTap='x' pressedScale='94'/>",
		G "><When bind='a.b' equals='1' style='s'/></Gauge>",
		"<Slider bind='a.b'/>",
		S "min='-10' max='10' direction='column' onChange='level'/>",
		S "crown='true' step='1'/>",
		S "crown='true' step='32767' crownDefault='true' crownHaptic='none'/>",
		S "crown='true' crownHapticEvery='16' maxBind='c.d' animated='false'/>",
		"<Bars bind='a.b'/>",
		B "max='1' gap='6' mark='0' emptyColor='0x48484a' radius='4'/>",
		B "maxBind='c.d' markBind='e.f' color='0xffd60a'/>",
		B "mark='32767'/>",
		B "maxBind='c.d' fromBind='e.f' radius='4'/>",
		"<Button pressedScale='50'/>",
		"<Button pressedScale='100'/>",
		"<Container clickable='true' pressedScale='94'/>",
		"<Row onTap='x' pressedScale='94' pressedBackground='0x101010'/>",
		"<Label text='a' page='x' pressedScale='86'/>",
		"<NavigationRow text='a' page='x' pressedScale='94'/>",
		"<Scroll snapY='start' onePage='true' crown='true' crownSnap='item'/>",
		"<Scroll snapY='none'/>",
		"<Scroll snapY='center' snapX='end'/>",
	};
	/* A Number and a Color for each, and neither for the other */
	static const struct {
		const char *xml;
		enum ui_error error;
	} referred[] = {
		{ G "kind='ring' min='#two' max='#five' thickness='#five' color='#ink' "
		    "trackColor='#ink'/>",
		  UI_OK },
		{ S "crown='true' step='#five' color='#ink'/>", UI_OK },
		{ B "max='#five' mark='#two' emptyColor='#ink'/>", UI_OK },
		{ "<Button pressedScale='#most'/>", UI_OK },
		{ G "min='#five' max='#two'/>", UI_RANGE },
		{ G "color='#two'/>", UI_RANGE },
		{ G "kind='ring' thickness='#ink'/>", UI_RANGE },
		{ S "crown='true' step='#ink'/>", UI_RANGE },
		{ B "mark='#ink'/>", UI_RANGE },
		{ "<Button pressedScale='#five'/>", UI_RANGE },
	};
	static char text[1024];

	for (size_t i = 0; i < sizeof(elements) / sizeof(*elements); i++) {
		snprintf(text, sizeof(text), IN_STACK("%s"), elements[i].element);
		reject_at(text, elements[i].error, 3);
	}
	for (size_t i = 0; i < sizeof(resources) / sizeof(*resources); i++) {
		snprintf(text, sizeof(text), IN_RESOURCES("%s"), resources[i].resource);
		reject_at(text, resources[i].error, 3);
	}
	for (size_t i = 0; i < sizeof(admitted) / sizeof(*admitted); i++) {
		snprintf(text, sizeof(text),
			 "<Page version='2'>\n<Resources><Style id='s'/></Resources>\n%s\n</Page>",
			 admitted[i]);
		admit(text);
	}
	for (size_t i = 0; i < sizeof(referred) / sizeof(*referred); i++) {
		snprintf(text, sizeof(text),
			 "<Page version='2'>\n<Resources><Number id='two' value='2'/>"
			 "<Number id='five' value='5'/><Number id='most' value='94'/>"
			 "<Color id='ink' value='0xffd60a'/></Resources>\n%s\n</Page>",
			 referred[i].xml);
		if (referred[i].error == UI_OK)
			admit(text);
		else
			reject_at(text, referred[i].error, 3);
	}
	/* A Slider is a crown target as the others are: two of them need a default */
	reject_at("<Page version='2'>\n<Slider bind='a.b' crown='true'/>\n"
		  "<Slider bind='a.b' crown='true'/>\n</Page>",
		  UI_ATTRIBUTE, 3);
	admit("<Page version='2'>\n<Slider bind='a.b' crown='true'/>\n"
	      "<Scroll crown='true' crownDefault='true'/>\n</Page>");
#undef G
#undef S
#undef B
}

/* How a Picker's caption and its other options are written, as the reader sees them (docs/
 * architecture/input.md): five attributes of a Picker alone; a caption belongs to a crown
 * target, and a look of the caption to a caption; a text style by its name, and a color its
 * own or a Color's */
static void picker_looks(void)
{
#define LOOK "<Picker options='a&#10;b' "
	static const struct {
		const char *element;
		enum ui_error error;
	} elements[] = {
		/* On any element but a Picker, another crown target included */
		{ "<Label text='a' caption='c'/>", UI_ATTRIBUTE },
		{ "<ValueRow text='a' value='b' caption='c'/>", UI_ATTRIBUTE },
		{ "<Scroll crown='true' caption='c'/>", UI_ATTRIBUTE },
		{ "<Label text='a' captionTextStyle='caption'/>", UI_ATTRIBUTE },
		{ "<Label text='a' captionTextColor='0x8e8e93'/>", UI_ATTRIBUTE },
		{ "<Label text='a' optionTextStyle='caption'/>", UI_ATTRIBUTE },
		{ "<Label text='a' optionTextColor='0x555555'/>", UI_ATTRIBUTE },
		/* A caption on a Picker the crown never turns */
		{ LOOK "caption='c'/>", UI_CONFLICT },
		{ LOOK "crown='false' caption='c'/>", UI_CONFLICT },
		{ "<Picker min='1' max='31' caption='c'/>", UI_CONFLICT },
		/* A look of a caption there is none of */
		{ LOOK "crown='true' captionTextStyle='caption'/>", UI_CONFLICT },
		{ LOOK "crown='true' captionTextColor='0x8e8e93'/>", UI_CONFLICT },
		/* No name of a text style, a reference included, and no color */
		{ LOOK "optionTextStyle=''/>", UI_RANGE },
		{ LOOK "optionTextStyle='Caption'/>", UI_RANGE },
		{ LOOK "optionTextStyle='#caption'/>", UI_RANGE },
		{ LOOK "crown='true' caption='c' captionTextStyle='a b'/>", UI_RANGE },
		{ LOOK "optionTextColor='555555'/>", UI_RANGE },
		{ LOOK "optionTextColor='#missing'/>", UI_REFERENCE },
		{ LOOK "crown='true' caption='c' captionTextColor='grey'/>", UI_RANGE },
	};
	static const char *const admitted[] = {
		LOOK "crown='true' caption='c'/>",
		LOOK "crown='true' caption='@slot.date'/>",
		LOOK "crown='true' caption=''/>",
		LOOK "crown='true' caption='#1'/>",
		LOOK "crown='true' caption='c' captionTextStyle='caption'/>",
		LOOK "crown='true' caption='c' captionTextColor='0x8e8e93'/>",
		"<Picker min='1' max='31' crown='true' caption='c' captionTextStyle='caption' "
		"captionTextColor='0x8e8e93' optionTextStyle='footnote' "
		"optionTextColor='0x555555'/>",
		/* The options' look needs neither a caption nor the crown */
		LOOK "optionTextStyle='footnote'/>",
		LOOK "optionTextColor='0x555555'/>",
	};
	static char text[1024];

	for (size_t i = 0; i < sizeof(elements) / sizeof(*elements); i++) {
		snprintf(text, sizeof(text), IN_STACK("%s"), elements[i].element);
		reject_at(text, elements[i].error, 3);
	}
	for (size_t i = 0; i < sizeof(admitted) / sizeof(*admitted); i++) {
		snprintf(text, sizeof(text), IN_STACK("%s"), admitted[i]);
		admit(text);
	}
	/* A Color for either color, and no Number */
	admit("<Page version='2'><Resources><Color id='c' value='0x555555'/></Resources>\n" LOOK
	      "crown='true' caption='c' captionTextColor='#c' optionTextColor='#c'/></Page>");
	reject_at("<Page version='2'><Resources><Number id='n' value='5'/></Resources>\n" LOOK
		  "optionTextColor='#n'/></Page>",
		  UI_RANGE, 2);
#undef LOOK
}

/* Every allocation of a range page, each failing in turn: the page parses or fails with
 * UI_MEMORY, and leaves nothing behind either way */
static void range_allocations(void)
{
	static const char xml[] =
		"<Page version='2' id='main' font='montserrat_16'>"
		"<Resources><Number id='lo' value='2000'/><Number id='hi' value='2099'/>"
		"</Resources>"
		"<Picker id='p' crown='true' min='#lo' max='#hi' selected='2026' wrap='true' "
		"format='%02d' maxBind='edit.max' bind='edit.year'/>"
		"<Picker id='q' options='x&#10;y' wrap='true' selected='1'/></Page>";
	struct ui_document *doc;
	struct ui_diagnostic diag;
	unsigned steps = 0;
	bool success = false;

	doc = ui_parse(xml, sizeof(xml) - 1, &memory, cancel, &steps, &diag);
	CHECK(!doc);
	CHECK_EQ(diag.error, UI_CANCELLED);
	CHECK_EQ(live, 0);
	for (fail_at = 1; fail_at < 256; fail_at++) {
		calls = 0;
		doc = ui_parse(xml, sizeof(xml) - 1, &memory, NULL, NULL, &diag);
		if (doc) {
			const struct ui_node *picker = node_of(doc, UI_PICKER, "p");
			const struct ui_node *options = node_of(doc, UI_PICKER, "q");
			const struct ui_field *f;

			CHECK_EQ(diag.error, UI_OK);
			CHECK(picker);
			CHECK(options);
			if (!picker || !options) {
				ui_destroy(doc);
				break;
			}
			f = ui_field(picker, UI_MIN);
			CHECK(f);
			if (f)
				CHECK_EQ(f->number, 2000);
			f = ui_field(picker, UI_MAX);
			CHECK(f);
			if (f)
				CHECK_EQ(f->number, 2099);
			f = ui_field(picker, UI_SELECTED);
			CHECK(f);
			if (f)
				CHECK_EQ(f->number, 2026);
			f = ui_field(picker, UI_WRAP);
			CHECK(f);
			if (f)
				CHECK_EQ(f->number, 1);
			CHECK_STR(ui_text(picker, UI_MAX_BIND), "edit.max");
			CHECK_STR(ui_text(picker, UI_FORMAT), "%02d");
			f = ui_field(options, UI_WRAP);
			CHECK(f);
			if (f)
				CHECK_EQ(f->number, 1);
			CHECK(ui_field(options, UI_MIN) == NULL);
			ui_destroy(doc);
			CHECK_EQ(live, 0);
			success = true;
			break;
		}
		CHECK_EQ(diag.error, UI_MEMORY);
		CHECK_EQ(live, 0);
	}
	fail_at = 0;
	CHECK(success);
}
/* ------------------------------------------------------------------ repeated rows */

/* The one source the reader tests lend ui_expand(), at SOURCE: its bytes, of length s_lent_len,
 * or of their strlen() when that is 0; none when s_lent is NULL */
#define SOURCE "S:apps/tapp/items.txt"
static const char *s_lent;
static size_t s_lent_len;

static bool lend(void *owner, const char *path, const char **bytes, size_t *len)
{
	(void)owner;
	if (!s_lent || strcmp(path, SOURCE))
		return false;
	*bytes = s_lent;
	*len = s_lent_len ? s_lent_len : strlen(s_lent);
	return true;
}

/* xml parsed and expanded with source as SOURCE, or NULL with the diagnostic of the step that
 * failed */
static struct ui_document *expanded(const char *xml, const char *source, size_t len,
				    struct ui_diagnostic *d)
{
	struct ui_document *doc = ui_parse(xml, strlen(xml), &memory, NULL, NULL, d);

	s_lent = source;
	s_lent_len = len;
	if (doc && ui_expand(doc, &memory, lend, NULL, NULL, d) != UI_OK) {
		ui_destroy(doc);
		doc = NULL;
	}
	return doc;
}

/* A page that parses, and fails to expand with source for one reason at one line */
static void expand_rejects(const char *xml, const char *source, size_t len, enum ui_error error,
			   uint32_t line)
{
	struct ui_diagnostic d;
	struct ui_document *doc = expanded(xml, source, len, &d);

	CHECK(!doc);
	CHECK_EQ(d.error, error);
	CHECK_EQ(d.line, line);
	ui_destroy(doc);
	CHECK_EQ(live, 0);
}

/* The elements of a document of a kind */
static unsigned count_of(const struct ui_document *doc, enum ui_kind kind)
{
	unsigned n = 0;

	for (const struct ui_node *p = ui_first(doc); p; p = p->next)
		n += p->kind == kind;
	return n;
}

/* A page and source that expand, with the number of elements of kind that result */
static void expand_admits(const char *xml, const char *source, size_t len, enum ui_kind kind,
			  unsigned count)
{
	struct ui_diagnostic d;
	struct ui_document *doc = expanded(xml, source, len, &d);

	CHECK(doc);
	if (doc) {
		CHECK_EQ(d.error, UI_OK);
		CHECK_EQ(count_of(doc, UI_REPEAT), 0);
		CHECK_EQ(count_of(doc, kind), count);
		ui_destroy(doc);
	}
	CHECK_EQ(live, 0);
}

/* A page whose Repeat is on line 4 and its child's first element on line 5 */
#define REPEAT(e)                                                      \
	"<Page version='2'>\n<Resources><Style id='s'/></Resources>\n" \
	"<List>\n<Repeat source='" SOURCE "'>\n" e "\n</Repeat></List></Page>"

/* The item's fields in each attribute of each element of the child, the copies a level up and
 * in item order, at the lines of the child, where the Repeat and its child were; each value
 * then checked and typed as the reader types one written in the page */
static void repeat_expansion(void)
{
	static const char xml[] =
		"<Page version='2'>\n"
		"<Resources><Style id='s' textColor='0x66dd00'/>"
		"<Number id='gap' value='6'/></Resources>\n"
		"<List id='list'>\n"
		"<Repeat source='" SOURCE "'>\n"
		"<Row id='row_{item.code}' onTap='language' data='{item.code}' gap='#gap'>\n"
		"<Label text='{item.name} ({item.code})' x='{item.x}'/>\n"
		"<When bind='a.b' equals='{item.code}' style='s'/>\n"
		"</Row>\n"
		"</Repeat>\n"
		"<Label id='after' text='end {item.code}'/>\n"
		"</List></Page>";
	static const char source[] = "# fields: code name x\n"
				     "en\tEnglish\t-4\n"
				     "zh\t\xe4\xb8\xad\xe6\x96\x87\t12\n";
	static const struct {
		enum ui_kind kind;
		uint8_t depth;
		uint32_t line;
		const char *id, *text;
	} want[] = {
		{ UI_CONTAINER, 0, 1, NULL, NULL },
		{ UI_RESOURCES, 1, 2, NULL, NULL },
		{ UI_STYLE, 2, 2, "s", NULL },
		{ UI_NUMBER, 2, 2, "gap", NULL },
		{ UI_LIST, 1, 3, "list", NULL },
		{ UI_ROW, 2, 5, "row_en", NULL },
		{ UI_LABEL, 3, 6, NULL, "English (en)" },
		{ UI_WHEN, 3, 7, NULL, NULL },
		{ UI_ROW, 2, 5, "row_zh", NULL },
		{ UI_LABEL, 3, 6, NULL, "\xe4\xb8\xad\xe6\x96\x87 (zh)" },
		{ UI_WHEN, 3, 7, NULL, NULL },
		/* Outside a Repeat, {item. is text like any other */
		{ UI_LABEL, 2, 10, "after", "end {item.code}" },
	};
	static const char *const codes[] = { "en", "zh" };
	static const int32_t xs[] = { -4, 12 };
	struct ui_diagnostic d;
	struct ui_document *doc;
	const struct ui_node *n;
	const struct ui_field *f;
	unsigned i = 0;

	doc = expanded(xml, source, 0, &d);
	CHECK(doc);
	if (!doc)
		return;
	for (n = ui_first(doc); n && i < ARRAY_SIZE(want); n = n->next, i++) {
		const char *id = ui_text(n, UI_ID), *text = ui_text(n, UI_CAPTION);

		CHECK_EQ(n->kind, want[i].kind);
		CHECK_EQ(n->depth, want[i].depth);
		CHECK_EQ(n->line, want[i].line);
		CHECK(want[i].id ? id && !strcmp(id, want[i].id) : !id);
		CHECK(want[i].text ? text && !strcmp(text, want[i].text) : !text);
		if (n->kind == UI_ROW) {
			CHECK_STR(ui_text(n, UI_DATA), codes[i > 5]);
			CHECK_STR(ui_text(n, UI_ON_TAP), "language");
			/* A Number named in the child is the Number's in every copy */
			f = ui_field(n, UI_GAP);
			CHECK(f && f->unit == UI_INTEGER && f->number == 6);
		} else if (n->kind == UI_LABEL && n->depth == 3) {
			f = ui_field(n, UI_X);
			CHECK(f && f->unit == UI_INTEGER && f->number == xs[i > 7]);
		} else if (n->kind == UI_WHEN) {
			/* Text, compared as text with a string subject */
			f = ui_field(n, UI_EQUALS);
			CHECK(f && f->unit == UI_STRING && !strcmp(f->text, codes[i > 8]));
			CHECK_STR(ui_text(n, UI_STYLES), "s");
		}
	}
	CHECK_EQ(i, ARRAY_SIZE(want));
	CHECK(!n);
	ui_destroy(doc);
	CHECK_EQ(live, 0);

	/* No item: no copy, and the Repeat gone all the same; a header without its end of line */
	expand_admits(xml, "# fields: code name x\n", 0, UI_ROW, 0);
	expand_admits(xml, "# fields: code name x", 0, UI_ROW, 0);
	/* Lines that end in "\r\n", the values without the '\r'; the names after several spaces */
	doc = expanded(REPEAT("<Label text='[{item.v}]'/>"), "# fields:   v\r\na\r\nb\r\n", 0, &d);
	CHECK(doc);
	if (doc) {
		n = ui_first(doc);
		while (n && n->kind != UI_LABEL)
			n = n->next;
		CHECK_STR(ui_text(n, UI_CAPTION), "[a]");
		CHECK_STR(ui_text(n->next, UI_CAPTION), "[b]");
		CHECK(!n->next->next);
		ui_destroy(doc);
	}
	CHECK_EQ(live, 0);
	/* A field named twice in a value, one never, and a field of the item left empty */
	expand_admits(REPEAT("<Label text='{item.v}{item.v}'/>"), "# fields: v w\na\tb\n\tc\n", 0,
		      UI_LABEL, 2);
}

/* The source and the child that the reader rejects, each at the line of the element at fault:
 * the Repeat's for its source and for a limit of the page, the child's element for its own */
static void repeat_rejected(void)
{
	static const struct {
		const char *source;
		size_t len;
		enum ui_error error;
	} sources[] = {
		/* No header */
		{ "", 0, UI_REPEAT_SOURCE },
		{ "en\tEnglish\n", 0, UI_REPEAT_SOURCE },
		{ "# field: v\na\n", 0, UI_REPEAT_SOURCE },
		{ "#fields: v\na\n", 0, UI_REPEAT_SOURCE },
		{ "# Fields: v\na\n", 0, UI_REPEAT_SOURCE },
		{ "\n# fields: v\na\n", 0, UI_REPEAT_SOURCE },
		/* A header without a name, a name that is no name, and one twice */
		{ "# fields:\na\n", 0, UI_REPEAT_SOURCE },
		{ "# fields:   \na\n", 0, UI_REPEAT_SOURCE },
		{ "# fields:v\na\n", 0, UI_REPEAT_SOURCE },
		{ "# fields: 1v\na\n", 0, UI_REPEAT_SOURCE },
		{ "# fields: v-w\na\n", 0, UI_REPEAT_SOURCE },
		{ "# fields: v\tw\na\tb\n", 0, UI_REPEAT_SOURCE },
		{ "# fields: v w v\na\tb\tc\n", 0, UI_REPEAT_SOURCE },
		/* An item with a value too few or too many, and a blank line */
		{ "# fields: v w\na\n", 0, UI_REPEAT_SOURCE },
		{ "# fields: v\na\tb\n", 0, UI_REPEAT_SOURCE },
		{ "# fields: v\na\n\nb\n", 0, UI_REPEAT_SOURCE },
		{ "# fields: v\na\n\n", 0, UI_REPEAT_SOURCE },
		{ "# fields: v\na\n\r\n", 0, UI_REPEAT_SOURCE },
		/* Not UTF-8, or with a NUL */
		{ "# fields: v\n\xff\n", 0, UI_REPEAT_SOURCE },
		{ "# fields: v\n\xc0\xaf\n", 0, UI_REPEAT_SOURCE },
		{ "# fields: v\n\xed\xa0\x80\n", 0, UI_REPEAT_SOURCE },
		{ "# fields: v\n\xf4\x90\x80\x80\n", 0, UI_REPEAT_SOURCE },
		{ "# fields: v\n\xe4\xb8\n", 0, UI_REPEAT_SOURCE },
		{ "# fields: v\na\0b\n", 16, UI_REPEAT_SOURCE },
	};
	/* The child, from line 5, and the line at fault */
	static const struct {
		const char *child;
		enum ui_error error;
		uint32_t line;
	} children[] = {
		/* A field the source does not name: a reference, as a Number unknown to the page */
		{ "<Label text='{item.nope}'/>", UI_REFERENCE, 5 },
		{ "<Row>\n<Label text='{item.v}' data='{item.w}' onTap='t'/></Row>", UI_REFERENCE,
		  6 },
		{ "<Label text='{item.v'/>", UI_REFERENCE, 5 },
		{ "<Label text='{item.}'/>", UI_REFERENCE, 5 },
		{ "<Label text='{item.V}'/>", UI_REFERENCE, 5 },
		/* A copy's value as the reader checks it */
		{ "<Label x='{item.v}'/>", UI_RANGE, 5 },
		{ "<Row>\n<Label style='{item.v}'/></Row>", UI_REFERENCE, 6 },
		/* The same id in every copy */
		{ "<Label id='same' text='{item.v}'/>", UI_DUPLICATE, 5 },
	};
	static char text[1024];
	size_t i;

	CHECK_STR(ui_message(UI_REPEAT_SOURCE), "invalid Repeat source");
	for (i = 0; i < ARRAY_SIZE(sources); i++)
		expand_rejects(REPEAT("<Label text='{item.v}'/>"), sources[i].source,
			       sources[i].len, sources[i].error, 4);
	/* A source the worker has not lent: as unknown as a resource the page does not have */
	expand_rejects(REPEAT("<Label text='{item.v}'/>"), NULL, 0, UI_REFERENCE, 4);
	for (i = 0; i < ARRAY_SIZE(children); i++) {
		snprintf(text, sizeof(text), REPEAT("%s"), children[i].child);
		expand_rejects(text, "# fields: v\nwide\nwide\n", 0, children[i].error,
			       children[i].line);
	}
	/* A reference to no field fails without an item too */
	expand_rejects(REPEAT("<Label text='{item.nope}'/>"), "# fields: v\n", 0, UI_REFERENCE, 5);
	/* An id of each item's own is no duplicate, unless two items have the same */
	expand_admits(REPEAT("<Label id='l_{item.v}'/>"), "# fields: v\na\nb\n", 0, UI_LABEL, 2);
	expand_rejects(REPEAT("<Label id='l_{item.v}'/>"), "# fields: v\na\na\n", 0, UI_DUPLICATE,
		       5);
	expand_admits(REPEAT("<Label id='same'/>"), "# fields: v\na\n", 0, UI_LABEL, 1);
}

/* Where a Repeat may be, its one child and its attributes, as the reader has them: each at the
 * line of the element at fault */
static void repeat_grammar(void)
{
	static const struct {
		const char *xml;
		enum ui_error error;
		uint32_t line;
	} pages[] = {
		/* No Repeat in a Repeat, whether its child or below it */
		{ "<Page version='2'>\n<List>\n<Repeat source='" SOURCE "'>\n"
		  "<Repeat source='" SOURCE "'>\n<Label/>\n</Repeat></Repeat></List></Page>",
		  UI_ELEMENT, 4 },
		{ "<Page version='2'>\n<List>\n<Repeat source='" SOURCE "'>\n<Stack>\n"
		  "<Repeat source='" SOURCE
		  "'>\n<Label/>\n</Repeat></Stack></Repeat></List></Page>",
		  UI_ELEMENT, 5 },
		/* One child: not two, not none, and an element */
		{ "<Page version='2'>\n<List>\n<Repeat source='" SOURCE "'>\n<Label/>\n<Label/>\n"
		  "</Repeat></List></Page>",
		  UI_ELEMENT, 5 },
		{ "<Page version='2'>\n<List>\n<Repeat source='" SOURCE "'>\n</Repeat>\n"
		  "</List></Page>",
		  UI_ELEMENT, 3 },
		{ "<Page version='2'>\n<List>\n<Repeat source='" SOURCE "'/>\n</List></Page>",
		  UI_ELEMENT, 3 },
		{ "<Page version='2'>\n<Resources><Style id='s'/></Resources>\n<List>\n"
		  "<Repeat source='" SOURCE "'>\n<When bind='a.b' equals='1' style='s'/>\n"
		  "</Repeat></List></Page>",
		  UI_ELEMENT, 5 },
		/* Where an element may be, and not the page itself */
		{ "<Page version='2'>\n<Label>\n<Repeat source='" SOURCE "'><Label/></Repeat>\n"
		  "</Label></Page>",
		  UI_ELEMENT, 3 },
		{ "<Page version='2'>\n<Resources>\n<Repeat source='" SOURCE "'><Label/></Repeat>\n"
		  "</Resources></Page>",
		  UI_ELEMENT, 3 },
		{ "<Page version='2' as='Repeat' source='" SOURCE "'>\n<Label/>\n</Page>",
		  UI_ELEMENT, 1 },
		/* source alone, and a file under a resource root on S: */
		{ "<Page version='2'>\n<List>\n<Repeat>\n<Label/></Repeat></List></Page>",
		  UI_ATTRIBUTE, 3 },
		{ "<Page version='2'>\n<List>\n<Repeat id='r' source='" SOURCE "'>\n<Label/>"
		  "</Repeat></List></Page>",
		  UI_ATTRIBUTE, 3 },
		{ "<Page version='2'>\n<List>\n<Repeat style='s' source='" SOURCE "'>\n<Label/>"
		  "</Repeat></List></Page>",
		  UI_ATTRIBUTE, 3 },
		{ "<Page version='2'>\n<List>\n<Repeat source='test/items.txt'>\n<Label/>"
		  "</Repeat></List></Page>",
		  UI_RANGE, 3 },
		{ "<Page version='2'>\n<List>\n<Repeat source='S:nowhere/items.txt'>\n<Label/>"
		  "</Repeat></List></Page>",
		  UI_RANGE, 3 },
		{ "<Page version='2'>\n<List>\n<Repeat source='S:lang/../x.txt'>\n<Label/>"
		  "</Repeat></List></Page>",
		  UI_RANGE, 3 },
		{ "<Page version='2'>\n<List>\n<Repeat source='S:/lang/x.txt'>\n<Label/>"
		  "</Repeat></List></Page>",
		  UI_RANGE, 3 },
		{ "<Page version='2'>\n<List>\n<Repeat source=''>\n<Label/></Repeat></List></Page>",
		  UI_RANGE, 3 },
		/* A source is no attribute of anything else */
		{ "<Page version='2'>\n<List source='" SOURCE "'>\n</List></Page>", UI_ATTRIBUTE,
		  2 },
		/* The child takes the attributes of its kind, whatever its values refer to */
		{ REPEAT("<Label src='{item.v}'/>"), UI_ATTRIBUTE, 5 },
		{ REPEAT("<Label bogus='{item.v}'/>"), UI_ATTRIBUTE, 5 },
		/* and a value that refers to no item is checked as it is read */
		{ REPEAT("<Label x='wide' text='{item.v}'/>"), UI_RANGE, 5 },
		{ REPEAT("<Label style='none' text='{item.v}'/>"), UI_REFERENCE, 5 },
	};

	for (size_t i = 0; i < ARRAY_SIZE(pages); i++)
		reject_at(pages[i].xml, pages[i].error, pages[i].line);
	/* As read, before any expansion: the child once, and the Repeat */
	admit(REPEAT("<Row data='{item.code}' onTap='t'>\n<Label text='{item.name}'/></Row>"));
}

/* Every limit, at it and one over: 64 items, 4,096 bytes of source, 256 elements once
 * expanded, 2,048 bytes of a value once substituted and the plan's 65,536 bytes; each over at
 * the Repeat's line but the value's, at its element's */
static void repeat_limits(void)
{
	static char source[UI_REPEAT_BYTES + 2], xml[4096];
	size_t n;

	/* Items */
	for (unsigned count = UI_REPEAT_ITEMS; count <= UI_REPEAT_ITEMS + 1; count++) {
		n = snprintf(source, sizeof(source), "# fields: v\n");
		for (unsigned i = 0; i < count; i++)
			n += snprintf(source + n, sizeof(source) - n, "%u\n", i);
		if (count == UI_REPEAT_ITEMS)
			expand_admits(REPEAT("<Label text='{item.v}'/>"), source, 0, UI_LABEL,
				      count);
		else
			expand_rejects(REPEAT("<Label text='{item.v}'/>"), source, 0, UI_LIMIT, 4);
	}
	/* Bytes: a header of 12 and four items of 1,020 and their ends of line make 4,096 */
	for (unsigned extra = 0; extra < 2; extra++) {
		n = snprintf(source, sizeof(source), "# fields: v\n");
		for (unsigned i = 0; i < 4; i++) {
			memset(source + n, 'a', 1020 + (i ? 0 : extra));
			n += 1020 + (i ? 0 : extra);
			source[n++] = '\n';
		}
		source[n] = '\0';
		CHECK_EQ(n, UI_REPEAT_BYTES + extra);
		if (!extra)
			expand_admits(REPEAT("<Label text='{item.v}'/>"), source, 0, UI_LABEL, 4);
		else
			expand_rejects(REPEAT("<Label text='{item.v}'/>"), source, 0, UI_LIMIT, 4);
	}
	/* Elements: the page and its List, fillers, and 64 copies of a Row and its Label, the
	 * Repeat and its child gone: 256 with 126 fillers, and 257 with 127 */
	n = snprintf(source, sizeof(source), "# fields: v\n");
	for (unsigned i = 0; i < UI_REPEAT_ITEMS; i++)
		n += snprintf(source + n, sizeof(source) - n, "%u\n", i);
	for (unsigned fillers = 126; fillers <= 127; fillers++) {
		n = snprintf(xml, sizeof(xml), "<Page version='2'>\n<List>");
		for (unsigned i = 0; i < fillers; i++)
			n += snprintf(xml + n, sizeof(xml) - n, "<Spacer/>");
		snprintf(xml + n, sizeof(xml) - n,
			 "\n<Repeat source='" SOURCE "'><Row><Label text='{item.v}'/></Row>"
			 "</Repeat></List></Page>");
		if (fillers == 126)
			expand_admits(xml, source, 0, UI_LABEL, UI_REPEAT_ITEMS);
		else
			expand_rejects(xml, source, 0, UI_LIMIT, 3);
	}
	/* A value of 2,048 bytes once substituted, then one of 2,049, at the Label's line */
	for (unsigned extra = 0; extra < 2; extra++) {
		n = snprintf(source, sizeof(source), "# fields: v\n");
		memset(source + n, 'a', UI_TEXT - 1 + extra);
		n += UI_TEXT - 1 + extra;
		snprintf(source + n, sizeof(source) - n, "\n");
		if (!extra)
			expand_admits(REPEAT("<Label text='x{item.v}'/>"), source, 0, UI_LABEL, 1);
		else
			expand_rejects(REPEAT("<Label text='x{item.v}'/>"), source, 0, UI_LIMIT, 5);
	}
	/* The plan's bytes: 64 copies of a Label with 1,100 bytes of text are more than 65,536 */
	n = snprintf(xml, sizeof(xml),
		     "<Page version='2'>\n<Resources><Style id='s'/>"
		     "</Resources>\n<List>\n<Repeat source='" SOURCE "'>\n<Label text='{item.v}");
	memset(xml + n, 'b', 1100);
	n += 1100;
	snprintf(xml + n, sizeof(xml) - n, "'/>\n</Repeat></List></Page>");
	n = snprintf(source, sizeof(source), "# fields: v\n");
	for (unsigned i = 0; i < UI_REPEAT_ITEMS; i++)
		n += snprintf(source + n, sizeof(source) - n, "%u\n", i);
	expand_rejects(xml, source, 0, UI_LIMIT, 4);
}

/* The copies are the page's crown targets: one default among them, at most eight in all; a
 * Repeat's child is no target until it is copied */
static void repeat_crown(void)
{
	static const char one[] =
		"<Page version='2'>\n<Stack>\n<Scroll crown='true'/>\n"
		"<Repeat source='" SOURCE "'>\n"
		"<Scroll crown='true' crownDefault='true'/>\n</Repeat></Stack></Page>";
	static char xml[1024];
	size_t n;

	expand_admits(one, "# fields: v\n", 0, UI_SCROLL, 1);
	expand_admits(one, "# fields: v\na\n", 0, UI_SCROLL, 2);
	expand_rejects(one, "# fields: v\na\nb\n", 0, UI_DUPLICATE, 5);
	/* Eight targets besides the child: admitted as read, and with no item, but not with one */
	n = snprintf(xml, sizeof(xml),
		     "<Page version='2'>\n<Stack>\n<Scroll crown='true' crownDefault='true'/>\n");
	for (unsigned i = 1; i < UI_CROWN_TARGETS; i++)
		n += snprintf(xml + n, sizeof(xml) - n, "<Scroll crown='true'/>\n");
	snprintf(xml + n, sizeof(xml) - n,
		 "<Repeat source='" SOURCE "'>\n<Scroll crown='true'/>\n</Repeat></Stack></Page>");
	admit(xml);
	expand_admits(xml, "# fields: v\n", 0, UI_SCROLL, UI_CROWN_TARGETS);
	expand_rejects(xml, "# fields: v\na\n", 0, UI_LIMIT, 4 + UI_CROWN_TARGETS);
}

static unsigned s_cancel_after;

static bool cancel_expansion(void *owner)
{
	unsigned *steps = owner;

	return ++*steps == s_cancel_after;
}

/* Each allocation of an expansion failing in turn, then a cancellation at each item: the
 * document fails whole, and goes without a leak; a valid retry then expands */
static void repeat_allocations(void)
{
	static const char xml[] = REPEAT("<Row data='{item.code}' onTap='t'>\n"
					 "<Label text='{item.name}'/></Row>");
	static const char source[] = "# fields: code name\nen\tEnglish\nzh\tChinese\nfr\tFrench\n";
	struct ui_document *doc;
	struct ui_diagnostic d;
	enum ui_error error;
	unsigned steps;
	bool success = false;

	s_lent = source;
	s_lent_len = 0;
	for (unsigned k = 1; k < 64 && !success; k++) {
		fail_at = 0;
		doc = ui_parse(xml, sizeof(xml) - 1, &memory, NULL, NULL, &d);
		CHECK(doc);
		if (!doc)
			break;
		calls = 0;
		fail_at = k;
		error = ui_expand(doc, &memory, lend, NULL, NULL, &d);
		fail_at = 0;
		if (!error) {
			CHECK_EQ(count_of(doc, UI_ROW), 3);
			CHECK_EQ(count_of(doc, UI_REPEAT), 0);
			success = true;
		} else {
			CHECK_EQ(error, UI_MEMORY);
			CHECK_EQ(d.line, 4);
		}
		ui_destroy(doc);
		CHECK_EQ(live, 0);
	}
	CHECK(success);
	for (s_cancel_after = 1; s_cancel_after <= 3; s_cancel_after++) {
		steps = 0;
		doc = ui_parse(xml, sizeof(xml) - 1, &memory, NULL, NULL, &d);
		CHECK(doc);
		if (!doc)
			break;
		CHECK_EQ(ui_expand(doc, &memory, lend, cancel_expansion, &steps, &d), UI_CANCELLED);
		CHECK_EQ(d.error, UI_CANCELLED);
		ui_destroy(doc);
		CHECK_EQ(live, 0);
	}
	expand_admits(xml, source, 0, UI_ROW, 3);
}

/* A Repeat's page through the resource worker: its source staged with it and its rows expanded
 * by READY; the reader's diagnostics of a source and a child at their lines, and a source the
 * system does not have unavailable at the Repeat's; nothing staged left once each is released,
 * and a valid page staged after the failures */
static void repeat_staged(void)
{
	static const char *const names[] = { "English", "\xe4\xb8\xad\xe6\x96\x87" };
	/* The reader's reason, or none for a file that cannot be staged */
	static const struct {
		const char *path;
		enum ui_error error;
		uint32_t line;
	} failed[] = {
		{ "S:test/xml/repeat_unknown.xml", UI_REFERENCE, 11 },
		{ "S:test/xml/repeat_many.xml", UI_LIMIT, 8 },
		{ "S:test/xml/repeat_missing.xml", UI_OK, 8 },
	};
	const char *path = "S:test/xml/repeat.xml";
	struct gui_preload_stats before, after;
	const struct ui_document *doc;
	struct staged_file *lease;
	unsigned rows = 0;
	uint32_t line;
	int owner;

	settle(&before);
	for (size_t i = 0; i < ARRAY_SIZE(failed); i++) {
		CHECK_EQ(ready(&owner, failed[i].path), GUI_LOAD_FAILED);
		CHECK_STR(gui_preload_error(&owner, &line),
			  failed[i].error ? ui_message(failed[i].error) : "resource unavailable");
		CHECK_EQ(line, failed[i].line);
		gui_preload_release(&owner);
	}
	CHECK_EQ(ready(&owner, path), GUI_READY);
	doc = stage_document(path + 2, resource_revision(), &lease);
	gui_preload_release(&owner);
	CHECK(doc);
	if (doc) {
		CHECK_EQ(count_of(doc, UI_REPEAT), 0);
		for (const struct ui_node *n = ui_first(doc); n; n = n->next) {
			if (n->kind != UI_ROW)
				continue;
			CHECK(rows < ARRAY_SIZE(names));
			if (rows < ARRAY_SIZE(names))
				CHECK_STR(ui_text(n->next, UI_CAPTION), names[rows]);
			rows++;
		}
		CHECK_EQ(rows, 2);
		stage_close(lease);
	}
	settle(&after);
	CHECK_EQ(after.used, before.used);
	CHECK_EQ(after.live, before.live);
}

/* equals, as the reader keeps it: an integer where it is one or names a Number, else text,
 * which only the subject the GUI binds can reject (test_repeat.c) */
static void when_equals(void)
{
	static const struct {
		const char *equals;
		uint8_t unit;
		int32_t number;
		const char *text;
	} admitted[] = {
		{ "23", UI_INTEGER, 23, "23" },
		{ "-7", UI_INTEGER, -7, "-7" },
		{ "#n", UI_INTEGER, 5, "5" },
		{ "on", UI_STRING, 0, "on" },
		{ "zh-Hans", UI_STRING, 0, "zh-Hans" },
		{ "", UI_STRING, 0, "" },
		{ "12abc", UI_STRING, 0, "12abc" },
		/* Beyond what a Number holds is no integer either */
		{ "40000", UI_STRING, 0, "40000" },
		{ "\xe4\xb8\xad\xe6\x96\x87", UI_STRING, 0, "\xe4\xb8\xad\xe6\x96\x87" },
	};
	static char xml[512];
	struct ui_document *doc;
	struct ui_diagnostic d;

	for (size_t i = 0; i < ARRAY_SIZE(admitted); i++) {
		const struct ui_node *n;
		const struct ui_field *f;

		snprintf(xml, sizeof(xml),
			 "<Page version='2'><Resources><Style id='s'/><Number id='n' value='5'/>"
			 "</Resources><Label><When bind='a.b' equals='%s' style='s'/>"
			 "</Label></Page>",
			 admitted[i].equals);
		doc = ui_parse(xml, strlen(xml), &memory, NULL, NULL, &d);
		CHECK(doc);
		if (!doc)
			continue;
		for (n = ui_first(doc); n && n->kind != UI_WHEN; n = n->next)
			;
		f = ui_field(n, UI_EQUALS);
		CHECK(f);
		if (f) {
			CHECK_EQ(f->unit, admitted[i].unit);
			CHECK_EQ(f->number, admitted[i].number);
			CHECK_STR(f->text, admitted[i].text);
		}
		ui_destroy(doc);
		CHECK_EQ(live, 0);
	}
	/* A When hides its element or styles it: one of them, and never the page itself */
	{
		static const char hides[] =
			"<Page version='2'><Label><When bind='a.b' equals='1' hidden='true'/>"
			"</Label></Page>";

		doc = ui_parse(hides, strlen(hides), &memory, NULL, NULL, &d);
		CHECK(doc);
		ui_destroy(doc);
		CHECK_EQ(live, 0);
	}
	reject_at("<Page version='2'><Resources><Style id='s'/></Resources>\n<Label>\n"
		  "<When bind='a.b' equals='1' style='s' hidden='true'/></Label></Page>",
		  UI_CONFLICT, 3);
	reject_at("<Page version='2'><Label>\n<When bind='a.b' equals='1' hidden='false'/>"
		  "</Label></Page>",
		  UI_ATTRIBUTE, 2);
	reject_at("<Page version='2'><Label>\n<When bind='a.b' equals='1' hidden='yes'/>"
		  "</Label></Page>",
		  UI_RANGE, 2);
	reject_at("<Page version='2'><Label>\n<When equals='1' hidden='true'/></Label></Page>",
		  UI_ATTRIBUTE, 2);
	reject_at("<Page version='2'>\n<When bind='a.b' equals='1' hidden='true'/></Page>",
		  UI_CONFLICT, 2);
	reject_at("<Page version='2'>\n<Label hidden='true'/></Page>", UI_ATTRIBUTE, 2);
	/* '#' names a Number still: one the page does not have, or a Color, is no value */
	reject_at("<Page version='2'><Resources><Style id='s'/></Resources>\n<Label>\n"
		  "<When bind='a.b' equals='#missing' style='s'/></Label></Page>",
		  UI_REFERENCE, 3);
	reject_at("<Page version='2'><Resources><Style id='s'/><Color id='c' value='0x000000'/>"
		  "</Resources>\n<Label>\n<When bind='a.b' equals='#c' style='s'/></Label></Page>",
		  UI_RANGE, 3);
}

#define INST(f)	      "S:fonts/instrument-sans/InstrumentSans-" f ".ttf"
#define NOTO(w)	      "S:fonts/noto-sans-sc/NotoSansSC-w" w "-gb2312.ttf"
#define ICON	      "S:fonts/material-symbols/MaterialSymbolsRounded-janus.ttf"
#define OWN(f)	      "S:faces/fontface/fonts/instrument-sans/InstrumentSans-" f ".ttf"
#define V2_FONTS      "S:test/xml/v2_fonts.xml"
#define V2_DEFAULT    "S:test/xml/v2_default.xml"
#define V2_KINDS      "S:test/xml/v2_kinds.xml"
#define V2_ROOT_STYLE "S:test/xml/v2_root_style.xml"
#define V2_ROOT_FONT  "S:test/xml/v2_root_font.xml"
#define V2_TEXT	      "S:test/xml/v2_text.xml"
#define V2_FACE	      "S:faces/fontface/face.xml"
#define USER_DIR      "/user/fonts/instrument-sans"

FS_FSTAB_DECLARE_ENTRY(DT_NODELABEL(user_fs));

static void check_list(const struct stage_font_list *l, enum stage_font_kind kind, const char *name,
		       unsigned size, const char *const paths[], unsigned count)
{
	CHECK_EQ(l->kind, kind);
	CHECK(l->name && name ? !strcmp(l->name, name) : l->name == name);
	CHECK_EQ(l->count, count);
	for (unsigned i = 0; i < count && i < l->count; i++)
		CHECK(l->faces[i].path && !strcmp(l->faces[i].path, paths[i]));
	for (unsigned i = 0; i < l->count; i++)
		CHECK_EQ(l->faces[i].size, size);
}

/* Stage path in the current language and hand out its font lists through a lease the caller
 * closes. NULL, with nothing staged, when the request fails. */
static const struct stage_font_list *font_lists(const char *path, int *owner, unsigned *count,
						struct staged_file **lease)
{
	*lease = NULL;
	*count = 0;
	if (ready(owner, path) != GUI_READY)
		return NULL;
	CHECK(stage_document(path + 2, resource_revision(), lease));
	gui_preload_release(owner);
	if (!*lease)
		return NULL;
	return stage_fonts(*lease, count);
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
	resource_changed();
	return n == (ssize_t)strlen(text);
}

/* Copy a file of the system image to /user, a chunk at a time */
static bool copy_sys_file(const char *from, const char *to)
{
	static uint8_t chunk[1024];
	struct fs_file_t src, dst;
	ssize_t n;
	bool ok;

	fs_file_t_init(&src);
	fs_file_t_init(&dst);
	if (fs_open(&src, from, FS_O_READ) != 0)
		return false;
	ok = fs_open(&dst, to, FS_O_CREATE | FS_O_WRITE | FS_O_TRUNC) == 0;
	while (ok && (n = fs_read(&src, chunk, sizeof(chunk))) > 0)
		ok = fs_write(&dst, chunk, n) == n;
	fs_close(&src);
	fs_close(&dst);
	resource_changed();
	return ok && n == 0;
}

/*
 * The worker resolves what a version 2 page names, in its language: each Font and each distinct
 * text style once, in document order, the root's own text style first, and the default style for
 * a root that names none. The lists stay with the request for as long as a lease does, in both
 * languages. The GUI builds these pages from the lists (test_page_v2.c): here a plan takes
 * the request over, and gives the lists back with its lease.
 */
static void version2_fonts(void)
{
	static const char *const body[] = { INST("w400"), NOTO("400") };
	static const char *const body_zh[] = { NOTO("400"), INST("w400") };
	static const char *const latin600[] = { INST("w600"), NOTO("600") };
	static const char *const latin600_zh[] = { NOTO("600"), INST("w600") };
	static const char *const headline[] = { INST("w550"), NOTO("500") };
	static const char *const headline_zh[] = { NOTO("500"), INST("w550") };
	static const char *const numeral[] = { INST("w600-tnum"), INST("w600"), NOTO("600") };
	static const char *const numeral_zh[] = { INST("w600-tnum"), NOTO("600"), INST("w600") };
	static const char *const tabular[] = { INST("w400-tnum"), INST("w400"), NOTO("400") };
	static const char *const icon[] = { ICON };
	static const char *const own[] = { OWN("w550"), NOTO("400") };
	struct gui_preload_stats before, after, hits;
	struct staged_file *lease = NULL;
	const struct stage_font_list *lists;
	char language[8], head[8];
	unsigned count;
	uint32_t line;
	int owner, face;

	snprintf(language, sizeof(language), "%s", text_language());
	settle(&before);
	text_set_language("en");

	lists = font_lists(V2_FONTS, &owner, &count, &lease);
	CHECK(lists);
	CHECK_EQ(count, 9);
	if (lists && count == 9) {
		/* the root's text style */
		check_list(&lists[0], STAGE_FONT_LIST_STYLE, "body", 24, body, 2);
		/* a size of its own overrides the style's */
		check_list(&lists[1], STAGE_FONT_LIST_FONT, "hero", 84, numeral, 3);
		check_list(&lists[2], STAGE_FONT_LIST_FONT, "clock", 26, numeral, 3);
		/* a family, with its weight through a Number */
		check_list(&lists[3], STAGE_FONT_LIST_FONT, "brand", 136, latin600, 2);
		/* a family with tabular figures */
		check_list(&lists[4], STAGE_FONT_LIST_FONT, "tabular", 30, tabular, 3);
		/* an icon family stands alone */
		check_list(&lists[5], STAGE_FONT_LIST_FONT, "icon", 40, icon, 1);
		/* an element's text style, twice named but resolved once */
		check_list(&lists[6], STAGE_FONT_LIST_STYLE, "title", 30, latin600, 2);
		check_list(&lists[7], STAGE_FONT_LIST_STYLE, "headline", 28, headline, 2);
		/* a Picker's caption's; its options' is the headline above */
		check_list(&lists[8], STAGE_FONT_LIST_STYLE, "footnote", 19, body, 2);
	}
	/* A hit says the plan found the request ready and registered it, lists and all; dropped,
	 * it closes the lease */
	gui_preload_stats(&hits);
	CHECK_EQ(loader_component("t_v2_fonts", V2_FONTS), 0);
	CHECK(plan_find("t_v2_fonts"));
	loader_component_drop("t_v2_fonts");
	gui_preload_stats(&after);
	CHECK_EQ(after.hits, hits.hits + 1);
	if (lease) {
		CHECK(lists && !strcmp(lists[0].faces[0].path, INST("w400")));
		CHECK_EQ(stage_read(lease, 0, head, sizeof(head)), sizeof(head));
		CHECK(!memcmp(head, "<!--", 4));
	}
	stage_close(lease);
	CHECK_EQ(ready(&owner, "S:test/xml/sample.xml"), GUI_READY);
	CHECK_EQ(loader_component("t_sample", "S:test/xml/sample.xml"), 0);
	loader_component_drop("t_sample");
	gui_preload_release(&owner);

	text_set_language("zh");
	lists = font_lists(V2_FONTS, &owner, &count, &lease);
	CHECK(lists);
	CHECK_EQ(count, 9);
	if (lists && count == 9) {
		check_list(&lists[0], STAGE_FONT_LIST_STYLE, "body", 24, body_zh, 2);
		check_list(&lists[1], STAGE_FONT_LIST_FONT, "hero", 84, numeral_zh, 3);
		check_list(&lists[2], STAGE_FONT_LIST_FONT, "clock", 26, numeral_zh, 3);
		/* a family's own files come first in either language */
		check_list(&lists[3], STAGE_FONT_LIST_FONT, "brand", 136, latin600, 2);
		check_list(&lists[4], STAGE_FONT_LIST_FONT, "tabular", 30, tabular, 3);
		check_list(&lists[5], STAGE_FONT_LIST_FONT, "icon", 40, icon, 1);
		check_list(&lists[6], STAGE_FONT_LIST_STYLE, "title", 30, latin600_zh, 2);
		check_list(&lists[7], STAGE_FONT_LIST_STYLE, "headline", 28, headline_zh, 2);
		check_list(&lists[8], STAGE_FONT_LIST_STYLE, "footnote", 19, body_zh, 2);
	}
	stage_close(lease);

	/* A face's page takes the family from the face's directory, which replaces the system's
	 * whole: its one file, of another weight, is the nearest to the style's */
	text_set_language("en");
	lists = font_lists(V2_FACE, &face, &count, &lease);
	CHECK(lists);
	CHECK_EQ(count, 1);
	if (lists && count == 1)
		check_list(&lists[0], STAGE_FONT_LIST_STYLE, "caption", 16, own, 2);
	stage_close(lease);

	/* A root naming neither a text style nor a font gives its text the default style */
	lists = font_lists(V2_DEFAULT, &owner, &count, &lease);
	CHECK(lists);
	CHECK_EQ(count, 1);
	if (lists && count == 1)
		check_list(&lists[0], STAGE_FONT_LIST_STYLE, "body", 24, body, 2);
	stage_close(lease);

	/* What the catalog cannot resolve fails the request at the declaration */
	CHECK_EQ(ready(&owner, "S:test/xml/v2_bad_style.xml"), GUI_LOAD_FAILED);
	CHECK_STR(gui_preload_error(&owner, &line), fonts_message(FONTS_STYLE));
	CHECK_EQ(line, 8);
	gui_preload_release(&owner);
	CHECK_EQ(ready(&owner, "S:test/xml/v2_bad_family.xml"), GUI_LOAD_FAILED);
	CHECK_STR(gui_preload_error(&owner, &line), fonts_message(FONTS_FAMILY));
	CHECK_EQ(line, 9);
	gui_preload_release(&owner);

	text_set_language(language);
	settle(&after);
	CHECK_EQ(after.used, before.used);
	CHECK_EQ(after.live, before.live);
}

/*
 * A Font and a text style are lists of two kinds, even under one name: the Font by its id,
 * the style by the style's name, each with its own files and size. A Font named body is a
 * font, so a root that names neither a text style nor a font still takes the default style
 * body, and each list says which it is.
 */
static void version2_kinds(void)
{
	static const char *const w400[] = { INST("w400"), NOTO("400") };
	static const char *const w600[] = { INST("w600"), NOTO("600") };
	struct gui_preload_stats before, after;
	struct staged_file *lease = NULL;
	const struct stage_font_list *lists;
	char language[8];
	unsigned count;
	int owner;

	snprintf(language, sizeof(language), "%s", text_language());
	settle(&before);
	text_set_language("en");

	lists = font_lists(V2_KINDS, &owner, &count, &lease);
	CHECK(lists);
	CHECK_EQ(count, 4);
	if (lists && count == 4) {
		/* the Fonts, in document order, by id */
		check_list(&lists[0], STAGE_FONT_LIST_FONT, "title", 20, w400, 2);
		check_list(&lists[1], STAGE_FONT_LIST_FONT, "body", 16, w400, 2);
		/* the Label's text style, under the first Font's name */
		check_list(&lists[2], STAGE_FONT_LIST_STYLE, "title", 30, w600, 2);
		/* the default, which the Font named body does not supply */
		check_list(&lists[3], STAGE_FONT_LIST_STYLE, "body", 24, w400, 2);
	}
	stage_close(lease);

	text_set_language(language);
	settle(&after);
	CHECK_EQ(after.used, before.used);
	CHECK_EQ(after.live, before.live);
}

/*
 * The default style body comes only where the root names neither a text style nor a font: a
 * root with a text style gives the page that list and no body, and a root with one of the
 * built-in fonts resolves no list at all, yet is READY with its document.
 */
static void version2_no_default(void)
{
	static const char *const latin600[] = { INST("w600"), NOTO("600") };
	struct gui_preload_stats before, after;
	struct staged_file *lease = NULL;
	const struct stage_font_list *lists;
	char language[8];
	unsigned count;
	int owner;

	snprintf(language, sizeof(language), "%s", text_language());
	settle(&before);
	text_set_language("en");

	lists = font_lists(V2_ROOT_STYLE, &owner, &count, &lease);
	CHECK(lists);
	CHECK_EQ(count, 1);
	if (lists && count == 1)
		check_list(&lists[0], STAGE_FONT_LIST_STYLE, "title", 30, latin600, 2);
	stage_close(lease);

	/* No list is not a failure: the request is READY and its document can be leased */
	CHECK_EQ(ready(&owner, V2_ROOT_FONT), GUI_READY);
	CHECK(stage_document(V2_ROOT_FONT + 2, resource_revision(), &lease));
	gui_preload_release(&owner);
	count = 1;
	lists = lease ? stage_fonts(lease, &count) : NULL;
	CHECK(!lists);
	CHECK_EQ(count, 0);
	if (lease)
		stage_close(lease);

	text_set_language(language);
	settle(&after);
	CHECK_EQ(after.used, before.used);
	CHECK_EQ(after.live, before.live);
}

/*
 * The worker stages the text of a version 2 page into the streamed fonts of its lists: at
 * READY, before the GUI draws or collects anything, every code point of a page literal answers
 * stage_glyph() with GUI_READY, which queues no read, through a file of its list. The
 * Instrument Sans file is staged whole, so any code point answers there; the CJK literal and
 * caption, which only the Noto Sans SC file has, are the proof, and a code point the page does
 * not name still asks for its read.
 */
static void version2_text(void)
{
	static const uint32_t latin[] = { 'B', 'P', 'M' };
	static const uint32_t han[] = { 0x5fc3, 0x7387, 0x9f99 };
	static const char *const body[] = { INST("w400"), NOTO("400") };
	struct gui_preload_stats before, after, probe;
	struct staged_file *lease = NULL, *sans = NULL, *noto = NULL;
	const struct stage_font_list *lists;
	char language[8];
	off_t length;
	unsigned count;
	int owner;

	snprintf(language, sizeof(language), "%s", text_language());
	settle(&before);
	text_set_language("en");
	/* READY publishes the request: from here its outlines are in the files' fixed sets */
	CHECK_EQ(ready(&owner, V2_TEXT), GUI_READY);
	CHECK(stage_document(V2_TEXT + 2, resource_revision(), &lease));
	gui_preload_release(&owner);
	lists = lease ? stage_fonts(lease, &count) : NULL;
	CHECK(lists);
	CHECK_EQ(count, 1);
	if (lists && count == 1) {
		check_list(&lists[0], STAGE_FONT_LIST_STYLE, "body", 24, body, 2);
		/* The list's paths are the catalog's, with the S: a lease does not take */
		sans = stage_open_entry(lists[0].faces[0].path + 2, resource_revision(), &length);
		noto = stage_open_entry(lists[0].faces[1].path + 2, resource_revision(), &length);
		CHECK(sans && noto);
	}
	if (sans && noto) {
		for (unsigned i = 0; i < ARRAY_SIZE(latin); i++)
			CHECK_EQ(stage_glyph(sans, latin[i]), GUI_READY);
		for (unsigned i = 0; i < ARRAY_SIZE(han); i++)
			CHECK_EQ(stage_glyph(noto, han[i]), GUI_READY);
		/* A code point the page does not name is not staged: its read is queued and adopted
		 * by the frames, after which it answers ready */
		gui_preload_stats(&probe);
		CHECK_EQ(stage_glyph(noto, 0x95f1), GUI_LOADING);
		for (unsigned i = 0; i < 500; i++) {
			stage_collect();
			gui_preload_stats(&after);
			if (after.glyph_reads != probe.glyph_reads)
				break;
			osal_sleep_ms(2);
		}
		CHECK(after.glyph_reads != probe.glyph_reads);
		CHECK_EQ(stage_glyph(noto, 0x95f1), GUI_READY);
	}
	if (sans)
		stage_close(sans);
	if (noto)
		stage_close(noto);
	if (lease)
		stage_close(lease);
	text_set_language(language);
	settle(&after);
	CHECK_EQ(after.used, before.used);
	CHECK_EQ(after.live, before.live);
}

/*
 * A family on /user replaces the system's as a whole, so each of its files must be on /user
 * too: one the system image has does not do, missing on /user or there but not to be opened.
 * With its file in place the page resolves to it, and a stack on /user is read like any other
 * text of the catalog.
 */
static void version2_user(void)
{
	static const char *const own[] = { INST("w550"), NOTO("400") };
	static const char family[] = "family = Instrument Sans\n"
				     "file.0 = InstrumentSans-w550.ttf\n"
				     "file.0.weight = 400\n"
				     "file.0.tnum = false\n"
				     "file.0.scripts = Latn\n"
				     "file.0.unitsPerEm = 1000\n"
				     "file.0.ascent = 970\n"
				     "file.0.descent = -250\n"
				     "file.0.lineGap = 0\n";
	struct fs_mount_t *mp = &FS_FSTAB_ENTRY(DT_NODELABEL(user_fs));
	struct gui_preload_stats before, after;
	const struct flash_area *fa;
	struct staged_file *lease = NULL;
	const struct stage_font_list *lists;
	const char *error;
	char language[8];
	unsigned count;
	uint32_t line;
	int owner, rc;

	snprintf(language, sizeof(language), "%s", text_language());
	settle(&before);
	text_set_language("en");
	if (flash_area_open(PARTITION_ID(user_partition), &fa) != 0) {
		CHECK(false);
		goto restore;
	}
	rc = flash_area_erase(fa, 0, fa->fa_size);
	flash_area_close(fa);
	CHECK_EQ(rc, 0);
	CHECK_EQ(fs_mount(mp), 0);
	CHECK_EQ(fs_mkdir("/user/fonts"), 0);
	CHECK_EQ(fs_mkdir(USER_DIR), 0);
	CHECK(write_user_file(USER_DIR "/family.txt", family));

	CHECK_EQ(ready(&owner, V2_DEFAULT), GUI_LOAD_FAILED);
	CHECK_STR(gui_preload_error(&owner, &line), fonts_message(FONTS_MISSING));
	CHECK_EQ(line, 8);
	gui_preload_release(&owner);

	/* A directory at the member's path is a file /user has but cannot open: the request fails
	 * as for a missing one, and the system's file of that name does not stand in for it */
	CHECK_EQ(fs_mkdir(USER_DIR "/InstrumentSans-w550.ttf"), 0);
	CHECK_EQ(ready(&owner, V2_DEFAULT), GUI_LOAD_FAILED);
	error = gui_preload_error(&owner, &line);
	CHECK(error);
	if (error)
		CHECK_STR(error, fonts_message(FONTS_MISSING));
	CHECK_EQ(line, 8);
	gui_preload_release(&owner);
	CHECK_EQ(fs_unlink(USER_DIR "/InstrumentSans-w550.ttf"), 0);

	CHECK(copy_sys_file("/sys/fonts/instrument-sans/InstrumentSans-w550.ttf",
			    USER_DIR "/InstrumentSans-w550.ttf"));
	lists = font_lists(V2_DEFAULT, &owner, &count, &lease);
	CHECK(lists);
	CHECK_EQ(count, 1);
	if (lists && count == 1)
		check_list(&lists[0], STAGE_FONT_LIST_STYLE, "body", 24, own, 2);
	/* the system's type scale sets no line height or letter spacing */
	CHECK(lists && !lists[0].line_height && !lists[0].letter_spacing);
	stage_close(lease);

	/* /user/fonts/styles.txt replaces the type scale as a whole: its line height and letter
	 * spacing come with the list, and a style it lacks is unknown */
	CHECK(write_user_file("/user/fonts/styles.txt", "body.weight = 400\n"
							"body.size = 20\n"
							"body.lineHeight = 30\n"
							"body.letterSpacing = 2\n"
							"body.tnum = true\n"));
	lists = font_lists(V2_DEFAULT, &owner, &count, &lease);
	CHECK(lists);
	CHECK_EQ(count, 1);
	if (lists && count == 1) {
		check_list(&lists[0], STAGE_FONT_LIST_STYLE, "body", 20, own, 2);
		CHECK_EQ(lists[0].line_height, 30);
		CHECK_EQ(lists[0].letter_spacing, 2);
	}
	stage_close(lease);
	CHECK_EQ(ready(&owner, V2_FONTS), GUI_LOAD_FAILED);
	CHECK_STR(gui_preload_error(&owner, &line), fonts_message(FONTS_STYLE));
	CHECK_EQ(line, 12);
	gui_preload_release(&owner);
	CHECK_EQ(fs_unlink("/user/fonts/styles.txt"), 0);
	resource_changed();

	CHECK(write_user_file("/user/fonts/stack.txt", "default\n"));
	CHECK_EQ(ready(&owner, V2_DEFAULT), GUI_LOAD_FAILED);
	CHECK_STR(gui_preload_error(&owner, &line), fonts_message(FONTS_SYNTAX));
	CHECK_EQ(line, 0);
	gui_preload_release(&owner);

	CHECK_EQ(fs_unlink("/user/fonts/stack.txt"), 0);
	CHECK_EQ(fs_unlink(USER_DIR "/InstrumentSans-w550.ttf"), 0);
	CHECK_EQ(fs_unlink(USER_DIR "/family.txt"), 0);
	CHECK_EQ(fs_unlink(USER_DIR), 0);
	CHECK_EQ(fs_unlink("/user/fonts"), 0);
	CHECK_EQ(fs_unmount(mp), 0);
	resource_changed();
restore:
	text_set_language(language);
	settle(&after);
	CHECK_EQ(after.used, before.used);
	CHECK_EQ(after.live, before.live);
}

/* A page of the test's /sys under a resource root that only unreadable_override() stages */
#define USER_PAGE "apps/tuser/main.xml"

/*
 * A page /user has but cannot open, here a directory at its path, fails the request: the page of
 * the same path on /sys does not stand in for it, as only an absent override lets it. At the
 * same revision the owner's request stays failed. Once the directory is gone and the revision
 * changes, the same owner gets the page from /sys. /user is left unmounted and erased.
 */
static void unreadable_override(void)
{
	struct fs_mount_t *mp = &FS_FSTAB_ENTRY(DT_NODELABEL(user_fs));
	static char sys[512];
	struct gui_preload_stats before, after;
	const struct flash_area *fa;
	struct fs_file_t file;
	const char *data;
	size_t size = 0;
	ssize_t n;
	int owner, rc;

	settle(&before);
	/* The page as the system image has it */
	fs_file_t_init(&file);
	CHECK_EQ(fs_open(&file, "/sys/" USER_PAGE, FS_O_READ), 0);
	n = fs_read(&file, sys, sizeof(sys));
	fs_close(&file);
	CHECK(n > 0 && n < (ssize_t)sizeof(sys));
	if (flash_area_open(PARTITION_ID(user_partition), &fa) != 0) {
		CHECK(false);
		return;
	}
	rc = flash_area_erase(fa, 0, fa->fa_size);
	flash_area_close(fa);
	CHECK_EQ(rc, 0);
	CHECK_EQ(fs_mount(mp), 0);
	CHECK_EQ(fs_mkdir("/user/apps"), 0);
	CHECK_EQ(fs_mkdir("/user/apps/tuser"), 0);
	CHECK_EQ(fs_mkdir("/user/" USER_PAGE), 0);
	resource_changed();

	CHECK_EQ(ready(&owner, "S:" USER_PAGE), GUI_LOAD_FAILED);
	CHECK(gui_preload_error(&owner, NULL));
	CHECK(!gui_preload_data(&owner, &size));
	CHECK_EQ(gui_preload(&owner, "S:" USER_PAGE), GUI_LOAD_FAILED);

	/* The same owner, without a release: the new revision supersedes its request */
	CHECK_EQ(fs_unlink("/user/" USER_PAGE), 0);
	resource_changed();
	CHECK_EQ(ready(&owner, "S:" USER_PAGE), GUI_READY);
	CHECK(!gui_preload_error(&owner, NULL));
	data = gui_preload_data(&owner, &size);
	CHECK(data);
	CHECK_EQ(size, n);
	if (data && size == (size_t)n)
		CHECK(!memcmp(data, sys, size));
	gui_preload_release(&owner);

	CHECK_EQ(fs_unlink("/user/apps/tuser"), 0);
	CHECK_EQ(fs_unlink("/user/apps"), 0);
	CHECK_EQ(fs_unmount(mp), 0);
	if (flash_area_open(PARTITION_ID(user_partition), &fa) == 0) {
		CHECK_EQ(flash_area_erase(fa, 0, fa->fa_size), 0);
		flash_area_close(fa);
	} else {
		CHECK(false);
	}
	resource_changed();
	settle(&after);
	CHECK_EQ(after.used, before.used);
	CHECK_EQ(after.live, before.live);
}

void test_source(void)
{
	negative();
	page_close();
	scrollbar();
	allocations();
	staged();
	language();
	unreadable_override();
}

void test_source_repeat(void)
{
	repeat_expansion();
	repeat_rejected();
	repeat_grammar();
	repeat_limits();
	repeat_crown();
	repeat_allocations();
	repeat_staged();
	when_equals();
}

void test_source_v2(void)
{
	version2();
	version2_allocations();
}

void test_source_crown(void)
{
	crown_targets();
	crown_allocations();
}

void test_source_picker(void)
{
	picker_ranges();
	picker_looks();
	range_allocations();
}

void test_source_shapes(void)
{
	shapes();
}

void test_source_v2_fonts(void)
{
	version2_fonts();
}

void test_source_v2_kinds(void)
{
	version2_kinds();
}

void test_source_v2_no_default(void)
{
	version2_no_default();
}

void test_source_v2_text(void)
{
	version2_text();
}

void test_source_v2_user(void)
{
	version2_user();
}
