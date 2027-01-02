/* SPDX-License-Identifier: GPL-3.0-only */
/*
 * Copyright (c) 2026 Troy Mitchell <me@troy-y.org>
 */

/**
 * @file
 * @brief The accelerometer that replays recorded movement (janus,accel-replay in the devicetree),
 * docs/architecture/motion-recording.md.
 *
 * Its samples are read through Zephyr's sensor interface like any others. These are the calls of
 * whoever loads and starts a recording, and of the reader of its samples for their time. There is
 * one such device at most. All calls are for threads.
 */
#ifndef JANUS_DRIVERS_SENSOR_ACCEL_REPLAY_H
#define JANUS_DRIVERS_SENSOR_ACCEL_REPLAY_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

/** The fastest replay, in times real time. */
#define ACCEL_REPLAY_SPEED_MAX 100U

/** How it stands. */
struct accel_replay_status {
	/** It was started and has not ended. */
	bool running;
	/** Samples loaded, the stretches without a gap they form, and room for more samples. */
	uint32_t samples, spans, room;
	/** The position after the last sample, and after the last one read; 0 before a start. */
	uint32_t end, at;
	/** Times real time, of the last start. */
	unsigned speed;
	/** CRC-32 (IEEE) of each stretch: its first position, 32 bits little-endian, and samples */
	uint32_t crc;
};

/**
 * @brief Forget the recording.
 *
 * @return 0, or -EBUSY while it plays.
 */
int accel_replay_clear(void);

/**
 * @brief Add samples to the recording.
 *
 * @param at Position of the first, in samples of 20 ms from the start of the recording. Later than
 *           the end leaves a gap.
 * @param mg The samples' x, y and z, in mg.
 * @param n  How many.
 * @return 0, also for samples that are there already; -EBUSY while it plays, -EEXIST for others at
 *         a position that is taken, -ENOSPC without room, -EINVAL for none.
 */
int accel_replay_put(uint32_t at, const int16_t (*mg)[3], size_t n);

/**
 * @brief Play from the beginning.
 *
 * The reader's next read fails, and the stream it starts then is the recording.
 *
 * @param speed Times real time, 1 to #ACCEL_REPLAY_SPEED_MAX.
 * @return 0, -EINVAL for another speed, -ENODATA without a recording, -EBUSY while it plays.
 */
int accel_replay_start(unsigned speed);

/** @brief End the replay where it is. */
void accel_replay_stop(void);

/**
 * @brief Tell how it stands.
 *
 * @param status Filled in.
 * @param crc    Whether to work out the checksum too, which takes some ms.
 */
void accel_replay_status(struct accel_replay_status *status, bool crc);

/**
 * @brief Tell when the last sample read was taken.
 *
 * @return The uptime in ms, modulo 2^32. Faster than real time it is dated back.
 */
uint32_t accel_replay_now(void);

/**
 * @brief Tell where in the recording the last sample read is.
 *
 * @param at Its position.
 * @return False if it is not of a recording; @p at is untouched.
 */
bool accel_replay_last(uint32_t *at);

/** Where in time a replay is, for another sensor that plays the same recording. */
struct accel_replay_line {
	/** The position it began at, the first sample's. */
	uint32_t origin;
	/** The uptime of that sample in ms, and the one it is dated, which its reader is told. They
	 * differ for a replay that is faster than real time. */
	int64_t origin_ms, dated_ms;
	/** Times real time. */
	unsigned speed;
};

/**
 * @brief Tell the time line of the replay that plays.
 *
 * @param line Filled in, if one plays.
 * @return Whether one does: from when its first sample is on its way until the reader has found its
 *         end.
 */
bool accel_replay_line(struct accel_replay_line *line);

/**
 * @brief Be told that accel_replay_line() has changed.
 *
 * @param changed Called on the reader's thread as a replay begins and after it has ended. It must
 *                not wait and not call anything here.
 */
void accel_replay_follow(void (*changed)(void));

#endif /* JANUS_DRIVERS_SENSOR_ACCEL_REPLAY_H */
