// SPDX-License-Identifier: GPL-3.0-only
/*
 * Copyright (c) 2026 Troy Mitchell <me@troy-y.org>
 *
 * Compare device output against independent composition cases.
 */
#include "janus/drivers/blit.h"
#include "trace/ui.h"

#include <zephyr/cache.h>
#include <zephyr/drivers/clock_control/sf32lb.h>
#include <zephyr/pm/device.h>
#include <zephyr/pm/device_runtime.h>
#include <zephyr/kernel.h>
#include <zephyr/logging/log.h>
#include <zephyr/irq.h>
#include <zephyr/devicetree.h>
#include <stdlib.h>
#include <string.h>

static const struct device *const blitter = DEVICE_DT_GET(DT_CHOSEN(janus_blitter));

LOG_MODULE_REGISTER(epic_matrix, CONFIG_JANUS_EPIC_MATRIX_LOG_LEVEL);

#define SIDE	 81
#define PITCH	 85
#define PIXELS	 (PITCH * SIDE)
#define GUARD	 16
#define REPS	 11
#define BG	 0x52c9
#define SENTINEL 0xa53c

/* Both the output and the inputs deliberately have row padding. */
struct buffers {
	uint32_t argb[PIXELS] __aligned(32);
	uint16_t dst[PIXELS + 2 * GUARD] __aligned(32);
	uint16_t rgb[PIXELS] __aligned(32);
	uint8_t coverage[PIXELS] __aligned(32);
};

static struct buffers external;
static uint16_t expected[PIXELS], backdrop[PIXELS];
static uint8_t mask[PIXELS];
static atomic_t traffic;
static unsigned cases, guard_errors, failures;
static uint32_t histogram[REPS];

struct rotation {
	int angle, cos, sin;
};

/* Fixed-point reference, independent of the accelerator and LVGL. */
static const struct rotation rotations[] = {
	{ 0, 16384, 0 },	 { 900, 0, 16384 },	 { 1800, -16384, 0 },
	{ 2700, 0, -16384 },	 { 300, 14189, 8192 },	 { 450, 11585, 11585 },
	{ 1370, -11982, 11174 }, { -300, 14189, -8192 }, { -900, 0, -16384 },
};

static int divide(int32_t n, int32_t d)
{
	return (n < 0 ? n - d / 2 : n + d / 2) / d;
}

static uint16_t mix(uint16_t fg, uint16_t bg, int a)
{
	int b = 255 - a;
	unsigned r = ((fg >> 11) * a + (bg >> 11) * b + 127) / 255;
	unsigned g = (((fg >> 5) & 63) * a + ((bg >> 5) & 63) * b + 127) / 255;
	unsigned blue = ((fg & 31) * a + (bg & 31) * b + 127) / 255;

	return (r << 11) | (g << 5) | blue;
}

static uint16_t reference(const struct blit_job *j, const struct rotation *rot, int x, int y)
{
	int dx = x - j->pivot_x - j->x, dy = y - j->pivot_y - j->y;
	int sx, sy, i, alpha = j->alpha;
	uint16_t color = j->color;
	uint16_t bg = j->bg ? j->bg[y * j->bg_stride + x] : BG;

	if (j->src) {
		/* The video layer rotates before scaling. */
		dx = divide(dx * 65536, j->scale_x);
		dy = divide(dy * 65536, j->scale_y);
		sx = j->pivot_x + divide(rot->cos * dx + rot->sin * dy, 1 << 22);
		sy = j->pivot_y + divide(rot->cos * dy - rot->sin * dx, 1 << 22);
		if (sx < 0 || sy < 0 || sx >= j->src_w || sy >= j->src_h)
			return bg;
		i = sy * j->src_stride + sx;
		if (j->format == BLIT_FMT_A8) {
			alpha = (alpha * ((const uint8_t *)j->src)[i] + 127) / 255;
		} else if (j->format == BLIT_FMT_ARGB8888) {
			uint32_t v = ((const uint32_t *)j->src)[i];

			alpha = (alpha * (v >> 24) + 127) / 255;
			color = ((v >> 8) & 0xf800) | ((v >> 5) & 0x7e0) | ((v >> 3) & 31);
		} else {
			color = ((const uint16_t *)j->src)[i];
		}
	}
	if (j->mask)
		alpha = (alpha * j->mask[y * j->mask_stride + x] + 127) / 255;
	return mix(color, bg, alpha);
}

static void prepare(struct buffers *b)
{
	for (unsigned i = 0; i < PIXELS; i++) {
		unsigned x = i % PITCH, y = i / PITCH;
		uint32_t red = x * 255 / SIDE, green = y * 255 / SIDE;
		uint32_t blue = (x + y) * 127 / SIDE;
		unsigned a = (x * 7 + y * 13) & 255;

		b->argb[i] = (a << 24) | (red << 16) | (green << 8) | blue;
		b->rgb[i] = ((red >> 3) << 11) | ((green >> 2) << 5) | (blue >> 3);
		b->coverage[i] = a;
		mask[i] = x * 255 / PITCH;
		backdrop[i] = (i & 1) ? 0xa8b5 : 0x07c0;
	}
}

static int cmp(const void *a, const void *b)
{
	uint32_t x = *(const uint32_t *)a, y = *(const uint32_t *)b;

	return (x > y) - (x < y);
}

static uint32_t ns(uint32_t ticks)
{
	return k_cyc_to_ns_floor64(ticks);
}

struct result {
	unsigned max, changed, beyond, guards, completions, lcd, missing, interior;
	uint32_t cpu, elapsed;
};

static unsigned difference(uint16_t a, uint16_t b)
{
	int dr = (a >> 11) - (b >> 11);
	int dg = ((a >> 5) & 63) - ((b >> 5) & 63);
	int db = (a & 31) - (b & 31);

	return MAX(abs(dr), MAX(abs(dg), abs(db)));
}

static uint32_t cpu(void)
{
	k_thread_runtime_stats_t s;

	k_thread_runtime_stats_get(k_current_get(), &s);
	return (uint32_t)s.execution_cycles;
}

static int measure(struct buffers *b, struct blit_job *job, const struct rotation *rot, bool cold,
		   unsigned reps, struct result *r)
{
	struct blit_clip clip = job->clip;
	unsigned pixels = job->stride * job->h;
	uint32_t count = ui_trace_total(UI_LCD).count;
	unsigned offset = job->dst - b->dst;

	*r = (struct result){ 0 };
	for (unsigned i = 0; i < pixels; i++) {
		unsigned x = i % job->stride, y = i / job->stride;

		expected[i] = x < job->w ? reference(job, rot, x, y) : SENTINEL;
	}
	for (unsigned rep = 0; rep < reps; rep++) {
		uint32_t start, charged;
		int rc;

		for (unsigned i = 0; i < ARRAY_SIZE(b->dst); i++)
			b->dst[i] = SENTINEL;
		for (unsigned i = 0; i < pixels; i++)
			if (i % job->stride < job->w)
				job->dst[i] = BG;
		if (cold && sys_cache_data_flush_and_invd_range(b, sizeof(*b)))
			return -EIO;
		charged = cpu();
		start = k_cycle_get_32();
		rc = blit_submit(blitter, job);
		if (!rc) {
			rc = blit_collect(blitter, false, NULL);
			if (rc == -EAGAIN)
				rc = blit_collect(blitter, true, NULL);
			else
				r->completions++;
		}
		histogram[rep] = k_cycle_get_32() - start;
		r->cpu += cpu() - charged;
		if (rc)
			return rc;
		for (unsigned i = 0; i < ARRAY_SIZE(b->dst); i++) {
			unsigned at = i - offset, x = at % job->stride, y = at / job->stride;
			uint16_t actual = b->dst[i];
			unsigned d;

			if (at >= pixels || x >= job->w) {
				r->guards += actual != SENTINEL;
				continue;
			}
			if (clip.w && (x < clip.x || x >= clip.x + clip.w || y < clip.y ||
				       y >= clip.y + clip.h)) {
				r->guards += actual != BG;
				continue;
			}
			d = difference(actual, expected[at]);
			r->max = MAX(d, r->max);
			r->changed += d != 0;
			r->beyond += d > 1;
			r->missing += d > 1 && actual == BG;
			r->interior += d > 1 && x && y && x + 1 < job->w && y + 1 < job->h;
		}
	}
	qsort(histogram, reps, sizeof(*histogram), cmp);
	r->elapsed = ns(histogram[reps / 2]);
	r->cpu = ns(r->cpu / reps);
	r->lcd = ui_trace_total(UI_LCD).count - count;
	cases += reps;
	guard_errors += r->guards;
	return 0;
}

/* Stop on any write outside the clip. Pixel deviations are recorded even
 * for unsupported hardware paths so the policy can reject them. */
static bool run(struct buffers *b, unsigned id, struct blit_job j, unsigned angle, bool cold)
{
	struct result r;
	int rc;

	j.angle = rotations[angle].angle;
	rc = measure(b, &j, &rotations[angle], cold, REPS, &r);
	LOG_INF("case %u %d %u %u %u %u %u %u %u %u %u %u", id, rc, r.elapsed, r.cpu, r.max,
		r.changed, r.beyond, r.guards, r.completions, r.lcd, r.missing, r.interior);
	if (rc)
		failures++;
	return !r.guards;
}

static struct blit_job base(struct buffers *b)
{
	return (struct blit_job){
		.dst = b->dst + GUARD,
		.src = b->rgb,
		.w = SIDE,
		.h = SIDE,
		.stride = PITCH,
		.src_stride = PITCH,
		.src_w = SIDE,
		.src_h = SIDE,
		.pivot_x = SIDE / 2,
		.pivot_y = SIDE / 2,
		.scale_x = 256,
		.scale_y = 256,
		.color = 0xe739,
		.alpha = 255,
	};
}

static bool transforms(struct buffers *b, unsigned group)
{
	static const uint16_t scale[] = { 26,  32,  64,	 128, 192, 230, 256,
					  275, 320, 384, 512, 768, 1024 };
	struct blit_job j = base(b);

	prepare(b);
	for (unsigned a = 0; a < ARRAY_SIZE(rotations); a++)
		if (!run(b, group + a, j, a, false))
			return false;
	for (unsigned i = 0; i < ARRAY_SIZE(scale); i++) {
		j.scale_x = j.scale_y = scale[i];
		if (!run(b, group + 10 + i, j, 0, false))
			return false;
	}
	j.scale_x = 192;
	j.scale_y = 320;
	j.x = -7;
	j.y = 4;
	j.clip = (struct blit_clip){ 7, 5, 61, 69 };
	if (!run(b, group + 23, j, 5, true))
		return false;
	for (unsigned k = 0; k < 3; k++) {
		j = base(b);
		j.format = k;
		if (k == BLIT_FMT_ARGB8888)
			j.src = b->argb;
		if (k == BLIT_FMT_A8)
			j.src = b->coverage;
		for (unsigned i = 0; i < 8; i++) {
			unsigned id = group + 24 + 8 * k + i;

			j.clip = i & 1 ? (struct blit_clip){ 3, 9, 57, 67 } :
					 (struct blit_clip){ 0 };
			j.alpha = i & 2 ? 127 : 255;
			j.scale_x = j.scale_y = i & 4 ? 192 : 256;
			if (!run(b, id, j, i & 4 ? 1 : 0, i & 1))
				return false;
		}
		j = base(b);
		j.format = k;
		if (k == BLIT_FMT_ARGB8888)
			j.src = b->argb;
		if (k == BLIT_FMT_A8)
			j.src = b->coverage;
		j.mask = mask;
		j.mask_stride = PITCH;
		j.bg = backdrop;
		j.bg_stride = PITCH;
		if (!run(b, group + 48 + k, j, 0, false))
			return false;
	}
	for (unsigned i = 0; i < 16; i++) {
		j = base(b);
		j.dst += i;
		j.w = j.src_w = SIDE - i;
		j.h = j.src_h = SIDE - 1;
		j.src = b->rgb + i;
		if (!run(b, group + 51 + i, j, 0, i & 1))
			return false;
	}
	return true;
}

/* Detect cropped borders and subpixel shifts with a non-symmetric pattern. */
static bool edges(struct buffers *b, unsigned group)
{
	for (unsigned i = 0; i < PIXELS; i++)
		b->rgb[i] = (uint16_t)((i * 9137 + 231) ^ (i >> 4));
	for (int k = 0; k < 4; k++) {
		struct blit_job j = base(b);
		j.w = j.h = j.src_w = j.src_h = SIDE - (k & 1);
		j.pivot_x = j.pivot_y = j.w / 2;
		if (k & 2)
			j.clip = (struct blit_clip){ 2, 2, j.w - 4, j.h - 4 };
		for (int a = 0; a < 4; a++)
			if (!run(b, group + 4 * k + a, j, a, false))
				return false;
	}
	return true;
}

static uint32_t random_step(uint32_t *seed)
{
	*seed = *seed * 1664525U + 1013904223U;
	return *seed >> 8;
}

/* Exercise odd cache boundaries, first/last column, and rapid reuse. */
static bool stress(struct buffers *b)
{
	uint32_t seed = 0x53464c49;
	unsigned errors = 0, worst = 0;
	prepare(b);
	for (unsigned n = 0; n < 4096; n++) {
		struct blit_job j = base(b);
		struct result r;
		int rc;
		j.w = j.src_w = 1 + random_step(&seed) % 48;
		j.h = j.src_h = 1 + random_step(&seed) % 32;
		j.stride = j.src_stride = j.w + random_step(&seed) % 24;
		j.dst += random_step(&seed) % 16;
		j.clip.x = random_step(&seed) % j.w;
		j.clip.y = random_step(&seed) % j.h;
		j.clip.w = 1 + random_step(&seed) % (j.w - j.clip.x);
		j.clip.h = 1 + random_step(&seed) % (j.h - j.clip.y);
		j.alpha = random_step(&seed);
		j.format = n % 3;
		if (j.format == BLIT_FMT_ARGB8888)
			j.src = b->argb;
		if (j.format == BLIT_FMT_A8)
			j.src = b->coverage;
		rc = measure(b, &j, rotations, n % 4 == 0, 1, &r);
		if (rc || r.guards) {
			LOG_ERR("stress %u rc %d guards %u", n, rc, r.guards);
			return false;
		}
		if (r.beyond && !errors)
			LOG_ERR("first mismatch %u fmt %u pitch %u rect %u %u %u %u alpha %u", n,
				j.format, j.stride, j.clip.x, j.clip.y, j.clip.w, j.clip.h,
				j.alpha);
		errors += r.beyond;
		worst = MAX(worst, r.max);
		if (!(n % 64))
			k_msleep(1);
	}
	LOG_INF("stress 4096 worst %u beyond %u", worst, errors);
	return !errors;
}

static bool alphas(struct buffers *b)
{
	for (unsigned fmt = 0; fmt < 4; fmt++) {
		struct blit_job j = base(b);
		unsigned peak = 0, bad = 0, changed = 0;

		j.src_w = j.w = 17;
		j.src_h = j.h = 13;
		j.format = fmt % 3;
		if (fmt == 1)
			j.src = b->argb;
		else if (fmt == 2)
			j.src = b->coverage;
		else if (fmt == 3) {
			j.src = NULL;
			j.scale_x = j.scale_y = 0;
		}
		for (int i = 0; i < 256; i++) {
			struct result r;
			int rc;

			j.alpha = i;
			rc = measure(b, &j, rotations, false, 1, &r);
			if (rc || r.guards) {
				LOG_ERR("alpha %u %d rc %d guard %u", fmt, i, rc, r.guards);
				return false;
			}
			peak = MAX(peak, r.max);
			changed += r.changed;
			bad += r.beyond;
			if (!(i % 32))
				k_msleep(1);
		}
		LOG_INF("alpha %u all 256 max %u changed %u beyond %u", fmt, peak, changed, bad);
	}
	return true;
}

static int foreign_result;
static K_SEM_DEFINE(checked_owner, 0, 1);

static void check_other_thread(struct k_work *work)
{
	ARG_UNUSED(work);
	foreign_result = blit_collect(blitter, false, NULL);
	k_sem_give(&checked_owner);
}

static K_WORK_DEFINE(owner_work, check_other_thread);

/* Observe the real RCC gate as well as Zephyr's bookkeeping. A separate
 * runtime reference may outlive a transfer, but busy must follow the job. */
static bool power_state(bool job, unsigned refs)
{
	static const struct sf32lb_clock_dt_spec clock =
		SF32LB_CLOCK_DT_SPEC_GET(DT_CHOSEN(janus_blitter));
	bool runtime = pm_device_runtime_is_enabled(blitter);
	enum pm_device_state state;
	enum clock_control_status gate = sf32lb_clock_control_get_status_dt(&clock);

	if (pm_device_state_get(blitter, &state) ||
	    pm_device_is_busy(blitter) != (IS_ENABLED(CONFIG_PM_DEVICE) && job))
		return false;
	if (runtime && pm_device_runtime_usage(blitter) != (int)refs)
		return false;
	if (state != (runtime && !refs ? PM_DEVICE_STATE_SUSPENDED : PM_DEVICE_STATE_ACTIVE))
		return false;
	return gate == (refs ? CLOCK_CONTROL_STATUS_ON : CLOCK_CONTROL_STATUS_OFF);
}

static bool power_cycle(struct buffers *b)
{
	struct blit_job j = base(b);
	bool runtime = pm_device_runtime_is_enabled(blitter);
	bool ok;
	int rc;

	if (!power_state(false, 0))
		return false;
	j.alpha = 0;
	if (blit_submit(blitter, &j))
		return false;
	ok = power_state(false, 0);
	if (blit_collect(blitter, true, NULL) || !ok || !power_state(false, 0))
		return false;
	if (runtime && pm_device_runtime_get(blitter))
		return false;
	j.alpha = 255;
	rc = blit_submit(blitter, &j);
	if (!rc) {
		ok = power_state(true, runtime ? 2 : 1) && blit_submit(blitter, &j) == -EBUSY;
		rc = blit_collect(blitter, true, NULL);
	}
	ok = !rc && ok && power_state(false, runtime ? 1 : 0);
	if (runtime && pm_device_runtime_put(blitter))
		return false;
	ok = ok && power_state(false, 0);
	LOG_INF("power runtime %u cycle %u", runtime, ok);
	return ok;
}

static bool ownership(struct buffers *b)
{
	struct blit_job j = base(b);
	int rc, result;

	if (!device_is_ready(blitter) || blit_check(blitter, &j) || blit_submit(blitter, &j))
		return false;
	rc = k_work_submit(&owner_work);
	if (rc >= 0)
		rc = k_sem_take(&checked_owner, K_MSEC(200));
	result = blit_collect(blitter, true, NULL);
	LOG_INF("owner %d foreign %d complete %d", rc, foreign_result, result);
	return !rc && foreign_result == -EPERM && !result && power_state(false, 0) &&
	       blit_collect(blitter, false, NULL) == -EINVAL;
}

static bool recovery(struct buffers *b)
{
	struct blit_job j = base(b);
	int ret, resumed;
	bool idle;

	j.src_stride = 1;
	if (blit_submit(blitter, &j) != -EINVAL)
		return false;
	j = base(b);
	j.src = (const uint8_t *)b->rgb + 1;
	if (blit_submit(blitter, &j) != -EINVAL)
		return false;
	j.src = j.dst;
	if (blit_submit(blitter, &j) != -EINVAL)
		return false;
	j = base(b);
	j.clip = (struct blit_clip){ 0, 1, SIDE, SIDE };
	if (blit_submit(blitter, &j) != -EINVAL)
		return false;
	j = base(b);
	/* The device is initialized. Suppress one completion interrupt. */
	irq_disable(DT_IRQN(DT_CHOSEN(janus_blitter)));
	ret = blit_submit(blitter, &j);
	if (!ret)
		ret = blit_collect(blitter, true, NULL);
	irq_enable(DT_IRQN(DT_CHOSEN(janus_blitter)));
	idle = power_state(false, 0);
	resumed = blit_submit(blitter, &j);
	if (!resumed)
		resumed = blit_collect(blitter, true, NULL);
	LOG_INF("timeout %d resumed %d", ret, resumed);
	return ret == -ETIMEDOUT && idle && !resumed && power_state(false, 0) &&
	       j.dst[0] == b->rgb[0];
}

bool epic_matrix_traffic(void);
bool epic_matrix_traffic(void)
{
	return atomic_get(&traffic) != 0;
}

bool epic_matrix_run(void);
bool epic_matrix_run(void)
{
	struct blit_job j = base(&external);
	bool ok;

	cases = guard_errors = failures = 0;
	prepare(&external);
	if (!ownership(&external) || !power_cycle(&external))
		return false;
	atomic_set(&traffic, 1);
	for (unsigned i = 0; i < 8; i++) {
		j.alpha = i & 2 ? 128 : 255;
		if (!run(&external, 200 + i, j, i & 1, i & 4)) {
			atomic_clear(&traffic);
			return false;
		}
	}
	atomic_clear(&traffic);
	ok = transforms(&external, 0) && alphas(&external) && recovery(&external) &&
	     edges(&external, 70) && stress(&external);
#if DT_HAS_CHOSEN(janus_blit_scratch)
	BUILD_ASSERT(sizeof(struct buffers) <= DT_REG_SIZE(DT_CHOSEN(janus_blit_scratch)));
	if (ok) {
		struct buffers *internal = (void *)DT_REG_ADDR(DT_CHOSEN(janus_blit_scratch));
		ok = transforms(internal, 100) && edges(internal, 170);
	}
#endif
	ok = ok && power_state(false, 0);
	LOG_INF("matrix samples %u guard %u failures %u checks %d", cases, guard_errors, failures,
		ok);
	return ok && !guard_errors && !failures;
}
