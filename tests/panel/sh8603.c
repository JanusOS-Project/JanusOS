// SPDX-License-Identifier: GPL-3.0-only
/*
 * Copyright (c) 2026 Troy Mitchell <me@troy-y.org>
 *
 * The SH8603's commands: what it is recognised by, its start byte for byte and with its waits,
 * windows on multiples of four pixels, the brightness, the panel switched off and on again, and
 * its registers within reach after a start that failed.
 */

#include "bus.h"
#include "janus/drivers/panel_raw.h"
#include "lvgl.h"

#include <zephyr/drivers/display.h>
#include <zephyr/drivers/gpio.h>
#include <zephyr/drivers/gpio/gpio_emul.h>
#include <zephyr/kernel.h>
#include <zephyr/pm/device.h>
#include <zephyr/sys/byteorder.h>

#include <errno.h>
#include <stdio.h>
#include <string.h>

#define PANEL	   DT_NODELABEL(test_sh8603)
#define BROKEN	   DT_NODELABEL(test_sh8603_broken)
#define OTHER	   DT_NODELABEL(test_sh8603_other)
#define WIDTH	   DT_PROP(PANEL, width)
#define HEIGHT	   DT_PROP(PANEL, height)
#define BAND	   40
#define BANDS	   DIV_ROUND_UP(HEIGHT, BAND)
#define BRIGHTNESS DT_PROP(PANEL, default_brightness)

#define CHECK(cond)                                                                             \
	do {                                                                                    \
		if (!(cond)) {                                                                  \
			printf("%s:%d: %s: failed: %s\n", __FILE__, __LINE__, __func__, #cond); \
			failures++;                                                             \
		}                                                                               \
	} while (0)

struct command {
	uint8_t cmd;
	uint8_t len;
	uint8_t data[4];
	uint8_t wait_ms; /* to the next one, at least */
};

/* As the watch's own firmware sends them, a command without parameters with one 0 */
static const struct command start[] = {
	{ 0x11, 1, { 0x00 }, 10 },
	{ 0x2a, 4, { 0x00, 0x00, 0x01, 0x9b } },
	{ 0x2b, 4, { 0x00, 0x00, 0x01, 0xef } },
	{ 0x44, 2, { 0x01, 0x0a } },
	{ 0x35, 1, { 0x00 } },
	{ 0x3a, 1, { 0x55 } },
	{ 0x51, 1, { 0x2a } },
	{ 0x53, 1, { 0x20 } },
	{ 0x91, 1, { 0x02 }, 80 },
	{ 0x29, 1, { 0x00 }, 80 },
};

/* What it answers after a reset, as measured on the watch, and is asked first */
static const uint8_t after_reset[][2] = {
	{ 0x0a, 0x08 }, { 0x0c, 0x77 }, { 0xda, 0x00 }, { 0xdb, 0x00 }, { 0xdc, 0x00 },
};
/* The one of them that reads something else on the panel that is there; none by default */
static size_t wrong = SIZE_MAX;

static const struct gpio_dt_spec reset = GPIO_DT_SPEC_GET(PANEL, reset_gpios);
static const struct gpio_dt_spec supply = GPIO_DT_SPEC_GET(PANEL, supply_gpios);
static const struct gpio_dt_spec broken_reset = GPIO_DT_SPEC_GET(BROKEN, reset_gpios);
static const struct gpio_dt_spec broken_supply = GPIO_DT_SPEC_GET(BROKEN, supply_gpios);
static const struct gpio_dt_spec other_reset = GPIO_DT_SPEC_GET(OTHER, reset_gpios);
static const struct gpio_dt_spec other_supply = GPIO_DT_SPEC_GET(OTHER, supply_gpios);

/* When the supply came and the reset ended last, looked at every ms */
static uint32_t supplied_at, released_at;
static bool was_supplied, was_released;

static bool high(const struct gpio_dt_spec *pin)
{
	return gpio_emul_output_get(pin->port, pin->pin) == 1;
}

static void look(struct k_timer *timer)
{
	bool supplied = high(&supply), released = high(&reset);

	ARG_UNUSED(timer);
	if (supplied && !was_supplied)
		supplied_at = k_uptime_get_32();
	if (released && !was_released)
		released_at = k_uptime_get_32();
	was_supplied = supplied;
	was_released = released;
}

static K_TIMER_DEFINE(looker, look, NULL);

void sh8603_watch(void)
{
	k_timer_start(&looker, K_MSEC(1), K_MSEC(1));
	bus_count = 0;
}

uint8_t sh8603_answer(uint16_t device, uint8_t reg)
{
	/* An ILI8688F's ID, whose mode after a reset is the same */
	if (device == DT_REG_ADDR(OTHER) && reg == 0xdb)
		return 0x80;
	for (size_t i = 0; i < ARRAY_SIZE(after_reset); i++) {
		if (reg == after_reset[i][0])
			return after_reset[i][1] ^ (device == DT_REG_ADDR(PANEL) && i == wrong);
	}
	return 0;
}

/* The panel's IC is asked what it is, and nothing else yet */
static bool is_question(const struct bus_sent *s)
{
	for (size_t i = 0; i < ARRAY_SIZE(after_reset); i++, s++) {
		if (s->op != 0x03 || s->addr != (uint32_t)after_reset[i][0] << 8 || s->len != 1 ||
		    s->settings.freq != 2000000 || s->settings.io_mode != MSPI_IO_MODE_SINGLE)
			return false;
	}
	return true;
}

static bool is(const struct bus_sent *s, uint8_t cmd, uint8_t len, const uint8_t *data)
{
	if (s->op == 0x02 && s->addr == (uint32_t)cmd << 8 && s->len == len &&
	    memcmp(s->data, data, len) == 0 && s->settings.freq == 48000000 &&
	    s->settings.io_mode == MSPI_IO_MODE_SINGLE)
		return true;
	printf("sent %02x %06x, %u bytes %02x %02x %02x %02x at %u Hz, not %02x with %u\n", s->op,
	       (unsigned int)s->addr, (unsigned int)s->len, s->data[0], s->data[1], s->data[2],
	       s->data[3], (unsigned int)s->settings.freq, cmd, len);
	return false;
}

static bool is_window(const struct bus_sent *s, uint16_t x0, uint16_t y0, uint16_t x1, uint16_t y1)
{
	uint8_t col[4], row[4];

	sys_put_be16(x0, &col[0]);
	sys_put_be16(x1, &col[2]);
	sys_put_be16(y0, &row[0]);
	sys_put_be16(y1, &row[2]);
	return is(&s[0], 0x2a, 4, col) && is(&s[1], 0x2b, 4, row);
}

static bool is_pixels(const struct bus_sent *s, uint32_t count)
{
	return s->op == 0x32 && s->addr == 0x2c00 && s->len == count * 2 &&
	       s->settings.freq == 48000000 && s->settings.io_mode == MSPI_IO_MODE_QUAD_1_1_4 &&
	       s->settings.data_rate == MSPI_DATA_RATE_SINGLE &&
	       s->settings.endian == MSPI_XFER_BIG_ENDIAN;
}

/*
 * The log from its first transfer on is a start: the question what IC it is, the table, a black
 * frame, the display on again
 */
static size_t check_start(void)
{
	static const uint8_t none;
	const struct bus_sent *s = bus_log;

	CHECK(bus_count >= ARRAY_SIZE(after_reset) + ARRAY_SIZE(start) + 3 * BANDS + 1);
	/* The looker sees a pin up to 1 ms late */
	CHECK(released_at - supplied_at >= 10 - 1);
	CHECK(s->at - released_at >= 160 - 1);
	CHECK(is_question(s));
	s += ARRAY_SIZE(after_reset);
	for (size_t i = 0; i < ARRAY_SIZE(start); i++, s++) {
		CHECK(is(s, start[i].cmd, start[i].len, start[i].data));
		CHECK(s[1].at - s->at >= start[i].wait_ms);
	}
	for (uint16_t y = 0; y < HEIGHT; y += BAND, s += 3) {
		uint16_t rows = MIN(BAND, HEIGHT - y);

		CHECK(is_window(s, 0, y, WIDTH - 1, y + rows - 1));
		CHECK(is_pixels(&s[2], WIDTH * rows));
	}
	CHECK(is(s, 0x29, 1, &none));
	CHECK(s->unknown == 0);
	return s + 1 - bus_log;
}

static void test_start(void)
{
	static const uint8_t none, brightness = BRIGHTNESS;
	size_t n = check_start();

	/* What it says of itself then is only logged */
	while (n < bus_count && bus_log[n].op == 0x03)
		n++;
	/* main.c has it lit next with nothing written: black once more, then the brightness */
	n += 3 * BANDS;
	CHECK(bus_count > n + 1);
	CHECK(is(&bus_log[n], 0x51, 1, &brightness));
	CHECK(is(&bus_log[n + 1], 0x29, 1, &none));
}

static int write_at(const struct device *dev, uint16_t x, uint16_t y, uint16_t w, uint16_t h)
{
	static const uint16_t pixels[16 * 16];
	const struct display_buffer_descriptor desc = {
		.buf_size = w * h * sizeof(uint16_t),
		.width = w,
		.height = h,
		.pitch = w,
	};

	return display_write(dev, x, y, &desc, pixels);
}

/* Lit, as main.c leaves it */
static void test_windows(const struct device *dev)
{
	static const uint16_t wrong[][4] = {
		{ 2, 0, 4, 4 },	  { 0, 2, 4, 4 },   { 0, 0, 2, 4 },   { 0, 0, 4, 2 },
		{ 101, 0, 4, 4 }, { 0, 0, 7, 4 },   { 410, 0, 4, 4 }, { 408, 0, 8, 4 },
		{ 0, 496, 4, 4 }, { 0, 492, 4, 8 },
	};

	bus_count = 0;
	for (size_t i = 0; i < ARRAY_SIZE(wrong); i++)
		CHECK(write_at(dev, wrong[i][0], wrong[i][1], wrong[i][2], wrong[i][3]) == -EINVAL);
	CHECK(bus_count == 0);

	CHECK(write_at(dev, 408, 492, 4, 4) == 0);
	CHECK(bus_count == 3 && is_window(bus_log, 408, 492, 411, 495) &&
	      is_pixels(&bus_log[2], 16));
	CHECK(write_at(dev, 4, 8, 12, 16) == 0);
	CHECK(bus_count == 6 && is_window(&bus_log[3], 4, 8, 15, 23) &&
	      is_pixels(&bus_log[5], 12 * 16));
}

static void test_brightness(const struct device *dev)
{
	static const uint8_t none, lit = 200, dark = 77;

	bus_count = 0;
	CHECK(display_set_brightness(dev, lit) == 0);
	CHECK(bus_count == 1 && is(bus_log, 0x51, 1, &lit));

	/* Dark it waits for the display to come on */
	CHECK(display_blanking_on(dev) == 0);
	CHECK(bus_count == 2 && is(&bus_log[1], 0x28, 1, &none));
	CHECK(display_set_brightness(dev, dark) == 0);
	CHECK(bus_count == 2);
	CHECK(display_blanking_off(dev) == 0);
	CHECK(bus_count == 2 + 3 * BANDS + 2);
	CHECK(is(&bus_log[bus_count - 2], 0x51, 1, &dark));
	CHECK(is(&bus_log[bus_count - 1], 0x29, 1, &none));
}

static void test_off(const struct device *dev)
{
	static const uint8_t none;
	uint8_t byte = 0;

	bus_count = 0;
	CHECK(pm_device_action_run(dev, PM_DEVICE_ACTION_SUSPEND) == -EBUSY);
	CHECK(bus_count == 0 && high(&supply));

	CHECK(display_blanking_on(dev) == 0);
	bus_count = 0;
	CHECK(pm_device_action_run(dev, PM_DEVICE_ACTION_SUSPEND) == 0);
	CHECK(k_uptime_get_32() - bus_log[1].at >= 120);
	CHECK(bus_count == 2 && is(bus_log, 0x28, 1, &none) && is(&bus_log[1], 0x10, 1, &none));
	CHECK(!high(&supply) && !high(&reset));
	CHECK(sh8603_raw(dev, true, 0x0a00, &byte, 1) == -EHOSTDOWN);
	CHECK(bus_count == 2);

	/* From its supplies on all over again */
	k_msleep(5);
	bus_count = 0;
	CHECK(pm_device_action_run(dev, PM_DEVICE_ACTION_RESUME) == 0);
	CHECK(check_start() == bus_count);
	CHECK(high(&supply) && high(&reset));
}

/* Any of its answers another: nothing is sent to that IC, and it loses its power again */
static void test_answers(const struct device *dev)
{
	CHECK(pm_device_action_run(dev, PM_DEVICE_ACTION_SUSPEND) == 0);
	for (wrong = 0; wrong < ARRAY_SIZE(after_reset); wrong++) {
		bus_count = 0;
		CHECK(pm_device_action_run(dev, PM_DEVICE_ACTION_RESUME) == -ENODEV);
		CHECK(bus_count == ARRAY_SIZE(after_reset) && is_question(bus_log));
		CHECK(!high(&supply) && !high(&reset));
	}
	wrong = SIZE_MAX;
	CHECK(pm_device_action_run(dev, PM_DEVICE_ACTION_RESUME) == 0);
	CHECK(high(&supply) && high(&reset));
}

/* A start that fails: no display, but a panel whose registers a developer reaches */
static void test_fails(const struct device *dev, int error, size_t sent)
{
	static const uint8_t none, dim = 0x12;
	uint8_t byte = 0xff;

	bus_count = 0;
	CHECK(sh8603_raw(dev, true, 0x0a00, &byte, 1) == -EAGAIN);
	CHECK(bus_count == 0);
	CHECK(device_init(dev) == error);
	CHECK(!device_is_ready(dev));
	CHECK(bus_count == sent && is_question(bus_log));

	bus_count = 0;
	CHECK(sh8603_raw(dev, true, 0x0c00, &byte, 1) == 0 && byte == 0x77);
	CHECK(bus_count == 1 && bus_log[0].op == 0x03 && bus_log[0].addr == 0x0c00 &&
	      bus_log[0].settings.freq == 2000000);
	CHECK(sh8603_raw(dev, false, 0x2300, NULL, 0) == 0);
	CHECK(bus_count == 2 && is(&bus_log[1], 0x23, 1, &none));
	byte = dim;
	CHECK(sh8603_raw(dev, false, 0x5100, &byte, 1) == 0);
	CHECK(bus_count == 3 && is(&bus_log[2], 0x51, 1, &dim));
}

void sh8603_test(const struct device *dev)
{
	test_start();
	test_windows(dev);
	test_brightness(dev);
	test_off(dev);
	test_answers(dev);
	k_timer_stop(&looker);

	/* In the middle of the table */
	bus_fail_in = ARRAY_SIZE(after_reset) + 4;
	test_fails(DEVICE_DT_GET(BROKEN), -EIO, bus_fail_in);
	CHECK(high(&broken_supply) && high(&broken_reset));
	test_fails(DEVICE_DT_GET(OTHER), -ENODEV, ARRAY_SIZE(after_reset));
	CHECK(high(&other_supply) && high(&other_reset));
}

/* What LVGL redraws goes out on multiples of four, wherever it is */
void sh8603_test_rounding(void)
{
	static const struct {
		lv_area_t object, window;
	} areas[] = {
		{ { 101, 203, 103, 207 }, { 100, 200, 103, 207 } },
		{ { 4, 8, 7, 11 }, { 4, 8, 7, 11 } },
		{ { 2, 2, 2, 2 }, { 0, 0, 3, 3 } },
		{ { 409, 494, 410, 494 }, { 408, 492, 411, 495 } },
	};
	lv_obj_t *obj = lv_obj_create(lv_screen_active());

	lv_obj_remove_style_all(obj);
	lv_obj_set_style_bg_opa(obj, LV_OPA_COVER, 0);
	for (size_t i = 0; i < ARRAY_SIZE(areas); i++) {
		const lv_area_t *a = &areas[i].object, *w = &areas[i].window;

		lv_obj_set_pos(obj, a->x1, a->y1);
		lv_obj_set_size(obj, lv_area_get_width(a), lv_area_get_height(a));
		lv_obj_set_style_bg_color(obj, lv_color_hex(0x112233), 0);
		/* All of it, as the driver sends no window that is the last one's */
		lv_obj_invalidate(lv_screen_active());
		run_gui();
		bus_count = 0;
		lv_obj_set_style_bg_color(obj, lv_color_hex(0x998877), 0);
		run_gui();
		CHECK(bus_count == 3 && is_window(bus_log, w->x1, w->y1, w->x2, w->y2) &&
		      is_pixels(&bus_log[2], lv_area_get_size(w)));
	}
	lv_obj_delete(obj);
}
