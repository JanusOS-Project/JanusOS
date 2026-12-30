/* SPDX-License-Identifier: GPL-3.0-only */
/*
 * Copyright (c) 2026 Troy Mitchell <me@troy-y.org>
 *
 * What an accelerometer with a FIFO and a movement interrupt does with recorded movement
 * (docs/architecture/motion-recording.md). It has no clock: positions count samples of 20 ms, and
 * whoever drives it says when one has come. Portable, as the host runs it too (tools/replay/).
 * The caller serializes the calls.
 */
#ifndef JANUS_DRIVERS_SENSOR_ACCEL_PLAYER_H
#define JANUS_DRIVERS_SENSOR_ACCEL_PLAYER_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

/* The time from one sample to the next */
#define ACCEL_PLAYER_MS 20U
/* The watermark a stream starts with, and the longest one: half the chip's FIFO */
#define ACCEL_PLAYER_BATCH     4U
#define ACCEL_PLAYER_BATCH_MAX 16U

struct accel_frame {
	int16_t mg[3];
};

/* Samples without a gap: the position of the first one and where it is in the memory */
struct accel_span {
	uint32_t at, first;
};

enum accel_player_state {
	/* A watch that lies still */
	ACCEL_REST,
	/* The next read fails, and the stream started after it is the recording */
	ACCEL_ASKED,
	ACCEL_PLAYING,
	/* The next read fails, and the stream started after it lies still again */
	ACCEL_ENDING,
};

struct accel_player {
	struct accel_frame *frames;
	struct accel_span *spans;
	uint32_t frame_room, span_room, frame_count, span_count;

	enum accel_player_state state;
	/* The stream was started; the movement interrupt is armed in place of the FIFO's */
	bool running, parked;
	/* The position of the next sample, and the span it is in or behind */
	uint32_t now, span;
	/* The watermark, what is left in the FIFO, and that it was read empty but not told yet */
	unsigned batch, level;
	bool drained;
	/* The pose while there are no samples */
	struct accel_frame pose;
	/* What the high-pass filter takes for gravity, in 1/256 mg */
	int32_t gravity[3];
	/* Whether the last sample read was a recorded one, and the position after the last such */
	bool recorded;
	uint32_t read;
};

/* Start empty and at rest, with memory for the recording */
void accel_player_init(struct accel_player *p, struct accel_frame *frames, uint32_t frame_room,
		       struct accel_span *spans, uint32_t span_room);

/* Forget the recording; -EBUSY while it plays */
int accel_player_clear(struct accel_player *p);

/*
 * Add n samples, the first at a position. They go on from the last one or leave a gap. The same
 * samples again change nothing. -EBUSY while it plays, -EEXIST for others at a position that is
 * taken, -ENOSPC without room.
 */
int accel_player_put(struct accel_player *p, uint32_t at, const struct accel_frame *frames,
		     uint32_t n);

/* The position after the last sample */
uint32_t accel_player_end(const struct accel_player *p);

/* Have the next stream be the recording; -ENODATA without one, -EBUSY while it plays */
int accel_player_start(struct accel_player *p);

/* End it after the samples in the FIFO */
void accel_player_stop(struct accel_player *p);

/* Start or stop the stream, with an empty FIFO and the first watermark */
void accel_player_stream(struct accel_player *p, bool on);

/*
 * Arm the movement interrupt in place of the FIFO's, or the other way round. Armed, the player goes
 * on to the sample behind the movement at once: accel_player_due() says when that is.
 */
void accel_player_park(struct accel_player *p, bool parked);

/* Change the watermark */
void accel_player_batch(struct accel_player *p, unsigned batch);

/*
 * The position of the sample that raises the next interrupt: false if none ever does. It has passed
 * already, and may be -1, where a replay is about to start.
 */
bool accel_player_due(const struct accel_player *p, int64_t *at);

/*
 * Read a sample, with due once the interrupt has come: 0, -EAGAIN when the batch is read, -EIO
 * where a replay starts or ends, after which the stream is to be started again, or -EACCES without
 * a stream.
 */
int accel_player_fetch(struct accel_player *p, bool due, struct accel_frame *frame);

#endif
