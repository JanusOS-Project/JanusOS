// SPDX-License-Identifier: GPL-3.0-only
/*
 * Copyright (c) 2026 Troy Mitchell <me@troy-y.org>
 *
 * Debug commands QEMU accepts, see sim_cmd.h.
 *
 *   monitors hide|show           hide live performance labels for pixel checks, or restore them
 *   uptime                        after the uptime "machine: N ms", the time by the board's 100 Hz
 *                                 counter, which the kernel's clock has no part in
 *
 * The GUI clock's, LVGL's tick (clock.c):
 *   clock                         the clock's time since the last hold: "clock held at MS" or
 *                                 "clock running at MS", a stepping clock as held; "clock
 *                                 running" before the first hold
 *   clock hold                    stop the clock where it is and restart every LVGL timer's
 *                                 period from there: "clock held"; until a step or a run the
 *                                 GUI thread only reads the bridge's lines and runs their
 *                                 commands
 *   clock step MS                 advance a held clock by 1 to 10000 ms, a millisecond per GUI
 *                                 loop turn once the resource worker has done its work, and
 *                                 draw: "clock stepped MS", or "clock: staging did not settle"
 *                                 if the worker takes more than 3 s
 *   clock redraw                  draw the whole screen again at the held time: "clock redrawn"
 *   clock run                     go on from the held value: "clock running"
 * "clock: cannot VERB while running|held|stepping" for a verb out of turn.
 *
 * The data center's:
 *   dc list                       every topic, with its value
 *   dc get TOPIC                  the value of a state topic
 *   dc set TOPIC FIELD=VALUE ...  change fields of a state and publish it, or publish an event
 *   dc call COMMAND [N]           send a command, print the outcome when it comes back; N is
 *                                 the argument of a command that takes a 1, 2 or 4 byte one
 *   dc call COMMAND FIELD=VALUE ...
 *                                 the same with the fields of its arguments, the rest 0; for
 *                                 a set command, the mask marks just the fields given
 *   dc query QUERY [ID]           run a query, with a uint32_t key when it takes one
 *   dc watch TOPIC                subscribe to a state or event, print what gets delivered
 *   dc unwatch TOPIC              end that subscription
 * They use the fake services' executor: the outcomes of calls and what watches see arrive on
 * the fake work queue.
 *
 * The window management's, for its tests:
 *   crown N                       turn the crown by N detents, signed, as the port tells it: "crown
 *                                 turn N PHASES: LAYER taken", or "ignored", also for a turn that
 *                                 WM keeps waiting or gives to a press
 *   crown phase N                 the same by N of its contacts, four to a detent
 *   crown press                   press the crown and let it go at once: "crown press: LAYER taken"
 *   crown down                    press it, with the same reply, and keep the key down
 *   crown up                      let it go: "crown up"
 *   side press                    press the side key and let it go: "side press: LAYER taken", also
 *                                 if the layer on top left it and the control center opens, or
 *                                 "ignored"
 *   side down                     the side key goes down: "side down". What its press opens is
 *                                 made ready
 *   side up                       it comes up: the reply of a press, and "side up"
 *   notice TEXT                   the system notice (wm/overlay/notice.h) with TEXT, a "@key"
 *                                 or another template: the wm log's "notice: TEXT" once it is
 *                                 shown, "notice: gone" when it goes; "notice: refused" for no
 *                                 text, one too long, or a screen that is not on. The only
 *                                 caller of the notice outside window management
 */
#include "trace/record.h"
#include "trace/report.h"
#include "trace/ui.h"
#include "sim_cmd.h"
#include "clock.h"

#include "datacenter/datacenter.h"
#include "datacenter/fields.h"
#include "datacenter/topics/notify.h"
#include "fake_data.h"
#include "janus/drivers/sim_health.h"
#ifdef CONFIG_SENSOR_SIM_PULSE
#include "janus/drivers/sim_pulse.h"
#endif
#include "lvgl.h"
#include "osal/osal.h"
#ifdef CONFIG_JANUS_SERVICES
#include "services/services.h"
#endif
#include "wm/app_manager.h"
#include "wm/display.h"
#include "wm/input.h"
#include "wm/layer.h"
#include "wm/power.h"
#include "gui/gui.h"
#ifdef CONFIG_JANUS_PRELOAD_LEDGER
#include "../../gui/loader/fonts.h"
#include "gui/preload.h"
#endif
#include "wm/page_manager.h"
#include "wm/root.h"
/* Window management's own, which shows notices only for itself and this command (notice.h) */
#include "../../wm/overlay/notice.h"
#include "gui/honeycomb.h"
#include "gui/target.h"
#include "gui/transition.h"
#include "wm/launcher.h"
#include <stdlib.h>
#include "../profile.h"
#include "port.h"

#include <zephyr/devicetree.h>
#include <zephyr/kernel.h>
#include <zephyr/sys/crc.h>
#include <zephyr/sys/sys_io.h>

#ifdef CONFIG_JANUS_NAND_SIM
#include "janus/drivers/nand.h"
#include "janus/drivers/sim_nand.h"

#include <zephyr/device.h>

#include <errno.h>
#endif

#include <stddef.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

/* CLK100HZ of the board's FPGA I/O block, whose first register is the LEDs' */
#define FPGAIO_CLK100HZ (DT_REG_ADDR(DT_NODELABEL(gpio_led0)) + 0x14)

/* Big enough for any payload or query result printed here */
union payload {
	max_align_t align;
	uint8_t bytes[512];
};

/* Keep the diagnostic vocabulary stable when a renderer changes class names. */
static const char *widget_name(const lv_obj_class_t *cls)
{
	if (cls == &lv_obj_class)
		return "lv_obj";
	if (cls == &lv_label_class)
		return "lv_label";
	if (cls == &lv_button_class)
		return "lv_button";
	if (cls == &lv_image_class)
		return "lv_image";
	if (cls == &lv_roller_class)
		return "lv_roller";
	if (cls == &lv_switch_class)
		return "lv_switch";
	if (cls == &lv_canvas_class)
		return "lv_canvas";
	return "?";
}

/*
 * One line per object for "tree": class, position and size, the text of a label, and whether
 * it reacts to taps. Hidden objects are skipped along with their children.
 */
static lv_obj_tree_walk_res_t tree_cb(lv_obj_t *obj, void *user_data)
{
	lv_display_t *disp = user_data;
	const lv_obj_class_t *cls;
	int depth = 0;
	bool visible;
	lv_area_t a;

	if (lv_obj_is_hidden(obj))
		return LV_OBJ_TREE_WALK_SKIP_CHILDREN;

	for (lv_obj_t *p = lv_obj_get_parent(obj); p; p = lv_obj_get_parent(p))
		depth++;
	lv_obj_get_coords(obj, &a);
	cls = lv_obj_get_class(obj);
	visible = a.x2 >= 0 && a.y2 >= 0 && a.x1 < lv_display_get_horizontal_resolution(disp) &&
		  a.y1 < lv_display_get_vertical_resolution(disp);

	sim_echo("%*s%s [%d,%d %dx%d]%s", depth * 2, "", widget_name(cls), (int)a.x1, (int)a.y1,
		 (int)lv_area_get_width(&a), (int)lv_area_get_height(&a),
		 visible ? "" : " offscreen");
	if (lv_obj_check_type(obj, &lv_label_class))
		sim_echo(" \"%s\"", lv_label_get_text(obj));
	/* Plain lv_obj is CLICKABLE by default; only count it when it has event callbacks */
	if (lv_obj_is_clickable(obj) && (cls != &lv_obj_class || lv_obj_get_event_count(obj) > 0))
		sim_echo(" clickable");
	sim_echo("\n");
	return LV_OBJ_TREE_WALK_NEXT;
}

static void cmd_tree(void)
{
	lv_display_t *disp = lv_display_get_default();

	lv_refr_now(disp);
	lv_obj_tree_walk(lv_display_get_screen_active(disp), tree_cb, disp);
}

/* The least a finger may get a target on, each way (docs/architecture/ui-format.md), in px */
#define TARGET_LEAST 72

/* One line per target for "targets", and how many of them a finger does not get well */
static void print_target(const struct gui_target *t, void *user)
{
	unsigned int *count = user;
	int32_t w = lv_area_get_width(&t->shown), h = lv_area_get_height(&t->shown);
	const char *name = lv_obj_get_name(t->obj);
	bool bad = t->lost != 0 || (t->whole && LV_MIN(t->across, t->down) < TARGET_LEAST);

	count[0]++;
	count[1] += bad;
	sim_echo("target: %s [%d,%d %dx%d] gets %dx%d", name ? name : "?", (int)t->shown.x1,
		 (int)t->shown.y1, (int)w, (int)h, (int)t->across, (int)t->down);
	if (!t->whole)
		sim_echo(", cut off");
	if (t->lost != 0)
		sim_echo(", %u points lost", (unsigned int)t->lost);
	sim_echo("%s\n", bad ? ", bad" : "");
}

static void cmd_targets(void)
{
	lv_display_t *disp = lv_display_get_default();
	unsigned int count[2] = { 0 };

	lv_refr_now(disp);
	gui_target_each(disp, print_target, count);
	sim_echo("targets: %u, %u bad\n", count[0], count[1]);
}

static void print_thread(const char *name, bool is_current, void *user)
{
	(void)user;
	sim_echo("  %-12s %s\n", name[0] ? name : "(unnamed)", is_current ? "*" : "");
}

static void mem_line(const char *text, void *user)
{
	(void)user;
	sim_echo("mem: %s\n", text);
}

/* "mem": the heaps, LVGL's pool and the threads' stacks, as the shell's "mem" says them */
static void cmd_mem(void)
{
	lv_mem_monitor_t m;
	struct gui_font_stats fonts;

	gui_font_stats(&fonts);
	sim_echo("mem: fonts: %u readers, %u files, %u pages, %u hits, %u misses\n", fonts.readers,
		 fonts.files, fonts.pages, fonts.hits, fonts.misses);
	sim_echo("mem: faces: %u live, %u idle, %u views, %u created, %u destroyed, %u evicted, "
		 "%u missing\n",
		 fonts.faces_live, fonts.faces_idle, fonts.views, (unsigned int)fonts.created,
		 (unsigned int)fonts.destroyed, (unsigned int)fonts.evicted,
		 (unsigned int)fonts.missing);

	osal_mem_report(mem_line, NULL);
	lv_mem_monitor(&m);
	sim_echo("mem: lvgl: %u of %u bytes used, %u at most, %u%% fragmented\n",
		 (unsigned int)(m.total_size - m.free_size), (unsigned int)m.total_size,
		 (unsigned int)m.max_used, (unsigned int)m.frag_pct);
}

#ifdef CONFIG_JANUS_PRELOAD_LEDGER
static const char *preload_phase_name(enum gui_preload_phase phase)
{
	switch (phase) {
	case GUI_PRELOAD_READING:
		return "READING";
	case GUI_PRELOAD_CANCELLED:
		return "CANCELLED";
	case GUI_PRELOAD_READY:
		return "READY";
	case GUI_PRELOAD_REAP:
		return "REAP";
	case GUI_PRELOAD_AGAIN:
		return "AGAIN";
	default:
		return "FREE";
	}
}

/* "gui staging": the preload ledger, staged files once, then requests */
static void cmd_gui_staging(void)
{
	static struct gui_preload_ledger_entry entries[GUI_PRELOAD_LEDGER_MAX_SLOTS];
	static struct gui_preload_ledger_file files[GUI_PRELOAD_LEDGER_MAX_ENTRIES];
	struct gui_preload_ledger_summary sum;
	size_t tot_files = 0, tot_prefix = 0, tot_sets = 0, tot_recent = 0, tot_refs = 0;
	size_t tot_parser = 0, tot_folders = 0, tot_wanted = 0, tot_fonts = 0, grand;
	int count;

	count = gui_preload_ledger(entries, GUI_PRELOAD_LEDGER_MAX_SLOTS, files,
				   GUI_PRELOAD_LEDGER_MAX_ENTRIES, &sum);
	sim_echo("staging: used=%zu peak=%zu budget=%u live=%u pending=%u files=%u "
		 "unattributed=%zu catalogs=%zu (%u read) outlines=%u read, %u for "
		 "other text, %u times ahead\n",
		 sum.stats.used, sum.stats.peak, CONFIG_JANUS_PRELOAD_KB * 1024u, sum.stats.live,
		 sum.stats.pending, sum.total_files, sum.unattributed_bytes,
		 sum.stats.catalog_bytes, (unsigned)sum.stats.catalog_reads,
		 (unsigned)sum.stats.outlines_read, (unsigned)sum.stats.glyph_reads,
		 (unsigned)sum.stats.ahead);
	sim_echo("  %-3s %-40s %4s %4s %4s %7s %6s %7s %15s %11s %7s\n", "#", "file", "rev", "refs",
		 "lses", "len", "struct", "prefix", "sets", "recent", "total");
	for (unsigned i = 0; i < sum.file_count; i++) {
		const struct gui_preload_ledger_file *f = &files[i];
		size_t total =
			f->struct_bytes + f->prefix_bytes + f->set_bytes + f->recent_outline_bytes;

		tot_files += f->struct_bytes;
		tot_prefix += f->prefix_bytes;
		tot_sets += f->set_bytes;
		tot_recent += f->recent_outline_bytes;
		sim_echo("  %-3u %-40s %4u %4u %4u %7u %6zu %7zu %u:%3u(%6zu) %3u(%zu) %7zu%s%s\n",
			 i, f->path, f->revision, f->refs, f->leases, (unsigned int)f->length,
			 f->struct_bytes, f->prefix_bytes, f->set_count, f->loaded, f->set_bytes,
			 f->recent_count, f->recent_outline_bytes, total,
			 f->shared ? "" : " private", f->missing ? " missing" : "");
	}
	sim_echo("  %-36s %-9s %4s %4s %7s %7s %5s %5s %6s  %s\n", "request", "phase", "rev",
		 "rdrs", "parser", "folders", "refs", "fonts", "wanted", "files");
	for (int i = 0; i < count; i++) {
		const struct gui_preload_ledger_entry *e = &entries[i];
		size_t fonts = e->catalog_bytes + e->font_list_bytes;
		char list[4 * GUI_PRELOAD_LEDGER_MAX_FILES + 1];
		size_t at = 0;

		list[0] = '\0';
		for (unsigned k = 0; k < e->file_count && at < sizeof(list); k++)
			at += snprintf(list + at, sizeof(list) - at, "%s%d", k ? "," : "",
				       e->files[k]);
		tot_refs += e->file_struct_bytes;
		tot_parser += e->parser_bytes;
		tot_folders += e->folder_bytes;
		tot_fonts += fonts;
		tot_wanted += e->wanted_bytes;
		sim_echo("  %-36s %-9s %4u %4u %7zu %7zu %5zu %5zu %6zu  [%s]%s\n", e->path,
			 preload_phase_name(e->phase), e->revision, e->readers, e->parser_bytes,
			 e->folder_bytes, e->file_struct_bytes, fonts, e->wanted_bytes, list,
			 e->failed ? " FAILED" : "");
	}
	grand = tot_files + tot_prefix + tot_sets + tot_recent + tot_refs + tot_parser +
		tot_folders + tot_fonts + tot_wanted + sum.unattributed_bytes;
	sim_echo("staging totals: files=%zu prefix=%zu sets=%zu recent=%zu refs=%zu parser=%zu "
		 "folders=%zu fonts=%zu wanted=%zu unattr=%zu sum=%zu stats.used=%zu (%s)\n",
		 tot_files, tot_prefix, tot_sets, tot_recent, tot_refs, tot_parser, tot_folders,
		 tot_fonts, tot_wanted, sum.unattributed_bytes, grand, sum.stats.used,
		 grand == sum.stats.used && sum.file_count == sum.total_files ? "OK" : "MISMATCH");
}

/* "gui staging hold BYTES": take all but that many bytes of the budget; "off" gives them back.
 * Fonts that nothing shows any more go first, or a page would have the room of those later */
static bool cmd_gui_hold(const char *args)
{
	char *end;
	size_t leave = strtoul(args, &end, 10);

	if (!strcmp(args, "off"))
		leave = SIZE_MAX;
	else if (end == args || *end)
		return false;
	else
		font_trim();
	sim_echo(gui_preload_hold(leave) ? "staging: held\n" : "staging: cannot be held\n");
	return true;
}
#endif

static void cmd_threads(void)
{
	sim_echo("%s, %u ms\n", osal_kernel_name(), (unsigned int)osal_time_ms());
	osal_thread_foreach(print_thread, NULL);
}

#ifdef CONFIG_JANUS_TRACE_REPORT
/* The answer to a command of the link, through buffers as large as the link's */
static int cmd_report(const char *cmd, const char *args)
{
	static char line[256], answer[2048];
	int rc;

	snprintf(line, sizeof(line), "%s%s%s", cmd, *args ? " " : "", args);
	rc = trace_report(line, answer, sizeof(answer));
	if (rc < 0) {
		sim_echo_error("%s: error %d\n", cmd, rc);
		return -1;
	}
	sim_echo("%s", answer);
	return 0;
}
#endif

static const char *app_name(const struct am_app *a)
{
	return am_desc(a)->name;
}

/* The name of place i in the root: its app's, or its system page's */
static const char *place_name(size_t i)
{
	return root_sys(i) != NULL ? root_sys(i)->name : root_app(i);
}

/*
 * "pixel X Y": the colour at (X, Y) in the default display's buffer. The QEMU port draws the
 * whole screen into one buffer (LV_DISPLAY_RENDER_MODE_DIRECT), so it is what shows.
 */
static int cmd_pixel(const char *args)
{
	lv_display_t *disp = lv_display_get_default();
	lv_draw_buf_t *buf = disp ? lv_display_get_buf_active(disp) : NULL;
	unsigned int x, y;
	lv_color32_t c;
	const uint8_t *px;

	if (buf == NULL || sscanf(args, "%u %u", &x, &y) != 2 || x >= buf->header.w ||
	    y >= buf->header.h) {
		sim_echo_error("pixel: bad arguments\n");
		return -1;
	}
	px = buf->data + (size_t)y * buf->header.stride;
	if (buf->header.cf == LV_COLOR_FORMAT_RGB565) {
		uint16_t v = ((const uint16_t *)px)[x];

		c.red = (uint8_t)((v >> 11) << 3);
		c.green = (uint8_t)(((v >> 5) & 0x3f) << 2);
		c.blue = (uint8_t)((v & 0x1f) << 3);
	} else if (buf->header.cf == LV_COLOR_FORMAT_XRGB8888 ||
		   buf->header.cf == LV_COLOR_FORMAT_ARGB8888) {
		c = ((const lv_color32_t *)px)[x];
	} else {
		sim_echo_error("pixel: cannot read colour format %u\n",
			       (unsigned int)buf->header.cf);
		return -1;
	}
	sim_echo("pixel %u %u: %02X%02X%02X\n", x, y, c.red, c.green, c.blue);
	return 0;
}

/* "sysfile PATH": the file read whole through drive S:, its length and CRC-32 */
static int cmd_sysfile(const char *path)
{
	char name[LV_FS_MAX_PATH_LENGTH + 3];
	uint8_t buf[512];
	uint32_t crc = 0, len = 0, n;
	lv_fs_res_t res;
	lv_fs_file_t f;

	snprintf(name, sizeof(name), "S:%s", path);
	if (lv_fs_open(&f, name, LV_FS_MODE_RD) != LV_FS_RES_OK) {
		sim_echo("sysfile: %s cannot be read\n", path);
		return 0;
	}
	do {
		res = lv_fs_read(&f, buf, sizeof(buf), &n);
		crc = crc32_ieee_update(crc, buf, n);
		len += n;
	} while (res == LV_FS_RES_OK && n == sizeof(buf));
	lv_fs_close(&f);
	if (res != LV_FS_RES_OK)
		sim_echo("sysfile: %s cannot be read\n", path);
	else
		sim_echo("sysfile: %s, %u bytes, crc %08x\n", path, (unsigned int)len,
			 (unsigned int)crc);
	return 0;
}

/* "sysdir [DIR]": the directory's names through drive S:, as lv_fs_dir_read() gives them */
static int cmd_sysdir(const char *dir)
{
	char name[LV_FS_MAX_PATH_LENGTH + 3], fn[LV_FS_MAX_FN_LENGTH];
	lv_fs_dir_t d;

	snprintf(name, sizeof(name), "S:%s", dir);
	if (lv_fs_dir_open(&d, name) != LV_FS_RES_OK) {
		sim_echo("sysdir: %s cannot be listed\n", dir);
		return 0;
	}
	sim_echo("sysdir: %s:", dir);
	while (lv_fs_dir_read(&d, fn, sizeof(fn)) == LV_FS_RES_OK && fn[0] != '\0')
		sim_echo(" %s", fn);
	sim_echo("\n");
	lv_fs_dir_close(&d);
	return 0;
}

/* The window management's state: what "wm" prints, a line each, see sim_cmd.h */
static void cmd_wm(void)
{
	static const char *const states[] = {
		[AM_NOT_RUNNING] = "not running",
		[AM_FOREGROUND] = "foreground",
		[AM_SUSPENDED] = "suspended",
		[AM_PREPARING] = "preparing",
		[AM_STARTING] = "starting",
		[AM_BACKGROUND] = "background",
		[AM_RECLAIMING] = "reclaiming",
		[AM_FAILED] = "failed",
		[AM_HELD] = "held",
	};

	sim_echo("layers:");
	for (size_t i = 0; i < layer_count(); i++)
		sim_echo(" %s", layer_at(i)->name);
	sim_echo("\nroot:");
	for (size_t i = 0; i < root_size(); i++) {
		if (i == root_index())
			sim_echo(" [%s]", place_name(i));
		else
			sim_echo(" %s", place_name(i));
	}
	sim_echo("\nforeground: %s", am_foreground() != NULL ? app_name(am_foreground()) : "none");
	sim_echo("\npages:");
	for (size_t i = 0; i < root_size(); i++) {
		if (root_host(i) != NULL)
			sim_echo(" %s", place_name(i));
	}
	/* The catalog's destinations, the system surfaces among them; a system page has no row */
	sim_echo("\napps:");
	for (size_t i = 0, n = 0; i < apps_catalog()->count; i++) {
		const char *name = apps_catalog()->items[i]->name;

		if (apps_present(apps_catalog()->items[i]))
			sim_echo("%s %s %s", n++ ? "," : "", name, states[am_state(am_find(name))]);
	}
	sim_echo("\npm: depth %u\n", (unsigned int)pm_depth());
}

/* "notice TEXT": the system notice, through the window management's own header */
static int cmd_notice(const char *args)
{
	if (notice_show(args) == 0)
		return 0;
	sim_echo_error("notice: refused\n");
	return -1;
}

/* ---------------------------------------------------------------- dc */

static const char *const s_kind_names[] = {
	[DC_STATE] = "state",
	[DC_EVENT] = "event",
	[DC_QUERY] = "query",
	[DC_COMMAND] = "command",
};

static void print_info(const struct dc_topic_info *info, void *user)
{
	const struct dc_topic *t = info->t;
	union payload p;
	char text[256] = "";

	(void)user;
	if (t->kind == DC_STATE && info->has_value && dc_read(t, p.bytes, t->size) == DC_OK)
		dc_format(t, p.bytes, text, sizeof(text));
	sim_echo("  %-22s %-7s count=%u subs=%u%s%s%s\n", t->name, s_kind_names[t->kind],
		 (unsigned int)info->count, (unsigned int)info->subscribers,
		 info->provided ? " provided" : "", text[0] ? " " : "", text);
}

static int cmd_get(const struct dc_topic *t)
{
	union payload p;
	char text[256];
	int rc;

	if (t->kind != DC_STATE) {
		sim_echo_error("dc get: %s is not a state topic\n", t->name);
		return -1;
	}
	rc = dc_read(t, p.bytes, t->size);
	if (rc == DC_ENODATA) {
		sim_echo("%s: no value\n", t->name);
		return 0;
	}
	dc_format(t, p.bytes, text, sizeof(text));
	sim_echo("%s: %s\n", t->name, text);
	return 0;
}

/*
 * "field=value field=value ...", parsed into data by t's field table; *mask gets the bit of
 * each field given. what names the command in the messages.
 */
static int parse_fields(const char *what, const struct dc_topic *t, const char *args, void *data,
			uint32_t *mask)
{
	char buf[256];
	char *save = NULL;

	*mask = 0;
	snprintf(buf, sizeof(buf), "%s", args);
	for (char *tok = strtok_r(buf, " \t", &save); tok; tok = strtok_r(NULL, " \t", &save)) {
		char *eq = strchr(tok, '=');
		const struct dc_field *f;

		if (eq == NULL) {
			sim_echo_error("%s: expected FIELD=VALUE, got '%s'\n", what, tok);
			return -1;
		}
		*eq = '\0';
		f = dc_field_find(t, tok);
		if (f == NULL || dc_field_parse(f, data, eq + 1) != DC_OK) {
			sim_echo_error("%s: bad field or value '%s=%s'\n", what, tok, eq + 1);
			return -1;
		}
		/* At most 32 fields when there is a mask; dc_table_check() saw to it */
		*mask |= 1u << (f - t->fields);
	}
	return 0;
}

/* "field=value field=value ...", applied to the current value of a state */
static int cmd_set(const struct dc_topic *t, const char *args)
{
	union payload p;
	uint32_t mask;

	if (t->kind != DC_STATE && t->kind != DC_EVENT) {
		sim_echo_error("dc set: %s has no fields\n", t->name);
		return -1;
	}
	memset(&p, 0, sizeof(p));
	if (t->kind == DC_STATE)
		dc_read(t, p.bytes, t->size);

	if (parse_fields("dc set", t, args, p.bytes, &mask) != 0)
		return -1;
	return dc_publish(t, p.bytes, t->size) == DC_OK ? 0 : -1;
}

static void on_call_done(int status, const void *result, void *user)
{
	(void)result;
	sim_echo("%s: status=%d\n", (const char *)user, status);
}

/* Arguments of 1, 2 or 4 bytes given as one number: an id, an action, a time */
static int parse_number(const struct dc_topic *t, const char *args, union payload *arg)
{
	unsigned long v;
	char *end;

	if (t->size == 0)
		return 0;
	v = strtoul(args, &end, 0);
	if (end == args || (t->size != 1 && t->size != 2 && t->size != 4)) {
		sim_echo_error("dc call: %s needs a number as its argument\n", t->name);
		return -1;
	}
	/* The union is aligned for any of them */
	if (t->size == 1)
		*(uint8_t *)arg->bytes = (uint8_t)v;
	else if (t->size == 2)
		*(uint16_t *)arg->bytes = (uint16_t)v;
	else
		*(uint32_t *)arg->bytes = (uint32_t)v;
	return 0;
}

/*
 * A command with a field table takes FIELD=VALUE ..., filled in from all zeros; a set
 * command's mask gets the bit of each field given, and its fields lie after the mask. Without
 * a table, or given no FIELD=VALUE but something else, the argument is one number.
 */
static int cmd_call(const struct dc_topic *t, const char *args)
{
	union payload arg;
	uint32_t mask;
	int rc;

	if (t->kind != DC_COMMAND) {
		sim_echo_error("dc call: %s is not a command\n", t->name);
		return -1;
	}
	if (t->size > sizeof(arg.bytes)) {
		sim_echo_error("dc call: %s takes too much to give here\n", t->name);
		return -1;
	}
	memset(&arg, 0, sizeof(arg));
	if (t->nfields == 0 || (args[0] != '\0' && strchr(args, '=') == NULL)) {
		rc = parse_number(t, args, &arg);
	} else {
		rc = parse_fields("dc call", t, args,
				  t->masked ? arg.bytes + sizeof(mask) : arg.bytes, &mask);
		if (t->masked)
			memcpy(arg.bytes, &mask, sizeof(mask));
	}
	if (rc != 0)
		return -1;

	rc = dc_call(t, arg.bytes, t->size, fake_data_exec(), on_call_done, (void *)t->name, 5000,
		     NULL);
	if (rc != DC_OK)
		sim_echo("%s: status=%d\n", t->name, rc);
	return 0;
}

static int cmd_query(const struct dc_topic *t, const char *args)
{
	const struct dc_notify_item *item;
	uint32_t id = (uint32_t)strtoul(args, NULL, 10);
	union payload p;
	size_t len;
	int rc;

	if (t->kind != DC_QUERY || (t->size != 0 && t->size != sizeof(id))) {
		sim_echo_error("dc query: %s is not a query with no key or a uint32_t key\n",
			       t->name);
		return -1;
	}
	/* id is the key when there is one; a query without a key gets size 0 and ignores it */
	rc = dc_query(t, &id, t->size, p.bytes, sizeof(p.bytes), &len);
	if (rc != DC_OK) {
		sim_echo("%s: status=%d\n", t->name, rc);
		return 0;
	}

	sim_echo("%s:", t->name);
	if (t == &dc_notify_ids) {
		for (size_t i = 0; i + sizeof(id) <= len; i += sizeof(id)) {
			memcpy(&id, p.bytes + i, sizeof(id));
			sim_echo(" %u", (unsigned int)id);
		}
	} else if (t == &dc_notify_item) {
		item = (const struct dc_notify_item *)p.bytes;
		sim_echo(" id=%u app=%u title=%s body=%s", (unsigned int)item->id,
			 (unsigned int)item->app, item->title, (const char *)(item + 1));
	} else {
		sim_echo(" %zu bytes", len);
	}
	sim_echo("\n");
	return 0;
}

/*
 * Watches deliver on the fake work queue, which runs below the GUI thread: everything a script
 * publishes before its next "wait" arrives together, a state as its newest value only.
 */
#define MAX_WATCHES 8

struct watch {
	const struct dc_topic *t;
	dc_sub_t sub;
};

static struct watch s_watches[MAX_WATCHES];

static void on_watch(const struct dc_topic *t, const void *data, void *user)
{
	const struct watch *w = user;
	uint32_t dropped = dc_sub_dropped(w->sub);
	char text[256], lost[24] = "";

	dc_format(t, data, text, sizeof(text));
	if (dropped)
		snprintf(lost, sizeof(lost), " (dropped %u)", (unsigned int)dropped);
	/* In one call: the gui thread, above this one, may have an answer to print by now */
	sim_echo("[%u ms] %s: %s%s\n", (unsigned int)osal_time_ms(), t->name, text, lost);
}

/* The watch on t; NULL finds a free slot */
static struct watch *find_watch(const struct dc_topic *t)
{
	for (size_t i = 0; i < MAX_WATCHES; i++) {
		if (s_watches[i].t == t)
			return &s_watches[i];
	}
	return NULL;
}

static int cmd_watch(const struct dc_topic *t)
{
	struct watch *w;

	if (find_watch(t) != NULL)
		return 0;
	w = find_watch(NULL);
	if (w == NULL || (t->kind != DC_STATE && t->kind != DC_EVENT)) {
		sim_echo_error("dc watch: cannot watch %s\n", t->name);
		return -1;
	}
	w->sub = dc_subscribe(t, fake_data_exec(), on_watch, w);
	if (w->sub == NULL)
		return -1;
	w->t = t;
	return 0;
}

static int cmd_unwatch(const struct dc_topic *t)
{
	struct watch *w = find_watch(t);

	if (w != NULL) {
		dc_unsubscribe(w->sub);
		w->sub = NULL;
		w->t = NULL;
	}
	return 0;
}

static bool cmd_dc(const char *cmd, const char *args, int *rc)
{
	const struct dc_topic *t;
	char sub[16] = "", name[64] = "";
	int n = 0;

	if (strcmp(cmd, "dc") != 0)
		return false;

	*rc = 0;
	/* n ends up where the subcommand's own arguments start, if there is a topic name */
	if (sscanf(args, "%15s %63s %n", sub, name, &n) < 1) {
		sim_echo_error("dc: expected list, get, set, call, query, watch or unwatch\n");
		*rc = -1;
		return true;
	}
	if (strcmp(sub, "list") == 0) {
		dc_foreach(print_info, NULL);
		return true;
	}

	t = dc_topic_find(name);
	if (t == NULL) {
		sim_echo_error("dc: no topic '%s'\n", name);
		*rc = -1;
	} else if (strcmp(sub, "get") == 0) {
		*rc = cmd_get(t);
	} else if (strcmp(sub, "set") == 0) {
		*rc = cmd_set(t, args + n);
	} else if (strcmp(sub, "call") == 0) {
		*rc = cmd_call(t, args + n);
	} else if (strcmp(sub, "query") == 0) {
		*rc = cmd_query(t, args + n);
	} else if (strcmp(sub, "watch") == 0) {
		*rc = cmd_watch(t);
	} else if (strcmp(sub, "unwatch") == 0) {
		*rc = cmd_unwatch(t);
	} else {
		sim_echo_error("dc: unknown subcommand '%s'\n", sub);
		*rc = -1;
	}
	return true;
}

#ifdef CONFIG_JANUS_SERVICES
/* More than a day's walk: a watch face has room for five figures */
#define STEPS_MOST 99999

/* "health STEPS": what the fake step sensor has counted */
static int cmd_health(const char *args)
{
	unsigned int steps;
	char more;

	if (sscanf(args, "%u%c", &steps, &more) != 1) {
		sim_echo_error("health: expected STEPS\n");
		return -1;
	}
	sim_health_set(steps);
	return 0;
}

#ifdef CONFIG_SENSOR_SIM_PULSE
/* "heart [NAME N]...": what the sensor of the light sees */
static int cmd_heart(const char *args)
{
	struct sim_pulse s;
	bool on = sim_pulse_get(&s);
	unsigned int value;
	char name[12];
	int n;

	while (sscanf(args, " %11s %u%n", name, &value, &n) == 2 && value <= UINT16_MAX) {
		args += n;
		if (strcmp(name, "rate") == 0)
			s.rate = value;
		else if (strcmp(name, "strength") == 0)
			s.strength = value;
		else if (strcmp(name, "breathing") == 0)
			s.breathing = value;
		else if (strcmp(name, "movement") == 0)
			s.movement = value;
		else if (strcmp(name, "noise") == 0)
			s.noise = value;
		else if (strcmp(name, "skin") == 0)
			s.skin = value != 0;
		else if (strcmp(name, "error") == 0)
			s.error = -(int)value;
		else
			break;
		sim_pulse_set(&s);
	}
	if (args[strspn(args, " ")] != '\0') {
		sim_echo_error("heart: expected [rate|strength|breathing|movement|noise|skin|error "
			       "N]...\n");
		return -1;
	}
	(void)sim_pulse_get(&s);
	sim_echo("heart: %s rate %u strength %u breathing %u movement %u noise %u skin %u error "
		 "%d\n",
		 on ? "on" : "off", s.rate, s.strength, s.breathing, s.movement, s.noise, s.skin,
		 -s.error);
	return 0;
}
#endif

/* After "battery" or "charger", which returned rc: the power service is to see it now */
static int cmd_power(int rc)
{
	services_read_battery();
	return rc;
}

/* "steps N": so many steps today, more or fewer than were counted */
static int cmd_steps(const char *args)
{
	unsigned int steps;
	char more;

	if (sscanf(args, "%u%c", &steps, &more) != 1 || steps > STEPS_MOST) {
		sim_echo_error("steps: expected N (0 to %d)\n", STEPS_MOST);
		return -1;
	}
	services_set_steps(steps);
	return 0;
}

/* "erase_user": what the services keep on /user, gone, as on a new watch */
static int cmd_erase_user(void)
{
	if (services_erase_storage() != 0) {
		sim_echo_error("erase_user: cannot erase /user\n");
		return -1;
	}
	sim_echo(
		"erase_user: /user erased; the defaults come back when the firmware starts over\n");
	return 0;
}

/* "flush_user": what the services saved, into /user now; the line says when it is there */
static int cmd_flush_user(void)
{
	if (services_flush_storage() != 0) {
		sim_echo_error("flush_user: cannot write /user\n");
		return -1;
	}
	sim_echo("flush_user: written\n");
	return 0;
}

/* "post_full on|off": storage turns down new posted values as if it had no room, or stops */
static int cmd_post_full(const char *args)
{
	char w[4] = "";
	bool on;

	on = sscanf(args, "%3s", w) == 1 && !strcmp(w, "on");
	if (!on && strcmp(w, "off")) {
		sim_echo_error("post_full: expected on or off\n");
		return -1;
	}
	services_refuse_posts(on);
	sim_echo("post_full: %s\n", on ? "on" : "off");
	return 0;
}
#endif

#ifdef CONFIG_JANUS_NAND_SIM
static void nand_usage(void)
{
	sim_echo_error("nand: expected nothing, bad BLOCK [factory], flip BLOCK PAGE BITS [STEP], "
		       "cut N|off [write|erase] [at OFF LEN] [stop], count [write|erase] "
		       "[at OFF LEN], or page BLOCK PAGE\n");
}

/*
 * The words after "cut N" or "count" in s: "write" or "erase", "at OFF LEN" (bytes of the chip,
 * 0x for hex), and with stop non-NULL "stop". 0, or -1 for a word it does not know.
 */
static int nand_filter(char *s, struct sim_nand_filter *f, bool *stop)
{
	char *save, *w, *end;

	memset(f, 0, sizeof(*f));
	for (w = strtok_r(s, " ", &save); w; w = strtok_r(NULL, " ", &save)) {
		if (!strcmp(w, "write")) {
			f->kind = SIM_NAND_WRITES;
		} else if (!strcmp(w, "erase")) {
			f->kind = SIM_NAND_ERASES;
		} else if (stop && !strcmp(w, "stop")) {
			*stop = true;
		} else if (!strcmp(w, "at")) {
			const char *o = strtok_r(NULL, " ", &save), *l = strtok_r(NULL, " ", &save);
			unsigned long long off, len;

			if (o == NULL || l == NULL)
				return -1;
			off = strtoull(o, &end, 0);
			if (*end)
				return -1;
			len = strtoull(l, &end, 0);
			if (*end || len == 0)
				return -1;
			f->first = (uint32_t)(off / 2048);
			f->pages = (uint32_t)((off + len + 2047) / 2048 - f->first);
		} else {
			return -1;
		}
	}
	return 0;
}

static const char *nand_kind(const struct sim_nand_filter *f)
{
	return f->kind == SIM_NAND_WRITES ? "write" :
	       f->kind == SIM_NAND_ERASES ? "erase" :
					    "write or erase";
}

/* "nand page BLOCK PAGE": whether the page is written, and how it reads */
static int nand_page(const struct device *dev, unsigned int b, unsigned int p)
{
	static uint8_t data[2048];
	const struct nand_info *ni = nand_info(dev);
	uint8_t spare[2];
	bool erased = true;
	int rc;

	if (ni->page_size > sizeof(data))
		return -1;
	rc = nand_read(dev, b, p, 0, data, ni->page_size, spare, sizeof(spare));
	if (rc == -EINVAL) {
		sim_echo_error("nand: no block %u page %u\n", b, p);
		return -1;
	}
	for (uint32_t i = 0; i < ni->page_size && erased; i++)
		erased = data[i] == 0xff;
	sim_echo("nand: block %u page %u: %s, ", b, p, erased ? "erased" : "holds data");
	if (rc == -EBADMSG)
		sim_echo("the ECC failed");
	else if (rc < 0)
		sim_echo("read failed (%d)", rc);
	else
		sim_echo("%d bits corrected", rc);
	sim_echo(", spare %02x %02x\n", spare[0], spare[1]);
	return 0;
}

/*
 * "nand ...": the fake NAND (janus/drivers/sim_nand.h). Alone, how it stands; "bad BLOCK" the block
 * wears out, "factory" with it bad from the factory; "flip BLOCK PAGE BITS [STEP]" the page reads
 * with BITS wrong in ECC step STEP, 0 by default; "cut N" the power goes in the middle of the
 * Nth write or erase from now and the board starts over, "stop" with the simulator stopping
 * instead, "off" not, "write" or "erase" counting only those, "at OFF LEN" only those of the
 * chip's bytes from OFF; "count" counts from now what "cut" would; "page BLOCK PAGE" how the page
 * reads.
 */
static int cmd_nand(const char *args)
{
	const struct device *dev = DEVICE_DT_GET(DT_NODELABEL(nand));
	char what[8] = "", how[8] = "";
	unsigned int a = 0, b = 0, c = 0, d = 0;
	struct sim_nand_stats st;
	int n, rc = 0;

	if (!device_is_ready(dev)) {
		sim_echo_error("nand: the fake NAND is not there\n");
		return -1;
	}
	n = sscanf(args, "%7s", what);
	if (n < 1) {
		sim_nand_stats(dev, &st);
		sim_echo("nand: pages written %u, blocks worn out %u, marked bad %u, odd pages %u; "
			 "since the start %u reads, %u writes, %u erases, %u rules broken; ",
			 st.written, st.worn, st.marked, st.odd, st.reads, st.writes, st.erases,
			 st.broken_rules);
		if (st.cut_in)
			sim_echo("the power goes in %u, then the board %s; ", st.cut_in,
				 st.cut_stops ? "stops" : "starts over");
		else
			sim_echo("no power cut; ");
		sim_echo("counted %u\n", st.counted);
		return 0;
	}
	if (!strcmp(what, "bad")) {
		n = sscanf(args, "%*s %u %7s", &a, how);
		if (n < 1 || (n == 2 && strcmp(how, "factory"))) {
			nand_usage();
			return -1;
		}
		rc = n == 2 ? sim_nand_factory_bad(dev, a) : sim_nand_wear_out(dev, a);
		if (rc == 0)
			sim_echo("nand: block %u %s\n", a,
				 n == 2 ? "bad from the factory" : "worn out");
	} else if (!strcmp(what, "flip")) {
		n = sscanf(args, "%*s %u %u %u %u", &a, &b, &c, &d);
		if (n < 3 || c > UINT8_MAX) {
			nand_usage();
			return -1;
		}
		rc = sim_nand_flip(dev, a, b, d, (uint8_t)c);
		if (rc == 0)
			sim_echo("nand: block %u page %u step %u: %u bits wrong\n", a, b, d, c);
	} else if (!strcmp(what, "cut") || !strcmp(what, "count")) {
		struct sim_nand_cut cut = { 0 };
		char rest[96] = "";
		bool stop = false;
		int at = 0;

		if (what[2] == 't') {
			if (sscanf(args, "%*s %7s %n", how, &at) < 1) {
				nand_usage();
				return -1;
			}
			cut.n = strcmp(how, "off") ? (unsigned int)strtoul(how, NULL, 0) : 0;
			if (cut.n == 0 && strcmp(how, "off")) {
				nand_usage();
				return -1;
			}
		} else {
			sscanf(args, "%*s %n", &at);
		}
		snprintf(rest, sizeof(rest), "%s", at ? args + at : "");
		if (nand_filter(rest, &cut.filter, what[2] == 't' ? &stop : NULL)) {
			nand_usage();
			return -1;
		}
		if (what[2] != 't') {
			sim_nand_count(dev, &cut.filter);
			sim_echo("nand: counting each %s", nand_kind(&cut.filter));
		} else if (cut.n) {
			cut.stop = stop;
			sim_nand_cut_at(dev, &cut);
			sim_echo("nand: the power goes in the middle of %s %u from now",
				 nand_kind(&cut.filter), cut.n);
		} else {
			sim_nand_cut_at(dev, &cut);
			sim_echo("nand: no power cut\n");
			return 0;
		}
		if (cut.filter.pages)
			sim_echo(" of pages %u to %u", cut.filter.first,
				 cut.filter.first + cut.filter.pages - 1);
		sim_echo(cut.n ? ", then the board %s\n" : "\n", stop ? "stops" : "starts over");
	} else if (!strcmp(what, "page")) {
		if (sscanf(args, "%*s %u %u", &a, &b) != 2) {
			nand_usage();
			return -1;
		}
		return nand_page(dev, a, b);
	} else {
		nand_usage();
		return -1;
	}
	if (rc) {
		sim_echo_error("nand: %s failed (%d)\n", what, rc);
		return -1;
	}
	return 0;
}
#endif

/*
 * "crash", "hang" and "stall": what a trial run of JanusOS must survive, for the boot chain's
 * tests, and the watchdog's
 */
static void cmd_crash(void)
{
	sim_echo("crash: now\n");
	k_panic();
}

static void cmd_hang(void)
{
	sim_echo("hang: now\n");
	/*
	 * The thread keeps the CPU from every one below it, and never checks in. It waits for
	 * interrupts in between: the board's time then goes on at no cost to the host, which
	 * otherwise counts every turn of the loop (ports/mps2/screen_link.h).
	 */
	for (;;)
		k_cpu_idle();
}

static int cmd_stall(const char *args)
{
	if (!strcmp(args, "work")) {
		sim_echo("stall: the fake work queue, now\n");
		return fake_data_stall();
	}
	if (*args != '\0') {
		sim_echo_error("stall: expected nothing or work\n");
		return -1;
	}
	sim_echo("stall: now\n");
	osal_sleep_ms(OSAL_WAIT_FOREVER);
	return 0;
}

/* "idle on|off": whether the screen goes dark once nobody has used the watch for a while */
static int cmd_idle(const char *args)
{
	bool on = !strcmp(args, "on");

	if (!on && strcmp(args, "off")) {
		sim_echo_error("idle: expected on or off\n");
		return -1;
	}
	port_input_stay_lit(!on);
	sim_echo("idle: %s\n", args);
	return 0;
}

#ifdef CONFIG_JANUS_RESOURCE_EDITOR
int resource_check(void);
#endif

/* Zoom that "x launcher at" waits for. */
static int wait_zoom;

/* Report the viewport once a preview is shown at wait_zoom or more, after
 * drawing that frame, so a script can take a screenshot of that state. */
static void wait_for_zoom(lv_timer_t *timer)
{
	struct launcher_view view = launcher_viewport();

	if (view.zoom < wait_zoom || !view.preview)
		return;
	lv_timer_delete(timer);
	lv_refr_now(NULL);
	sim_echo("grid %d %d zoom %d preview %d\n", view.x, view.y, view.zoom, view.preview);
}

/* Give the crown an event as the port does, through the layer on top, and say which layer that
 * was and whether it took it: "crown press: root taken", "crown turn -3 -12: launcher taken". A
 * turn that waits, or belongs to a press, is ignored: wm_input(). */
static void crown(const struct wm_input *event)
{
	const struct layer *top = layer_top();
	bool taken = wm_input(event);

	record_crown(event->steps, event->phases);
	if (event->kind == WM_INPUT_CROWN_PRESS)
		sim_echo("crown press: %s %s\n", top ? top->name : "none",
			 taken ? "taken" : "ignored");
	else
		sim_echo("crown turn %d %d: %s %s\n", event->steps, event->phases,
			 top ? top->name : "none", taken ? "taken" : "ignored");
}

static void side_press(void)
{
	const struct wm_input event = { .kind = WM_INPUT_SIDE_PRESS };
	const struct layer *top = layer_top();
	bool taken = wm_input(&event);

	sim_echo("side press: %s %s\n", top ? top->name : "none", taken ? "taken" : "ignored");
}

/* A press as the port tells it: the key is down before the event comes */
static void crown_press(void)
{
	const struct wm_input event = { .kind = WM_INPUT_CROWN_PRESS };

	wm_crown_key(true);
	crown(&event);
}

/* Use the guest clock for mid-frame interruption. The UART and touch
 * ring are independent, and a busy renderer can delay a whole UART line. */
static void reverse_dial(lv_timer_t *timer)
{
	static unsigned growing;
	struct launcher_view view = launcher_viewport();
	const struct wm_input event = { .kind = WM_INPUT_CROWN_TURN, .steps = -3, .phases = -12 };

	/* The page grows out of its icon by itself once the grid has no preview any more: a few
	 * frames into that */
	if (!launcher_animating() || view.preview)
		growing = 0;
	else
		growing++;
	if (growing < 8)
		return;
	growing = 0;
	lv_timer_delete(timer);
	profile_input();
	crown(&event);
	sim_echo("dial reversed at %d\n", view.zoom);
}

static void interrupt_motion(lv_timer_t *timer)
{
	struct launcher_view view = launcher_viewport();

	/* Observe an actual slide away from the clock. Including the view
	 * coordinate lets the script distinguish a slide from an aperture. */
	if (!launcher_animating() || !view.x)
		return;
	sim_echo("interrupt at %d %d\n", view.x, view.y);
	lv_timer_delete(timer);
	profile_input();
	crown_press();
	wm_crown_key(false);
}

int32_t sim_sheet_top(void)
{
	return tr_sheet_top();
}

bool sim_cmd(const char *cmd, const char *args, int *rc)
{
	*rc = 0;
#ifdef CONFIG_JANUS_RESOURCE_EDITOR
	if (!strcmp(cmd, "resource_check")) {
		*rc = resource_check();
		sim_echo("resource check: %d\n", *rc);
		return true;
	}
#endif
	if (!strcmp(cmd, "tree"))
		cmd_tree();
	else if (!strcmp(cmd, "targets"))
		cmd_targets();
	else if (!strcmp(cmd, "threads"))
		cmd_threads();
	else if (!strcmp(cmd, "mem"))
		cmd_mem();
	else if (!strcmp(cmd, "clock"))
		return sim_clock_cmd(args);
#ifdef CONFIG_JANUS_PRELOAD_LEDGER
	else if (!strcmp(cmd, "gui") && !strcmp(args, "staging"))
		cmd_gui_staging();
	else if (!strcmp(cmd, "gui") && !strncmp(args, "staging hold ", 13))
		return cmd_gui_hold(args + 13);
#endif
	else if (!strcmp(cmd, "monitors")) {
		bool show = !strcmp(args, "show");

		if (!show && strcmp(args, "hide"))
			return false;
#if LV_USE_SYSMON && LV_USE_PERF_MONITOR && !LV_USE_PERF_MONITOR_LOG_MODE
		if (show)
			lv_sysmon_show_performance(NULL);
		else
			lv_sysmon_hide_performance(NULL);
#endif
#if LV_USE_SYSMON && LV_USE_MEM_MONITOR
		if (show)
			lv_sysmon_show_memory(NULL);
		else
			lv_sysmon_hide_memory(NULL);
#endif
	} else if (!strcmp(cmd, "launcher")) {
		if (!strcmp(args, "reclaim")) {
			launcher_reclaim();
			return true;
		}
		if (!strcmp(args, "viewport")) {
			struct launcher_view v = launcher_viewport();

			sim_echo("grid %d %d zoom %d preview %d\n", v.x, v.y, v.zoom, v.preview);
			return true;
		}
		if (!strncmp(args, "at ", 3)) {
			lv_timer_t *timer = lv_timer_create(wait_for_zoom, 8, NULL);

			if (timer) {
				wait_zoom = atoi(args + 3);
				lv_timer_set_repeat_count(timer, 250);
			}
			return true;
		}
		if (!strcmp(args, "standby")) {
			struct launcher_standby_stats s = launcher_standby_read();
			sim_echo("standby built %u hits %u missed %u bytes %u\n", s.built, s.hits,
				 s.missed, s.bytes);
			return true;
		}
		if (!strcmp(args, "cache")) {
			struct launcher_cache_stats s = launcher_cache_read();

			sim_echo("icons used %u peak %u entries %u hits %u misses %u\n", s.used,
				 s.peak, s.entries, s.hits, s.misses);
			return true;
		}
		/* The crown itself is the crown command's; these two time an event to the
		 * guest's clock */
		profile_input();
		if (!strcmp(args, "interrupt")) {
			lv_timer_t *timer = lv_timer_create(interrupt_motion, 8, NULL);
			if (timer) {
				lv_timer_set_repeat_count(timer, 250);
				sim_echo("interrupt armed\n");
			}
		} else if (!strcmp(args, "reverse")) {
			lv_timer_t *timer = lv_timer_create(reverse_dial, 8, NULL);
			const struct wm_input event = { .kind = WM_INPUT_CROWN_TURN,
							.steps = 12,
							.phases = 48 };

			if (timer) {
				lv_timer_set_repeat_count(timer, 250);
				crown(&event);
			}
		} else
			return false;
	} else if (!strcmp(cmd, "crown")) {
		struct wm_input event = { .kind = WM_INPUT_CROWN_TURN, .steps = atoi(args) };

		if (!*args)
			return false;
		profile_input();
		if (!strcmp(args, "up")) {
			wm_crown_key(false);
			sim_echo("crown up\n");
			return true;
		}
		if (!strcmp(args, "press") || !strcmp(args, "down")) {
			crown_press();
			if (*args == 'p')
				wm_crown_key(false);
			return true;
		}
		if (!strncmp(args, "phase ", 6))
			event.phases = atoi(args + 6);
		else
			/* As the port counts them without a phase axis */
			event.phases = LV_CLAMP(-20, event.steps, 20) * WM_CROWN_DETENT;
		crown(&event);
	} else if (!strcmp(cmd, "side")) {
		if (!strcmp(args, "down")) {
			wm_side_key(true);
			sim_echo("side down\n");
			return true;
		}
		if (strcmp(args, "press") && strcmp(args, "up"))
			return false;
		profile_input();
		side_press();
		wm_side_key(false);
		if (*args == 'u')
			sim_echo("side up\n");
	} else if (!strcmp(cmd, "frames")) {
		struct frame_stats s;

#ifdef CONFIG_JANUS_GUI_PROFILE
		if (!strcmp(args, "raw")) {
			uint32_t end = ui_trace_next();

			for (uint32_t i = end - 256; i != end; i++) {
				struct ui_sample t;

				if (ui_trace_read(i, &t))
					sim_echo("trace %u %u %s %u %u\n", t.sequence, t.tick,
						 ui_trace_name(t.stage), t.us, t.value);
			}
		}
		for (int i = 0; i < UI_STAGES; i++) {
			struct ui_total t = ui_trace_total(i);

			if (t.count)
				sim_echo("stage %s n %u us %llu max %u value %llu\n",
					 ui_trace_name(i), t.count, (unsigned long long)t.us,
					 t.worst, (unsigned long long)t.value);
		}
#endif
		s = profile_read(true);

		sim_echo("frames %u span_ms %u p95_us %u p99_us %u worst_us %u "
			 "flush_us %u input_us %u\n",
			 s.frames, s.span, s.p95, s.p99, s.worst, s.flush, s.input);
		sim_echo("gap_us %u %u %u %u missed %u over %u "
			 "wait_us %u input_p95_us %u samples %u\n",
			 s.interval50, s.interval95, s.interval99, s.interval_max, s.missed,
			 s.over_budget, s.flush_wait, s.input95, s.input_count);
		sim_echo("used_peak lv %zu %zu heap %zu %zu kernel %zu %zu\n", s.lv_used, s.lv_peak,
			 s.heap_used, s.heap_peak, s.kernel_used, s.kernel_peak);
	} else if (!strcmp(cmd, "power_menu"))
		*rc = wm_power_open();
	else if (!strcmp(cmd, "idle"))
		*rc = cmd_idle(args);
	else if (!strcmp(cmd, "light"))
		wm_display_light();
#ifndef CONFIG_JANUS_COMPANION
	else if (!strcmp(cmd, "phone"))
		*rc = fake_phone_cmd(args);
#endif
#ifdef CONFIG_JANUS_USAGE
	else if (!strcmp(cmd, "usage"))
		*rc = cmd_report(cmd, args);
#endif
#ifdef CONFIG_JANUS_MOTION_REPLAY
	else if (!strcmp(cmd, "replay"))
		*rc = cmd_report(cmd, args);
#endif
#ifdef CONFIG_JANUS_PULSE_RECORD
	else if (!strcmp(cmd, "pulse"))
		*rc = cmd_report(cmd, args);
#endif
#ifdef CONFIG_JANUS_RECORD
	else if (!strcmp(cmd, "record"))
		*rc = cmd_report(cmd, args);
#endif
	else if (!strcmp(cmd, "wm"))
		cmd_wm();
	else if (!strcmp(cmd, "notice"))
		*rc = cmd_notice(args);
	else if (!strcmp(cmd, "echo"))
		sim_echo("%s\n", args);
	else if (!strcmp(cmd, "uptime"))
		sim_echo("uptime: %u ms\nmachine: %u ms\n", (unsigned int)osal_time_ms(),
			 (unsigned int)sys_read32(FPGAIO_CLK100HZ) * 10);
	else if (!strcmp(cmd, "log"))
		*rc = sim_cmd_log(args);
	else if (!strcmp(cmd, "logram"))
		*rc = sim_cmd_logram(args);
	else if (!strcmp(cmd, "pixel"))
		*rc = cmd_pixel(args);
	else if (!strcmp(cmd, "sysfile"))
		*rc = cmd_sysfile(args);
	else if (!strcmp(cmd, "sysdir"))
		*rc = cmd_sysdir(args);
	else if (!strcmp(cmd, "crash"))
		cmd_crash();
	else if (!strcmp(cmd, "hang"))
		cmd_hang();
	else if (!strcmp(cmd, "stall"))
		*rc = cmd_stall(args);
#ifdef CONFIG_JANUS_SERVICES
	else if (!strcmp(cmd, "battery"))
		*rc = cmd_power(sim_cmd_battery(args));
	else if (!strcmp(cmd, "charger"))
		*rc = cmd_power(sim_cmd_charger(args));
	else if (!strcmp(cmd, "health"))
		*rc = cmd_health(args);
#ifdef CONFIG_SENSOR_SIM_PULSE
	else if (!strcmp(cmd, "heart"))
		*rc = cmd_heart(args);
#endif
	else if (!strcmp(cmd, "steps"))
		*rc = cmd_steps(args);
	else if (!strcmp(cmd, "erase_user"))
		*rc = cmd_erase_user();
	else if (!strcmp(cmd, "flush_user"))
		*rc = cmd_flush_user();
	else if (!strcmp(cmd, "post_full"))
		*rc = cmd_post_full(args);
#endif
#ifdef CONFIG_JANUS_NAND_SIM
	else if (!strcmp(cmd, "nand"))
		*rc = cmd_nand(args);
#endif
	else
		return cmd_dc(cmd, args, rc);
	return true;
}
