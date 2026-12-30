// SPDX-License-Identifier: GPL-3.0-only
/*
 * Copyright (c) 2026 Troy Mitchell <me@troy-y.org>
 *
 * Exercise the sensor API over an emulated bus and interrupt line.
 */
#include <zephyr/drivers/emul.h>
#include <zephyr/drivers/gpio/gpio_emul.h>
#include <zephyr/drivers/i2c_emul.h>
#include <zephyr/drivers/sensor.h>
#include <zephyr/kernel.h>
#include <zephyr/sys/byteorder.h>

#include "datacenter/topics/topics.h"
#include "health/motion.h"
#include "health/motion_idle.h"
#include "osal/zephyr.h"
#include "../../wm/display/wrist.h"
#include "cases.h"
#include "health/wrist.h"
#include "../common/check.h"
#ifdef CONFIG_JANUS_POWER_TRACE
#include "trace/power.h"
#endif
#include <stdlib.h>

#ifdef CONFIG_JANUS_POWER_TRACE
static char history[1024];
#endif
int test_failures;

static uint8_t regs[128] = { [0x0f] = 0x11, [0x70] = 0x28 };
static int samples;
static int transfers;
static bool still;
static int writes;
static bool fail;
static K_SEM_DEFINE(irq, 0, 1);

static bool raised(struct wrist *w, const struct motion_sample *s, uint32_t ms, bool enabled,
		   enum motion_boundary boundary)
{
	return wrist_sample(w, s, ms, enabled, true, boundary) == WRIST_RAISE;
}

/* The dial as eyes above it see it best, pitched by 35 degrees */
static const struct motion_sample seen = { .y = -574, .z = 819 };

/* A slow, smooth raise changes little from sample to sample. */
static void test_slow_raise(void)
{
	static const struct motion_sample poses[] = {
		{ .x = 1000 },		{ .x = 985, .z = 174 }, { .x = 940, .z = 342 },
		{ .x = 866, .z = 500 }, { .x = 766, .z = 643 }, { .x = 643, .z = 766 },
		{ .x = 500, .z = 866 },
	};
	struct wrist w = { 0 };
	unsigned hits = 0;

	for (unsigned i = 0; i < 80; i++) {
		unsigned index = i > 15 ? MIN((i - 15) / 8, 5U) : 0;
		unsigned part = i > 15 ? MIN(i - 15 - index * 8, 8U) : 0;
		const struct motion_sample *p = &poses[index];
		int out = p[0].z + (p[1].z - p[0].z) * (int)part / 8;
		struct motion_sample s = {
			.x = p[0].x + (p[1].x - p[0].x) * (int)part / 8,
			.y = out * seen.y / 1000,
			.z = out * seen.z / 1000,
		};

		hits += raised(&w, &s, i * 20, true, i ? MOTION_CONTINUE : MOTION_RESET);
	}
	CHECK(hits == 1);
}

static void test_axes(void)
{
	static const struct motion_sample away[] = {
		{ .x = 1000 }, { .x = -1000 }, { .y = 1000 }, { .y = -1000 }, { .z = -1000 }
	};
	/* From any side, once, and soon after the dial came to rest */
	for (unsigned i = 0; i < ARRAY_SIZE(away); i++) {
		struct wrist w = { 0 };
		unsigned hits = 0;

		CHECK(!raised(&w, &away[i], 0, true, MOTION_RESET));
		for (unsigned t = 20; t <= 2000; t += 20) {
			if (!raised(&w, &seen, t, true, MOTION_CONTINUE))
				continue;
			CHECK(t > 80 && t <= 160);
			hits++;
		}
		CHECK_EQ(hits, 1);
	}
}

/* Count the raises in 400 ms of a pose. */
static unsigned pose(struct wrist *w, const struct motion_sample *s, uint32_t *t, bool enabled,
		     enum motion_boundary boundary)
{
	unsigned hits = 0;

	for (int i = 0; i < 20; i++, *t += 20)
		hits += raised(w, s, *t, enabled, i ? MOTION_CONTINUE : boundary);
	return hits;
}

static void test_wrist(void)
{
	const struct motion_sample up = seen;
	const struct motion_sample side = { .x = 1000 };
	const struct motion_sample shake = { .z = 1700 };
	struct wrist w = { 0 };
	uint32_t t = UINT32_MAX - 1000;

	/* Nobody saw the arm come up. */
	CHECK(!pose(&w, &up, &t, true, MOTION_RESET));
	CHECK(!pose(&w, &side, &t, true, MOTION_CONTINUE));
	/* The time wraps here. */
	CHECK_EQ(pose(&w, &up, &t, true, MOTION_CONTINUE), 1);
	CHECK(!pose(&w, &up, &t, true, MOTION_CONTINUE));
	/* A shaken arm is not in view. Lost samples and the setting end what was known. */
	CHECK(!pose(&w, &side, &t, true, MOTION_CONTINUE));
	CHECK(!pose(&w, &shake, &t, true, MOTION_CONTINUE));
	CHECK(!pose(&w, &up, &t, true, MOTION_RESET));
	CHECK(!pose(&w, &side, &t, true, MOTION_CONTINUE));
	CHECK(!pose(&w, &up, &t, false, MOTION_CONTINUE));
	CHECK(!pose(&w, &up, &t, true, MOTION_CONTINUE));
	CHECK(!pose(&w, &side, &t, true, MOTION_CONTINUE));
	CHECK_EQ(pose(&w, &up, &t, true, MOTION_CONTINUE), 1);
	/* An intended pause does not. */
	CHECK(!pose(&w, &side, &t, true, MOTION_RESET));
	t += 54000;
	CHECK_EQ(pose(&w, &up, &t, true, MOTION_RESUME), 1);
}

/* A bent elbow can point the dial at the wearer without ever pointing
 * it at the ceiling. A lateral swing to the same gravity angle must
 * still fail, as must a dial pitched away from the wearer. Neither pitch
 * must trigger its own release on a lit screen.
 */
static void test_inclined_view(void)
{
	const struct motion_sample side = { .x = 870, .y = 490, .z = 220 };
	const struct motion_sample across = { .x = 860, .z = 510 };
	const struct motion_sample vertical = { .y = 990, .z = 120 };
	const struct motion_sample up = { .z = 1000 };

	for (int sign = -1; sign <= 1; sign += 2) {
		struct motion_sample read = { .x = 80, .y = sign * 860, .z = 540 };
		struct wrist w = { 0 };
		uint32_t t = UINT32_MAX - 1200;
		unsigned hits = 0;

		for (int i = 0; i < 16; ++i, t += 20)
			CHECK(!raised(&w, &read, t, true, MOTION_CONTINUE));
		for (int i = 0; i < 16; ++i, t += 20)
			CHECK(!raised(&w, &side, t, true, MOTION_CONTINUE));
		for (int i = 0; i < 16; ++i, t += 20)
			CHECK(!raised(&w, &across, t, true, MOTION_CONTINUE));
		for (int i = 0; i < 16; ++i, t += 20)
			CHECK(!raised(&w, &vertical, t, true, MOTION_CONTINUE));
		CHECK(!raised(&w, &side, t, true, MOTION_CONTINUE));
		t += 60000;
		for (int i = 0; i < 12; ++i, t += 20)
			hits += raised(&w, &read, t, true, i ? MOTION_CONTINUE : MOTION_RESUME);
		CHECK_EQ(hits, sign < 0);
		/* Rolling between views must not produce two wake requests. */
		for (int i = 0; i < 12; ++i, t += 20)
			CHECK(!raised(&w, &up, t, true, MOTION_CONTINUE));
		for (int i = 0; i < 24; ++i, t += 20)
			CHECK(wrist_sample(&w, &read, t, true, false, MOTION_CONTINUE) !=
			      WRIST_LOWER);
		CHECK(w.viewed);
		for (int i = 0; i < 10; ++i, t += 20)
			CHECK(!wrist_sample(&w, &side, t, true, false, MOTION_CONTINUE));
		CHECK(wrist_sample(&w, &side, t, true, false, MOTION_CONTINUE) == WRIST_LOWER);
	}
}

static void test_lower(void)
{
	const struct motion_sample up = { .z = 1000 };
	const struct motion_sample edge = { .x = 707, .z = 707 };
	const struct motion_sample away = { .x = 1000 };
	const struct motion_sample impact = { .x = 1800 };
	struct wrist w = { 0 };
	uint32_t now = 0;

	/* A manually lit watch at the side is not a lowering gesture. */
	for (int i = 0; i < 20; i++, now += 20)
		CHECK(!wrist_sample(&w, &away, now, true, false, MOTION_CONTINUE));
	for (int i = 0; i < 4; i++, now += 20)
		CHECK(!wrist_sample(&w, &up, now, true, false, MOTION_CONTINUE));
	for (int i = 0; i < 20; i++, now += 20)
		CHECK(!wrist_sample(&w, &edge, now, true, false, MOTION_CONTINUE));
	for (int i = 0; i < 10; i++, now += 20)
		CHECK(!wrist_sample(&w, &away, now, true, false, MOTION_CONTINUE));
	CHECK(!wrist_sample(&w, &impact, now, true, false, MOTION_CONTINUE));
	now += 20;
	for (int i = 0; i < 10; i++, now += 20)
		CHECK(!wrist_sample(&w, &away, now, true, false, MOTION_CONTINUE));

	/* Preserve a confirmed view across parking, never a partial turn. */
	now += 60000;
	for (int i = 0; i < 10; i++, now += 20)
		CHECK(!wrist_sample(&w, &away, now, true, false,
				    i ? MOTION_CONTINUE : MOTION_RESUME));
	CHECK(wrist_sample(&w, &away, now, true, false, MOTION_CONTINUE) == WRIST_LOWER);
	CHECK(now - w.since_ms == 200);
	for (int i = 0; i < 20; i++)
		CHECK(!wrist_sample(&w, &away, now += 20, true, false, MOTION_CONTINUE));

	for (int i = 0; i < 4; i++)
		CHECK(!wrist_sample(&w, &up, now += 20, true, false, MOTION_CONTINUE));
	for (int i = 0; i < 20; i++)
		CHECK(!wrist_sample(&w, &away, now += 20, true, false,
				    i ? MOTION_CONTINUE : MOTION_RESET));
	for (int i = 0; i < 4; i++)
		CHECK(!wrist_sample(&w, &up, now += 20, true, false, MOTION_CONTINUE));
	for (int i = 0; i < 20; i++)
		CHECK(!wrist_sample(&w, &away, now += 20, i != 0, false, MOTION_CONTINUE));
}

static struct display_gesture panel;
static bool take(struct display_gesture *g, uint32_t now, bool dark, bool wrist, bool busy,
		 uint32_t inactive_ms)
{
	struct display_activity a = {
		.now_ms = now,
		.dark = dark,
		.wrist = wrist,
		.used = true,
		.interacting = busy,
		.inactive_ms = inactive_ms,
	};

	return display_decide(g, &a) != DISPLAY_KEEP;
}

static int requests;

static void received(const struct dc_topic *topic, const void *payload, void *user)
{
	(void)user;
	requests += wrist_post(&panel, topic, payload);
}

static void kick(void *user)
{
	(void)user;
}

/* A turn ends in the light and by its limit, over the wrap of the clock too */
static void test_wrist_turn(void)
{
	struct wrist_turn t = { .on = true, .since_ms = UINT32_MAX - 99 };

	CHECK(wrist_turning(&t, true, UINT32_MAX - 99));
	CHECK(wrist_turning(&t, true, WRIST_TURN_LIMIT_MS - 101));
	CHECK(!wrist_turning(&t, true, WRIST_TURN_LIMIT_MS - 100));
	CHECK(!wrist_turning(&t, true, UINT32_MAX - 99));
	t = (struct wrist_turn){ .on = true, .since_ms = 5 };
	CHECK(!wrist_turning(&t, false, 6));
	CHECK(!wrist_turning(&t, true, 7));
}

static void test_wrist_events(void)
{
	struct dc_power_profile display = { .wrist = 1 };
	struct dc_system_screen screen = { .state = DC_SCREEN_ON };
	const struct motion_sample up = { .z = 1000 };
	const struct motion_sample away = { .x = 1000 };
	struct motion_sample frames[20], turned[10];
	struct display_gesture saved;
	dc_exec_t exec;
	dc_sub_t raise, lower;
	uint32_t now = UINT32_MAX - 150;

	CHECK(dc_init(dc_topics, dc_topic_count) == DC_OK);
	exec = dc_exec_create(kick, NULL);
	CHECK(exec);
	raise = dc_subscribe(&dc_health_raise, exec, received, NULL);
	lower = dc_subscribe(&dc_health_lower, exec, received, NULL);
	CHECK(raise && lower);
	CHECK(dc_publish(&dc_power_profile, &display, sizeof(display)) == DC_OK);
	CHECK(dc_publish(&dc_system_screen, &screen, sizeof(screen)) == DC_OK);
	for (int i = 0; i < 20; i++)
		frames[i] = i < 4 ? up : away;
	for (int i = 0; i < 10; i++)
		turned[i] = seen;
	/* A lower crossing both a FIFO boundary and uptime wrap. */
	motion_consume(frames, 10, now, MOTION_RESET);
	dc_exec_run(exec);
	CHECK(!requests);
	motion_consume(frames + 10, 10, now + 200, MOTION_CONTINUE);
	dc_exec_run(exec);
	now += 400;
	CHECK(requests == 1 && panel.action == DISPLAY_LOWER);
	CHECK(now - panel.at_ms == 120 && now - panel.since_ms == 320);
#ifdef CONFIG_JANUS_POWER_TRACE
	/* Sample time wraps in the second batch. It is not the publish time. */
	CHECK(pmon_report("power events 0", history, sizeof(history)) > 0);
	CHECK(strstr(history, ",lower,129\n"));
#endif
	saved = panel;
	CHECK(take(&panel, now, false, true, false, 1000));
	CHECK(!take(&panel, now, false, true, false, 1000));

	/* A hold or modal, recent activity, changed setting or panel state,
	 * and late delivery each cancel the request permanently. */
	panel = saved;
	CHECK(!take(&panel, now, false, true, true, 1000));
	CHECK(!take(&panel, now, false, true, false, 1000));
	panel = saved;
	CHECK(!take(&panel, now, false, true, false, 320));
	panel = saved;
	CHECK(!take(&panel, now, false, false, false, 1000));
	panel = saved;
	CHECK(!take(&panel, now, true, true, false, 1000));
	panel = saved;
	CHECK(!take(&panel, now + 380, false, true, false, 1000));

	screen.state = DC_SCREEN_OFF;
	CHECK(dc_publish(&dc_system_screen, &screen, sizeof(screen)) == DC_OK);
	motion_consume(turned, 10, now, MOTION_RESUME);
	dc_exec_run(exec);
	CHECK(requests == 2 && panel.action == DISPLAY_RAISE);
	CHECK_EQ(panel.at_ms - now, 140);
	CHECK(take(&panel, now + 200, true, true, false, 0));
	now += 120;

	/* Already back in view when the worker catches up. */
	screen.state = DC_SCREEN_ON;
	CHECK(dc_publish(&dc_system_screen, &screen, sizeof(screen)) == DC_OK);
	frames[19] = up;
	motion_consume(frames, 20, now + 80, MOTION_RESET);
	dc_exec_run(exec);
	CHECK(requests == 2);
	frames[19] = away;
	screen.state = DC_SCREEN_OFF;
	CHECK(dc_publish(&dc_system_screen, &screen, sizeof(screen)) == DC_OK);
	motion_consume(frames, 20, now + 480, MOTION_RESET);
	dc_exec_run(exec);
	CHECK(requests == 2);
	/* Reversal arrives in a second batch before the executor runs. */
	screen.state = DC_SCREEN_ON;
	CHECK(dc_publish(&dc_system_screen, &screen, sizeof(screen)) == DC_OK);
	motion_consume(frames, 16, now + 880, MOTION_RESET);
	motion_consume(&up, 1, now + 1200, MOTION_CONTINUE);
	dc_exec_run(exec);
	CHECK(requests == 3);
	CHECK(panel.action == DISPLAY_KEEP);
#ifdef CONFIG_JANUS_POWER_TRACE
	CHECK(pmon_report("power events 0", history, sizeof(history)) > 0);
	CHECK(strstr(history, ",raise,389\n"));
	CHECK(strstr(history, ",lower,1529\n"));
	CHECK(strstr(history, ",cancel,1529\n"));
#endif
	/* A reset discards unconsumed poses even when still away. */
	motion_consume(frames, 16, now + 1220, MOTION_RESET);
	motion_consume(&away, 1, now + 1540, MOTION_RESET);
	dc_exec_run(exec);
	CHECK(requests == 4 && panel.action == DISPLAY_KEEP);

	/* A raise is told in the dark. A limited profile still delivers
	 * frames to the step counter. */
	screen.state = DC_SCREEN_OFF;
	CHECK(dc_publish(&dc_system_screen, &screen, sizeof(screen)) == DC_OK);
	motion_consume(turned, 10, now + 1600, MOTION_RESUME);
	dc_exec_run(exec);
	CHECK(requests == 5 && panel.action == DISPLAY_RAISE);
	display.wrist = false;
	CHECK(dc_publish(&dc_power_profile, &display, sizeof(display)) == DC_OK);
	motion_consume(&away, 1, now + 1800, MOTION_RESET);
	motion_consume(turned, 10, now + 1820, MOTION_CONTINUE);
	dc_exec_run(exec);
	CHECK(requests == 5);
	dc_unsubscribe(raise);
	dc_unsubscribe(lower);
	CHECK(dc_exec_delete(exec) == DC_OK);
}

static int transfer(const struct emul *target, struct i2c_msg *msgs, int count, int addr)
{
	uint8_t reg = msgs[0].buf[0];

	ARG_UNUSED(target);
	transfers++;
	if (fail || reg >= sizeof(regs))
		return -EIO;
	if (count == 1 && msgs[0].len == 2) {
		regs[reg] = msgs[0].buf[1];
		writes++;
		return 0;
	}
	if (count != 2 || !(msgs[1].flags & I2C_MSG_READ))
		return -EINVAL;
	if (reg != 0x69) {
		msgs[1].buf[0] = addr == 0x18 && reg == 0x70 ? 0x26 : regs[reg];
		return 0;
	}
	if (msgs[1].len % 6 || msgs[1].len > regs[0x2f] * 6)
		return -EINVAL;
	for (size_t i = 0; i < msgs[1].len; i += 6) {
		sys_put_be16(still ? 0 : ++samples * 16, msgs[1].buf + i);
		sys_put_be16((uint16_t)(-500 * 16), msgs[1].buf + i + 2);
		sys_put_be16(32752, msgs[1].buf + i + 4);
		regs[0x2f]--;
	}
	if (still && !regs[0x2f]) {
		const struct gpio_dt_spec pin = GPIO_DT_SPEC_GET(DT_ALIAS(accel0), int_gpios);

		/* Draining the FIFO releases the level before the next route. */
		gpio_emul_input_set(pin.port, pin.pin, 1);
	}
	return 0;
}

static const struct i2c_emul_api bus = { .transfer = transfer };

static int init(const struct emul *target, const struct device *parent)
{
	ARG_UNUSED(target);
	ARG_UNUSED(parent);
	return 0;
}

EMUL_DT_DEFINE(DT_NODELABEL(test_accel), init, NULL, NULL, &bus, NULL);
EMUL_DT_DEFINE(DT_NODELABEL(bad_accel), init, NULL, NULL, &bus, NULL);

static void triggered(const struct device *dev, const struct sensor_trigger *trigger)
{
	ARG_UNUSED(dev);
	ARG_UNUSED(trigger);
	k_sem_give(&irq);
}

static void test_idle(const struct device *dev, const struct gpio_dt_spec *pin,
		      const struct sensor_trigger *fifo)
{
	static const struct sensor_trigger move = { SENSOR_TRIG_MOTION, SENSOR_CHAN_ACCEL_XYZ };
	struct motion_idle idle = { 0 };
	struct motion_sample sample = { .z = 1000 };

	for (int i = 0; i < 199; i++) {
		sample.z = i % 4 ? 1000 : 1052;
		CHECK(!motion_quiet(&idle, &sample, 1, !i));
	}
	CHECK(motion_quiet(&idle, &sample, 1, false));
	{
		struct motion_sample batch[10] = { 0 };

		CHECK(!motion_quiet(&idle, batch, 1, true));
		for (unsigned i = 0; i < 19; ++i)
			CHECK(!motion_quiet(&idle, batch, 10, false));
		CHECK(motion_quiet(&idle, batch, 10, false));
		batch[0].x = 800;
		CHECK(!motion_quiet(&idle, batch, 1, false));
	}
	CHECK(!motion_quiet(&idle, &sample, 1, true));
	for (int i = 0; i < 300; i++) {
		sample.x += 2;
		CHECK(!motion_quiet(&idle, &sample, 1, false));
	}
	CHECK(gpio_emul_input_set(pin->port, pin->pin, 1) == 0);
	CHECK(sensor_trigger_set(dev, &move, triggered) == 0);
	CHECK(regs[0x20] == 0x27 && regs[0x21] == 0x72 && regs[0x22] == 0x20);
	CHECK(!regs[0x2e] && regs[0x24] == 2 && regs[0x34] == 0x2a);
	CHECK(regs[0x36] == 2 && regs[0x37] == 1);
	CHECK(sensor_sample_fetch(dev) == -EACCES);
	CHECK(k_sem_take(&irq, K_MSEC(400)) == -EAGAIN);
	CHECK(gpio_emul_input_set(pin->port, pin->pin, 0) == 0);
	CHECK(k_sem_take(&irq, K_MSEC(30)) == 0);
	CHECK(sensor_trigger_set(dev, fifo, triggered) == 0);
	CHECK(regs[0x20] == 0x47 && regs[0x22] == 4 && !regs[0x34]);
	CHECK(regs[0x2e] == 0x83 && regs[0x24] == 0x40);
	/* An already asserted line must also wake the worker. */
	CHECK(sensor_trigger_set(dev, &move, triggered) == 0);
	CHECK(k_sem_take(&irq, K_MSEC(30)) == 0);
	fail = true;
	CHECK(sensor_trigger_set(dev, fifo, triggered) == -EIO);
	fail = false;
	CHECK(sensor_sample_fetch(dev) == -EACCES);
	CHECK(sensor_trigger_set(dev, fifo, NULL) == 0);
}

static unsigned delivered, starts;

static bool receive(const struct motion_sample *s, unsigned count, uint32_t first,
		    enum motion_boundary boundary)
{
	ARG_UNUSED(s);
	ARG_UNUSED(first);
	delivered += count;
	starts += boundary != MOTION_CONTINUE;
	if (starts == 2)
		CHECK(boundary == MOTION_RESUME);
	/* Confirm a new gesture during a long stream. */
	return delivered == 140;
}

static void test_collector(const struct gpio_dt_spec *pin)
{
	int before;

	still = true;
	regs[0x2f] = 0;
	CHECK(gpio_emul_input_set(pin->port, pin->pin, 1) == 0);
	CHECK(motion_hw_start(receive) == 0);
	for (int i = 0; i < 10; i++) {
		if (i == 6 || i == 8)
			CHECK(regs[0x2e] == 0x89);
		if (i == 7)
			CHECK(regs[0x2e] == 0x83);
		regs[0x2f] = 20;
		CHECK(gpio_emul_input_set(pin->port, pin->pin, 0) == 0);
		k_msleep(10);
		CHECK(gpio_emul_input_set(pin->port, pin->pin, 1) == 0);
	}
	CHECK(delivered == 200 && starts == 1);
	CHECK(regs[0x20] == 0x27);
	before = transfers;
	k_msleep(1200);
	CHECK(transfers == before);
	/* A pulse that has already gone inactive is a stale watermark. */
	k_sched_lock();
	CHECK(gpio_emul_input_set(pin->port, pin->pin, 0) == 0);
	CHECK(gpio_emul_input_set(pin->port, pin->pin, 1) == 0);
	k_sched_unlock();
	k_msleep(10);
	CHECK(transfers == before);
#ifdef CONFIG_JANUS_POWER_TRACE
	CHECK(pmon_report("power events 0", history, sizeof(history)) > 0);
	CHECK(!strstr(history, ",motion,"));
#endif
	CHECK(gpio_emul_input_set(pin->port, pin->pin, 0) == 0);
	k_msleep(10);
	CHECK(regs[0x20] == 0x47 && regs[0x2e] == 0x83);
	CHECK(gpio_emul_input_set(pin->port, pin->pin, 1) == 0);
	/* A gauge conversion can occupy the service queue while the
	 * first watermark arrives. Drain before the next sample even
	 * when that thread remains runnable for the entire period. */
	{
		int saved = k_thread_priority_get(k_current_get());
		int service = osal_zephyr_prio(CONFIG_JANUS_SVC_SYSTEM_PRIO);

		k_thread_priority_set(k_current_get(), service);
		regs[0x2f] = 4;
		CHECK(gpio_emul_input_set(pin->port, pin->pin, 0) == 0);
		k_busy_wait(MOTION_SAMPLE_MS * USEC_PER_MSEC);
		CHECK(delivered == 204 && starts == 2);
		k_thread_priority_set(k_current_get(), saved);
	}
	k_msleep(10);
	CHECK(delivered == 204 && starts == 2);
#ifdef CONFIG_JANUS_POWER_TRACE
	CHECK(pmon_report("power events 0", history, sizeof(history)) > 0);
	CHECK(strstr(history, ",motion,4\n"));
	CHECK(!strstr(history, ",key,") && !strstr(history, ",visible,"));
#endif
}

int main(void)
{
	const struct device *dev = DEVICE_DT_GET(DT_NODELABEL(test_accel));
	const struct gpio_dt_spec pin = GPIO_DT_SPEC_GET(DT_NODELABEL(test_accel), int_gpios);
	const struct sensor_trigger trigger = { SENSOR_TRIG_FIFO_WATERMARK, SENSOR_CHAN_ACCEL_XYZ };
	struct sensor_value rate = { .val1 = 25 };
	struct sensor_value xyz[3];

	CHECK(device_is_ready(dev));
	CHECK(device_init(DEVICE_DT_GET(DT_NODELABEL(bad_accel))) == -ENODEV);
	CHECK(sensor_sample_fetch(dev) == -EACCES);
	CHECK(sensor_attr_set(dev, SENSOR_CHAN_ACCEL_XYZ, SENSOR_ATTR_SAMPLING_FREQUENCY, &rate) ==
	      -EINVAL);
	CHECK(!writes);
	rate.val1 = 50;
	CHECK(sensor_attr_set(dev, SENSOR_CHAN_ACCEL_XYZ, SENSOR_ATTR_SAMPLING_FREQUENCY, &rate) ==
	      0);
	CHECK(regs[0x20] == 0x47 && regs[0x25] == 2 && regs[0x22] == 4);
	CHECK(sensor_channel_get(dev, SENSOR_CHAN_ACCEL_XYZ, xyz) == -ENODATA);
	CHECK(gpio_emul_input_set(pin.port, pin.pin, 1) == 0);
	CHECK(sensor_trigger_set(dev, &trigger, triggered) == 0);
	CHECK(gpio_emul_input_set(pin.port, pin.pin, 0) == 0);
	CHECK(k_sem_take(&irq, K_MSEC(30)) == 0);
	CHECK(sensor_trigger_set(dev, &trigger, NULL) == 0);
	regs[0x2f] = 13;
	for (int i = 1; i <= 13; i++) {
		CHECK(sensor_sample_fetch(dev) == 0);
		CHECK(sensor_channel_get(dev, SENSOR_CHAN_ACCEL_XYZ, xyz) == 0);
		CHECK(sensor_ms2_to_mg(xyz) == 2 * i);
		CHECK(sensor_ms2_to_mg(xyz + 1) == -1000);
		CHECK(sensor_ms2_to_mg(xyz + 2) == 4094);
	}
	CHECK(sensor_sample_fetch(dev) == -EAGAIN);
	regs[0x2f] = 0x5f;
	CHECK(sensor_sample_fetch(dev) == -EOVERFLOW);
	fail = true;
	CHECK(sensor_sample_fetch(dev) == -EIO);
	fail = false;
	test_idle(dev, &pin, &trigger);
	rate.val1 = 0;
	CHECK(sensor_attr_set(dev, SENSOR_CHAN_ACCEL_XYZ, SENSOR_ATTR_SAMPLING_FREQUENCY, &rate) ==
	      0);
	CHECK(!regs[0x20] && !regs[0x2e]);
	test_steps();
	test_wrist();
	test_axes();
	test_slow_raise();
	test_inclined_view();
	test_lower();
	test_raise();
#ifdef CONFIG_JANUS_POWER_TRACE
	pmon_begin(1, 0, true);
#endif
	test_wrist_turn();
	test_wrist_events();
#ifdef CONFIG_JANUS_POWER_TRACE
	pmon_dark();
#endif
	test_collector(&pin);
	/* Last, as their raises would fill the report of the power trace */
	test_raise_batches();
	test_raise_worn();
	test_turn_events();
	test_back_events();
	printf("%d failure(s)\n", test_failures);
	exit(test_failures ? 1 : 0);
	return 0;
}
