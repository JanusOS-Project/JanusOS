// SPDX-License-Identifier: GPL-3.0-only
/*
 * Copyright (c) 2026 Troy Mitchell <me@troy-y.org>
 *
 * wm tests: a system surface (docs/architecture/system-surfaces.md), the tests' own, in the
 * catalog main.c registers after the hello apps, so the launcher shows it in cell 7. Its
 * controller counts its enters and leaves, notes that its page is about to be built and the pages
 * it is told have closed, and enters or refuses as test_surface_answer says. It goes through
 * navigation as an application does, then through the launcher, a tap on its cell opening it, each
 * left with pages open over its root, and last through the app manager alone, which never reclaims
 * it. The actions its other pages publish on its topic tsurface/ui are for test_close.c and
 * test_notice.c.
 */
#include "harness.h"

#include "gui/gui.h"
#include "gui/honeycomb.h"
#include "launcher/model.h"
#include "runtime/app.h"
#include "wm/app_manager.h"
#include "wm/input.h"
#include "wm/launcher.h"
#include "wm/layer.h"
#include "wm/navigation.h"

#include <string.h>

int test_surface_enters, test_surface_leaves, test_surface_answer;
/* What the controller was told, for test_surface_told() */
static char s_told[64];

static void note(const char *call)
{
	size_t n = strlen(s_told);

	snprintf(s_told + n, sizeof(s_told) - n, "%s%s", n ? " " : "", call);
}

bool test_surface_told(const char *calls)
{
	bool same = strcmp(s_told, calls) == 0;

	if (!same)
		printf("  the surface was told \"%s\", \"%s\" expected\n", s_told, calls);
	s_told[0] = '\0';
	return same;
}

static void prepare(void)
{
	note("prepare");
}

static int enter(void)
{
	test_surface_enters++;
	return test_surface_answer;
}

static void leave(void)
{
	test_surface_leaves++;
	note("leave");
}

static void page_closed(const char *page)
{
	char call[16];

	snprintf(call, sizeof(call), "%s:%u", page, (unsigned int)pm_depth());
	note(call);
}

static const struct apps_system controller = {
	.prepare = prepare, .enter = enter, .leave = leave, .page_closed = page_closed
};

static const struct apps_page pages[] = {
	{ "root", TEST_SURFACE_ROOT },
	{ "under", TEST_SURFACE_UNDER },
	{ "detail", "S:system/tsurface/detail.xml" },
	{ "deeper", "S:system/tsurface/deeper.xml" },
};

RTM_APP_EVENTS_DEFINE(test_surface_ui, "tsurface");

/* Something only some watches have: test_registry.c publishes it */
static const struct dc_field there_fields[] = { DC_FIELD(struct test_there, kind, DC_U8) };
DC_STATE_DEFINE(test_surface_there, "tsurface/there", struct test_there, there_fields);
static const struct dc_topic *const topics[] = { &test_surface_there };

/* No icon: the launcher draws its letter tile */
const struct apps_desc test_surface_desc = {
	.name = "tsurface",
	.pages = pages,
	.npages = DC_ARRAY_SIZE(pages),
	.topics = topics,
	.ntopics = DC_ARRAY_SIZE(topics),
	.events = &test_surface_ui,
	.title = "Test surface",
	.system = &controller,
};

static const struct wm_input s_press = { .kind = WM_INPUT_CROWN_PRESS };

static bool on_top(const char *name)
{
	const struct layer *top = layer_top();

	return top && !strcmp(top->name, name);
}

/* Turns of the gui until the launcher stops moving and nothing is being launched */
static void settle(void)
{
	for (int i = 0; i < 400 && (launcher_animating() || nav_busy()); i++)
		run_for(5);
	run_for(100);
}

/* The surface's enters and leaves so far, against what is expected */
static void counted(int enters, int leaves, unsigned line)
{
	if (test_surface_enters != enters || test_surface_leaves != leaves) {
		printf("  FAIL %u: %d enters and %d leaves, %d and %d expected\n", line,
		       test_surface_enters, test_surface_leaves, enters, leaves);
		test_failures++;
	}
}

/* Through navigation, as an application's launch: a refused enter commits nothing, and the
 * transaction is cancelled by its owner; one that enters is left once */
static void through_navigation(const struct am_app *s, int enters, int leaves)
{
	const struct am_app *before = am_foreground();
	nav_token_t token;

	CHECK(on_top("root"));
	test_surface_answer = -1;
	token = nav_prepare(test_surface_desc.name);
	CHECK(token != 0);
	if (!token)
		return;
	/* Nothing to reserve: ready as soon as its page is, and not entered before the commit. But
	 * it has been told, once, that its page is about to be seen */
	CHECK(test_surface_told("prepare"));
	CHECK_EQ(nav_continue(token), 1);
	counted(enters, leaves, __LINE__);
	CHECK_EQ(nav_commit(token), -1);
	counted(++enters, leaves, __LINE__);
	CHECK(on_top("root"));
	CHECK(am_foreground() == before);
	CHECK_EQ(am_state(s), AM_REGISTERED);
	CHECK(nav_busy());
	nav_cancel(token);
	CHECK(!nav_busy());
	/* The cancelled token commits nothing, and asks the surface nothing */
	CHECK_EQ(nav_commit(token), -1);
	counted(enters, leaves, __LINE__);

	test_surface_answer = 0;
	token = nav_prepare(test_surface_desc.name);
	CHECK(token != 0);
	if (!token)
		return;
	CHECK_EQ(nav_commit(token), 0);
	CHECK(test_surface_told("prepare"));
	counted(++enters, leaves, __LINE__);
	CHECK(on_top("launched"));
	CHECK(am_foreground() == s);
	CHECK_EQ(am_state(s), AM_FOREGROUND);
	/* Left while a page over its root slides back: leaving ends that slide first, so the
	 * controller hears of the page before leave, and not again */
	test_open("tsurface", "open", 1);
	CHECK(test_surface_told(""));
	CHECK_EQ(pm_back(), 0);
	CHECK(test_surface_told(""));
	CHECK_EQ(nav_leave(token), 0);
	CHECK(test_surface_told("detail:0 leave"));
	counted(enters, ++leaves, __LINE__);
	CHECK(on_top("root"));
	CHECK(am_foreground() == before);
	CHECK_EQ(am_state(s), AM_REGISTERED);
}

/* Where cell 7 is in the launcher's grid as it is now */
static bool cell_7(struct honey_cell *cell)
{
	struct launcher_view view = launcher_viewport();
	lv_display_t *disp = lv_display_get_default();
	struct launcher_model model = { 0 };
	bool found;

	CHECK_EQ(view.zoom, HONEY_NORMAL_ZOOM);
	if (!launcher_model_open(&model, apps_catalog(), lv_display_get_horizontal_resolution(disp),
				 lv_display_get_vertical_resolution(disp)))
		return false;
	model.grid.x = view.x;
	model.grid.y = view.y;
	CHECK(launcher_target(&model, 7) == &test_surface_desc);
	found = honey_cell_at(&model.grid, 7, cell);
	CHECK(found && honey_hit(&model.grid, cell->x, cell->y) == 7);
	launcher_model_close(&model);
	return found;
}

static void tap_cell_7(void)
{
	struct honey_cell cell;

	if (!cell_7(&cell))
		return;
	finger(0, cell.x, cell.y, true);
	finger(50, cell.x, cell.y, false);
	settle();
}

/* Through the launcher, a tap on cell 7: refused, the launch turns back into the menu with
 * nothing launched; entered, a crown press returns to the grid as it was */
static void through_launcher(const struct am_app *s, int enters, int leaves)
{
	struct launcher_view open, back;

	CHECK(wm_input(&s_press));
	settle();
	CHECK(on_top("launcher"));
	test_surface_answer = -1;
	tap_cell_7();
	counted(++enters, leaves, __LINE__);
	CHECK(on_top("launcher"));
	CHECK(!nav_busy());
	CHECK(am_foreground() == NULL);
	CHECK_EQ(am_state(s), AM_REGISTERED);

	test_surface_answer = 0;
	tap_cell_7();
	counted(++enters, leaves, __LINE__);
	CHECK(on_top("launched"));
	CHECK(am_foreground() == s);
	open = launcher_viewport();
	/* Told once for each launch, the refused one too, and not for the pages over its own */
	CHECK(test_surface_told("prepare prepare"));
	/* Left with two pages open: leave first, then each page, the top one first */
	test_open("tsurface", "open", 1);
	test_open("detail", "deeper", 2);
	CHECK(test_surface_told(""));
	CHECK(wm_input(&s_press));
	settle();
	CHECK(test_surface_told("leave deeper:1 detail:0"));
	CHECK_EQ(pm_depth(), 0);
	counted(enters, ++leaves, __LINE__);
	CHECK(on_top("launcher"));
	CHECK(am_foreground() == NULL);
	back = launcher_viewport();
	CHECK_EQ(back.x, open.x);
	CHECK_EQ(back.y, open.y);
	CHECK_EQ(back.zoom, open.zoom);
	CHECK(wm_input(&s_press));
	settle();
	CHECK(on_top("root"));
}

/* The app manager alone: ready at once, one enter and one leave per period in front, never
 * trimmed or reclaimed, counted as registered and system only */
static void through_app_manager(const struct am_app *s, const struct am_app *h0, int enters,
				int leaves)
{
	struct am_stats before, now;

	CHECK_EQ(am_activate(NULL), 0);
	am_stats(&before);
	CHECK_EQ(before.registered, apps_catalog()->count);
	/* With Settings and Breathe left out: tsurface, needsys, Steps, Now Playing and the heart
	 * rate */
	CHECK_EQ(before.system, 5);
	am_hint(s);
	CHECK_EQ(am_state(s), AM_REGISTERED);
	CHECK_EQ(am_prepare(s), 1);
	CHECK_EQ(am_start(s), 0);
	am_cancel(s);
	CHECK_EQ(am_state(s), AM_REGISTERED);
	counted(enters, leaves, __LINE__);

	CHECK_EQ(am_activate(s), 0);
	counted(++enters, leaves, __LINE__);
	CHECK(am_foreground() == s);
	CHECK_EQ(am_state(s), AM_FOREGROUND);
	am_stats(&now);
	CHECK_EQ(now.registered, before.registered);
	CHECK_EQ(now.system, before.system);
	CHECK_EQ(now.resident, before.resident);
	CHECK_EQ(now.background, before.background);
	CHECK_EQ(now.suspended, before.suspended);
	CHECK_EQ(now.reclaiming, before.reclaiming);
	/* In front already: not entered again */
	CHECK_EQ(am_activate(s), 0);
	CHECK_EQ(am_set_foreground(s), 0);
	counted(enters, leaves, __LINE__);

	/* An app in front: the surface leaves, once; back in front, it enters again */
	CHECK_EQ(am_activate(h0), 0);
	counted(enters, ++leaves, __LINE__);
	CHECK(am_foreground() == h0);
	CHECK_EQ(am_state(s), AM_REGISTERED);
	CHECK_EQ(am_activate(s), 0);
	counted(++enters, leaves, __LINE__);
	CHECK_EQ(am_state(h0), AM_SUSPENDED);

	/* Trimmed to nothing: the app is reclaimed, the surface in front is not, nor lost */
	am_trim(0);
	CHECK_EQ(am_state(h0), AM_RECLAIMING);
	CHECK(am_collect() == NULL);
	CHECK(am_foreground() == s);
	CHECK_EQ(am_state(s), AM_FOREGROUND);
	am_stats(&now);
	CHECK_EQ(now.system, before.system);
	CHECK_EQ(am_activate(NULL), 0);
	counted(enters, ++leaves, __LINE__);
	CHECK(am_foreground() == NULL);
	am_trim(0);
	CHECK_EQ(am_state(s), AM_REGISTERED);
	CHECK_EQ(am_activate(NULL), 0);
	counted(enters, leaves, __LINE__);

	/* Refused: asked once, the foreground stays none, and there is nothing to leave */
	test_surface_answer = -1;
	CHECK_EQ(am_activate(s), -1);
	counted(++enters, leaves, __LINE__);
	CHECK(am_foreground() == NULL);
	CHECK_EQ(am_state(s), AM_REGISTERED);
	test_surface_answer = 0;

	for (int i = 0; i < 1000 && am_state(h0) == AM_RECLAIMING; i++) {
		osal_sleep_ms(1);
		am_collect();
	}
	CHECK_EQ(am_state(h0), AM_REGISTERED);
	am_stats(&now);
	CHECK_EQ(now.reclaiming, 0);
	CHECK_EQ(now.system, before.system);
}

void test_surface(void)
{
	const struct am_app *s = am_find(test_surface_desc.name), *h0 = am_find("hello0");

	CHECK(s != NULL && h0 != NULL);
	if (!s || !h0)
		return;
	CHECK(am_desc(s) == &test_surface_desc);
	/* The launcher test leaves the menu closing */
	settle();
	CHECK(on_top("root"));
	test_surface_enters = test_surface_leaves = 0;
	/* The launcher's tests have had a finger on its icon, and it was never entered for that */
	CHECK(strstr(s_told, "leave") == NULL);
	s_told[0] = '\0';
	through_navigation(s, 0, 0);
	through_launcher(s, 2, 1);
	through_app_manager(s, h0, 4, 2);
	/* With no page open, leave alone */
	CHECK(test_surface_told("leave leave"));
	test_surface_answer = 0;
}
