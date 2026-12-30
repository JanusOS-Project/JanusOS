// SPDX-License-Identifier: GPL-3.0-only
/*
 * Copyright (c) 2026 Troy Mitchell <me@troy-y.org>
 *
 * Replay recorded movement: the player by itself, its device through the sensor interface, and
 * the command with the health service's collector behind it. tests/scripts/replay.mjs compares a
 * whole image with the host.
 */
#include "accel_player.h"
#include "datacenter/topics/topics.h"
#include "health/motion_hw.h"
#include "health/outcome.h"
#include "health/replay.h"
#include "janus/drivers/sensor/accel_replay.h"
#include "trace/report.h"

#include <zephyr/drivers/sensor.h>
#include <zephyr/kernel.h>
#include <zephyr/sys/base64.h>

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static int failures;
#define CHECK(cond)                                                              \
	do {                                                                     \
		if (!(cond)) {                                                   \
			printf("  FAIL %s:%d: %s\n", __FILE__, __LINE__, #cond); \
			failures++;                                              \
		}                                                                \
	} while (0)

static struct accel_player player;
static struct accel_frame store[1200];
static struct accel_span spans[3];

/* ---- the player */

/* Put n samples whose x counts up from a value */
static int put(uint32_t at, uint32_t n, int16_t x)
{
	struct accel_frame frames[16];

	for (uint32_t i = 0; i < n; i++)
		frames[i] = (struct accel_frame){ { (int16_t)(x + i), 0, 1000 } };
	return accel_player_put(&player, at, frames, n);
}

/* Put n samples of one pose */
static void hold(uint32_t at, uint32_t n, int16_t x)
{
	const struct accel_frame frame = { { x, 0, 1000 } };

	for (uint32_t i = 0; i < n; i++)
		CHECK(accel_player_put(&player, at + i, &frame, 1) == 0);
}

static void begin(void)
{
	accel_player_init(&player, store, ARRAY_SIZE(store), spans, ARRAY_SIZE(spans));
}

/* Where the interrupt comes next, or -2 for never */
static int due(void)
{
	int64_t at;

	return accel_player_due(&player, &at) ? (int)at : -2;
}

/* Read a batch, with the interrupt there: the samples until there are no more, or an error */
static int batch(int16_t *x)
{
	struct accel_frame frame;

	for (int n = 0;; n++) {
		int rc = accel_player_fetch(&player, true, &frame);

		if (rc == -EAGAIN)
			return n;
		if (rc)
			return rc;
		if (x)
			x[n] = frame.mg[0];
	}
}

/* Play from the start, as the collector does: the read fails, and it starts the stream again */
static void play(void)
{
	accel_player_stream(&player, true);
	CHECK(accel_player_start(&player) == 0);
	CHECK(batch(NULL) == -EIO);
	accel_player_stream(&player, true);
}

static void test_recording(void)
{
	begin();
	CHECK(accel_player_end(&player) == 0);
	CHECK(accel_player_start(&player) == -ENODATA);
	CHECK(put(10, 0, 0) == -EINVAL);
	CHECK(put(UINT32_MAX - 1, 2, 0) == -EINVAL);
	CHECK(put(10, 4, 0) == 0);
	CHECK(put(14, 4, 4) == 0);
	CHECK(player.span_count == 1 && player.frame_count == 8);
	CHECK(put(20, 4, 20) == 0);
	CHECK(player.span_count == 2 && accel_player_end(&player) == 24);

	/* Sent twice: the same is there already, anything else is not taken */
	CHECK(put(14, 4, 4) == 0 && put(12, 4, 2) == 0 && put(20, 4, 20) == 0);
	CHECK(player.frame_count == 12);
	CHECK(put(14, 4, 5) == -EEXIST);
	CHECK(put(8, 4, 0) == -EEXIST);
	CHECK(put(16, 4, 6) == -EEXIST); /* past a stretch's end */
	CHECK(put(22, 4, 22) == -EEXIST); /* past the last one's */

	CHECK(put(30, 4, 0) == 0);
	CHECK(put(40, 4, 0) == -ENOSPC); /* a fourth stretch */
	accel_player_stream(&player, true);
	CHECK(accel_player_start(&player) == 0);
	CHECK(put(34, 4, 4) == -EBUSY && accel_player_clear(&player) == -EBUSY);
	CHECK(accel_player_start(&player) == -EBUSY);
	accel_player_stop(&player);
	CHECK(accel_player_clear(&player) == 0);
	CHECK(accel_player_end(&player) == 0);
	hold(0, ARRAY_SIZE(store), 0);
	CHECK(put(ARRAY_SIZE(store), 1, 0) == -ENOSPC);
}

static void test_stream(void)
{
	struct accel_frame frame;
	int16_t x[16];

	begin();
	CHECK(put(100, 6, 100) == 0 && put(110, 10, 110) == 0);
	CHECK(due() == -2);
	CHECK(accel_player_fetch(&player, true, &frame) == -EACCES);

	/* Still, before a start: batches of the watermark and nothing between them */
	accel_player_stream(&player, true);
	CHECK(due() == 3);
	CHECK(accel_player_fetch(&player, false, &frame) == -EAGAIN);
	CHECK(batch(x) == 4 && x[3] == 0 && !player.recorded);
	CHECK(due() == 7);
	accel_player_batch(&player, 10);
	CHECK(due() == 13 && batch(x) == 10);

	/* A start fails the next read, at once, and the stream after it is the recording */
	CHECK(accel_player_start(&player) == 0);
	CHECK(due() == 13);
	CHECK(accel_player_fetch(&player, false, &frame) == -EIO);
	CHECK(accel_player_fetch(&player, true, &frame) == -EACCES);
	accel_player_stream(&player, true);
	CHECK(due() == 103);
	CHECK(batch(x) == 4 && x[0] == 100 && x[3] == 103 && player.recorded && player.read == 104);
	/* The last pose holds in a gap */
	accel_player_batch(&player, 10);
	CHECK(due() == 113);
	CHECK(batch(x) == 10 && x[1] == 105 && x[5] == 105 && x[6] == 110 && x[9] == 113);
	/* The last batch is short. Then the read fails once more, and it is still again */
	CHECK(batch(x) == 6 && x[5] == 119 && player.read == 120);
	CHECK(due() == 119);
	CHECK(batch(x) == -EIO);
	accel_player_stream(&player, true);
	CHECK(batch(x) == 4 && x[0] == 119 && !player.recorded && player.read == 120);

	/* Again from the beginning, and stopped inside a batch */
	play();
	CHECK(accel_player_fetch(&player, true, &frame) == 0 && frame.mg[0] == 100);
	accel_player_stop(&player);
	CHECK(batch(x) == 3 && x[2] == 103);
	CHECK(batch(x) == -EIO);
	accel_player_stream(&player, false);
	CHECK(due() == -2);
}

static void test_parking(void)
{
	int16_t x[16];

	/* Still for good: at rest a parked watch is never woken, and a start wakes it */
	begin();
	hold(0, 40, 0);
	accel_player_stream(&player, true);
	accel_player_park(&player, true);
	CHECK(due() == -2);
	CHECK(batch(NULL) == -EACCES);
	CHECK(accel_player_start(&player) == 0);
	CHECK(due() == -1);
	accel_player_park(&player, false);
	CHECK(batch(NULL) == -EIO);

	/* A small turn does not raise the interrupt. A larger one does with its second conversion,
	 * the eighth sample, if the first one falls into it. While the watch streams, the filter
	 * settles on the new pose. The end wakes the watch, too. */
	begin();
	hold(0, 40, 0);
	hold(40, 40, 50);
	hold(80, 400, 200);
	play();
	CHECK(batch(x) == 4);
	accel_player_park(&player, true);
	CHECK(due() == 87);
	accel_player_park(&player, false);
	CHECK(batch(x) == 4 && x[0] == 200 && player.read == 92);
	while (player.read < 380)
		CHECK(batch(x) == 4);
	accel_player_park(&player, true);
	CHECK(due() == 479);
	accel_player_park(&player, false);
	CHECK(batch(x) == -EIO);
	accel_player_stream(&player, true);
	CHECK(!player.recorded && batch(x) == 4);

	/* A single conversion off is a knock on the table */
	begin();
	hold(0, 40, 0);
	hold(40, 4, 500);
	hold(44, 40, 0);
	play();
	CHECK(batch(x) == 4);
	accel_player_park(&player, true);
	CHECK(due() == 83 && player.state == ACCEL_ENDING);

	/* The filter follows a slow turn, and a quick one of the same size wakes the watch */
	begin();
	for (int i = 0; i < 1000; i++)
		hold(i, 1, (int16_t)(i / 10));
	play();
	CHECK(batch(x) == 4);
	accel_player_park(&player, true);
	CHECK(due() == 999 && player.state == ACCEL_ENDING);

	/* The first sample after a gap wakes it whatever it is, for the watch was woken there */
	begin();
	hold(0, 40, 0);
	hold(1000, 40, 0);
	hold(5000, 8, 7);
	play();
	CHECK(batch(x) == 4);
	accel_player_park(&player, true);
	CHECK(due() == 999);
	accel_player_park(&player, false);
	CHECK(batch(x) == 4 && player.read == 1004);
	accel_player_park(&player, true);
	CHECK(due() == 4999);
	/* Stopped while parked */
	accel_player_stop(&player);
	CHECK(due() == 4999);
	accel_player_park(&player, false);
	CHECK(batch(x) == -EIO);
}

/* ---- the device */

static const struct device *const accel = DEVICE_DT_GET(DT_ALIAS(accel0));
static const struct sensor_trigger watermark = {
	.type = SENSOR_TRIG_FIFO_WATERMARK,
	.chan = SENSOR_CHAN_ACCEL_XYZ,
};
static const struct sensor_trigger movement = {
	.type = SENSOR_TRIG_MOTION,
	.chan = SENSOR_CHAN_ACCEL_XYZ,
};
static K_SEM_DEFINE(irq, 0, 1);
static const struct sensor_trigger *raised;

static void interrupt(const struct device *dev, const struct sensor_trigger *trigger)
{
	CHECK(dev == accel);
	raised = trigger;
	k_sem_give(&irq);
}

static int set(enum sensor_attribute attr, int32_t value)
{
	const struct sensor_value v = { .val1 = value };

	return sensor_attr_set(accel, SENSOR_CHAN_ACCEL_XYZ, attr, &v);
}

static int read_mg(int16_t *mg)
{
	struct sensor_value xyz[3];
	int rc = sensor_sample_fetch_chan(accel, SENSOR_CHAN_ACCEL_XYZ);

	if (rc)
		return rc;
	CHECK(sensor_channel_get(accel, SENSOR_CHAN_ACCEL_XYZ, xyz) == 0);
	for (int i = 0; i < 3; i++) {
		int32_t v = sensor_ms2_to_mg(&xyz[i]);

		mg[i] = (int16_t)v;
		CHECK(mg[i] == v);
	}
	return 0;
}

/* Have the recording play, as the collector would */
static void start(unsigned speed)
{
	int16_t mg[3];

	k_sem_reset(&irq);
	CHECK(accel_replay_start(speed) == 0);
	CHECK(k_sem_take(&irq, K_MSEC(60)) == 0);
	CHECK(read_mg(mg) == -EIO);
	k_sem_reset(&irq);
	CHECK(set(SENSOR_ATTR_SAMPLING_FREQUENCY, 50) == 0);
}

/* Whether this long has passed. QEMU goes by the host's clock here, and may be held up. */
static bool passed(uint32_t from, uint32_t ms)
{
	uint32_t now = k_uptime_get_32() - from;

	if (now < ms || now > ms + 60)
		printf("  %u ms in place of %u\n", now, ms);
	return now >= ms && now <= ms + 60;
}

static void test_device(void)
{
	const struct sensor_trigger other = { .type = SENSOR_TRIG_TAP,
					      .chan = SENSOR_CHAN_ACCEL_XYZ };
	const struct sensor_value rate = { .val1 = 50 };
	int16_t mg[3], still[8][3] = { 0 };
	struct accel_replay_status status;
	uint32_t at, from;

	CHECK(device_is_ready(accel));
	/* Refused where the chip's driver refuses */
	CHECK(set(SENSOR_ATTR_SAMPLING_FREQUENCY, 25) == -EINVAL);
	CHECK(set(SENSOR_ATTR_FULL_SCALE, 2) == -ENOTSUP);
	CHECK(set(SENSOR_ATTR_BATCH_DURATION, k_ms_to_ticks_near32(80)) == -EACCES);
	CHECK(sensor_attr_set(accel, SENSOR_CHAN_GYRO_XYZ, SENSOR_ATTR_SAMPLING_FREQUENCY, &rate) ==
	      -ENOTSUP);
	CHECK(sensor_trigger_set(accel, &other, interrupt) == -ENOTSUP);
	CHECK(sensor_trigger_set(accel, &movement, interrupt) == -EACCES);
	CHECK(read_mg(mg) == -EACCES);

	CHECK(sensor_trigger_set(accel, &watermark, interrupt) == 0);
	CHECK(k_sem_take(&irq, K_MSEC(200)) != 0);
	from = k_uptime_get_32();
	CHECK(set(SENSOR_ATTR_SAMPLING_FREQUENCY, 50) == 0);
	CHECK(set(SENSOR_ATTR_BATCH_DURATION, k_ms_to_ticks_near32(90)) == -EINVAL);
	CHECK(set(SENSOR_ATTR_BATCH_DURATION, k_ms_to_ticks_near32(340)) == -EINVAL);
	CHECK(set(SENSOR_ATTR_BATCH_DURATION, 0) == -EINVAL);
	/* At rest: a batch after 80 ms, then one 200 ms later, by the time of the samples and not
	 * of the reads */
	CHECK(k_sem_take(&irq, K_MSEC(200)) == 0 && raised == &watermark);
	CHECK(passed(from, 80));
	for (int i = 0; i < 4; i++)
		CHECK(read_mg(mg) == 0 && mg[2] == 1000);
	CHECK(read_mg(mg) == -EAGAIN);
	CHECK(passed(accel_replay_now(), 0));
	CHECK(!accel_replay_last(&at));
	CHECK(set(SENSOR_ATTR_BATCH_DURATION, k_ms_to_ticks_near32(200)) == 0);
	CHECK(k_sem_take(&irq, K_MSEC(400)) == 0);
	CHECK(passed(from, 280));
	for (int i = 0; i < 10; i++)
		CHECK(read_mg(mg) == 0);
	CHECK(read_mg(mg) == -EAGAIN);

	/* A read whose interrupt was missed finds the batch once it is due, and not before */
	CHECK(accel_replay_put(50, still, ARRAY_SIZE(still)) == 0);
	start(1);
	CHECK(read_mg(mg) == -EAGAIN);
	CHECK(sensor_trigger_set(accel, &watermark, NULL) == 0);
	k_sleep(K_MSEC(85));
	CHECK(read_mg(mg) == -EAGAIN); /* no interrupt is set: nothing is ever due */
	CHECK(sensor_trigger_set(accel, &watermark, interrupt) == 0);
	k_sleep(K_MSEC(5));
	CHECK(read_mg(mg) == 0);
	CHECK(accel_replay_last(&at) && at == 50);
	accel_replay_stop();
	accel_replay_status(&status, false);
	CHECK(status.running && status.at == 51 && status.end == 58);
	for (int i = 0; i < 3; i++)
		CHECK(read_mg(mg) == 0);
	CHECK(read_mg(mg) == -EAGAIN);
	k_sleep(K_MSEC(5));
	CHECK(read_mg(mg) == -EIO);
	accel_replay_status(&status, false);
	CHECK(!status.running && status.at == 54);
	CHECK(accel_replay_clear() == 0);
}

/* Every value of 16 bits comes out as it went in, though it is m/s2 in between */
static void test_values(void)
{
	static int16_t line[29][3];
	uint32_t count = 0, end = 65536 / 3 + 1, from;
	int16_t mg[3], next = INT16_MIN;
	bool same = true;
	int rc;

	while (count < end) {
		uint32_t n = MIN(end - count, ARRAY_SIZE(line));

		for (uint32_t i = 0; i < n * 3; i++)
			line[i / 3][i % 3] = next++;
		CHECK(accel_replay_put(count, line, n) == 0);
		count += n;
	}
	CHECK(accel_replay_start(0) == -EINVAL);
	CHECK(accel_replay_start(ACCEL_REPLAY_SPEED_MAX + 1) == -EINVAL);
	CHECK(set(SENSOR_ATTR_SAMPLING_FREQUENCY, 50) == 0);
	start(ACCEL_REPLAY_SPEED_MAX);
	from = k_uptime_get_32();
	next = INT16_MIN;
	for (count = 0; count < end;) {
		CHECK(k_sem_take(&irq, K_MSEC(200)) == 0);
		while (!(rc = read_mg(mg))) {
			for (int i = 0; i < 3; i++)
				same = same && mg[i] == next++;
			count++;
			/* The display takes no gesture this old for one of now */
			same = same && (int32_t)(k_uptime_get_32() - accel_replay_now()) >= 1000;
		}
		if (rc != -EAGAIN)
			break;
	}
	CHECK(same && count == end);
	/* 20 ms a sample, a hundred times as fast, but no more than a batch of 4 in a tick */
	CHECK(IN_RANGE((k_uptime_get_32() - from), end / 5 - 10, end / 4 + 1000));
	CHECK(k_sem_take(&irq, K_MSEC(100)) == 0 && read_mg(mg) == -EIO);
	CHECK(accel_replay_clear() == 0);
	CHECK(sensor_trigger_set(accel, &watermark, NULL) == 0);
	CHECK(set(SENSOR_ATTR_SAMPLING_FREQUENCY, 0) == 0);
}

/* ---- the command, with the collector behind it */

static char answer[2048];

static int ask(const char *line)
{
	return trace_report(line, answer, sizeof(answer));
}

/* Send n samples of a pose from a position on, in lines as long as they may be */
static void send(uint32_t at, uint32_t n, int16_t x)
{
	while (n) {
		uint32_t part = MIN(n, 29);
		int16_t mg[29][3];
		char line[256];
		size_t len;
		int head = snprintf(line, sizeof(line), "replay put %u ", (unsigned)at);

		for (uint32_t i = 0; i < part; i++) {
			mg[i][0] = x;
			mg[i][1] = 0;
			mg[i][2] = 1000;
		}
		CHECK(base64_encode((uint8_t *)line + head, sizeof(line) - head, &len,
				    (const uint8_t *)mg, part * sizeof(mg[0])) == 0);
		CHECK(ask(line) == 0);
		at += part;
		n -= part;
	}
}

/* Wait until a replay has ended and the service has seen it */
static void finish(void)
{
	for (int i = 0; i < 2000; i++) {
		CHECK(ask("replay") > 0);
		if (strstr(answer, "state=done"))
			break;
		k_sleep(K_MSEC(10));
	}
	CHECK(strstr(answer, "state=done"));
	k_sleep(K_MSEC(200));
}

static void test_command(void)
{
	static const char *const wrong[] = {
		"replay  ",	   "replay go",
		"replay put",	   "replay put 1",
		"replay put x AA", "replay put 1 AAAA",
		"replay put 1 !",  "replay start x",
		"replay start 0",  "replay start 101",
		"replay rows",	   "replay rows 1x",
		"replays",	   "replay rows 4294967296",
	};
	struct dc_system_screen screen = { .state = DC_SCREEN_ON };
	struct dc_power_profile profile = { .wrist = 1 };
	char small[8];

	CHECK(dc_init(dc_topics, dc_topic_count) == DC_OK);
	CHECK(ask("replay") == -EINVAL);
	replay_start();
	CHECK(outcome_start() == 0);
	CHECK(dc_publish(&dc_system_screen, &screen, sizeof(screen)) == DC_OK);
	CHECK(dc_publish(&dc_power_profile, &profile, sizeof(profile)) == DC_OK);
	ARRAY_FOR_EACH(wrong, i) {
		if (ask(wrong[i]) != -EINVAL) {
			printf("  FAIL taken: %s\n", wrong[i]);
			failures++;
		}
	}
	CHECK(ask("replay") > 0 && !strncmp(answer, "state=empty samples=0 spans=0 ", 30));
	CHECK(ask("replay start") == -ENODATA);
	CHECK(ask("replay rows 1") == -ERANGE);
	CHECK(trace_report("replay", small, sizeof(small)) == -ENOSPC);
	CHECK(trace_report("replay rows 0", small, sizeof(small)) == -ENOSPC);

	/* A watch on a table, turned over while it is parked, and one that is woken by a gap. The
	 * collector reads the device in batches, parks and is woken as by the sensor. */
	send(1000, 400, 0);
	send(1400, 300, 300);
	send(3000, 40, 300);
	CHECK(ask("replay put 1400 AAAA") == -EINVAL);
	CHECK(ask("replay check") > 0);
	CHECK(strstr(answer, "state=loaded samples=740 spans=2 "));
	CHECK(strstr(answer, " end=3040 at=0 speed=100 rows=0 lost=0 crc="));
	CHECK(motion_hw_start(outcome_consume) == 0);
	CHECK(ask("replay start 50") == 0);
	CHECK(ask("replay start 50") == -EBUSY);
	CHECK(ask("replay clear") == -EBUSY);
	finish();
	CHECK(ask("replay rows 0") > 0);
	printf("%s", answer);
	CHECK(!strcmp(answer, "seq,ms,kind,value,extra\n"
			      "0,20000,reset,0,0\n"
			      "1,20000,wrist,1,0\n"
			      "2,20000,screen,1,0\n"
			      "3,28160,resume,0,4160\n"
			      "4,60000,resume,0,27840\n"));
	CHECK(ask("replay rows 5") > 0 && !strcmp(answer, "seq,ms,kind,value,extra\n"));
	CHECK(ask("replay rows 6") == -ERANGE);

	/* More rows than there is room for: the last are left, and it says how many are gone. The
	 * collector has parked at rest, and the start wakes it. */
	CHECK(ask("replay clear") == 0);
	for (uint32_t i = 0; i < 80; i++)
		send(i * 500, 230, 0);
	k_sleep(K_SECONDS(8));
	CHECK(ask("replay start 100") == 0);
	finish();
	CHECK(strstr(answer, " rows=82 lost=18"));
	CHECK(ask("replay rows 17") == -ERANGE);
	CHECK(ask("replay rows 18") > 0);
	CHECK(strstr(answer, "\n18,160000,resume,0,"));
	CHECK(strstr(answer, "\n81,790000,resume,0,"));

	/* Stopped: what was read by then is there */
	CHECK(ask("replay start") == 0);
	k_sleep(K_MSEC(500));
	CHECK(ask("replay stop") == 0);
	finish();
	CHECK(strstr(answer, " rows=3 lost=0"));
	CHECK(ask("replay stop") == 0);
}

int main(void)
{
	test_recording();
	test_stream();
	test_parking();
	test_device();
	test_values();
	test_command();
	printf("%d failure(s)\n", failures);
	exit(failures ? 1 : 0);
}
