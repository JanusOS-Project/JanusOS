// SPDX-License-Identifier: GPL-3.0-only
/*
 * Copyright (c) 2026 Troy Mitchell <me@troy-y.org>
 *
 * JBM's debug commands on QEMU, from a script or the web page, in place
 * of JanusOS's (ports/sim/sim_cmd.h):
 *   echo ...         print the rest of the line
 *   uptime           "uptime: N ms"
 *   mem              the heaps, LVGL's pool and the threads' stacks, as JanusOS's "mem"
 *   log MODULE LEVEL a module's level, as JanusOS's "log"
 *   logram [crash]   the log RAM, as JanusOS's "logram"
 *   stall            the gui thread blocks for good, as JanusOS's "stall"
 *   battery PCT [charging|full|keep]
 *                    the fake battery's charge, and whether it is on the charger, as JanusOS's
 *                    "battery"
 *   charger [regs|off|charging|full]
 *                    the charger alone, or its registers, as JanusOS's "charger"
 *   touch            "touch: N transfers, N frames, N resets, N without its supply", what was done
 *                    to the touch controller since the start
 *   touch well|silent|garbage|stuck|no-panel
 *                    what is broken about it from the next start on: it does not answer, answers
 *                    nonsense whatever resets it, or holds the bus; or the panel does not come up,
 *                    which has its supply
 *   screen           "screen: NAME", what JBM shows, and a client's number while it is asked
 *                    about
 *   send_janus NAME [unplug]
 *                    the web page sends a package, as the recording NAME has it (link_sim.c),
 *                    the charger unplugged once its first bytes are written if unplug:
 *                    good, code-only (JanusOS without its /sys), JBM (JBM's
 *                    own update), ram (a program to load into RAM), restart (the link drops,
 *                    and it is sent again), abort, refused, pick-promax-good,
 *                    pick-promaxplus-refused (a model picked first), stop-abort (the web
 *                    page's Stop: the menu asked for, then the abort). "file" is the
 *                    recording of a package as it is given out, too large to be built in: the
 *                    file FLASH.rec beside the bridge's flash file (tools/release/install.py)
 *   backup_pull [drop PAGE]
 *                    the web page reads the backup offered, connecting first if it is not,
 *                    the link lost at PAGE if given
 *   link_down, link_up
 *                    the web page gone, or connected again, as Bluetooth's link (link_sim.c)
 *   client new|gone  a client connected that the user has not allowed, or gone again
 *   client ask [NUMBER]
 *                    one that asks to be: the number to compare, any if not given
 *   remote_view      "link: view ...", JBM's screen as the web page is sent it
 *   link_log [FROM]  the web page's log window, over the protocol (link_sim.c): subscribed
 *                    from the log's byte FROM, 0 if not given, "new" for what comes next only:
 *                    "link_log: session S, bytes O to E held", each line it is sent after
 *                    "web| ", "link_log: N bytes lost" where a gap is, and "link_log: crash of
 *                    session N, PROGRAM, kind K, thread T, N stack bytes" or "link_log: no
 *                    crash"; "link_log: not ready" without a log RAM
 *   link_shell LINE  the web page's command line, over the protocol (link_sim.c): LINE run,
 *                    "link_shell: returned R" (", cut" if the output was), then each line it
 *                    printed after "sh| "; "link_shell: no shell" for a build without one
 *   link_info        the web page's DEVICE_INFO, over the protocol (link_sim.c): "link_info:
 *                    version V, N bytes, model M, program P, flags 0xF"
 *   remote_answer NAME [SCREEN]
 *                    the web page's button NAME: cancel, restore, boot,
 *                    install, backup, reboot, shut_down, to_menu, the answers of view.h;
 *                    restore_item, the menu's restore item; allow or refuse, which are not the
 *                    page's to give; or a number, as sent; given on screen SCREEN, the one shown
 *                    if not given
 *   from0 N          the boot state's count of JBM's starts not up set to N, 0 to 7, as
 *                    starts that did not come up leave it (jbm/start/fallback.h)
 *   remote_answer2 A B
 *                    the web page's button A, as remote_answer, and then a tap on the watch's
 *                    button B (view.h's answers only), both before JBM looks
 * A JBM with a radio (jbm/boards/mps2_radio.conf) has none of those that act for the web page.
 */
#include "sim_cmd.h"

#include "dfu/dfu.h"
#include "jbm/session/view.h"
#include "link_sim.h"
#include "touch_sim.h"
#include "jbm/front/remote.h"

#include "boot/state.h"
#include "lvgl.h"
#include "osal/osal.h"

#include <zephyr/kernel.h>
#include <zephyr/sys/byteorder.h>
#include <zephyr/sys/util.h>

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

/*
 * The web page's log window: where the next byte is expected, the end JBM gives if
 * only what comes next was asked for, and whether a line has begun
 */
static struct {
	uint64_t next;
	bool only_new, mid_line;
} s_web;

static void web_message(uint16_t id, const uint8_t *body, size_t len)
{
	uint64_t seq;

	switch (id) {
	case 0x91:
		if (len < 24 || sys_get_le16(body) != 0) {
			sim_echo("link_log: not ready (%u)\n", len >= 2 ? sys_get_le16(body) : 0);
			return;
		}
		if (s_web.only_new)
			s_web.next = sys_get_le64(&body[16]);
		sim_echo("link_log: session %u, bytes %llu to %llu held\n",
			 (unsigned int)sys_get_le32(&body[4]),
			 (unsigned long long)sys_get_le64(&body[8]),
			 (unsigned long long)sys_get_le64(&body[16]));
		return;
	case 0x92:
		if (len < 8)
			return;
		seq = sys_get_le64(body);
		if (seq > s_web.next) {
			if (s_web.mid_line)
				sim_echo("\n");
			sim_echo("link_log: %llu bytes lost\n",
				 (unsigned long long)(seq - s_web.next));
			s_web.mid_line = false;
		}
		for (size_t i = 8; i < len; i++) {
			if (!s_web.mid_line)
				sim_echo("web| ");
			sim_echo("%c", body[i]);
			s_web.mid_line = body[i] != '\n';
		}
		s_web.next = seq + len - 8;
		return;
	case 0x94:
		if (s_web.mid_line)
			sim_echo("\n");
		s_web.mid_line = false;
		if (len < 4 || sys_get_le16(body) != 0)
			sim_echo("link_log: crash not ready\n");
		else if (len < 4 + 120)
			sim_echo("link_log: no crash\n");
		else
			sim_echo("link_log: crash of session %u, %.24s, kind %u, thread %.16s, "
				 "%u stack bytes\n",
				 (unsigned int)sys_get_le32(&body[4]), (const char *)&body[4 + 16],
				 (unsigned int)sys_get_le32(&body[4 + 4]),
				 (const char *)&body[4 + 40],
				 (unsigned int)sys_get_le32(&body[4 + 116]));
		return;
	default:
		return;
	}
}

static int cmd_link_log(const char *args)
{
	uint64_t from = 0;
	int rc;

	if (!strcmp(args, "new"))
		from = DFU_LOG_NEW;
	else if (*args != '\0')
		from = strtoull(args, NULL, 0);
	s_web.next = from == DFU_LOG_NEW ? 0 : from;
	s_web.only_new = from == DFU_LOG_NEW;
	s_web.mid_line = false;
	rc = link_sim_log(from, web_message);
	if (rc != 0)
		sim_echo_error("link_log: no link (%d)\n", rc);
	return rc ? -1 : 0;
}

static void shell_result(uint16_t id, const uint8_t *body, size_t len)
{
	bool line_start = true;

	if (id != 0x96)
		return;
	if (len < 8 || sys_get_le16(body) != 0) {
		sim_echo("link_shell: no shell (%u)\n", len >= 2 ? sys_get_le16(body) : 0);
		return;
	}
	sim_echo("link_shell: returned %d%s\n", (int)sys_get_le32(&body[2]),
		 body[6] ? ", cut" : "");
	for (size_t i = 8; i < len; i++) {
		if (body[i] == '\r')
			continue;
		if (line_start)
			sim_echo("sh| ");
		sim_echo("%c", body[i]);
		line_start = body[i] == '\n';
	}
	if (!line_start)
		sim_echo("\n");
}

static int cmd_link_shell(const char *args)
{
	int rc = link_sim_shell(args, shell_result);

	if (rc != 0)
		sim_echo_error("link_shell: no link (%d)\n", rc);
	return rc ? -1 : 0;
}

/* DEVICE_INFO_RSP: its version, model, program and flags, past the version 4's geometry */
static void info_result(uint16_t id, const uint8_t *body, size_t len)
{
	if (id != 0x89)
		return;
	if (len < 4 || sys_get_le16(body) != 0) {
		sim_echo("link_info: not ready (%u)\n", len >= 2 ? sys_get_le16(body) : 0);
		return;
	}
	sim_echo("link_info: version %u, %u bytes, model %.24s, program %u, flags 0x%02x\n",
		 sys_get_le16(&body[2]), (unsigned int)len, (const char *)&body[4],
		 len > 69 ? body[69] : 0, len > 348 ? body[348] : 0);
}

static int cmd_link_info(void)
{
	int rc = link_sim_info(info_result);

	if (rc != 0)
		sim_echo_error("link_info: no link (%d)\n", rc);
	return rc ? -1 : 0;
}

static const char *const s_screens[] = {
	[JBM_CHECKING] = "checking",
	[JBM_BACKING_UP] = "backing_up",
	[JBM_PREPARING] = "preparing",
	[JBM_WAITING] = "waiting",
	[JBM_RECEIVING] = "receiving",
	[JBM_VERIFYING] = "verifying",
	[JBM_TRYING] = "trying",
	[JBM_MENU] = "menu",
	[JBM_POWER_OFF] = "power_off",
	[JBM_ERROR] = "error",
	[JBM_RESTORE_ASK] = "restore_ask",
	[JBM_RESTORING] = "restoring",
	[JBM_RESTORE_REFUSED] = "restore_refused",
	[JBM_RESTORE_FAILED] = "restore_failed",
	[JBM_TRYING_SELF] = "trying_self",
	[JBM_RECEIVING_SELF] = "receiving_self",
	[JBM_ERASING] = "erasing",
	[JBM_CLIENT_ASK] = "client_ask",
};

/* The web page's answers by name, as remote_answer takes them */
static const struct {
	const char *name;
	unsigned int a;
} s_answers[] = {
	{ "cancel", JBM_CANCEL },
	{ "restore", JBM_RESTORE },
	{ "boot", JBM_BOOT },
	{ "install", JBM_INSTALL },
	{ "backup", JBM_BACKUP },
	{ "reboot", JBM_REBOOT },
	{ "shut_down", JBM_SHUT_DOWN },
	{ "to_menu", JBM_TO_MENU },
	{ "allow", JBM_ALLOW },
	{ "refuse", JBM_REFUSE },
	{ "restore_item", REMOTE_RESTORE_ITEM },
};

/* An answer by name or number: its value, or -1 */
static int answer_of(const char *name)
{
	unsigned long n;
	char *end;

	for (size_t i = 0; i < ARRAY_SIZE(s_answers); i++) {
		if (!strcmp(name, s_answers[i].name))
			return (int)s_answers[i].a;
	}
	n = strtoul(name, &end, 0);
	if (end == name || *end != '\0' || n > 255) {
		sim_echo_error("remote_answer: '%s' is no answer\n", name);
		return -1;
	}
	return (int)n;
}

/*
 * "remote_answer2 A B": the scheduler held across both, so that JBM's thread, woken
 * by the first, takes neither before the second is in, as two in the one poll would be
 */
static int cmd_answer2(const char *args)
{
	char a[24], b[24];
	int x, y;

	if (sscanf(args, "%23s %23s", a, b) != 2) {
		sim_echo_error("remote_answer2: expected A B\n");
		return -1;
	}
	x = answer_of(a);
	y = answer_of(b);
	if (x < 0 || y < JBM_CANCEL || y > JBM_TO_MENU)
		return -1;
	k_sched_lock();
	link_sim_answer((unsigned int)x, -1);
	session_answer((enum jbm_answer)y);
	k_sched_unlock();
	return 0;
}

/* "remote_answer NAME [SCREEN]", NAME or a number */
static int cmd_answer(const char *args)
{
	char name[24];
	unsigned int screen;
	int scr = -1, n;

	switch (sscanf(args, "%23s %u", name, &screen)) {
	case 2:
		scr = (int)screen;
		break;
	case 1:
		break;
	default:
		sim_echo_error("remote_answer: expected NAME [SCREEN]\n");
		return -1;
	}
	n = answer_of(name);
	if (n < 0)
		return -1;
	/* What JBM said is printed, for the script to check */
	link_sim_answer((unsigned int)n, scr);
	return 0;
}

/* "client new", "client gone" and "client ask [NUMBER]" */
static int cmd_client(const char *args)
{
	/* Any six figures, and not the same ones each time */
	unsigned int number = osal_time_ms() * 7919u % 1000000u;
	int rc = 0;

	if (!strcmp(args, "new")) {
		link_sim_client();
	} else if (!strcmp(args, "gone")) {
		link_sim_connect(false);
	} else if (!strcmp(args, "ask") || !strncmp(args, "ask ", 4)) {
		(void)sscanf(args, "ask %u", &number);
		rc = link_sim_ask(number % 1000000u);
		if (rc != 0)
			sim_echo_error("client: cannot ask, no link yet\n");
	} else {
		sim_echo_error("client: expected new, gone or ask [NUMBER]\n");
		rc = -1;
	}
	return rc ? -1 : 0;
}

/* "from0 N" */
static int cmd_from0(const char *args)
{
	struct boot_state bs;
	unsigned int n;

	if (sscanf(args, "%u", &n) != 1 || n > 7) {
		sim_echo_error("from0: expected N (0 to 7)\n");
		return -1;
	}
	if (boot_state_get(&bs) != 0) {
		sim_echo_error("from0: no boot state\n");
		return -1;
	}
	bs.from0 = (uint8_t)n;
	return boot_state_set(&bs) == 0 ? 0 : -1;
}

static void mem_line(const char *text, void *user)
{
	ARG_UNUSED(user);
	sim_echo("mem: %s\n", text);
}

/* "mem" */
static void cmd_mem(void)
{
	lv_mem_monitor_t m;

	osal_mem_report(mem_line, NULL);
	lv_mem_monitor(&m);
	sim_echo("mem: lvgl: %u of %u bytes used, %u at most, %u%% fragmented\n",
		 (unsigned int)(m.total_size - m.free_size), (unsigned int)m.total_size,
		 (unsigned int)m.max_used, (unsigned int)m.frag_pct);
}

/*
 * What the page does over the simulated link, which a JBM with a radio is built without
 * (jbm/boards/mps2_radio.conf): there a phone does it
 */
static bool link_cmd(const char *cmd, const char *args, int *rc)
{
	if (!strcmp(cmd, "send_janus")) {
		*rc = link_sim_send(args);
	} else if (!strcmp(cmd, "backup_pull")) {
		unsigned int page;

		link_sim_pull(sscanf(args, "drop %u", &page) == 1 ? page : UINT32_MAX);
	} else if (!strcmp(cmd, "link_down") || !strcmp(cmd, "link_up")) {
		link_sim_connect(!strcmp(cmd, "link_up"));
	} else if (!strcmp(cmd, "client")) {
		*rc = cmd_client(args);
	} else if (!strcmp(cmd, "remote_view")) {
		link_sim_view();
	} else if (!strcmp(cmd, "remote_answer")) {
		*rc = cmd_answer(args);
	} else if (!strcmp(cmd, "remote_answer2")) {
		*rc = cmd_answer2(args);
	} else if (!strcmp(cmd, "link_log")) {
		*rc = cmd_link_log(args);
	} else if (!strcmp(cmd, "link_shell")) {
		*rc = cmd_link_shell(args);
	} else if (!strcmp(cmd, "link_info")) {
		*rc = cmd_link_info();
	} else {
		return false;
	}
	return true;
}

int32_t sim_sheet_top(void)
{
	return -1;
}

bool sim_cmd(const char *cmd, const char *args, int *rc)
{
	struct jbm_view v;
	bool linked;

	*rc = 0;
	if (!strcmp(cmd, "echo")) {
		sim_echo("%s\n", args);
	} else if (!strcmp(cmd, "uptime")) {
		sim_echo("uptime: %u ms\n", (unsigned int)osal_time_ms());
	} else if (!strcmp(cmd, "mem")) {
		cmd_mem();
	} else if (!strcmp(cmd, "log")) {
		*rc = sim_cmd_log(args);
	} else if (!strcmp(cmd, "logram")) {
		*rc = sim_cmd_logram(args);
	} else if (!strcmp(cmd, "stall")) {
		sim_echo("stall: now\n");
		osal_sleep_ms(OSAL_WAIT_FOREVER);
	} else if (!strcmp(cmd, "battery")) {
		*rc = sim_cmd_battery(args);
	} else if (!strcmp(cmd, "charger")) {
		*rc = sim_cmd_charger(args);
	} else if (!strcmp(cmd, "touch")) {
		*rc = touch_sim_cmd(args);
	} else if (!strcmp(cmd, "screen")) {
		char blocks[32] = "";

		session_view(&v);
		if (v.screen == JBM_ERASING)
			snprintf(blocks, sizeof(blocks), " %u of %u blocks", v.done, v.total);
		if (v.screen == JBM_CLIENT_ASK)
			snprintf(blocks, sizeof(blocks), " %06u", (unsigned int)v.number);
		/* Kept up to date only where a screen says it */
		linked = v.linked || (v.screen != JBM_WAITING && v.screen != JBM_BACKING_UP);
		sim_echo("screen: %s %d%%%s%s\n", s_screens[v.screen], v.percent,
			 linked ? "" : " unlinked", blocks);
	} else if (!IS_ENABLED(CONFIG_BT) && link_cmd(cmd, args, rc)) {
		return true;
	} else if (!strcmp(cmd, "from0")) {
		*rc = cmd_from0(args);
	} else {
		return false;
	}
	return true;
}
