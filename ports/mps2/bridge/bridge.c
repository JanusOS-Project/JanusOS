// SPDX-License-Identifier: GPL-3.0-only
/*
 * Copyright (c) 2026 Troy Mitchell <me@troy-y.org>
 *
 * The screen of the mps2 port, on the host. It starts QEMU with the board's RAM in a file under
 * /dev/shm that it maps too, so it reads the frame buffer without copying it through the
 * emulated machine, and writes the page's touch points and its answers to the board's boxes
 * into the same RAM (../screen_link.h). UART1 is a socket to it, carrying the short lines of
 * ../screen.c; UART0, the console, is QEMU's stdio and comes out on our stdout.
 *
 * The pages' status is JSON, sent whole as anything in it changes:
 *   {"w":W,"h":H,"corner":RADIUS,"watch":{NAME:"FIELD=VALUE ...", ...}}
 * watch has the values the board has told ("V NAME FIELD=VALUE ...", ../screen.c) since it
 * started, and of the bridge itself "screen", dark=0|1, and "bridge", sys_broken=0|1. The page
 * takes "program" for the sign that the firmware is up. {"restarting":true} is the last status
 * before the bridge starts over.
 *
 * The board's flash is a file, which the firmware reads and writes through semihosting
 * (boards/janus/mps2/). Before QEMU starts, the /sys image of the build goes into it, where it
 * differs (ports/host/sysflash.c); the rest, /user among it, is kept from one run to the next.
 * The firmware opens it as flash.bin in the directory QEMU runs in, which is a directory of our
 * own with a link of that name to the file. The retained memory of a program that has some
 * (janus,sim-retained) is a file next to it, FLASH.reg, linked there as retained.bin: always, so
 * that one that is not there yet is made by the first program that opens it, and by no other. A
 * recording of a package for JBM to be sent, too large to be built into it (jbm/sim/link_sim.c,
 * "send_janus file"), is a file FLASH.rec, linked there as package.rec.
 *
 * Options for every use:
 *   --flash FILE   the flash file, flash.bin in the firmware's build directory by default
 *   --sys-img FILE the /sys image, the build directory's sys.img by default
 *   --sys-broken   /sys all 0xff instead, as a damaged partition that cannot be mounted; so does
 *                  a file FLASH.sys_broken next to the flash file, which the page's
 *                  "sys_break" makes and "sys_fix" removes, each starting it all over
 *   --no-sys       nothing put into /sys: a missing flash file is made the fake NAND's, all
 *                  erased, and an existing one left as it is, for a program that does not mount
 *                  /sys, as Janus Boot Manager (jbm/)
 *   --qemu PATH    the QEMU to run
 *   --host-clock   run --shot or --script by the host's clock, as the page does
 *   --shift N      for --shot or --script by the board's clock: an instruction takes 2^N ns, N
 *                  from 0 to 5 and 2 by default. With 4 the board draws about as slowly as the
 *                  watch, whose memory QEMU knows nothing of
 *   --no-reboot    end QEMU where the board resets, with status 0, instead of starting the
 *                  firmware over: for a host that decides what runs next, as the boot loader of
 *                  the watch does (jbm/tests/boot_chain.py). A script that comes to its end
 *                  first ends the bridge without a line of QEMU's exit
 *   --ram FILE     the board's RAM, all of it, kept in FILE from one run to the next, as a reset
 *                  keeps it: for --no-reboot. Without the file, or without this, it begins as 0
 *   --hci WHERE    a Bluetooth controller for a firmware built with a radio
 *                  (main/boards/mps2_radio.conf): HCI in H4 packets on the board's third serial
 *                  line, UART2. WHERE is HOST:PORT, a server of HCI over TCP, or the path of a
 *                  Unix socket, and has a "/" then. Or the path of a directory with hci.in and
 *                  hci.out in it, for a firmware whose controller is janus,sim-hci
 *                  (drivers/bluetooth/hci_sim_semihost.c), many times as fast. The controller goes
 *                  by the host's clock, and so the board does too (--host-clock)
 *
 *   janus_bridge [--serve [ADDR:]PORT] [--qemu PATH] FIRMWARE.elf
 *       show the screen on a web page (ports/host/serve.c), and send its input and the page's
 *       commands to the board; the page's "R" starts it all over, QEMU and the firmware too
 *   janus_bridge --shot FILE [--qemu PATH] FIRMWARE.elf
 *       no page: once the screen has been still for a moment, save it as a PNG, say how many
 *       pixels are lit, and at most were in any frame the board showed until then, and stop
 *   janus_bridge --script FILE [--qemu PATH] FIRMWARE.elf
 *       no page: once the screen has been still for a moment, send the board FILE's lines as the
 *       page would send them, "wait MS" between them, and stop at its end; # starts a comment.
 *       "until MS TEXT" waits for a line of the console with TEXT in it, at most MS, and fails
 *       the run if none comes. "shot FILE" saves the current frame and continues the script.
 *       "type TEXT" types TEXT on the console, without an end of line.
 *       {w} and {h} in a line are the screen's size, and {w-64}, {h/2} or {w*220+512/1024} what is
 *       worked out from it in whole numbers, one step after another from the left: for a place
 *       that goes by an edge or the middle, on a board of any size
 *       "-" for FILE takes the lines from standard input as they come, and ends with it: for a
 *       program that decides what to send by what the board does (tools/companion/phone.py). By
 *       the host's clock only, as the board's would stand still between two lines
 *
 * Shots and scripts go by the board's clock (../screen_link.h), so that a run does the same on
 * a busy host as on an idle one. QEMU counts the guest's instructions for its time and skips the
 * time the guest sleeps. The board asks for the script's next line once a "wait" is over, and
 * its clock stands still until the answer: every MS above is the board's, and a line is taken by
 * one turn of the board's gui loop, as are points that follow each other. A board that asks for
 * nothing more fails the run after BOARD_TIMEOUT_MS of the host's.
 */
#ifndef _GNU_SOURCE
#define _GNU_SOURCE
#endif

#include "screen_link.h"
#include "serve.h"
#include "shot.h"
#include "sys_layout.h"
#include "sysflash.h"

#include <ctype.h>
#include <errno.h>
#include <fcntl.h>
#include <libgen.h>
#include <limits.h>
#include <poll.h>
#include <signal.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/mman.h>
#include <sys/prctl.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <sys/un.h>
#include <sys/wait.h>
#include <time.h>
#include <unistd.h>

/* The machine's RAM, where the board puts its data */
#define RAM_BASE 0x80000000u
#define RAM_SIZE (16u * 1024 * 1024)
/* One to the board and the end of a line of the script */
#define LINE_LEN (SCREEN_LINE_LEN + 2)
/* --shot: the screen counts as done once nothing has changed for this long */
#ifdef JANUS_SYSMON
/* The overlay updates every 300 ms, even on an idle screen. */
#define SHOT_STILL_MS 100
#else
#define SHOT_STILL_MS 500
#endif
#define SHOT_TIMEOUT_MS 30000
/*
 * By the host's clock: a board that has sent nothing for this long is taken to hang. Below the 60 s
 * most tests have, so that the log says so.
 */
#define BOARD_TIMEOUT_MS 45000
/*
 * The board's time by its instructions: 2^2 ns each, 250 MHz at one a cycle, about the watch's
 * Cortex-M33 (--shift). Its sleeps take no time of the host's.
 */
#define BOARD_SHIFT 2
#define SHIFT_MAX   5
/* The screen's rounded corners: the page draws them, and screenshots mark them */
#define SCREEN_CORNER 60
/* The board's values kept for the pages, more than the programs have */
#define VALUES 16

struct line_buf {
	char text[LINE_LEN];
	size_t len;
	bool too_long;
};

/* One of the board's values, as its last "V" line has it */
struct value {
	char name[32];
	char text[SCREEN_LINE_LEN];
};

static const char *s_shot;
static FILE *s_script;
/* A line of the script read ahead, for the next turn; empty if none */
static char s_script_line[LINE_LEN];
/* Whether the script has started and has ended, and when its next line goes, by script_ms() */
static bool s_script_on, s_script_ended;
static uint32_t s_script_at;
/*
 * What the script's "until" waits for on the console, if anything, how long, and whether
 * run_turn() has started that time
 */
static char s_until[LINE_LEN];
static uint32_t s_until_ms, s_until_by;
static bool s_until_timed;
/* The console's line so far, for "until" */
static struct line_buf s_console_in;
/*
 * By the board's clock (--shot and --script): the FIFO of the answers, the board's time when it
 * last asked for more of the script, over its restarts, the part of it from before the last one,
 * whether it waits for the answer, and the answer. s_heard is when it last sent a line, by the
 * host's clock.
 */
static bool s_paced;
static int s_answers = -1;
static uint32_t s_board_ms, s_board_base;
static bool s_asked;
static struct screen_answer s_answer;
static uint32_t s_heard;
static pid_t s_qemu = -1;
static char s_shm_path[PATH_MAX];
static char s_sock_path[108];
/*
 * The board's flash file, --flash's or flash.bin in the firmware's build directory, and whether
 * its /sys is to be made broken (--sys-broken): both set in main() before flash_setup() reads
 * them, which happens before QEMU starts, so before the board's first line and any page
 */
static char s_flash[PATH_MAX + 16];
static bool s_sys_broken;
static bool s_no_sys;
/* QEMU ends where the board resets (--no-reboot) */
static bool s_no_reboot;
/* The board's RAM is the caller's file (--ram), and stays */
static bool s_keep_ram;
/* The controller's socket, as QEMU takes it, or its files' directory (--hci); empty for none */
static char s_hci[PATH_MAX + 32];
static char s_hci_dir[PATH_MAX];
/* The script comes from standard input, a line at a time (--script -) */
static bool s_script_live;
/* The time of an instruction (--shift) */
static int s_shift = BOARD_SHIFT;
/*
 * The directory QEMU runs in, and the links in it to the flash file, the retained memory's, the
 * recorded package's, and the controller's two
 */
static char s_run_dir[64];
static char s_flash_link[80];
static char s_retained_link[80];
static char s_package_link[80];
#define HCI_FILES 2
static char s_hci_links[HCI_FILES][80];
static char s_answers_path[96];
static const uint8_t *s_ram;
/* In s_ram, once the board has said where; the only part of it we write */
static struct screen_link *s_link;
/* Boxes copied, as s_link->copied has it */
static uint32_t s_copied;
/*
 * Points from the page that wait for room in the board's ring, oldest first: none is merged or
 * dropped, however far behind the board is. s_waited counts those that could not go straight in,
 * since the ring last had room for all.
 */
static struct screen_point *s_pending;
static size_t s_npending, s_pending_cap;
static unsigned long s_waited;
static int s_listen = -1, s_screen = -1, s_console = -1, s_typed = -1;
static struct line_buf s_screen_in;

static uint16_t *s_shadow;
static int s_w, s_h;
static size_t s_fb_off;
static bool s_serving;
static struct value s_values[VALUES];
static int s_nvalues;
static bool s_dark;
static const char *s_serve_where = "8081";
/* The flash file's marker of a broken /sys, s_flash's name with .sys_broken after it */
static char s_sys_marker[PATH_MAX + 32];
static unsigned long s_boxes;
/* The boxes when the last one was looked for, and when a new one was found */
static unsigned long s_boxes_seen;
static uint32_t s_last_box;
/* --shot by the board's clock: the most pixels lit in any whole frame so far */
static unsigned long s_most_lit;

static volatile sig_atomic_t s_stop;

static uint32_t now_ms(void)
{
	struct timespec ts;

	clock_gettime(CLOCK_MONOTONIC, &ts);
	return (uint32_t)(ts.tv_sec * 1000 + ts.tv_nsec / 1000000);
}

/* The clock shots and scripts go by */
static uint32_t script_ms(void)
{
	return s_paced ? s_board_ms : now_ms();
}

static void cleanup(void)
{
	/* First: a board that waits for an answer keeps QEMU from ending until the FIFO closes */
	if (s_answers >= 0) {
		close(s_answers);
		s_answers = -1;
	}
	if (s_qemu > 0) {
		kill(s_qemu, SIGTERM);
		waitpid(s_qemu, NULL, 0);
		s_qemu = -1;
	}
	if (s_shm_path[0] && !s_keep_ram)
		unlink(s_shm_path);
	if (s_sock_path[0])
		unlink(s_sock_path);
	if (s_flash_link[0])
		unlink(s_flash_link);
	if (s_retained_link[0])
		unlink(s_retained_link);
	if (s_package_link[0])
		unlink(s_package_link);
	for (size_t i = 0; i < HCI_FILES; i++) {
		if (s_hci_links[i][0])
			unlink(s_hci_links[i]);
	}
	if (s_answers_path[0])
		unlink(s_answers_path);
	if (s_run_dir[0])
		rmdir(s_run_dir);
}

static void on_signal(int sig)
{
	(void)sig;
	s_stop = 1;
}

/* The board goes on: it has waited for this since its H, D or S. Short enough to go in whole. */
static void answer_send(const char *line, uint32_t wait_ms)
{
	struct screen_answer answer = { .wait_ms = wait_ms };

	snprintf(answer.line, sizeof(answer.line), "%s", line);
	if (write(s_answers, &answer, sizeof(answer)) != (ssize_t)sizeof(answer))
		printf("bridge: %s: %s\n", s_answers_path, strerror(errno));
}

/* A line to the board; the socket is blocking, and lines are short */
static void screen_send(const char *line)
{
	char buf[LINE_LEN + 1];
	int n = snprintf(buf, sizeof(buf), "%s\n", line);
	ssize_t done = 0;

	if (s_screen < 0 || n <= 0 || (size_t)n >= sizeof(buf))
		return;
	while (done < n) {
		ssize_t w = write(s_screen, buf + done, (size_t)(n - done));

		if (w <= 0)
			return;
		done += w;
	}
}

/*
 * The waiting points into the ring, as many as it has room for. The acquire load of tail comes
 * before slots it frees are written, and the release store of head after the points it covers
 * (screen_link.h).
 */
static void points_flush(void)
{
	uint32_t head, tail;
	size_t n = 0;

	if (s_link == NULL || s_npending == 0)
		return;
	head = s_link->head;
	tail = __atomic_load_n(&s_link->tail, __ATOMIC_ACQUIRE);
	while (n < s_npending && head - tail < SCREEN_LINK_POINTS)
		s_link->points[head++ % SCREEN_LINK_POINTS] = s_pending[n++];
	__atomic_store_n(&s_link->head, head, __ATOMIC_RELEASE);
	s_npending -= n;
	memmove(s_pending, s_pending + n, s_npending * sizeof(*s_pending));
	if (s_npending == 0 && s_waited) {
		printf("bridge: the board's touch ring was full, %lu points waited\n", s_waited);
		s_waited = 0;
	}
}

/* A finger's line from the page into the ring: p X Y [T], m X Y [T], r [T] */
static void point_add(const char *line)
{
	struct screen_point pt = { .kind = (uint8_t)line[0] };
	int x = 0, y = 0;

	if (pt.kind != SCREEN_POINT_RELEASE && sscanf(line + 1, "%d %d", &x, &y) != 2) {
		printf("bridge: a point without x and y: %s\n", line);
		return;
	}
	/* The page's points are on its screen, or a little past an edge */
	pt.x = (int16_t)(x < INT16_MIN ? INT16_MIN : x > INT16_MAX ? INT16_MAX : x);
	pt.y = (int16_t)(y < INT16_MIN ? INT16_MIN : y > INT16_MAX ? INT16_MAX : y);
	if (s_npending == s_pending_cap) {
		size_t cap = s_pending_cap ? s_pending_cap * 2 : SCREEN_LINK_POINTS;
		struct screen_point *p = realloc(s_pending, cap * sizeof(*p));

		if (p == NULL) {
			printf("bridge: out of memory, a point is lost\n");
			return;
		}
		s_pending = p;
		s_pending_cap = cap;
	}
	s_pending[s_npending++] = pt;
	points_flush();
	/* The new point is the last to go in: if any wait, it does */
	if (s_npending)
		s_waited++;
}

/* In quotes, for JSON: the board's text may hold a phone's name */
static void json_string(FILE *f, const char *text)
{
	fputc('"', f);
	for (const unsigned char *p = (const unsigned char *)text; *p; p++) {
		if (*p == '"' || *p == '\\')
			fputc('\\', f);
		if (*p < ' ')
			fprintf(f, "\\u%04x", *p);
		else
			fputc(*p, f);
	}
	fputc('"', f);
}

/* What there is to know, to the pages */
static void status_send(void)
{
	char *json = NULL;
	size_t len;
	FILE *f;

	if (!s_serving)
		return;
	f = open_memstream(&json, &len);
	if (f == NULL)
		return;
	fprintf(f, "{\"w\":%d,\"h\":%d,\"corner\":%d,\"watch\":{", s_w, s_h, SCREEN_CORNER);
	for (int i = 0; i < s_nvalues; i++) {
		json_string(f, s_values[i].name);
		fputc(':', f);
		json_string(f, s_values[i].text);
		fputc(',', f);
	}
	fprintf(f, "\"screen\":\"dark=%d\",\"bridge\":\"sys_broken=%d\"}}", s_dark, s_sys_broken);
	if (fclose(f) == 0)
		serve_status(json);
	free(json);
}

/* "NAME FIELD=VALUE ...", from the board */
static void on_value(const char *line)
{
	size_t n = strcspn(line, " ");
	struct value *v = s_values;

	if (n == 0 || n >= sizeof(v->name)) {
		printf("bridge: a value without a name: %s\n", line);
		return;
	}
	while (v < s_values + s_nvalues && (strncmp(v->name, line, n) != 0 || v->name[n]))
		v++;
	if (v == s_values + VALUES) {
		printf("bridge: no room for the value %s\n", line);
		return;
	}
	if (v == s_values + s_nvalues) {
		s_nvalues++;
		snprintf(v->name, sizeof(v->name), "%.*s", (int)n, line);
	}
	snprintf(v->text, sizeof(v->text), "%s", line + n + (line[n] == ' '));
	status_send();
}

/* The board's screen is dark, or lit again: it keeps its last frame, and the watch shows black */
static void on_dark(bool dark)
{
	s_dark = dark;
	if (dark && s_shadow)
		memset(s_shadow, 0, (size_t)s_w * (size_t)s_h * sizeof(*s_shadow));
	status_send();
}

/* A new QEMU, from the firmware's file, comes with the new bridge */
static void start_over(void)
{
	if (s_serving)
		serve_status("{\"restarting\":true}");
	cleanup();
	serve_restart();
}

/*
 * Break /sys, or mend it, for good: the marker next to the flash file says so to every bridge
 * started on that file from now on, the one the restart below makes first. The restart is the
 * one of "R", so that the flash is prepared again before QEMU starts.
 */
static void sys_mark(bool broken)
{
	int fd;

	if (broken) {
		fd = open(s_sys_marker, O_WRONLY | O_CREAT | O_CLOEXEC, 0644);
		if (fd < 0) {
			printf("bridge: %s: %s\n", s_sys_marker, strerror(errno));
			return;
		}
		close(fd);
	} else if (unlink(s_sys_marker) != 0 && errno != ENOENT) {
		printf("bridge: %s: %s\n", s_sys_marker, strerror(errno));
		return;
	}
	printf("bridge: /sys %s, starting over\n", broken ? "broken" : "mended");
	start_over();
}

/* Input and the panel's commands go to the board: touch through the RAM, the rest on UART1 */
static void page_line(const char *line)
{
	if (strchr("pmr", line[0]) && (line[1] == ' ' || line[1] == '\0')) {
		point_add(line);
	} else if (strchr("ckx", line[0]) && (line[1] == ' ' || line[1] == '\0')) {
		if (!s_paced)
			screen_send(line);
		else if (strlen(line) < sizeof(s_answer.line))
			snprintf(s_answer.line, sizeof(s_answer.line), "%s", line);
		else
			printf("bridge: cannot send a line this long: %s\n", line);
	} else if (!strcmp(line, "R")) {
		start_over();
	} else if (!strcmp(line, "sys_break") || !strcmp(line, "sys_fix")) {
		sys_mark(line[4] == 'b');
	} else {
		printf("bridge: unknown line from the page: %s\n", line);
	}
}

/* A page went away, perhaps with its finger or a key down */
static void page_closed(void)
{
	point_add("r");
	screen_send("k crown up");
	screen_send("k side up");
}

static const struct serve_ops s_page_ops = { .line = page_line, .closed = page_closed };

/*
 * The shared struct at addr, writable from now on: the RAM is mapped read only, so that nothing
 * else of the board's can be written by mistake. False if it is not in the RAM.
 */
static bool link_map(unsigned long addr)
{
	long page = sysconf(_SC_PAGESIZE);
	size_t off, start, end;

	if (addr < RAM_BASE || addr - RAM_BASE + sizeof(struct screen_link) > RAM_SIZE ||
	    addr % sizeof(uint32_t)) {
		printf("bridge: the board's link at %#lx is not in the RAM\n", addr);
		return false;
	}
	off = addr - RAM_BASE;
	start = off / (size_t)page * (size_t)page;
	end = off + sizeof(struct screen_link);
	if (mprotect((void *)(s_ram + start), end - start, PROT_READ | PROT_WRITE) != 0) {
		printf("bridge: mprotect: %s\n", strerror(errno));
		return false;
	}
	s_link = (struct screen_link *)(s_ram + off);
	/* Where the board's count is: it may have started over without the RAM being cleared */
	s_copied = s_link->copied;
	return true;
}

/* False if the board gave places that are not in its RAM: the bridge does not answer it then */
static bool on_hello(unsigned long addr, int w, int h, unsigned long link)
{
	if (w <= 0 || h <= 0 || addr < RAM_BASE ||
	    addr - RAM_BASE + (size_t)w * (size_t)h * 2 > RAM_SIZE) {
		printf("bridge: frame buffer %dx%d at %#lx is not in the RAM\n", w, h, addr);
		return false;
	}
	if (!link_map(link))
		return false;
	if (s_shadow && (w != s_w || h != s_h)) {
		printf("bridge: the screen changed size to %dx%d, restart the bridge\n", w, h);
		return false;
	}
	s_fb_off = addr - RAM_BASE;
	/* Nothing it told before it started, or started over, holds any more */
	s_nvalues = 0;
	s_dark = false;
	if (!s_shadow) {
		s_w = w;
		s_h = h;
		s_shadow = calloc((size_t)w * (size_t)h, sizeof(uint16_t));
		if (!s_shadow) {
			printf("bridge: out of memory\n");
			return false;
		}
		if (!s_shot && !s_script) {
			if (serve_start(s_serve_where, w, h, s_shadow, &s_page_ops) != 0)
				exit(1);
			s_serving = true;
		}
	}
	status_send();
	if (!s_paced)
		screen_send("h");
	/*
	 * On a page the clock is the host's; shots and scripts keep the board's default time, so
	 * that every run draws the same
	 */
	if (s_serving) {
		char line[32];

		snprintf(line, sizeof(line), "t %lld", (long long)time(NULL));
		screen_send(line);
	}
	if (!s_paced)
		points_flush();
	return true;
}

static void on_box(int x, int y, int w, int h)
{
	const uint16_t *fb = (const uint16_t *)(s_ram + s_fb_off);

	if (s_shadow && x >= 0 && y >= 0 && w > 0 && h > 0 && x + w <= s_w && y + h <= s_h) {
		for (int j = y; j < y + h; j++)
			memcpy(s_shadow + (size_t)j * s_w + x, fb + (size_t)j * s_w + x,
			       (size_t)w * sizeof(uint16_t));
		s_boxes++;
	} else {
		printf("bridge: box %d %d %d %d is off the screen\n", x, y, w, h);
	}
	/* Answered even when wrong, or the board would wait for it; after the copy (release) */
	if (s_link)
		__atomic_store_n(&s_link->copied, ++s_copied, __ATOMIC_RELEASE);
}

static void screen_line(const char *line)
{
	unsigned long addr, link;
	unsigned int ms;
	int x, y, w, h;

	s_heard = now_ms();
	if (sscanf(line, "H %lx %d %d %lx", &addr, &w, &h, &link) == 4) {
		bool linked = on_hello(addr, w, h, link);

		if (s_paced) {
			/* A board that starts over counts from 0 again */
			s_board_base = s_board_ms;
			answer_send(linked ? "h" : "", 0);
		}
	} else if (sscanf(line, "F %d %d %d %d", &x, &y, &w, &h) == 4) {
		on_box(x, y, w, h);
	} else if (!strcmp(line, "B 1") || !strcmp(line, "B 0")) {
		on_dark(line[2] == '1');
	} else if (!strncmp(line, "V ", 2)) {
		on_value(line + 2);
	} else if (s_paced && !strcmp(line, "D")) {
		if (s_shot && s_shadow) {
			unsigned long lit = shot_lit(s_shadow, s_w, s_h, SCREEN_CORNER);

			if (lit > s_most_lit)
				s_most_lit = lit;
		}
		answer_send("", 0);
	} else if (s_paced && sscanf(line, "S %u", &ms) == 1) {
		/* Answered by the main loop, after what the board wrote on the console before */
		s_board_ms = s_board_base + ms;
		s_asked = true;
	} else {
		printf("bridge: unknown line from the board: %s\n", line);
	}
}

static void screen_read(void)
{
	char buf[512];
	ssize_t n = read(s_screen, buf, sizeof(buf));
	struct line_buf *in = &s_screen_in;

	if (n <= 0) {
		close(s_screen);
		s_screen = -1;
		return;
	}
	for (ssize_t i = 0; i < n; i++) {
		if (buf[i] == '\n') {
			in->text[in->len] = '\0';
			if (!in->too_long)
				screen_line(in->text);
			in->len = 0;
			in->too_long = false;
		} else if (in->len < sizeof(in->text) - 1) {
			in->text[in->len++] = buf[i];
		} else {
			in->too_long = true;
		}
	}
}

/* Whether there is a line of the script to read, or its end: always, unless it is typed live */
static bool script_ready(void)
{
	struct pollfd p = { .fd = fileno(s_script), .events = POLLIN };

	return !s_script_live || s_script_line[0] || poll(&p, 1, 0) > 0;
}

/*
 * What "{w-64}" stands for, or {h}: the screen's size, and what follows done to it from the left
 * on. Returns where it ends, or NULL if it does not say a number.
 */
static const char *from_size(const char *at, int *value)
{
	*value = at[1] == 'w' ? s_w : s_h;
	for (at += 2; *at && *at != '}';) {
		char step = *at++;
		char *end;
		long by = strtol(at, &end, 10);

		if (!isdigit((unsigned char)*at) || (step == '/' && by == 0))
			return NULL;
		if (step == '+')
			*value += (int)by;
		else if (step == '-')
			*value -= (int)by;
		else if (step == '*')
			*value *= (int)by;
		else if (step == '/')
			*value /= (int)by;
		else
			return NULL;
		at = end;
	}
	return *at ? at + 1 : NULL;
}

/* A line of the script with the numbers that go by the screen's size in it */
static void script_sizes(char *line, size_t size)
{
	char raw[LINE_LEN];
	const char *at = raw;
	size_t n = 0;

	snprintf(raw, sizeof(raw), "%s", line);
	while (*at && n + 1 < size) {
		int value;

		if (at[0] != '{' || (at[1] != 'w' && at[1] != 'h')) {
			line[n++] = *at++;
			continue;
		}
		at = from_size(at, &value);
		if (at == NULL) {
			fprintf(stderr, "bridge: cannot work out \"%s\"\n", raw);
			exit(1);
		}
		n += (size_t)snprintf(line + n, size - n, "%d", value);
	}
	line[n < size ? n : size - 1] = '\0';
}

/* The script's next line that says something, kept in s_script_line until taken; NULL at its end */
static char *script_next(void)
{
	while (s_script_line[0] == '#' || s_script_line[0] == '\0') {
		if (!fgets(s_script_line, sizeof(s_script_line), s_script)) {
			s_script_ended = true;
			return NULL;
		}
		s_script_line[strcspn(s_script_line, "\r\n")] = '\0';
		if (s_script_line[0] != '#')
			script_sizes(s_script_line, sizeof(s_script_line));
	}
	return s_script_line;
}

/* The script's next line, if it is an "until", to wait for from here on */
static bool until_take(void)
{
	char *line = script_ready() ? script_next() : NULL;
	int text;

	if (line == NULL || sscanf(line, "until %u %n", &s_until_ms, &text) != 1 || !line[text])
		return false;
	snprintf(s_until, sizeof(s_until), "%s", line + text);
	s_until_timed = false;
	line[0] = '\0';
	return true;
}

/*
 * The console goes to our stdout, which serve.c also hands to the pages. False if there was
 * nothing to read.
 */
static bool console_read(void)
{
	char buf[1024];
	ssize_t n = read(s_console, buf, sizeof(buf));

	if (n < 0 && errno == EAGAIN)
		return false;
	if (n <= 0) {
		close(s_console);
		s_console = -1;
		return false;
	}
	fwrite(buf, 1, (size_t)n, stdout);
	fflush(stdout);
	for (ssize_t i = 0; i < n; i++) {
		struct line_buf *in = &s_console_in;

		if (buf[i] == '\n') {
			in->text[in->len] = '\0';
			if (s_until[0] && strstr(in->text, s_until)) {
				s_until[0] = '\0';
				/* One "until" after another waits for a line after this one */
				(void)until_take();
			}
			in->len = 0;
		} else if (in->len < sizeof(in->text) - 1) {
			in->text[in->len++] = buf[i];
		}
	}
	return true;
}

/* A link named link, one of s_run_dir's, to the file target; link empty again if it fails */
static int run_link(const char *target, char *link)
{
	if (symlink(target, link) == 0)
		return 0;
	fprintf(stderr, "%s: %s\n", link, strerror(errno));
	link[0] = '\0';
	return -1;
}

/*
 * The flash file s_flash ready, with img in its /sys, or a broken /sys if s_sys_broken, and a
 * directory for QEMU to run in, whose flash.bin, the name the firmware opens, is a link to it:
 * the file may have any name, and be anywhere. So with retained.bin, the retained memory's, and
 * package.rec, a recorded package's: links to files named after the flash file, there or not.
 */
static int flash_setup(const char *img)
{
	char abs[PATH_MAX], beside[PATH_MAX + 8];

	if (s_no_sys) {
		/* The fake NAND's file, a new one all erased, whatever is in it left as it is */
		if (sysflash_extend(s_flash, JANUS_SYS_FLASH_SIZE) != 0)
			return -1;
	} else if (sysflash_prepare(s_flash, JANUS_SYS_FLASH_SIZE, img, JANUS_SYS_OFFSET,
				    JANUS_SYS_SIZE, s_sys_broken) != 0) {
		return -1;
	}
	if (sysflash_writes && !s_no_sys)
		printf("bridge: %s put into %s\n", s_sys_broken ? "a broken /sys" : img, s_flash);
	if (realpath(s_flash, abs) == NULL) {
		fprintf(stderr, "%s: %s\n", s_flash, strerror(errno));
		return -1;
	}
	snprintf(s_run_dir, sizeof(s_run_dir), "/tmp/janus-mps2.%d.d", (int)getpid());
	snprintf(s_flash_link, sizeof(s_flash_link), "%s/flash.bin", s_run_dir);
	if (mkdir(s_run_dir, 0700) != 0) {
		fprintf(stderr, "%s: %s\n", s_run_dir, strerror(errno));
		s_run_dir[0] = '\0';
		return -1;
	}
	if (run_link(abs, s_flash_link) != 0)
		return -1;
	snprintf(beside, sizeof(beside), "%s.reg", abs);
	snprintf(s_retained_link, sizeof(s_retained_link), "%s/retained.bin", s_run_dir);
	if (run_link(beside, s_retained_link) != 0)
		return -1;
	snprintf(beside, sizeof(beside), "%s.rec", abs);
	snprintf(s_package_link, sizeof(s_package_link), "%s/package.rec", s_run_dir);
	if (run_link(beside, s_package_link) != 0)
		return -1;
	for (size_t i = 0; s_hci_dir[0] && i < HCI_FILES; i++) {
		static const char *const names[HCI_FILES] = { "hci.in", "hci.out" };

		snprintf(beside, sizeof(beside), "%s/%s", s_hci_dir, names[i]);
		snprintf(s_hci_links[i], sizeof(s_hci_links[i]), "%s/%s", s_run_dir, names[i]);
		if (run_link(beside, s_hci_links[i]) != 0)
			return -1;
	}
	return 0;
}

static int setup(void)
{
	struct sockaddr_un sa = { .sun_family = AF_UNIX };
	int fd;

	if (!s_keep_ram)
		snprintf(s_shm_path, sizeof(s_shm_path), "/dev/shm/janus-mps2.%d", (int)getpid());
	fd = open(s_shm_path, O_RDWR | O_CREAT | (s_keep_ram ? 0 : O_EXCL), 0600);
	if (fd < 0 || ftruncate(fd, RAM_SIZE) != 0) {
		fprintf(stderr, "%s: %s\n", s_shm_path, strerror(errno));
		return -1;
	}
	s_ram = mmap(NULL, RAM_SIZE, PROT_READ, MAP_SHARED, fd, 0);
	close(fd);
	if (s_ram == MAP_FAILED) {
		fprintf(stderr, "mmap %s: %s\n", s_shm_path, strerror(errno));
		return -1;
	}

	snprintf(s_sock_path, sizeof(s_sock_path), "/tmp/janus-mps2.%d.sock", (int)getpid());
	snprintf(sa.sun_path, sizeof(sa.sun_path), "%s", s_sock_path);
	/*
	 * Open for both, so that the board's open finds a writer, and a write before it a reader;
	 * not inherited by QEMU, whose reads then end when we do
	 */
	snprintf(s_answers_path, sizeof(s_answers_path), "%s/" SCREEN_ANSWERS, s_run_dir);
	if (s_paced) {
		if (mkfifo(s_answers_path, 0600) == 0)
			s_answers = open(s_answers_path, O_RDWR | O_CLOEXEC);
		if (s_answers < 0) {
			fprintf(stderr, "%s: %s\n", s_answers_path, strerror(errno));
			return -1;
		}
	}

	s_listen = socket(AF_UNIX, SOCK_STREAM, 0);
	if (s_listen < 0 || bind(s_listen, (struct sockaddr *)&sa, sizeof(sa)) != 0 ||
	    listen(s_listen, 1) != 0) {
		fprintf(stderr, "%s: %s\n", s_sock_path, strerror(errno));
		return -1;
	}
	return 0;
}

static int qemu_start(const char *qemu, const char *firmware)
{
	char mem[PATH_MAX + 96], scr[160], icount[32];
	/* The machine always has its Ethernet chip, and QEMU warns at every start unless it is
	 * plugged into something: a user network with restrict=on reaches nothing. Without
	 * ipv6=off it announces its router now and then, into the log of a board that hangs
	 */
	const char *args[40] = {
		qemu,
		"-M",
		"mps2-an521,memory-backend=ram",
		"-object",
		mem,
		"-kernel",
		firmware,
		"-nodefaults",
		"-nic",
		"user,restrict=on,ipv6=off",
		"-display",
		"none",
		"-monitor",
		"none",
		"-chardev",
		"stdio,id=console,signal=off",
		"-serial",
		"chardev:console",
		"-chardev",
		scr,
		"-serial",
		"chardev:screen",
		"-semihosting-config",
		"enable=on,target=native",
		"-action",
		s_no_reboot ? "reboot=shutdown" : "reboot=reset",
	};
	int out[2], in[2];
	size_t n = 0;

	while (args[n])
		n++;
	if (s_paced) {
		args[n++] = "-icount";
		args[n++] = icount;
	}
	if (s_hci[0]) {
		args[n++] = "-chardev";
		args[n++] = s_hci;
		args[n++] = "-serial";
		args[n++] = "chardev:hci";
	}
	snprintf(icount, sizeof(icount), "shift=%d,sleep=off", s_shift);
	snprintf(mem, sizeof(mem), "memory-backend-file,id=ram,size=%uM,mem-path=%s,share=on",
		 RAM_SIZE >> 20, s_shm_path);
	snprintf(scr, sizeof(scr), "socket,id=screen,path=%s", s_sock_path);
	if (pipe2(out, O_CLOEXEC) != 0 || pipe2(in, O_CLOEXEC) != 0) {
		fprintf(stderr, "pipe: %s\n", strerror(errno));
		return -1;
	}
	s_qemu = fork();
	if (s_qemu < 0) {
		fprintf(stderr, "fork: %s\n", strerror(errno));
		return -1;
	}
	if (s_qemu == 0) {
		/* QEMU goes when we go, however we go */
		prctl(PR_SET_PDEATHSIG, SIGTERM);
		dup2(in[0], STDIN_FILENO);
		dup2(out[1], STDOUT_FILENO);
		/*
		 * Where the firmware's semihosting finds flash.bin; the firmware's path is absolute
		 */
		if (chdir(s_run_dir) != 0) {
			fprintf(stderr, "%s: %s\n", s_run_dir, strerror(errno));
			_exit(127);
		}
		execvp(qemu, (char *const *)args);
		fprintf(stderr, "%s: %s\n", qemu, strerror(errno));
		_exit(127);
	}
	close(out[1]);
	close(in[0]);
	/* Open for as long as QEMU runs, used or not: it must not see the console's input close */
	s_typed = in[1];
	s_console = out[0];
	/* console_all() reads until there is nothing more */
	fcntl(s_console, F_SETFL, O_NONBLOCK);
	return 0;
}

static void usage(const char *argv0)
{
	fprintf(stderr,
		"usage: %s [--serve [ADDR:]PORT | --shot FILE | --script FILE] [--flash FILE] "
		"[--sys-img FILE] [--sys-broken] [--no-sys] [--qemu PATH] [--host-clock] "
		"[--shift N] [--no-reboot] [--ram FILE] [--hci HOST:PORT|SOCKET|DIRECTORY] "
		"FIRMWARE.elf\n",
		argv0);
}

/*
 * --ram's argument, made absolute, as QEMU runs in another directory. False, having said why, if
 * it cannot be.
 */
static bool ram_where(const char *where)
{
	int fd = open(where, O_RDWR | O_CREAT | O_CLOEXEC, 0600);

	if (fd >= 0)
		close(fd);
	if (fd < 0 || realpath(where, s_shm_path) == NULL) {
		fprintf(stderr, "%s: %s\n", where, strerror(errno));
		return false;
	}
	s_keep_ram = true;
	return true;
}

/*
 * --hci's argument as QEMU's -chardev takes it, or the directory of the controller's files. QEMU
 * runs in another directory, so a path is made absolute, which also finds out that there is nothing
 * there. False, having said why, if not.
 */
static bool hci_where(const char *where)
{
	const char *port = strrchr(where, ':');
	char path[PATH_MAX];
	struct stat st;
	size_t host;

	if (strchr(where, ',')) {
		fprintf(stderr, "%s: a comma ends a name for QEMU\n", where);
		return false;
	}
	if (strchr(where, '/')) {
		if (realpath(where, path) == NULL) {
			fprintf(stderr, "%s: %s\n", where, strerror(errno));
			return false;
		}
		if (stat(path, &st) == 0 && S_ISDIR(st.st_mode))
			snprintf(s_hci_dir, sizeof(s_hci_dir), "%s", path);
		else
			snprintf(s_hci, sizeof(s_hci), "socket,id=hci,path=%s", path);
		return true;
	}
	if (port == NULL || port == where || port[1] == '\0') {
		fprintf(stderr, "%s: neither HOST:PORT nor a path\n", where);
		return false;
	}
	host = (size_t)(port - where);
	/* [::1]:6402 */
	if (where[0] == '[' && host > 2 && where[host - 1] == ']') {
		where++;
		host -= 2;
	}
	/* H4 is many small packets that wait for each other: each goes out at once */
	snprintf(s_hci, sizeof(s_hci), "socket,id=hci,host=%.*s,port=%s,nodelay=on", (int)host,
		 where, port + 1);
	return true;
}

/*
 * The script's lines that are due, up to its next wait; true at its end. By the host's clock
 * lines go out one after another, as fast as the page could send them, so the board may read
 * several at once. By the board's, up to one command, or points that follow each other: the
 * board's gui loop goes once around, LVGL's read of the points included, before the next.
 */
static bool script_run(int *status)
{
	enum {
		NOTHING,
		POINTS,
		COMMAND
	} sent = NOTHING;
	unsigned int ms;
	char *line;

	while (!s_until[0] && (int32_t)(script_ms() - s_script_at) >= 0) {
		bool point;

		if (!s_script_ended && !script_ready())
			return false;
		line = script_next();
		if (line == NULL)
			return sent == NOTHING;
		point = strchr("pmr", line[0]) && (line[1] == ' ' || line[1] == '\0');
		/* The board takes all of the points before what follows them */
		if (s_paced && s_npending && !point)
			return false;
		if (sscanf(line, "wait %u", &ms) == 1) {
			s_script_at = script_ms() + ms;
		} else if (until_take()) {
			return false;
		} else if (s_paced && sent != NOTHING && !(point && sent == POINTS)) {
			return false;
		} else if (!strncmp(line, "shot ", 5)) {
			if (shot_png(line + 5, s_shadow, s_w, s_h, SCREEN_CORNER) != 0) {
				*status = 1;
				return true;
			}
		} else if (!strncmp(line, "type ", 5)) {
			if (write(s_typed, line + 5, strlen(line + 5)) < 0)
				fprintf(stderr, "the console takes no input: %s\n",
					strerror(errno));
		} else {
			page_line(line);
			sent = point ? POINTS : COMMAND;
		}
		line[0] = '\0';
	}
	return false;
}

/* Everything the board has written on the console so far */
static void console_all(void)
{
	while (s_console >= 0 && console_read())
		;
}

/*
 * What a shot or a script does now, by the clock it goes by; true once it is done, with its
 * status. It starts once the board has drawn its first screen and is still.
 */
static bool run_turn(uint32_t start, int *status)
{
	uint32_t now = script_ms();
	bool still;

	if (s_boxes != s_boxes_seen) {
		s_boxes_seen = s_boxes;
		s_last_box = now;
	}
	still = s_boxes && now - s_last_box >= SHOT_STILL_MS;
	if (s_shot && still) {
		if (s_paced)
			printf("bridge: at most %lu lit pixels in a frame\n", s_most_lit);
		*status = shot_png(s_shot, s_shadow, s_w, s_h, SCREEN_CORNER) ? 1 : 0;
		return true;
	}
	if (s_script && !s_script_on && still) {
		s_script_on = true;
		s_script_at = now;
	}
	if (s_script_on && script_run(status))
		return true;
	if (s_until[0] && !s_until_timed) {
		s_until_timed = true;
		s_until_by = now + s_until_ms;
	}
	if (s_until[0] && (int32_t)(now - s_until_by) > 0) {
		printf("bridge: \"%s\" did not come in time\n", s_until);
		*status = 1;
		return true;
	}
	/* Whoever writes a live script waits as long as they like: a screen may never be still */
	if ((s_shot || (s_script && !s_script_live && !s_script_on)) &&
	    now - start >= SHOT_TIMEOUT_MS) {
		printf("shot: no frame within %d s\n", SHOT_TIMEOUT_MS / 1000);
		*status = 1;
		return true;
	}
	return false;
}

/*
 * How long the board goes on before it asks again: until the script's next line is due, or for a
 * turn of its loop, while the script waits for the console, the screen or room in the ring
 */
static uint32_t answer_wait(void)
{
	int32_t left = (int32_t)(s_script_at - s_board_ms);

	return s_script_on && !s_until[0] && !s_npending && left > 0 ? (uint32_t)left : 0;
}

int main(int argc, char **argv)
{
	const char *qemu = "qemu-system-arm", *firmware = NULL;
	const char *flash = NULL, *img = NULL;
	char fw_abs[PATH_MAX], build[PATH_MAX], def_img[PATH_MAX + 16];
	struct sigaction sa = { .sa_handler = on_signal };
	bool host_clock = false;
	uint32_t start;
	int status = 0;

	for (int i = 1; i < argc; i++) {
		const char *val = i + 1 < argc ? argv[i + 1] : NULL;

		if (!strcmp(argv[i], "--serve") && val) {
			s_serve_where = argv[++i];
		} else if (!strcmp(argv[i], "--shot") && val) {
			s_shot = argv[++i];
		} else if (!strcmp(argv[i], "--script") && val && !strcmp(val, "-")) {
			i++;
			s_script = stdin;
			s_script_live = true;
			/* What poll() does not see is not there: nothing is read ahead */
			setvbuf(stdin, NULL, _IONBF, 0);
		} else if (!strcmp(argv[i], "--script") && val) {
			s_script = fopen(argv[++i], "r");
			if (!s_script) {
				fprintf(stderr, "%s: %s\n", argv[i], strerror(errno));
				return 2;
			}
		} else if (!strcmp(argv[i], "--qemu") && val) {
			qemu = argv[++i];
		} else if (!strcmp(argv[i], "--flash") && val) {
			flash = argv[++i];
		} else if (!strcmp(argv[i], "--sys-img") && val) {
			img = argv[++i];
		} else if (!strcmp(argv[i], "--sys-broken")) {
			s_sys_broken = true;
		} else if (!strcmp(argv[i], "--no-sys")) {
			s_no_sys = true;
		} else if (!strcmp(argv[i], "--shift") && val) {
			s_shift = atoi(argv[++i]);
			if (s_shift < 0 || s_shift > SHIFT_MAX) {
				usage(argv[0]);
				return 2;
			}
		} else if (!strcmp(argv[i], "--host-clock")) {
			host_clock = true;
		} else if (!strcmp(argv[i], "--no-reboot")) {
			s_no_reboot = true;
		} else if (!strcmp(argv[i], "--ram") && val) {
			if (!ram_where(argv[++i]))
				return 2;
		} else if (!strcmp(argv[i], "--hci") && val) {
			if (!hci_where(argv[++i]))
				return 2;
		} else if (argv[i][0] != '-' && !firmware) {
			firmware = argv[i];
		} else {
			usage(argv[0]);
			return 2;
		}
	}
	if (!firmware) {
		usage(argv[0]);
		return 2;
	}
	s_paced = (s_shot || s_script) && !host_clock && !s_hci[0] && !s_hci_dir[0] &&
		  !s_script_live;
	/* QEMU runs elsewhere; the build directory is the one above the firmware's, zephyr/ */
	if (realpath(firmware, fw_abs) == NULL) {
		fprintf(stderr, "%s: %s\n", firmware, strerror(errno));
		return 2;
	}
	snprintf(build, sizeof(build), "%s", fw_abs);
	/* dirname() cuts its argument in place: twice, the zephyr/ the firmware is in goes too */
	dirname(build);
	dirname(build);
	if (flash)
		snprintf(s_flash, sizeof(s_flash), "%s", flash);
	else
		snprintf(s_flash, sizeof(s_flash), "%s/flash.bin", build);
	snprintf(def_img, sizeof(def_img), "%s/sys.img", build);
	firmware = fw_abs;

	sigaction(SIGINT, &sa, NULL);
	sigaction(SIGTERM, &sa, NULL);
	signal(SIGPIPE, SIG_IGN);
	atexit(cleanup);
	snprintf(s_sys_marker, sizeof(s_sys_marker), "%s.sys_broken", s_flash);
	if (access(s_sys_marker, F_OK) == 0)
		s_sys_broken = true;
	if (flash_setup(img ? img : def_img) != 0 || setup() != 0 ||
	    qemu_start(qemu, firmware) != 0)
		return 1;

	start = script_ms();
	s_heard = now_ms();
	while (!s_stop) {
		/*
		 * The board's two lines, then the pages' sockets, so that what a page sends, its
		 * finger or that it has shown a frame, is taken at once, not up to 5 ms later
		 */
		struct pollfd p[2 + 1 + SERVE_CLIENTS] = {
			{ .fd = s_console, .events = POLLIN },
			{ .fd = s_screen >= 0 ? s_screen : s_listen, .events = POLLIN },
		};
		int np = 2;
		int wstatus;

		if (s_serving)
			np += serve_fds(p + 2, (int)(sizeof(p) / sizeof(p[0])) - 2);
		if (poll(p, (nfds_t)np, 5) > 0) {
			if (p[0].revents & (POLLIN | POLLHUP))
				console_read();
			if (p[1].revents & (POLLIN | POLLHUP)) {
				if (s_screen >= 0)
					screen_read();
				else
					s_screen = accept4(s_listen, NULL, NULL, SOCK_CLOEXEC);
			}
		}
		if (s_serving)
			serve_poll();
		if (!s_paced) {
			points_flush();
			if (run_turn(start, &status))
				break;
		} else if (s_asked) {
			/* The console first: the board wrote what is there before it asked */
			console_all();
			points_flush();
			if (run_turn(start, &status))
				break;
			s_asked = false;
			answer_send(s_answer.line, answer_wait());
			s_answer.line[0] = '\0';
		} else if (now_ms() - s_heard >= BOARD_TIMEOUT_MS) {
			printf("bridge: the board has sent nothing for %d s, it hangs\n",
			       BOARD_TIMEOUT_MS / 1000);
			status = 1;
			break;
		}
		/*
		 * QEMU's status is the bridge's: a program that asks for another, as 77 asks for
		 * JanusOS on trial (boot), tells the host so
		 */
		if (waitpid(s_qemu, &wstatus, WNOHANG) == s_qemu) {
			s_qemu = -1;
			/* What the board wrote last is still in the pipe */
			console_all();
			printf("bridge: QEMU exited, status %d\n",
			       WIFEXITED(wstatus) ? WEXITSTATUS(wstatus) : -1);
			status = WIFEXITED(wstatus) ? WEXITSTATUS(wstatus) : 1;
			break;
		}
	}
	fflush(stdout);
	return status;
}
