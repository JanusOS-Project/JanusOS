// SPDX-License-Identifier: GPL-3.0-only
/*
 * Copyright (c) 2026 Troy Mitchell <me@troy-y.org>
 *
 * QEMU's mps2-an521 has no screen, so the host plays one. The board's RAM is a file the host
 * maps too: LVGL draws into a frame buffer there, and the screen bridge (bridge/) reads the
 * pixels straight out of it. Past the board's data the bridge writes into that RAM too
 * (screen_link.h): the page's touch points, in a ring, and how many boxes it has copied. UART1
 * carries short text lines between the two:
 *
 *   to the bridge    H ADDR W H LINK  the frame buffer is at ADDR (hex), W by H RGB565, and the
 *                                     shared struct screen_link at LINK (hex)
 *                    F X Y W H        this box of it changed
 *                    D                a frame's last box is announced (script only)
 *                    S MS             the board, up for MS, is ready for more of the script
 *                                     (script only)
 *                    B 0|1            the screen went dark (1), or is lit again and its frame
 *                                     announced (0)
 *                    V NAME TEXT      a value of the program's as it is now, for the web page: TEXT
 *                                     is FIELD=VALUE ..., see screen_value()
 *   from the bridge  h                the bridge is there (an answer to H)
 *                    c N              turn the crown by N detents, see keys.c
 *                    k KEY down|up    press a key, "crown" or "side", and hold it, or let it go
 *                    x LINE           a command from the web page, see ports/sim/sim_cmd.h, or
 *                                     one for a finger that moves by itself, see finger.c
 *                    t EPOCH          a web page is served, not a script run; the host's time, UTC
 *                                     seconds: once at the start (sim_page_start())
 *
 * Touch points and the bridge's answers to F do not use UART1: QEMU's CMSDK UART takes in one
 * byte at a time, which a line of a key or a command can wait for (read_byte()). A finger's moves
 * queued up there for seconds, with the answers behind them.
 *
 * LVGL does not draw again until every box of a frame has been copied, so the bridge never
 * reads a half drawn frame. While the screen is dark nothing of it is announced.
 *
 * In a script's run the board waits for the bridge's answer to H, D and S with its clock still
 * (screen_link.h), and takes the bridge's lines from those answers instead of UART1. What it
 * does, and when, then depends on the script and not on how busy the host is.
 */
#include "screen.h"

#include "janus/drivers/emul_ft3168.h"
#include "finger.h"
#include "keys.h"
#include "sim_cmd.h"

#include "screen/pointer.h"
#include "screen/screen.h"
#include "trace/usage.h"
#include "osal/osal.h"

#include "screen_link.h"

#include <zephyr/arch/common/semihost.h>
#include <zephyr/device.h>
#include <zephyr/devicetree.h>
#include <zephyr/drivers/uart.h>
#include <zephyr/input/input.h>
#include <zephyr/logging/log.h>
#include <zephyr/sys/util.h>

#include <stdarg.h>
#include <stdio.h>
#include <string.h>

LOG_MODULE_REGISTER(sim_screen, CONFIG_JANUS_SIM_SCREEN_LOG_LEVEL);

/* The panel the board has (janus,sim-panel): its size, and what its areas are on multiples of */
#define PANEL_NODE   DT_NODELABEL(sim_panel)
#define SCREEN_W     DT_PROP(PANEL_NODE, width)
#define SCREEN_H     DT_PROP(PANEL_NODE, height)
#define SCREEN_ALIGN DT_PROP(PANEL_NODE, pixel_align)
/* Long enough for a bridge that is busy; after it the bridge is taken to be gone */
#define ACK_TIMEOUT_MS 1000
/* Longer than a touch panel's driver takes from one read of the panel to the next */
#define PANEL_READ_MS 20
#define LINE_LEN      SCREEN_LINE_LEN

/* In the RAM the bridge maps: the board puts all of its data there */
static uint16_t s_fb[SCREEN_W * SCREEN_H] __aligned(64);
static const struct device *const s_uart = DEVICE_DT_GET(DT_NODELABEL(uart1));
/* Out of the board's data, where the board says: the bridge writes it */
static struct screen_link *const s_link =
	(struct screen_link *)DT_REG_ADDR(DT_NODELABEL(host_link));

BUILD_ASSERT(sizeof(struct screen_link) <= DT_REG_SIZE(DT_NODELABEL(host_link)),
	     "the board's host_link is too small");
BUILD_ASSERT(SCREEN_W % SCREEN_ALIGN == 0 && SCREEN_H % SCREEN_ALIGN == 0,
	     "the panel's size is not aligned");

static lv_display_t *s_disp;
/* The bridge answered H; until it does, frames are not announced */
static bool s_linked;
/* Boxes announced; they are all copied once s_link->copied gets here */
static uint32_t s_announced;
static char s_line[LINE_LEN];
static size_t s_line_len;
static bool s_line_too_long;
/* The bridge's answers, open in a script's run only */
static long s_answers = -1;
/* When the board last asked for more of the script, and how long it goes on from then */
static uint32_t s_asked, s_wait;
/* The screen is dark; and it is to be lit with the frame LVGL draws next */
static bool s_dark, s_reveal;

static struct gui_pointer *s_ptr;
/* Where the bridge put the finger last, whether it touches, and how often it moved since */
static struct {
	int32_t x, y;
	bool pressed;
	unsigned int moves;
	/* It came down on the dark screen, and does nothing but light it until it is lifted */
	bool ignored;
	/* When it was put there */
	uint32_t at;
} s_finger;

#if DT_HAS_CHOSEN(zephyr_touch)
/* A board with a touch panel, as JBM's: the finger is on its emulated controller */
#define PANEL true

void screen_finger(int32_t x, int32_t y, bool pressed)
{
	const struct emul_ft3168_contact none = { .id = -1 }, at = {
		.x = CLAMP(x, 0, SCREEN_W - 1),
		.y = CLAMP(y, 0, SCREEN_H - 1),
	};

	emul_ft3168_contacts(EMUL_DT_GET(DT_CHOSEN(zephyr_touch)), pressed ? at : none, none);
}
#else
#define PANEL false

void screen_finger(int32_t x, int32_t y, bool pressed)
{
	gui_pointer_report(s_ptr, x, y, pressed);
}
#endif

/*
 * Every point goes to LVGL, in order: they are taken many at a time, between LVGL's reads. That a
 * finger comes down or is lifted is an event of Zephyr's too, as a touch panel's driver reports it,
 * and on the dark screen the one its driver wakes the watch with (drivers/input/input_ft3168.c).
 * On a board with a touch panel its driver does all that (screen/screen.c).
 */
static void finger(int32_t x, int32_t y, bool pressed)
{
	bool moved = s_finger.pressed == pressed;

	s_finger.x = x;
	s_finger.y = y;
	s_finger.pressed = pressed;
	s_finger.at = osal_time_ms();
	if (PANEL) {
		screen_finger(x, y, pressed);
		return;
	}
	if (!moved && pressed)
		s_finger.ignored = s_dark;
	if (!moved)
		(void)input_report_key(NULL, s_finger.ignored ? INPUT_KEY_WAKEUP : INPUT_BTN_TOUCH,
				       pressed, true, K_NO_WAIT);
	if (!s_finger.ignored)
		gui_pointer_report(s_ptr, x, y, pressed);
}

static __printf_like(1, 2) void send_line(const char *fmt, ...)
{
	/* The GUI thread's alone, as the lines are */
	static char buf[LINE_LEN];
	va_list ap;
	int n;

	va_start(ap, fmt);
	n = vsnprintf(buf, sizeof(buf), fmt, ap);
	va_end(ap);
	if (n <= 0 || (size_t)n >= sizeof(buf))
		return;
	for (int i = 0; i < n; i++)
		uart_poll_out(s_uart, buf[i]);
}

void screen_value(const char *name, const char *text)
{
	send_line("V %s %s\n", name, text);
}

/* Its output goes to the console, which the bridge shows on the page as well */
static void run_cmd(const char *line)
{
	char cmd[32] = { 0 };
	int n = 0, rc;

	if (sscanf(line, "%31s %n", cmd, &n) < 1)
		return;
	if (!strcmp(cmd, "finger")) {
		if (!finger_cmd(line + n))
			LOG_WRN("bad arguments '%s'", line);
		return;
	}
	if (!sim_cmd(cmd, line + n, &rc))
		LOG_WRN("unknown command '%s'", cmd);
}

static void handle_line(const char *line)
{
	int n;
	unsigned int epoch;
	char more;

	if (!strcmp(line, "h")) {
		/* A bridge that comes late has seen nothing yet: give it the whole screen */
		s_linked = true;
		s_announced = __atomic_load_n(&s_link->copied, __ATOMIC_ACQUIRE);
		lv_obj_invalidate(lv_display_get_screen_active(s_disp));
	} else if (sscanf(line, "c %d%c", &n, &more) == 1) {
		keys_turn(n);
	} else if (!strncmp(line, "k ", 2)) {
		if (!keys_move(line + 2))
			LOG_WRN("unknown key '%s'", line + 2);
	} else if (!strncmp(line, "x ", 2)) {
		/* Only screen_poll() reads lines, not flush(): a command may redraw the screen */
		run_cmd(line + 2);
	} else if (sscanf(line, "t %u", &epoch) == 1) {
		sim_page_start(epoch);
	} else {
		LOG_WRN("unknown line from the bridge: %s", line);
	}
}

/*
 * The next byte from the bridge, false if there is none. QEMU gives the UART one only some
 * microseconds after the board has read the one before, so within a line it is waited for:
 * otherwise a line took as many turns of the gui loop as it has bytes, and a key was down for the
 * watch some 0.4 s later than for the hand, and that much shorter.
 */
#define BYTE_WAIT_US 500
#define BYTE_LOOK_US 10

static bool read_byte(unsigned char *c)
{
	for (int us = 0; uart_poll_in(s_uart, c) != 0; us += BYTE_LOOK_US) {
		if ((s_line_len == 0 && !s_line_too_long) || us >= BYTE_WAIT_US)
			return false;
		k_busy_wait(BYTE_LOOK_US);
	}
	return true;
}

static void read_lines(void)
{
	unsigned char c;

	while (read_byte(&c)) {
		if (c == '\n') {
			s_line[s_line_len] = '\0';
			if (!s_line_too_long)
				handle_line(s_line);
			s_line_len = 0;
			s_line_too_long = false;
		} else if (s_line_len < sizeof(s_line) - 1) {
			s_line[s_line_len++] = (char)c;
		} else {
			s_line_too_long = true;
		}
	}
}

static void take_point(const struct screen_point *pt)
{
	switch (pt->kind) {
	case SCREEN_POINT_PRESS:
		s_finger.moves = 0;
		finger(pt->x, pt->y, true);
		LOG_INF("press %d %d", pt->x, pt->y);
		break;
	case SCREEN_POINT_MOVE:
		s_finger.moves++;
		finger(pt->x, pt->y, s_finger.pressed);
		break;
	case SCREEN_POINT_RELEASE:
		/* The bridge also sends one when a page goes away, finger down or not */
		if (s_finger.pressed)
			LOG_INF("release %d %d after %u moves", (int)s_finger.x, (int)s_finger.y,
				s_finger.moves);
		finger(s_finger.x, s_finger.y, false);
		break;
	default:
		LOG_WRN("unknown point '%c' from the bridge", pt->kind);
		break;
	}
}

/*
 * All the points in the ring, to LVGL's queue. The acquire load of head comes before the points
 * it covers are read, and the release store of tail after: the bridge reuses their slots only
 * once it sees tail (screen_link.h).
 */
static void take_points(void)
{
	uint32_t head = __atomic_load_n(&s_link->head, __ATOMIC_ACQUIRE);
	uint32_t tail = s_link->tail;

	for (; tail != head; tail++) {
		const struct screen_point *pt = &s_link->points[tail % SCREEN_LINK_POINTS];

		/* On a touch panel only once the point before was read: a click may be shorter */
		if (PANEL && pt->kind != SCREEN_POINT_MOVE &&
		    osal_time_ms() - s_finger.at < PANEL_READ_MS)
			break;
		take_point(pt);
	}
	__atomic_store_n(&s_link->tail, tail, __ATOMIC_RELEASE);
}

/*
 * The bridge's answer to the line just sent. The read returns once the bridge has written it, and
 * the board's clock stands still until then. False once the bridge has ended the run.
 */
static bool take_answer(struct screen_answer *answer)
{
	if (semihost_read(s_answers, answer, sizeof(*answer)) == sizeof(*answer)) {
		answer->line[sizeof(answer->line) - 1] = '\0';
		return true;
	}
	semihost_close(s_answers);
	s_answers = -1;
	return false;
}

/*
 * More of the script, once it is due. Its points are in the ring by the time the answer comes,
 * its next command in the answer.
 */
static void script_poll(void)
{
	struct screen_answer answer;
	uint32_t now = osal_time_ms();

	if (now - s_asked < s_wait)
		return;
	send_line("S %u\n", (unsigned int)now);
	if (!take_answer(&answer))
		return;
	s_asked = now;
	s_wait = answer.wait_ms;
	if (answer.line[0])
		handle_line(answer.line);
}

void screen_poll(void)
{
	if (s_answers >= 0)
		script_poll();
	else
		read_lines();
	take_points();
	finger_poll();
}

/* Boxes announced that the bridge has not copied yet */
static bool boxes_out(void)
{
	return (int32_t)(s_announced - __atomic_load_n(&s_link->copied, __ATOMIC_ACQUIRE)) > 0;
}

/* What LVGL is to redraw, grown as the watch's screen grows it (screen/screen.c) */
static void round_area(lv_event_t *e)
{
	screen_align(lv_event_get_param(e), SCREEN_ALIGN);
}

/* Whether the panel takes the area */
static bool takes(const lv_area_t *a)
{
	return a->x1 % SCREEN_ALIGN == 0 && a->y1 % SCREEN_ALIGN == 0 &&
	       (a->x2 + 1) % SCREEN_ALIGN == 0 && (a->y2 + 1) % SCREEN_ALIGN == 0;
}

/*
 * Each box goes to the bridge as an F line; after a frame's last, wait for the bridge to have
 * copied them all. The acquire load of s_link->copied keeps LVGL's next writes to the frame
 * buffer after the bridge's reads of it.
 */
static void flush(lv_display_t *disp, const lv_area_t *area, uint8_t *px)
{
	struct screen_answer answer;
	uint32_t start;

	(void)px; /* Direct mode: px is s_fb, already holding the box */
	if (s_dark) {
		lv_display_flush_ready(disp);
		return;
	}
	if (!takes(area)) {
		/* As a panel's driver refuses it: what was drawn there is not seen */
		LOG_ERR("area %d,%d %dx%d is not on %d pixels", (int)area->x1, (int)area->y1,
			(int)lv_area_get_width(area), (int)lv_area_get_height(area), SCREEN_ALIGN);
	} else if (s_linked) {
		send_line("F %d %d %d %d\n", (int)area->x1, (int)area->y1,
			  (int)lv_area_get_width(area), (int)lv_area_get_height(area));
		s_announced++;
	}
	if (s_linked && lv_display_flush_is_last(disp)) {
		/* The answer to D comes after the copies, so there is nothing to wait for below */
		if (s_answers >= 0) {
			send_line("D\n");
			(void)take_answer(&answer);
		}
		start = osal_time_ms();
		while (boxes_out() && osal_time_ms() - start < ACK_TIMEOUT_MS)
			osal_sleep_ms(1);
		if (boxes_out()) {
			LOG_ERR("the bridge stopped answering");
			s_linked = false;
		}
	}
	if (s_reveal && lv_display_flush_is_last(disp)) {
		s_reveal = false;
		send_line("B 0\n");
	}
	if (lv_display_flush_is_last(disp))
		finger_frame(disp);
	if (IS_ENABLED(CONFIG_JANUS_USAGE) && lv_display_flush_is_last(disp)) {
		usage_add(USAGE_FRAMES, 1);
		usage_set(USAGE_PANEL, 100);
	}
	lv_display_flush_ready(disp);
}

/* screen_blank(): lit again only with a whole new frame, so that the old one is never seen */
static int blank(lv_display_t *disp, bool on)
{
	if (on == s_dark)
		return 0;
	s_dark = on;
	s_reveal = !on;
	if (on) {
		send_line("B 1\n");
		if (IS_ENABLED(CONFIG_JANUS_USAGE))
			usage_set(USAGE_PANEL, 0);
	} else {
		lv_obj_invalidate(lv_display_get_screen_active(disp));
		lv_timer_ready(lv_display_get_refr_timer(disp));
	}
	return 0;
}

bool screen_dark(void)
{
	return s_dark;
}

lv_display_t *screen_create(void)
{
	struct screen_answer answer;

	if (!device_is_ready(s_uart))
		LOG_ERR("UART1 is not ready");
	s_disp = lv_display_create(SCREEN_W, SCREEN_H);
	lv_display_set_color_format(s_disp, LV_COLOR_FORMAT_RGB565);
	lv_display_set_buffers(s_disp, s_fb, NULL, sizeof(s_fb), LV_DISPLAY_RENDER_MODE_DIRECT);
	lv_display_set_flush_cb(s_disp, flush);
	if (SCREEN_ALIGN > 1)
		lv_display_add_event_cb(s_disp, round_area, LV_EVENT_INVALIDATE_AREA, NULL);
	screen_port_blank(blank);

	if (PANEL)
		screen_touch(s_disp);
	else
		s_ptr = gui_pointer_create(s_disp);
	if (!PANEL && s_ptr == NULL)
		LOG_ERR("no memory for the pointer");

	s_answers = semihost_open(SCREEN_ANSWERS, SEMIHOST_OPEN_RB);
	send_line("H %lx %d %d %lx\n", (unsigned long)(uintptr_t)s_fb, SCREEN_W, SCREEN_H,
		  (unsigned long)(uintptr_t)s_link);
	if (s_answers >= 0 && take_answer(&answer))
		handle_line(answer.line);
	return s_disp;
}
