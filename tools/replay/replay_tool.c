// SPDX-License-Identifier: GPL-3.0-only
/*
 * Copyright (c) 2026 Troy Mitchell <me@troy-y.org>
 *
 * A replay on the host (docs/architecture/motion-recording.md, "Comparing with the host"). The
 * motion collector and all behind it are the watch's own files, built with this one by
 * tools/webota/src/replay-host.js. Zephyr's calls (zephyr/ here), osal's and the data center's are
 * a few functions for a single thread that never waits: whatever the collector waits for has come.
 *
 *   replay_tool [-v] < INPUT
 *
 * INPUT has a line for each sample and for each change of what the rules see besides them, those of
 * a time in any order and both kinds by themselves in the order of their times:
 *
 *   AT X Y Z          a sample in mg, AT counted in samples of 20 ms; a jump of AT is a gap
 *   screen MS 0|1     the screen is off or on from the batch on whose first sample is at MS
 *   wrist MS 0|1      the same for the wrist gestures' setting
 *   worn MS 1         the watch leaves the charger, on which it has been until that batch
 *
 * It prints the rows as "replay rows" does, all of them. -v gives the log on standard error.
 */
#include "accel_player.h"
#include "health/activity.h"
#include "health/motion_hw.h"
#include "health/outcome.h"
#include "health/replay.h"
#include "health/sitting.h"
#include "janus/drivers/sensor/accel_replay.h"

#include "datacenter/topics/health.h"
#include "datacenter/topics/power.h"
#include "datacenter/topics/system.h"
#include "osal/irq.h"
#include "osal/log.h"
#include "osal/time.h"
#include "osal/zephyr.h"

#include <zephyr/drivers/sensor.h>
#include <zephyr/kernel.h>

#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

/* The uptime of the recording's sample 0, so that a gesture may begin before it */
#define ORIGIN_MS 100000U

struct sample {
	uint32_t at;
	struct accel_frame frame;
};

/* A change of a state the consumer reads */
struct change {
	uint32_t ms;
	bool on;
};

struct changes {
	struct change *list;
	size_t count, room, next;
	bool on;
};

static struct changes screen, wrist, worn;
static enum dc_supply supply;
static struct accel_player player;
static struct accel_frame frame;
static bool verbose;

static void die(const char *what, unsigned long line)
{
	if (line)
		fprintf(stderr, "replay_tool: line %lu: %s\n", line, what);
	else
		fprintf(stderr, "replay_tool: %s\n", what);
	exit(1);
}

/* Room for one more of size bytes */
static void *grow(void *list, size_t count, size_t *room, size_t size)
{
	if (count < *room)
		return list;
	*room = *room ? *room * 2 : 1024;
	list = realloc(list, *room * size);
	if (!list)
		die("out of memory", 0);
	return list;
}

/* ---- Zephyr's kernel */

static struct {
	k_thread_entry_t entry;
	void *a, *b, *c;
} thread;

void k_sem_give(struct k_sem *sem)
{
	(void)sem;
}

void k_sem_reset(struct k_sem *sem)
{
	(void)sem;
}

int k_sem_take(struct k_sem *sem, k_timeout_t timeout)
{
	(void)sem;
	(void)timeout;
	return 0;
}

int32_t k_sleep(k_timeout_t timeout)
{
	(void)timeout;
	return 0;
}

struct k_thread *k_thread_create(struct k_thread *t, k_thread_stack_t *stack, size_t size,
				 k_thread_entry_t entry, void *a, void *b, void *c, int prio,
				 uint32_t options, k_timeout_t delay)
{
	(void)stack;
	(void)size;
	(void)prio;
	(void)options;
	(void)delay;
	thread.entry = entry;
	thread.a = a;
	thread.b = b;
	thread.c = c;
	return t;
}

int k_thread_name_set(struct k_thread *t, const char *name)
{
	(void)t;
	(void)name;
	return 0;
}

struct k_thread *k_current_get(void)
{
	return NULL;
}

void k_thread_priority_set(struct k_thread *t, int prio)
{
	(void)t;
	(void)prio;
}

/* ---- the device, as drivers/sensor/accel_replay.c but for the time */

const struct device replay_accel;

bool device_is_ready(const struct device *dev)
{
	(void)dev;
	return true;
}

int device_init(const struct device *dev)
{
	(void)dev;
	return -EALREADY;
}

int sensor_trigger_set(const struct device *dev, const struct sensor_trigger *trigger,
		       sensor_trigger_handler_t handler)
{
	(void)dev;
	if (handler)
		accel_player_park(&player, trigger->type == SENSOR_TRIG_MOTION);
	return 0;
}

int sensor_attr_set(const struct device *dev, enum sensor_channel chan, enum sensor_attribute attr,
		    const struct sensor_value *value)
{
	(void)dev;
	(void)chan;
	if (attr == SENSOR_ATTR_BATCH_DURATION)
		accel_player_batch(&player, (unsigned)value->val1 / ACCEL_PLAYER_MS);
	else
		accel_player_stream(&player, value->val1 != 0);
	return 0;
}

int sensor_sample_fetch_chan(const struct device *dev, enum sensor_channel chan)
{
	(void)dev;
	(void)chan;
	return accel_player_fetch(&player, true, &frame);
}

int sensor_channel_get(const struct device *dev, enum sensor_channel chan,
		       struct sensor_value *value)
{
	(void)dev;
	(void)chan;
	for (int i = 0; i < 3; i++)
		value[i] = (struct sensor_value){ .val1 = frame.mg[i] };
	return 0;
}

uint32_t accel_replay_now(void)
{
	return ORIGIN_MS + (player.now - 1) * ACCEL_PLAYER_MS;
}

/* ---- osal */

const struct osal_log_module {
	const char *name;
} osal_log_svc_health = { "svc_health" };

static void vlog(const char *fmt, va_list ap)
{
	if (!verbose)
		return;
	vfprintf(stderr, fmt, ap);
	fputc('\n', stderr);
}

void osal_vlog(const struct osal_log_module *module, unsigned int level, const char *fmt,
	       va_list ap)
{
	(void)module;
	(void)level;
	vlog(fmt, ap);
}

void replay_log(const char *fmt, ...)
{
	va_list ap;

	va_start(ap, fmt);
	vlog(fmt, ap);
	va_end(ap);
}

osal_irq_state_t osal_irq_lock(void)
{
	return 0;
}

void osal_irq_unlock(osal_irq_state_t state)
{
	(void)state;
}

uint32_t osal_time_ms(void)
{
	return accel_replay_now();
}

int osal_zephyr_prio(osal_prio_t prio)
{
	return (int)prio;
}

/* ---- the data center: three events for one executor, and two states */

/* A batch of 32 samples has room for no more gestures */
static struct {
	const struct dc_topic *topic;
	union {
		struct dc_health_raise raise;
		struct dc_health_lower lower;
		struct dc_health_turn turn;
	} data;
} events[8];
static unsigned waiting;
static dc_notify_fn on_raise, on_lower, on_turn;

const struct dc_topic dc_health_raise = { .name = "health/raise" };
const struct dc_topic dc_health_turn = { .name = "health/turn" };
const struct dc_topic dc_health_lower = { .name = "health/lower" };
const struct dc_topic dc_system_screen = { .name = "system/screen" };
const struct dc_topic dc_power_profile = { .name = "power/profile" };
const struct dc_topic dc_power_battery = { .name = "power/battery" };

dc_exec_t dc_exec_create(void (*kick)(void *user), void *user)
{
	(void)kick;
	(void)user;
	return (dc_exec_t)&waiting;
}

dc_sub_t dc_subscribe(const struct dc_topic *t, dc_exec_t ex, dc_notify_fn fn, void *user)
{
	(void)ex;
	(void)user;
	if (t == &dc_health_raise)
		on_raise = fn;
	else if (t == &dc_health_lower)
		on_lower = fn;
	else if (t == &dc_health_turn)
		on_turn = fn;
	return (dc_sub_t)&waiting;
}

int dc_publish(const struct dc_topic *t, const void *data, size_t size)
{
	if (waiting == sizeof(events) / sizeof(events[0]) || size > sizeof(events[0].data))
		die("too many events in a batch", 0);
	events[waiting].topic = t;
	memcpy(&events[waiting++].data, data, size);
	return DC_OK;
}

void dc_exec_run(dc_exec_t ex)
{
	(void)ex;
	for (unsigned i = 0; i < waiting; i++) {
		dc_notify_fn fn = events[i].topic == &dc_health_raise ? on_raise :
				  events[i].topic == &dc_health_lower ? on_lower :
									on_turn;

		fn(events[i].topic, &events[i].data, NULL);
	}
	waiting = 0;
}

int dc_read(const struct dc_topic *t, void *buf, size_t size)
{
	memset(buf, 0, size);
	if (t == &dc_system_screen)
		((struct dc_system_screen *)buf)->state = screen.on ? DC_SCREEN_ON : DC_SCREEN_OFF;
	else if (t == &dc_power_profile)
		((struct dc_power_profile *)buf)->wrist = wrist.on;
	else if (t == &dc_power_battery)
		((struct dc_power_battery *)buf)->supply = supply;
	else
		return DC_ENODATA;
	return DC_OK;
}

/* ---- the rest of the health service */

void activity_steps(uint32_t steps)
{
	outcome_steps(steps);
}

void sitting_motion(uint32_t walked_ms, const struct motion_sample *samples, unsigned count)
{
	(void)walked_ms;
	(void)samples;
	(void)count;
}

void replay_hw_start(void)
{
}

bool replay_hw_last(uint32_t *at)
{
	if (player.recorded)
		*at = player.read - 1;
	return player.recorded;
}

/* ---- the run */

static void change(struct changes *c, uint32_t ms, bool on, unsigned long line)
{
	if (c->count && ms < c->list[c->count - 1].ms)
		die("goes back in time", line);
	c->list = grow(c->list, c->count, &c->room, sizeof(*c->list));
	c->list[c->count++] = (struct change){ ms, on };
}

static void see(struct changes *c, uint32_t ms)
{
	while (c->next < c->count && c->list[c->next].ms <= ms)
		c->on = c->list[c->next++].on;
}

static void print(void)
{
	static char page[8192];
	uint32_t first, end;

	replay_range(&first, &end);
	if (first)
		die("more rows than there is room for", 0);
	for (uint32_t n = 0; !n || n < end; n += REPLAY_PAGE) {
		if (replay_rows(n, page, sizeof(page)) < 0)
			die("cannot read the rows", 0);
		/* The names of the columns once */
		fputs(n ? strchr(page, '\n') + 1 : page, stdout);
	}
	if (fflush(stdout) || ferror(stdout))
		die("cannot write the rows", 0);
	exit(0);
}

static bool sink(const struct motion_sample *samples, unsigned count, uint32_t first,
		 enum motion_boundary boundary)
{
	uint32_t ms = first - ORIGIN_MS;
	size_t before = worn.next;
	bool following;

	if (player.recorded) {
		see(&screen, ms);
		see(&wrist, ms);
		see(&worn, ms);
		if (worn.next > before)
			supply = DC_SUPPLY_BATTERY;
		else if (worn.next < worn.count)
			supply = DC_SUPPLY_EXTERNAL;
	}
	following = outcome_consume(samples, count, first, boundary);
	if (player.state == ACCEL_REST && !player.recorded)
		print();
	return following;
}

/* Add the samples to the player, a stretch without a gap at a time */
static void load(const struct sample *samples, size_t count)
{
	struct accel_frame *frames = malloc(count * sizeof(*frames)), *all;
	struct accel_span *spans;
	size_t gaps = 0;

	for (size_t i = 1; i < count; i++)
		gaps += samples[i].at != samples[i - 1].at + 1;
	all = malloc(count * sizeof(*all));
	spans = malloc((gaps + 1) * sizeof(*spans));
	if (!frames || !all || !spans)
		die("out of memory", 0);
	accel_player_init(&player, all, (uint32_t)count, spans, (uint32_t)gaps + 1);
	for (size_t i = 0, n; i < count; i += n) {
		for (n = 0; i + n < count && samples[i + n].at == samples[i].at + n; n++)
			frames[n] = samples[i + n].frame;
		if (accel_player_put(&player, samples[i].at, frames, (uint32_t)n))
			die("the player does not take the recording", 0);
	}
	free(frames);
}

static void read_input(void)
{
	struct sample *samples = NULL;
	size_t count = 0, room = 0;
	unsigned long line = 0;
	char text[128];

	while (fgets(text, sizeof(text), stdin)) {
		unsigned at, on;
		int x, y, z;

		line++;
		if (sscanf(text, "screen %u %u", &at, &on) == 2) {
			change(&screen, at, on, line);
		} else if (sscanf(text, "wrist %u %u", &at, &on) == 2) {
			change(&wrist, at, on, line);
		} else if (sscanf(text, "worn %u %u", &at, &on) == 2) {
			change(&worn, at, on, line);
		} else if (sscanf(text, "%u %d %d %d", &at, &x, &y, &z) == 4) {
			if (count && at <= samples[count - 1].at)
				die("goes back in time", line);
			if (x != (int16_t)x || y != (int16_t)y || z != (int16_t)z)
				die("out of 16 bits", line);
			samples = grow(samples, count, &room, sizeof(*samples));
			samples[count++] =
				(struct sample){ at, { { (int16_t)x, (int16_t)y, (int16_t)z } } };
		} else {
			die("not understood", line);
		}
	}
	if (ferror(stdin) || !count)
		die("no samples", 0);
	load(samples, count);
	free(samples);
}

int main(int argc, char **argv)
{
	verbose = argc == 2 && !strcmp(argv[1], "-v");
	if (argc > 1 + verbose)
		die("usage: replay_tool [-v] < INPUT", 0);
	read_input();
	replay_start();
	if (outcome_start() || motion_hw_start(sink) || accel_player_start(&player))
		die("cannot start", 0);
	thread.entry(thread.a, thread.b, thread.c);
	die("the collector gave up", 0);
}
