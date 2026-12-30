// SPDX-License-Identifier: GPL-3.0-only
/*
 * Copyright (c) 2026 Troy Mitchell <me@troy-y.org>
 *
 * Compare CPU and engine costs with the same buffers and reference pixels.
 */
#include <zephyr/kernel.h>
#include <zephyr/logging/log.h>
#include <string.h>
#include <stdlib.h>
#include "janus/drivers/blit.h"
static const struct device *const blitter = DEVICE_DT_GET(DT_CHOSEN(janus_blitter));

LOG_MODULE_REGISTER(epic_bench, CONFIG_JANUS_EPIC_BENCH_LOG_LEVEL);

#ifdef CONFIG_JANUS_EPIC_CLOCK_MATRIX
#include <zephyr/cpu_freq/cpu_freq.h>
#define POINT(node) PSTATE_DT_GET(node),
static const struct pstate *const points[] = { DT_FOREACH_CHILD_STATUS_OKAY(
	DT_PATH(performance_states), POINT) };
#define N	 101
#define START_MS (CONFIG_JANUS_SCREEN_IDLE_MS + 4500)
#else
#define N	 21
#define START_MS 3500
#endif
#define PIX (410 * 494 + 32)
static uint16_t src[PIX] __aligned(32), dst[PIX] __aligned(32), refbuf[PIX] __aligned(32);
static const uint16_t side[] = { 1,  2,	 4,   8,   12,	16,  24,  32,  48, 64,
				 80, 96, 128, 160, 200, 256, 320, 410, 17, 403 };
static uint32_t samples[7][N];

static uint16_t blend(uint16_t fg, uint16_t bg, uint8_t a)
{
	uint32_t f = (fg | (fg << 16U)) & 0x07e0f81f, b = (bg | (bg << 16U)) & 0x07e0f81f;
	b = (b + (((f - b) * (a >> 3)) >> 5)) & 0x07e0f81f;
	return b | (b >> 16);
}

static void software(const struct blit_job *j)
{
	for (unsigned y = 0; y < j->h; y++) {
		unsigned offset = y * j->stride;
		if (j->src && j->alpha == 255)
			memcpy(refbuf + offset, (const uint16_t *)j->src + offset, 2 * j->w);
		else
			for (unsigned i = offset; i < offset + j->w; i++) {
				uint16_t color = j->src ? ((const uint16_t *)j->src)[i] : j->color;
				refbuf[i] = j->alpha == 255 ? color :
							      blend(color, refbuf[i], j->alpha);
			}
	}
}

static unsigned quantile(unsigned k, unsigned q)
{
	uint32_t *v = samples[k];
	for (unsigned i = 1; i < N; i++) {
		uint32_t x = v[i];
		unsigned j = i;
		while (j && v[j - 1] > x) {
			v[j] = v[j - 1];
			j--;
		}
		v[j] = x;
	}
	return k_cyc_to_ns_floor64(v[q]);
}

static uint32_t cpu(void)
{
	k_thread_runtime_stats_t stats;

	k_thread_runtime_stats_get(k_current_get(), &stats);
	return (uint32_t)stats.execution_cycles;
}

static unsigned difference(uint16_t a, uint16_t b)
{
	int dr = (a >> 11) - (b >> 11);
	int dg = ((a >> 5) & 63) - ((b >> 5) & 63);
	int db = (a & 31) - (b & 31);

	return MAX(abs(dr), MAX(abs(dg), abs(db)));
}

static bool sample(unsigned group, unsigned n)
{
	static unsigned errors, guard, worst;
	unsigned ix = group / 4, op = group % 4, w, h, stride, len;
	uint32_t t0, t1, t2, t3, c0, c1, c2;
	struct blit_timing timing;
	int rc;
	struct blit_job j;

	w = side[ix];
	h = w == 410 ? 494 : w == 17 ? 401 : w == 403 ? 9 : w;
	stride = ix >= 18 ? 410 : w;
	len = stride * h + 16;
	if (!group && !n) {
		if (!device_is_ready(blitter) || blit_check(blitter, NULL) != -EINVAL ||
		    blit_submit(blitter, NULL) != -EINVAL ||
		    blit_collect(blitter, true, NULL) != -EINVAL) {
			LOG_ERR("invalid job accepted");
			return false;
		}
		for (unsigned i = 0; i < PIX; i++)
			src[i] = i * 131U;
	}
	j = (struct blit_job){ .dst = dst + 16,
			       .src = op & 1 ? src : NULL,
			       .w = w,
			       .h = h,
			       .stride = stride,
			       .src_stride = stride,
			       .color = 0xe739,
			       .alpha = op >= 2 ? 128 : 255 };
	memset(dst, 0x55, 2 * (len + 16));
	memset(refbuf, 0x55, 2 * len);
	c0 = cpu();
	t0 = k_cycle_get_32();
	software(&j);
	samples[0][n] = k_cycle_get_32() - t0;
	c1 = cpu();
	t1 = k_cycle_get_32();
	rc = blit_submit(blitter, &j);
	t2 = k_cycle_get_32();
	if (!rc) {
		bool busy = n || blit_submit(blitter, &j) == -EBUSY;
		rc = blit_collect(blitter, true, &timing);
		if (!busy)
			rc = -EINVAL;
	}
	t3 = k_cycle_get_32();
	c2 = cpu();
	if (rc) {
		LOG_ERR("abort %u %d", group, rc);
		return false;
	}
	samples[3][n] = c1 - c0;
	samples[4][n] = c2 - c1;
	samples[5][n] = timing.clean_cycles + timing.invalidate_cycles;
	samples[6][n] = timing.irq_cycles;
	samples[1][n] = t2 - t1;
	samples[2][n] = t3 - t1;
	for (unsigned i = 0; i < 16; i++)
		if (dst[i] != 0x5555)
			guard++;
	for (unsigned i = 0; i < len; i++) {
		unsigned delta = difference(j.dst[i], refbuf[i]);

		if (i >= stride * h || i % stride >= w)
			guard += delta != 0;
		else if (delta) {
			errors++;
			worst = MAX(delta, worst);
		}
	}
	if (n + 1 == N) {
#ifdef CONFIG_JANUS_EPIC_CLOCK_MATRIX
		LOG_INF("point %u %u %u %u %u %u %u %u %u", sys_clock_hw_cycles_per_sec(), op, w,
			quantile(0, 50), quantile(0, 95), quantile(0, 99), quantile(2, 50),
			quantile(2, 95), quantile(2, 99));
		LOG_INF("work %u %u %u %u %u %u %u %u", group, quantile(3, 50), quantile(4, 50),
			quantile(5, 50), quantile(6, 50), worst, guard, errors);
		if (worst > 1)
			return false;
#else
		LOG_INF("row %u %u %u %u %u %u %u %u %u", op, w, h, stride, quantile(0, 10),
			quantile(1, 10), quantile(2, 10), quantile(2, 19), errors);
		LOG_INF("cost %u %u %u %u %u %u %u", group, quantile(3, 10), quantile(4, 10),
			quantile(5, 10), quantile(6, 10), worst, guard);
#endif
		if (guard)
			return false;
		errors = guard = worst = 0;
	}
	return true;
}

#ifdef CONFIG_JANUS_EPIC_CLOCK_MATRIX
static int compare_points(void)
{
	unsigned last_hz = 0;

	for (unsigned p = 0; p < ARRAY_SIZE(points); p++) {
		unsigned hz;
		int rc = cpu_freq_pstate_set(points[p]);

		if (rc)
			return rc;
		hz = sys_clock_hw_cycles_per_sec();
		if (!hz || (p && hz >= last_hz))
			return -ERANGE;
		last_hz = hz;
		for (unsigned g = 0; g < ARRAY_SIZE(side) * 4; g++) {
			unsigned w = side[g / 4];

			if (w != 1 && w != 16 && w != 48 && w != 96 && w != 160)
				continue;
			for (unsigned n = 0; n < N; n++) {
				if (!sample(g, n) || sys_clock_hw_cycles_per_sec() != hz)
					return -EIO;
			}
			k_msleep(12);
		}
	}
	return 0;
}
#else
bool epic_matrix_run(void);
#endif

static void benchmark(void *a, void *b, void *c)
{
#ifdef CONFIG_JANUS_EPIC_CLOCK_MATRIX
	int rc, restore;
#endif

	ARG_UNUSED(a);
	ARG_UNUSED(b);
	ARG_UNUSED(c);
#ifdef CONFIG_JANUS_EPIC_CLOCK_MATRIX
	rc = compare_points();
	restore = cpu_freq_pstate_set(points[0]);

	LOG_INF("points complete result %d restore %d hz %u", rc, restore,
		sys_clock_hw_cycles_per_sec());
#else
	LOG_INF("begin %u samples, thread cycles in ns, wall in ns", N);
	if (!epic_matrix_run()) {
		LOG_ERR("matrix rejected");
		return;
	}
	for (unsigned g = 0; g < 4 * ARRAY_SIZE(side); g++) {
		for (unsigned n = 0; n < N; n++)
			if (!sample(g, n)) {
				LOG_ERR("stopped group %u sample %u", g, n);
				return;
			}
		k_msleep(12);
	}
	LOG_INF("complete");
#endif
}

K_THREAD_DEFINE(epic_test, 8192, benchmark, NULL, NULL, NULL, 29, 0, START_MS);
