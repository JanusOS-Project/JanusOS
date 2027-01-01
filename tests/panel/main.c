// SPDX-License-Identifier: GPL-3.0-only
/*
 * Copyright (c) 2026 Troy Mitchell <me@troy-y.org>
 *
 * What a panel shows once it is lit again: the frame drawn while it was dark, whether that came
 * in one write or in strips, and black instead of anything not known. The bus keeps the panel's
 * memory; the drivers, the screen and LVGL are the watch's.
 */

#include "bus.h"
#include "osal/osal.h"
#include "screen/screen.h"

#include <zephyr/device.h>
#include <zephyr/drivers/display.h>
#include <zephyr/drivers/mspi.h>
#include <zephyr/kernel.h>
#include <zephyr/sys/byteorder.h>
#include <zephyr/sys/crc.h>

#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define CHOSEN DT_CHOSEN(zephyr_display)
#define WIDTH  DT_PROP(CHOSEN, width)
#define HEIGHT DT_PROP(CHOSEN, height)
/* A strip as LVGL makes it out of a tenth of the screen, on even rows */
#define STRIP 48

/* What the memory holds after a reset: anything, and never to be seen */
#define NOISE 0xdeadU

int failures;
struct bus_sent bus_log[BUS_LOG];
size_t bus_count;
int bus_fail_in;

/* The panel's own memory and window, one panel at a time, and the write of pixels that fails */
static uint16_t memory[HEIGHT][WIDTH];
static uint16_t x0, x1, y0, y1;
static bool lit;
static int fail_in;
/* Pixels are read so long after the write began, as by a bus's own reads of memory */
static uint32_t late_ms;
static struct mspi_dev_cfg settings;

static int bus_config(const struct mspi_dt_spec *spec)
{
	ARG_UNUSED(spec);
	return 0;
}

static int bus_dev_config(const struct device *bus, const struct mspi_dev_id *id,
			  const enum mspi_dev_cfg_mask mask, const struct mspi_dev_cfg *cfg)
{
	ARG_UNUSED(bus);
	ARG_UNUSED(id);
	ARG_UNUSED(mask);
	settings = *cfg;
	return 0;
}

static int bus_status(const struct device *bus, uint8_t channel)
{
	ARG_UNUSED(bus);
	ARG_UNUSED(channel);
	return 0;
}

static int pixels(const struct mspi_xfer_packet *pkt)
{
	const uint16_t *from = (const uint16_t *)pkt->data_buf;
	size_t width = x1 - x0 + 1U;

	if (fail_in > 0 && --fail_in == 0)
		return -EIO;
	if (late_ms)
		k_msleep((int32_t)late_ms);
	if (pkt->num_bytes != width * (y1 - y0 + 1U) * sizeof(uint16_t)) {
		printf("%u bytes for %u,%u to %u,%u\n", (unsigned int)pkt->num_bytes, x0, y0, x1,
		       y1);
		failures++;
		return -EINVAL;
	}
	for (size_t y = y0; y <= y1; y++, from += width)
		memcpy(&memory[y][x0], from, width * sizeof(uint16_t));
	return 0;
}

static uint32_t unknown(void)
{
	uint32_t n = 0;

	for (size_t y = 0; y < HEIGHT; y++) {
		for (size_t x = 0; x < WIDTH; x++)
			n += memory[y][x] == NOISE;
	}
	return n;
}

/* The first BUS_LOG transfers since bus_count was 0 */
static void record(const struct mspi_dev_id *id, const struct mspi_xfer_packet *pkt)
{
	struct bus_sent *s;

	if (bus_count == BUS_LOG)
		return;
	s = &bus_log[bus_count++];
	*s = (struct bus_sent){
		.at = k_uptime_get_32(),
		.device = id->dev_idx,
		.op = (uint8_t)pkt->cmd,
		.addr = pkt->address,
		.len = pkt->num_bytes,
		.settings = settings,
	};
	if (pkt->dir == MSPI_TX)
		memcpy(s->data, pkt->data_buf, MIN(sizeof(s->data), pkt->num_bytes));
	if (pkt->address == 0x2900)
		s->unknown = unknown();
}

static uint8_t answer(uint16_t device, uint8_t reg)
{
#ifdef TEST_SH8603
	return sh8603_answer(device, reg);
#else
	/* As DA, DB and DC read */
	static const uint8_t ids[2][3] = { { 0x00, 0x80, 0x00 }, { 0x40, 0x00, 0x00 } };

	return reg >= 0xda && reg <= 0xdc ? ids[device][reg - 0xda] : 0;
#endif
}

static int bus_transceive(const struct device *bus, const struct mspi_dev_id *id,
			  const struct mspi_xfer *req)
{
	const struct mspi_xfer_packet *pkt = req->packets;
	uint8_t reg = (uint8_t)(pkt->address >> 8);

	ARG_UNUSED(bus);
	record(id, pkt);
	if (bus_fail_in > 0 && --bus_fail_in == 0)
		return -EIO;
	if (pkt->dir == MSPI_RX) {
		pkt->data_buf[0] = answer(id->dev_idx, reg);
		return 0;
	}
	switch (reg) {
	case 0x28:
		lit = false;
		break;
	case 0x29:
		lit = true;
		break;
	case 0x2a:
		x0 = sys_get_be16(&pkt->data_buf[0]);
		x1 = sys_get_be16(&pkt->data_buf[2]);
		break;
	case 0x2b:
		y0 = sys_get_be16(&pkt->data_buf[0]);
		y1 = sys_get_be16(&pkt->data_buf[2]);
		break;
	case 0x2c:
		return pixels(pkt);
	default:
		break;
	}
	return 0;
}

static DEVICE_API(mspi, bus_api) = {
	.config = bus_config,
	.dev_config = bus_dev_config,
	.get_channel_status = bus_status,
	.transceive = bus_transceive,
};

DEVICE_DT_DEFINE(DT_NODELABEL(test_lcd), NULL, NULL, NULL, NULL, POST_KERNEL,
		 CONFIG_MSPI_INIT_PRIORITY, &bus_api);

static void noise(void)
{
	for (size_t y = 0; y < HEIGHT; y++) {
		for (size_t x = 0; x < WIDTH; x++)
			memory[y][x] = NOISE;
	}
}

static uint16_t pixel(size_t x, size_t y)
{
	return (uint16_t)(1U + (y * 31U + x) % 0x7fffU);
}

static uint16_t black(size_t x, size_t y)
{
	ARG_UNUSED(x);
	ARG_UNUSED(y);
	return 0;
}

/* The panel lit, and each of its pixels as want() has it */
static void expect(const struct device *dev, const char *what, uint16_t (*want)(size_t x, size_t y))
{
	size_t wrong = 0;

	for (size_t y = 0; y < HEIGHT; y++) {
		for (size_t x = 0; x < WIDTH; x++)
			wrong += memory[y][x] != want(x, y);
	}
	if (lit && wrong == 0)
		return;
	printf("%s: %s: %s, %u pixels wrong\n", dev->name, what, lit ? "lit" : "dark",
	       (unsigned int)wrong);
	failures++;
}

static int write_rows(const struct device *dev, uint16_t y, uint16_t rows, bool last)
{
	static uint16_t buf[WIDTH * HEIGHT];
	const struct display_buffer_descriptor desc = {
		.buf_size = WIDTH * rows * sizeof(uint16_t),
		.width = WIDTH,
		.height = rows,
		.pitch = WIDTH,
		.frame_incomplete = !last,
	};

	for (size_t i = 0; i < (size_t)WIDTH * rows; i++)
		buf[i] = pixel(i % WIDTH, y + i / WIDTH);
	return display_write(dev, 0, y, &desc, buf);
}

/* A frame from the top down, but for the strip at row without, HEIGHT for a whole one */
static void write_strips(const struct device *dev, uint16_t without)
{
	for (uint16_t y = 0; y < HEIGHT; y += STRIP) {
		if (y != without)
			(void)write_rows(dev, y, MIN(STRIP, HEIGHT - y), y + STRIP >= HEIGHT);
	}
}

static void go_dark(const struct device *dev)
{
	if (display_blanking_on(dev) != 0 || lit) {
		printf("%s: not dark\n", dev->name);
		failures++;
	}
	noise();
}

static void test_driver(const struct device *dev)
{
	noise();
	lit = false;
	if (device_init(dev) != 0) {
		printf("%s does not start\n", dev->name);
		failures++;
		return;
	}
	(void)display_blanking_off(dev);
	expect(dev, "nothing written", black);

	go_dark(dev);
	(void)write_rows(dev, 0, HEIGHT, true);
	(void)display_blanking_off(dev);
	expect(dev, "a frame in one write", pixel);

	go_dark(dev);
	write_strips(dev, HEIGHT);
	(void)display_blanking_off(dev);
	expect(dev, "a frame in strips", pixel);

	/* Lit, a write is seen as it is, and lighting it again changes nothing */
	noise();
	write_strips(dev, HEIGHT);
	(void)display_blanking_off(dev);
	expect(dev, "a frame while lit", pixel);

	/* The frame before does not count for the next */
	go_dark(dev);
	(void)display_blanking_off(dev);
	expect(dev, "dark, nothing written", black);
	for (uint16_t y = 0; y < HEIGHT; y += STRIP) {
		go_dark(dev);
		write_strips(dev, y);
		(void)display_blanking_off(dev);
		expect(dev, "a strip missing", black);
	}
	go_dark(dev);
	fail_in = 3;
	write_strips(dev, HEIGHT);
	(void)display_blanking_off(dev);
	expect(dev, "a strip that failed", black);

	/* What failed comes again, in a whole frame */
	go_dark(dev);
	fail_in = 3;
	write_strips(dev, HEIGHT);
	write_strips(dev, HEIGHT);
	(void)display_blanking_off(dev);
	expect(dev, "a frame after one that failed", pixel);
}

/* LVGL's timers for long enough to draw and send a frame */
void run_gui(void)
{
	for (int i = 0; i < 20; i++) {
		(void)lv_timer_handler();
		k_msleep(5);
	}
}

static uint32_t shown(void)
{
	return crc32_ieee((const uint8_t *)memory, sizeof(memory));
}

/*
 * A board on which no display starts draws into what a watch draws into: whole frames of whole
 * cache lines, which the drawing engine works in, though there is nothing to send and so no second
 * one. What is measured there says something of a watch
 */
static void test_no_display(void)
{
	size_t rows = IS_ENABLED(CONFIG_JANUS_SCREEN_FRAME_BUFFER) ? HEIGHT : HEIGHT / 10;
	size_t row = WIDTH * sizeof(uint16_t);
	struct osal_heap_stats before = { 0 }, after = { 0 };
	lv_display_t *disp;
	lv_draw_buf_t *buf;
	void *pixels;

	(void)osal_heap_stats(&before);
	disp = screen_start(NULL);
	(void)osal_heap_stats(&after);
	buf = disp ? lv_display_get_buf_active(disp) : NULL;
	pixels = buf ? buf->data : NULL;
	if (pixels == NULL || buf->data_size / row != rows ||
	    after.used - before.used > (rows + 1) * row) {
		printf("without a display LVGL draws into %u bytes, %u of the heap\n",
		       buf ? (unsigned int)buf->data_size : 0,
		       (unsigned int)(after.used - before.used));
		failures++;
	}
	lit = false;
	run_gui();
	if (lit) {
		printf("a panel is lit that nobody has started\n");
		failures++;
	}
	if (disp)
		lv_display_delete(disp);
	osal_free(pixels);
}

/* As JBM's menu and JanusOS's pages have it: dark with nobody there, lit again by a key */
static void test_screen(void)
{
	lv_display_t *disp;
	lv_obj_t *label;
	uint32_t before, other;

	noise();
	lit = false;
	disp = screen_start(screen_display());
	if (disp == NULL) {
		printf("no display for LVGL\n");
		failures++;
		return;
	}
	lv_obj_set_style_bg_color(lv_screen_active(), lv_color_hex(0x204060), 0);
	label = lv_label_create(lv_screen_active());
	lv_obj_center(label);
	lv_label_set_text(label, "646436");
	run_gui();
	before = shown();
	lv_label_set_text(label, "387148");
	run_gui();
	other = shown();
	if (!lit || before == other || memory[0][0] == 0 || memory[0][0] == NOISE) {
		printf("LVGL's frames do not come to the panel\n");
		failures++;
		return;
	}
	for (int i = 0; i < 3; i++) {
		if (screen_blank(disp, true) != 0 || lit)
			failures++;
		noise();
		run_gui();
		/* Something new to show lights it too, a client's question for one */
		if (i == 2)
			lv_label_set_text(label, "646436");
		if (screen_blank(disp, false) != 0)
			failures++;
		run_gui();
		if (!lit || shown() != (i == 2 ? before : other)) {
			printf("lit again %d: %s, the corner %04x\n", i, lit ? "lit" : "dark",
			       memory[0][0]);
			failures++;
		}
	}
}

static lv_obj_t *plain(int32_t w, uint32_t color)
{
	lv_obj_t *obj = lv_obj_create(lv_screen_active());

	lv_obj_remove_style_all(obj);
	lv_obj_set_width(obj, w);
	lv_obj_set_style_radius(obj, LV_RADIUS_CIRCLE, 0);
	lv_obj_set_style_bg_opa(obj, LV_OPA_COVER, 0);
	lv_obj_set_style_bg_color(obj, lv_color_hex(color), 0);
	return obj;
}

/*
 * A page sends small areas, several in a frame, one frame after another: a bar with round ends that
 * grows, shrinks and fades at the edge of the screen, and a line that runs beside it. After each
 * frame the panel has the screen as it is drawn whole
 */
static void test_areas(void)
{
	LV_DRAW_BUF_DEFINE_STATIC(whole, WIDTH, HEIGHT, LV_COLOR_FORMAT_RGB565);
	lv_obj_t *track = plain(8, 0x5a5a5e), *fill = plain(8, 0xffffff);
	lv_obj_t *line = plain(61, 0x30d158);
	unsigned int bad = 0;

	LV_DRAW_BUF_INIT_STATIC(whole);
	lv_obj_set_pos(track, WIDTH - 18, 134);
	lv_obj_set_height(track, 150);
	lv_obj_set_height(line, 7);
	late_ms = 1;
	for (int i = 0; i < 240; i++) {
		int32_t h = i < 80 ? i * 37 % 151 : i < 160 ? LV_ABS(120 - i) * 3 : 75;
		lv_opa_t opa = (lv_opa_t)(i < 160 ? 255 : LV_MAX(255 - (i - 160) * 4, 0));
		size_t wrong = 0;

		lv_obj_set_size(fill, 8, h);
		lv_obj_set_pos(fill, WIDTH - 18, 134 + 150 - h);
		lv_obj_set_style_opa(fill, opa, 0);
		lv_obj_set_style_opa(track, opa, 0);
		/* Every other frame has the bar alone */
		lv_obj_set_pos(line, 41 + i / 2 * 2, 335 + i / 2 % 3);
		lv_refr_now(NULL);
		k_msleep(5);
		if (lv_snapshot_take_to_draw_buf(lv_screen_active(), LV_COLOR_FORMAT_RGB565,
						 &whole) != LV_RESULT_OK) {
			printf("the screen is not drawn whole\n");
			failures++;
			break;
		}
		for (uint32_t y = 0; y < HEIGHT; y++) {
			const uint16_t *want = lv_draw_buf_goto_xy(&whole, 0, y);

			for (size_t x = 0; x < WIDTH; x++)
				wrong += memory[y][x] != want[x];
		}
		if (wrong && bad++ < 5)
			printf("frame %d: %u pixels are not as in the whole screen\n", i,
			       (unsigned int)wrong);
	}
	printf("240 frames in parts, %u not as the whole screen\n", bad);
	failures += (int)bad;
	late_ms = 0;
	lv_obj_delete(track);
	lv_obj_delete(fill);
	lv_obj_delete(line);
	run_gui();
}

static void runner(void *arg)
{
	ARG_UNUSED(arg);
#ifdef TEST_SH8603
	sh8603_watch();
	test_driver(DEVICE_DT_GET(CHOSEN));
	sh8603_test(DEVICE_DT_GET(CHOSEN));
#else
	test_driver(DEVICE_DT_GET(DT_NODELABEL(test_ft2308)));
	test_driver(DEVICE_DT_GET(CHOSEN));
#endif
	(void)display_blanking_on(DEVICE_DT_GET(CHOSEN));
	lv_init();
	lv_tick_set_cb(k_uptime_get_32);
	test_no_display();
	test_screen();
	test_areas();
#ifdef TEST_SH8603
	sh8603_test_rounding();
#endif
	printf("%d failure(s)\n", failures);
	exit(failures != 0);
}

int main(void)
{
	osal_kernel_init();
	if (osal_thread_create("runner", runner, NULL, 16384, 20) == NULL) {
		printf("cannot create the runner thread\n");
		return 1;
	}
	osal_kernel_start();
	return 1;
}
