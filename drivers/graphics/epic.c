// SPDX-License-Identifier: GPL-3.0-only
/*
 * Copyright (c) 2026 Troy Mitchell <me@troy-y.org>
 *
 * SF32LB EPIC job ownership and interrupt completion.
 */
#define DT_DRV_COMPAT sifli_sf32lb_epic

#include <zephyr/cache.h>
#include <zephyr/drivers/clock_control/sf32lb.h>
#include <zephyr/drivers/reset.h>
#include <zephyr/irq.h>
#include <zephyr/kernel.h>
#include <zephyr/pm/device.h>
#include <zephyr/pm/device_runtime.h>
#include <zephyr/sys/barrier.h>
#include "layers.h"

struct epic_config {
	EPIC_TypeDef *base;
	struct sf32lb_clock_dt_spec clock;
	struct reset_dt_spec reset;
	unsigned int irq;
	void (*connect)(void);
};

struct epic_data {
	struct k_sem done;
	atomic_ptr_t owner;
	void *target;
	struct blit_timing timing;
	uint32_t started;
	int64_t deadline;
	size_t bytes;
	bool armed;
	bool held;
};

static void interrupt(const void *arg)
{
	const struct device *dev = arg;
	const struct epic_config *cfg = dev->config;
	struct epic_data *d = dev->data;
	EPIC_TypeDef *e = cfg->base;
	uint32_t irq;

	if (!d->armed)
		return;
	irq = e->EOF_IRQ;
	e->EOF_IRQ = irq;
	if (!(irq & EPIC_EOF_IRQ_IRQ_CAUSE))
		return;
	e->SETTING = 0;
	d->armed = false;
	d->timing.irq_cycles = k_cycle_get_32() - d->started;
	k_sem_give(&d->done);
}

static int recover(const struct device *dev)
{
	const struct epic_config *cfg = dev->config;
	struct epic_data *d = dev->data;
	int rc;

	irq_disable(cfg->irq);
	d->armed = false;
	rc = reset_line_toggle_dt(&cfg->reset);
	k_irq_clear_pending(cfg->irq);
	if (!rc)
		irq_enable(cfg->irq);
	return rc;
}

BUILD_ASSERT(CONFIG_DCACHE_LINE_SIZE == EPIC_LINE);
#define TIMEOUT_MS 40

static int prepare(const struct blit_job *j, struct blit_clip *clip, struct epic_window *window)
{
	int rc = epic_validate(j);

	if (rc)
		return rc;
	*clip = j->clip.w ? j->clip : (struct blit_clip){ 0, 0, j->w, j->h };
	return epic_window_prepare(j, clip, window);
}

static int check(const struct device *dev, const struct blit_job *j)
{
	struct epic_window window;
	struct blit_clip clip;

	ARG_UNUSED(dev);
	return prepare(j, &clip, &window);
}

static int clean(const void *addr, size_t size)
{
	uintptr_t start = ROUND_DOWN((uintptr_t)addr, EPIC_LINE);

	return sys_cache_data_flush_range((void *)start,
					  ROUND_UP((uintptr_t)addr + size, EPIC_LINE) - start);
}

/* Keep the whole cache transaction visible to the idle and DVFS policies,
 * including the interval after EOF but before the owner collects. */
static int acquire(const struct device *dev)
{
	const struct epic_config *cfg = dev->config;
	struct epic_data *d = dev->data;
	enum pm_device_state state;
	int rc;

	pm_device_busy_set(dev);
	if (pm_device_runtime_is_enabled(dev)) {
		rc = pm_device_runtime_get(dev);
	} else if (pm_device_state_get(dev, &state) || state != PM_DEVICE_STATE_ACTIVE) {
		rc = -EHOSTDOWN;
	} else {
		rc = sf32lb_clock_control_on_dt(&cfg->clock);
	}
	if (rc) {
		pm_device_busy_clear(dev);
		return rc;
	}
	d->held = true;
	return 0;
}

static int release(const struct device *dev)
{
	const struct epic_config *cfg = dev->config;
	struct epic_data *d = dev->data;
	int rc;

	d->held = false;
	if (pm_device_runtime_is_enabled(dev))
		rc = pm_device_runtime_put(dev);
	else
		rc = sf32lb_clock_control_off_dt(&cfg->clock);
	pm_device_busy_clear(dev);
	return rc;
}

static int finish(const struct device *dev, int rc, struct blit_timing *timing)
{
	struct epic_data *d = dev->data;
	uint32_t begin;

	if (d->bytes && rc && recover(dev))
		rc = -EIO;
	begin = k_cycle_get_32();
	if (d->bytes && sys_cache_data_invd_range(d->target, d->bytes) && !rc)
		rc = -EIO;
	d->timing.invalidate_cycles = k_cycle_get_32() - begin;
	if (timing)
		*timing = d->timing;
	d->bytes = 0;
	if (d->held && release(dev))
		rc = -EIO;
	atomic_ptr_clear(&d->owner);
	return rc;
}

static int collect(const struct device *dev, bool wait, struct blit_timing *timing)
{
	struct epic_data *d = dev->data;
	void *owner = atomic_ptr_get(&d->owner);
	int64_t left;
	int rc;
	uint32_t t;

	if (!owner)
		return -EINVAL;
	if (k_is_in_isr() || owner != k_current_get())
		return -EPERM;
	left = d->deadline - k_uptime_get();
	t = k_cycle_get_32();
	rc = k_sem_take(&d->done, wait && left > 0 ? K_MSEC(left) : K_NO_WAIT);
	d->timing.wait_cycles += k_cycle_get_32() - t;
	if (rc && !wait && left > 0)
		return -EAGAIN;
	if (rc)
		return finish(dev, -ETIMEDOUT, timing);
	return finish(dev, 0, timing);
}

static int submit(const struct device *dev, const struct blit_job *j)
{
	const struct epic_config *cfg = dev->config;
	struct epic_data *d = dev->data;
	EPIC_TypeDef *e = cfg->base;
	struct epic_window window;
	struct blit_clip clip;
	int rc;
	uint32_t t;
	uint16_t *dst;
	size_t size;

	if (k_is_in_isr())
		return -EPERM;
	if (!atomic_ptr_cas(&d->owner, NULL, k_current_get()))
		return -EBUSY;
	rc = prepare(j, &clip, &window);
	if (rc) {
		atomic_ptr_clear(&d->owner);
		return rc;
	}
	d->timing = (struct blit_timing){ 0 };
	k_sem_reset(&d->done);
	d->deadline = k_uptime_get() + TIMEOUT_MS;
	if ((!j->alpha || (j->src && !window.visible)) && !j->bg && !j->plain) {
		k_sem_give(&d->done);
		return 0;
	}
	rc = acquire(dev);
	if (rc)
		return finish(dev, rc, NULL);
	dst = j->dst + clip.y * j->stride + clip.x;
	size = span(clip.w, clip.h, j->stride, 2);
	t = k_cycle_get_32();
	if (clean(dst, size) ||
	    (j->src && clean(j->src, span(j->src_w ? j->src_w : j->w, j->src_h ? j->src_h : j->h,
					  j->src_stride, pixel_size(j->format)))) ||
	    (j->bg && clean(j->bg, span(j->w, j->h, j->bg_stride, 2))) ||
	    (j->mask && clean(j->mask, span(j->w, j->h, j->mask_stride, 1))))
		return finish(dev, -EIO, NULL);
	d->timing.clean_cycles = k_cycle_get_32() - t;
	d->target = (void *)ROUND_DOWN((uintptr_t)dst, EPIC_LINE);
	d->bytes = ROUND_UP((uintptr_t)dst + size, EPIC_LINE) - (uintptr_t)d->target;
	configure_canvas(e, j, &clip, &window, dst);
	e->EOF_IRQ = e->EOF_IRQ;
	d->deadline = k_uptime_get() + TIMEOUT_MS;
	d->started = k_cycle_get_32();
	d->armed = true;
	e->SETTING = EPIC_SETTING_EOF_IRQ_MASK | EPIC_SETTING_LINE_IRQ_NUM;
	barrier_dsync_fence_full();
	e->COMMAND = EPIC_COMMAND_START;
	return 0;
}

static int power_up(const struct device *dev)
{
	const struct epic_config *cfg = dev->config;
	int rc;

	rc = sf32lb_clock_control_on_dt(&cfg->clock);
	if (rc)
		return rc;
	rc = recover(dev);
	if (sf32lb_clock_control_off_dt(&cfg->clock))
		return -EIO;
	return rc;
}

static int power_action(const struct device *dev, enum pm_device_action action)
{
	const struct epic_config *cfg = dev->config;
	const struct epic_data *d = dev->data;

	switch (action) {
	case PM_DEVICE_ACTION_TURN_ON:
		return power_up(dev);
	case PM_DEVICE_ACTION_RESUME:
		/* Without runtime PM each submission gates the clock itself. */
		if (pm_device_runtime_is_enabled(dev))
			return sf32lb_clock_control_on_dt(&cfg->clock);
		return 0;
	case PM_DEVICE_ACTION_SUSPEND:
		if (d->held)
			return -EBUSY;
		return sf32lb_clock_control_off_dt(&cfg->clock);
	case PM_DEVICE_ACTION_TURN_OFF:
		irq_disable(cfg->irq);
		k_irq_clear_pending(cfg->irq);
		return 0;
	default:
		return -ENOTSUP;
	}
}

static int initialize(const struct device *dev)
{
	const struct epic_config *cfg = dev->config;
	struct epic_data *d = dev->data;

	if (!sf32lb_clock_is_ready_dt(&cfg->clock) || !device_is_ready(cfg->reset.dev))
		return -ENODEV;
	k_sem_init(&d->done, 0, 1);
	cfg->connect();
	return pm_device_driver_init(dev, power_action);
}

static DEVICE_API(blit, epic_api) = {
	.check = check,
	.submit = submit,
	.collect = collect,
};

#define EPIC_DEFINE(n)                                                                         \
	static void connect_##n(void)                                                          \
	{                                                                                      \
		IRQ_CONNECT(DT_INST_IRQN(n), DT_INST_IRQ(n, priority), interrupt,              \
			    DEVICE_DT_INST_GET(n), 0);                                         \
	}                                                                                      \
	static struct epic_data data_##n;                                                      \
	static const struct epic_config config_##n = {                                         \
		.base = (EPIC_TypeDef *)DT_INST_REG_ADDR(n),                                   \
		.clock = SF32LB_CLOCK_DT_INST_SPEC_GET(n),                                     \
		.reset = RESET_DT_SPEC_INST_GET(n),                                            \
		.irq = DT_INST_IRQN(n),                                                        \
		.connect = connect_##n,                                                        \
	};                                                                                     \
	PM_DEVICE_DT_INST_DEFINE(n, power_action, PM_DEVICE_ISR_SAFE);                         \
	DEVICE_DT_INST_DEFINE(n, initialize, PM_DEVICE_DT_INST_GET(n), &data_##n, &config_##n, \
			      POST_KERNEL, CONFIG_KERNEL_INIT_PRIORITY_DEVICE, &epic_api);

DT_INST_FOREACH_STATUS_OKAY(EPIC_DEFINE)
