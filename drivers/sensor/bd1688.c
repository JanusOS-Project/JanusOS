// SPDX-License-Identifier: GPL-3.0-only
/*
 * Copyright (c) 2026 Troy Mitchell <me@troy-y.org>
 *
 * The BD1688, a light and a receiver against the wrist, behind Zephyr's sensor interface, with the
 * second lamp a pin of the processor switches (docs/architecture/drivers.md#heart-rate-sensor).
 *
 * The chip converts on and on and has neither a FIFO nor an interrupt. So a conversion is begun
 * every 40 ms of the uptime and its result read as the next one is begun, by a thread of its own:
 * of 40 ms a conversion takes 31.3, and the system work queue, which also waits for other chips,
 * is late by more than the rest now and then. A reading has its place by the time it was begun at.
 * One that failed or came too late is missing, and those after it stay where they belong.
 *
 * The thread waits without a time limit while nothing is measured.
 */
#define DT_DRV_COMPAT hk_bd1688

#include "bd1688_chip.h"

#include "janus/drivers/sensor/health.h"

#include <zephyr/drivers/sensor.h>
#include <zephyr/logging/log.h>
#include <zephyr/pm/device.h>
#include <zephyr/pm/policy.h>
#include <zephyr/sys/atomic.h>
#include <zephyr/sys/byteorder.h>

#include <string.h>

LOG_MODULE_REGISTER(bd1688, CONFIG_SENSOR_LOG_LEVEL);

/* A second's readings, how far apart they are begun, and which two of them are not for the pulse.
 * Those stand alone, as two gaps of 80 ms do less harm to it than one of 120 */
#define SLOTS	  25
#define PERIOD_MS 40
#define SLOT_DARK 6
#define SLOT_LAMP 18
#define SECOND_MS (SLOTS * PERIOD_MS)

/* The values its maker uses, which most limits of worn() go with. DRIVE is the light's current: the
 * most the chip is ever given, whatever the register would take */
#define CYCLES 0xc7
#define GAIN   0x08
#define DRIVE  0x0f
/* Not its maker's 0xf0, with which a conversion takes 38.3 ms in place of 31.3: what the transfers
 * of a slot take did not fit beside it. The counts are the same */
#define WAIT 0xfe
/* Written and read back to tell that it is this chip */
#define PROBE 0x21

/* The least of the second lamp's light that skin sends back. Its maker asks for 700, which an arm in
 * an HK10 ULTRA3 often stays below: that gave 540 to 750, and a table 70 to 76 */
#define LAMP_SKIN 300

/* The light is stronger after a slot without it, in which it cools: by so many millionths in the
 * first slot after that, the second and so on. It is the same share of a table's light and of an arm's. Left
 * in, it is a pulse of 120 beats a minute, half as strong as that of an arm */
static const uint16_t s_cooled[] = { 600, 230, 130, 85, 55, 40, 30, 15 };

/* In ms from the one a conversion was begun in: the middle of the time its light is counted in;
 * when it is over for certain, with a clock that is 10 % slow and one begun at the end of its ms;
 * and the earliest that the next one may have taken the place of its result */
#define CENTRE_MS 17
#define OVER_MS	  36
#define STALE_MS  57
/* A slot begun later than this is given up, as its light would be another moment's. As much as
 * another device's transfer on the same bus takes, and half as much again */
#define LATE_MS 3
/* The lamp is lit for one slot. Should the thread not get to put it out, a timer does */
#define LAMP_MS (PERIOD_MS + 2)

/* A tick in which a transfer failed loses a reading. So many in a row end it all: each may hold
 * the processor for 60 ms */
#define FAILURES 3

enum light {
	LIT,
	DARK,
	LAMP
};

struct second {
	/* The uptime, in ms, that the first reading's light was counted at */
	int64_t at;
	uint16_t light[SLOTS];
	uint16_t dark, lamp;
	bool worn;
};

struct bd_data {
	const struct device *dev;
	struct k_thread thread;
	struct k_sem kick;
	struct k_timer guard;
	/* The constraint on the power states is held, once */
	atomic_t held;

	/* All that the thread and attr_set() share, and the transfers themselves */
	struct k_mutex lock;
	bool running, suspended;
	/* The uptime slot 0 of this second is begun at, and the slot that is begun, -1 for none */
	int64_t first;
	int slot;
	/* The conversion of slot goes on, since this uptime */
	bool converting;
	int64_t begun;
	/* A conversion was done in time: the chip is quick enough */
	bool timed;
	/* What the chip has in BD1688_DRIVE, -1 if that is not known */
	int drive;
	/* The uptime the light was last put on at, after it was off */
	int64_t lit;
	unsigned failures;
	struct second fill;
	/* The chip could not be told to go dark: when to try again, and how often that was done */
	int64_t again;
	unsigned tries;

	/* What was handed over: the last second, or why there are no more */
	struct k_spinlock over;
	struct second done;
	bool fresh;
	int error;
	struct k_work work;
	const struct sensor_trigger *trigger;
	sensor_trigger_handler_t handler;

	/* The second the caller has fetched, and the next reading of it */
	struct second taken;
	unsigned next;
	bool any;

	K_KERNEL_STACK_MEMBER(stack, CONFIG_SENSOR_BD1688_STACK_SIZE);
};

/* When to try again to put the light out, in ms after the last time: then it has to be enough */
static const uint16_t s_again[] = { 1000, 5000, 30000 };

static enum light light_of(int slot)
{
	return slot == SLOT_DARK ? DARK : slot == SLOT_LAMP ? LAMP : LIT;
}

/* The pads are isolated in some of the power states, and nobody promises that a pin then keeps its
 * level: no such state while the lamp is lit, and no constraint while it is not */
static void hold(const struct device *dev, bool on)
{
	struct bd_data *data = dev->data;

	if (atomic_set(&data->held, on) == (atomic_val_t)on)
		return;
	if (on)
		pm_policy_device_power_lock_get(dev);
	else
		pm_policy_device_power_lock_put(dev);
}

static void lamp_off(const struct device *dev)
{
	const struct bd1688_wires *w = dev->config;
	struct bd_data *data = dev->data;

	k_timer_stop(&data->guard);
	(void)gpio_pin_set_dt(&w->lamp, 0);
	hold(dev, false);
}

static void lamp_on(const struct device *dev)
{
	const struct bd1688_wires *w = dev->config;
	struct bd_data *data = dev->data;
	unsigned key;

	hold(dev, true);
	/* Never lit without the timer running */
	key = irq_lock();
	k_timer_start(&data->guard, K_MSEC(LAMP_MS), K_NO_WAIT);
	(void)gpio_pin_set_dt(&w->lamp, 1);
	irq_unlock(key);
}

/* In the timer's interrupt: the thread did not come to it in time */
static void guard(struct k_timer *timer)
{
	const struct device *dev = k_timer_user_data_get(timer);
	const struct bd1688_wires *w = dev->config;

	(void)gpio_pin_set_dt(&w->lamp, 0);
	hold(dev, false);
}

static void wait_until(int64_t ms)
{
	if (k_uptime_get() < ms)
		k_sleep(K_TIMEOUT_ABS_MS(ms));
}

static void hand_over(struct bd_data *data, int error)
{
	k_spinlock_key_t key = k_spin_lock(&data->over);

	if (error) {
		data->error = error;
		data->fresh = false;
	} else {
		data->done = data->fill;
		data->fresh = true;
	}
	k_spin_unlock(&data->over, key);
	k_work_submit(&data->work);
}

/* Nothing was read yet of the second that begins at data->first */
static void begin_second(struct bd_data *data)
{
	data->fill.at = data->first + CENTRE_MS;
	data->fill.dark = data->fill.lamp = JANUS_SENSOR_NO_READING;
	for (unsigned i = 0; i < SLOTS; i++)
		data->fill.light[i] = JANUS_SENSOR_NO_READING;
}

/*
 * Whether that second was on skin: it sends the light back, more than is there without it, and the
 * second lamp's too, and it keeps the day out. With one of the three readings missing there is
 * nothing to tell it by, and it is as it was.
 */
static bool worn(const struct second *s, bool was)
{
	uint32_t sum = 0, n = 0;
	int lit;

	for (unsigned i = 0; i < SLOTS; i++) {
		if (s->light[i] == JANUS_SENSOR_NO_READING)
			continue;
		sum += s->light[i];
		n++;
	}
	if (!n || s->dark == JANUS_SENSOR_NO_READING || s->lamp == JANUS_SENSOR_NO_READING)
		return was;
	lit = sum / n;
	return lit <= 53000 && s->dark <= 45000 && lit - s->dark >= 1000 &&
	       s->lamp - s->dark >= LAMP_SKIN;
}

/* The light and the conversions off. What the chip did not hear is told it again by the thread */
static int halt(const struct device *dev)
{
	const struct bd1688_wires *w = dev->config;
	struct bd_data *data = dev->data;
	int rc;

	lamp_off(dev);
	if (!data->running)
		return 0;
	data->running = false;
	data->converting = false;
	rc = bd1688_put_out(w);
	if (rc) {
		data->tries = 0;
		data->again = k_uptime_get() + s_again[0];
		return rc;
	}
	bd1688_release(w);
	return 0;
}

/* The time for another try has come */
static void halt_again(const struct device *dev)
{
	const struct bd1688_wires *w = dev->config;
	struct bd_data *data = dev->data;
	int rc = bd1688_put_out(w);

	if (rc && ++data->tries < ARRAY_SIZE(s_again)) {
		data->again = k_uptime_get() + s_again[data->tries];
		return;
	}
	if (rc)
		LOG_ERR("does not go dark (%d)", rc);
	data->again = 0;
	bd1688_release(w);
}

/* Set up, and the thread to begin slot 0 with the next ms but one */
static int start(const struct device *dev)
{
	static const uint8_t setup[][2] = {
		{ BD1688_CYCLES, CYCLES },
		{ BD1688_GAIN, GAIN },
		{ BD1688_WAIT, WAIT },
		{ BD1688_UNKNOWN, 0 },
	};
	const struct bd1688_wires *w = dev->config;
	struct bd_data *data = dev->data;
	k_spinlock_key_t key;
	int rc = 0;

	if (data->suspended)
		return -EACCES;
	if (data->running)
		return 0;
	/* Still to be put out, with the supply held for it: begun anew instead */
	if (data->again)
		data->again = 0;
	else
		rc = bd1688_reach(w);
	if (rc)
		return rc;
	data->running = true;
	for (unsigned i = 0; i < 2; i++) {
		rc = bd1688_put_out(w);
		for (unsigned r = 0; !rc && r < ARRAY_SIZE(setup); r++)
			rc = bd1688_write(w, setup[r][0], setup[r][1]);
		if (!rc || bd1688_free_bus(w))
			break;
	}
	if (rc) {
		(void)halt(dev);
		return rc;
	}
	data->drive = 0;
	data->converting = false;
	data->timed = false;
	data->failures = 0;
	data->slot = -1;
	data->first = k_uptime_get() + 2;
	data->fill.worn = false;
	begin_second(data);
	key = k_spin_lock(&data->over);
	data->fresh = false;
	data->error = 0;
	k_spin_unlock(&data->over, key);
	return 0;
}

/*
 * Of the conversion that goes on, as soon as it is over: -EAGAIN if it is too late for it. One that
 * was begun in its place was over before its slot is. One that was begun late is read as early as
 * that goes, and the next one is begun closer to its own place by what is left of the slot.
 */
static int result(const struct device *dev, uint16_t *counts)
{
	const struct bd1688_wires *w = dev->config;
	struct bd_data *data = dev->data;
	uint8_t raw[2];
	int rc;

	wait_until(data->begun + OVER_MS);
	/* Before the transfer, which may take its time to fail */
	lamp_off(dev);
	/* Once. Of a chip that is slower than any other every result would be the last but one, and
	 * nothing would show it */
	if (!data->timed) {
		rc = i2c_reg_read_byte_dt(&w->bus, BD1688_STATUS, raw);
		if (rc)
			return rc;
		if (!(raw[0] & BD1688_READY))
			return -ETIME;
		data->timed = true;
	}
	rc = i2c_burst_read_dt(&w->bus, BD1688_RESULT, raw, sizeof(raw));
	if (rc)
		return rc;
	if (k_uptime_get() - data->begun > STALE_MS)
		return -EAGAIN;
	*counts = sys_get_le16(raw);
	return 0;
}

/*
 * The light of a slot set and its conversion begun. The chip takes 2 ms to begin with and waits for
 * another before it counts: what was lit before is not in it. After a failure the chip may not
 * convert at all, and its last result is an old one.
 */
static int begin(const struct device *dev, int slot)
{
	const struct bd1688_wires *w = dev->config;
	struct bd_data *data = dev->data;
	int drive = light_of(slot) == LIT ? DRIVE : 0;
	int rc = 0;

	/* It keeps its value: written only if the chip may have another one */
	if (data->drive != drive) {
		data->drive = -1;
		rc = bd1688_write(w, BD1688_DRIVE, drive);
		if (!rc)
			data->drive = drive;
		if (drive)
			data->lit = k_uptime_get();
	}
	if (!rc)
		rc = bd1688_write(w, BD1688_CONTROL, BD1688_HELD);
	if (!rc)
		rc = bd1688_write(w, BD1688_CONTROL, BD1688_CONVERT);
	if (rc)
		return rc;
	if (light_of(slot) == LAMP)
		lamp_on(dev);
	data->begun = k_uptime_get();
	data->converting = true;
	return 0;
}

/* What a reading of the light would be had the light never been off. ms is how long after it was put
 * on the reading was begun */
static uint16_t evened(uint16_t counts, int64_t ms)
{
	int64_t n = (ms + PERIOD_MS / 2) / PERIOD_MS;
	uint32_t more = n < (int64_t)ARRAY_SIZE(s_cooled) ? s_cooled[n] : 0;

	return counts - (counts * more + USEC_PER_SEC / 2) / USEC_PER_SEC;
}

static void keep(struct bd_data *data, uint16_t counts)
{
	switch (light_of(data->slot)) {
	case LIT:
		data->fill.light[data->slot] = evened(counts, data->begun - data->lit);
		break;
	case DARK:
		data->fill.dark = counts;
		break;
	case LAMP:
		data->fill.lamp = counts;
		break;
	}
}

/* The result of the slot that ends, and the begin of the one that is due */
static void tick(const struct device *dev)
{
	const struct bd1688_wires *w = dev->config;
	struct bd_data *data = dev->data;
	int64_t since;
	int failed = 0, slot, rc;

	if (data->converting) {
		uint16_t counts;

		rc = result(dev, &counts);
		if (!rc)
			keep(data, counts);
		data->converting = false;
		if (rc && rc != -EAGAIN) {
			failed = rc;
			(void)bd1688_free_bus(w);
		}
	}
	lamp_off(dev);

	since = k_uptime_get() - data->first;
	slot = since / PERIOD_MS;
	if (slot >= SLOTS) {
		data->fill.worn = worn(&data->fill, data->fill.worn);
		hand_over(data, 0);
		/* A whole second that nobody came to is not given: the next one's time tells it */
		data->first += slot / SLOTS * SECOND_MS;
		slot %= SLOTS;
		begin_second(data);
	}
	data->slot = slot;
	if (since % PERIOD_MS <= LATE_MS) {
		rc = begin(dev, slot);
		if (rc) {
			failed = rc;
			(void)bd1688_free_bus(w);
		}
	}
	if (!failed) {
		data->failures = 0;
		return;
	}
	if (++data->failures < FAILURES)
		return;
	LOG_WRN("does not answer any more (%d)", failed);
	(void)halt(dev);
	hand_over(data, failed);
}

/* The uptime of what the thread has to do next, or INT64_MAX */
static int64_t due(const struct bd_data *data)
{
	if (!data->running)
		return data->again ? data->again : INT64_MAX;
	return data->first + (data->slot + 1) * PERIOD_MS;
}

static void measure(void *dev_arg, void *p2, void *p3)
{
	const struct device *dev = dev_arg;
	struct bd_data *data = dev->data;

	ARG_UNUSED(p2);
	ARG_UNUSED(p3);
	for (;;) {
		int64_t at;

		k_mutex_lock(&data->lock, K_FOREVER);
		at = due(data);
		if (k_uptime_get() >= at) {
			if (data->running)
				tick(dev);
			else
				halt_again(dev);
			at = due(data);
		}
		k_mutex_unlock(&data->lock);
		(void)k_sem_take(&data->kick, at == INT64_MAX	   ? K_FOREVER :
					      k_uptime_get() >= at ? K_NO_WAIT :
								     K_TIMEOUT_ABS_MS(at));
	}
}

/* On the system work queue, as the accelerometer's: a handler may take its time */
static void notify(struct k_work *work)
{
	struct bd_data *data = CONTAINER_OF(work, struct bd_data, work);
	const struct sensor_trigger *trigger;
	sensor_trigger_handler_t handler;
	k_spinlock_key_t key = k_spin_lock(&data->over);

	trigger = data->trigger;
	/* Stopped since then */
	handler = data->fresh || data->error ? data->handler : NULL;
	k_spin_unlock(&data->over, key);
	if (handler)
		handler(data->dev, trigger);
}

static int trigger_set(const struct device *dev, const struct sensor_trigger *trig,
		       sensor_trigger_handler_t handler)
{
	struct bd_data *data = dev->data;
	k_spinlock_key_t key;

	if (trig->type != SENSOR_TRIG_FIFO_WATERMARK || trig->chan != SENSOR_CHAN_GREEN)
		return -ENOTSUP;
	key = k_spin_lock(&data->over);
	data->trigger = trig;
	data->handler = handler;
	k_spin_unlock(&data->over, key);
	return 0;
}

static int stop(const struct device *dev)
{
	struct bd_data *data = dev->data;
	k_spinlock_key_t key;
	int rc = halt(dev);

	key = k_spin_lock(&data->over);
	data->fresh = false;
	data->error = 0;
	k_spin_unlock(&data->over, key);
	return rc;
}

static int attr_set(const struct device *dev, enum sensor_channel chan, enum sensor_attribute attr,
		    const struct sensor_value *value)
{
	struct bd_data *data = dev->data;
	int rc;

	if ((chan != SENSOR_CHAN_GREEN && chan != SENSOR_CHAN_ALL) ||
	    attr != SENSOR_ATTR_SAMPLING_FREQUENCY)
		return -ENOTSUP;
	if (value->val2 || (value->val1 != 0 && value->val1 != SLOTS))
		return -EINVAL;
	k_mutex_lock(&data->lock, K_FOREVER);
	rc = value->val1 ? start(dev) : stop(dev);
	k_mutex_unlock(&data->lock);
	k_sem_give(&data->kick);
	return rc;
}

static int fetch(const struct device *dev, enum sensor_channel chan)
{
	struct bd_data *data = dev->data;
	k_spinlock_key_t key;
	int rc = 0;

	if (chan != SENSOR_CHAN_ALL)
		return -ENOTSUP;
	key = k_spin_lock(&data->over);
	if (data->error)
		rc = data->error;
	else if (!data->fresh)
		rc = -EAGAIN;
	else
		data->taken = data->done;
	data->error = 0;
	data->fresh = false;
	k_spin_unlock(&data->over, key);
	if (!rc) {
		data->next = 0;
		data->any = true;
	}
	return rc;
}

static int channel_get(const struct device *dev, enum sensor_channel chan, struct sensor_value *val)
{
	struct bd_data *data = dev->data;
	const struct second *s = &data->taken;

	if (!data->any)
		return -ENODATA;
	val->val2 = 0;
	switch ((int)chan) {
	case SENSOR_CHAN_GREEN:
		if (data->next == SLOTS)
			return -ENODATA;
		val->val1 = s->light[data->next++];
		return 0;
	case SENSOR_CHAN_AMBIENT_LIGHT:
		val->val1 = s->dark;
		return 0;
	case SENSOR_CHAN_PROX:
		val->val1 = s->worn;
		return 0;
	case JANUS_SENSOR_CHAN_SECOND_LAMP:
		val->val1 = s->lamp;
		return 0;
	case JANUS_SENSOR_CHAN_UPTIME:
		val->val1 = s->at / MSEC_PER_SEC;
		val->val2 = s->at % MSEC_PER_SEC * USEC_PER_MSEC;
		return 0;
	default:
		return -ENOTSUP;
	}
}

#ifdef CONFIG_PM_DEVICE
/* Dark before the system goes to sleep. Whoever measured begins again, not the driver */
static int pm_action(const struct device *dev, enum pm_device_action action)
{
	struct bd_data *data = dev->data;
	int rc = 0;

	switch (action) {
	case PM_DEVICE_ACTION_SUSPEND:
		k_mutex_lock(&data->lock, K_FOREVER);
		rc = stop(dev);
		/* The lamp is off in any case. A chip that did not hear it is told by the thread,
		 * which needs the system for that */
		data->suspended = !rc;
		k_mutex_unlock(&data->lock);
		k_sem_give(&data->kick);
		return rc;
	case PM_DEVICE_ACTION_RESUME:
		data->suspended = false;
		return 0;
	default:
		return -ENOTSUP;
	}
}
#endif

/* Its answer to a value that no program leaves there */
static int probe(const struct bd1688_wires *w, uint8_t *answer)
{
	int rc = bd1688_write(w, BD1688_WAIT, PROBE);

	if (rc == -EBUSY || rc == -EIO || rc == -ETIMEDOUT) {
		rc = bd1688_free_bus(w);
		if (rc)
			return rc;
		k_msleep(BD1688_POWER_ON_MS);
		rc = bd1688_write(w, BD1688_WAIT, PROBE);
	}
	return rc ? rc : i2c_reg_read_byte_dt(&w->bus, BD1688_WAIT, answer);
}

static int init(const struct device *dev)
{
	const struct bd1688_wires *w = dev->config;
	struct bd_data *data = dev->data;
	uint8_t answer = 0;
	int rc;

	if (!i2c_is_ready_dt(&w->bus) || !gpio_is_ready_dt(&w->lamp))
		return -ENODEV;
	rc = gpio_pin_configure_dt(&w->lamp, GPIO_OUTPUT_INACTIVE);
	if (!rc)
		rc = bd1688_reach(w);
	if (rc)
		return rc;
	rc = probe(w, &answer);
	/* It may still be lit from before a restart */
	if (!rc && answer == PROBE)
		rc = bd1688_put_out(w);
	bd1688_release(w);
	if (rc) {
		LOG_WRN("no heart rate sensor answers (%d)", rc);
		return -ENODEV;
	}
	if (answer != PROBE) {
		LOG_WRN("another chip answers, %02x in place of %02x", answer, PROBE);
		return -ENODEV;
	}
	data->dev = dev;
	k_mutex_init(&data->lock);
	k_sem_init(&data->kick, 0, 1);
	k_work_init(&data->work, notify);
	k_timer_init(&data->guard, guard, NULL);
	k_timer_user_data_set(&data->guard, (void *)dev);
	k_thread_create(&data->thread, data->stack, K_KERNEL_STACK_SIZEOF(data->stack), measure,
			(void *)dev, NULL, NULL,
			K_PRIO_PREEMPT(CONFIG_SENSOR_BD1688_THREAD_PRIORITY), 0, K_NO_WAIT);
	k_thread_name_set(&data->thread, "heart_light");
	return 0;
}

static DEVICE_API(sensor, api) = {
	.attr_set = attr_set,
	.sample_fetch = fetch,
	.channel_get = channel_get,
	.trigger_set = trigger_set,
};

#define BD_DEFINE(i)                                                                           \
	static const struct bd1688_wires wires_##i = BD1688_WIRES_INST(i);                     \
	static struct bd_data data_##i;                                                        \
	PM_DEVICE_DT_INST_DEFINE(i, pm_action);                                                \
	SENSOR_DEVICE_DT_INST_DEFINE(i, init, PM_DEVICE_DT_INST_GET(i), &data_##i, &wires_##i, \
				     POST_KERNEL, CONFIG_SENSOR_INIT_PRIORITY, &api);

DT_INST_FOREACH_STATUS_OKAY(BD_DEFINE)
