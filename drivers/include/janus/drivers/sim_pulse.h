/* SPDX-License-Identifier: GPL-3.0-only */
/*
 * Copyright (c) 2026 Troy Mitchell <me@troy-y.org>
 */

/**
 * @file
 * @brief The heart rate sensor without hardware (janus,sim-pulse in the devicetree): a pulse made
 * by rule, or a recording played with the accelerometer's.
 *
 * Its readings are read through Zephyr's sensor interface like the watch's. These are the calls of
 * whoever says what it sees. There is one such device at most. All calls are for threads.
 */
#ifndef JANUS_DRIVERS_SIM_PULSE_H
#define JANUS_DRIVERS_SIM_PULSE_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

/** Readings in a second, two of them always missing as on the watch. */
#define SIM_PULSE_READINGS 25U

/** What the sensor sees by rule. */
struct sim_pulse {
	/** Beats a minute, 20 to 300. */
	uint16_t rate;
	/** How deep a beat goes into the light, in permille of it. */
	uint16_t strength;
	/** How much breathing moves the light, in permille of it, 15 times a minute. The rate goes
	 * up and down with it by twice as much. */
	uint16_t breathing;
	/** How far the arm swings, in mg, at 108 steps a minute. It goes into the light, at 400 mg
	 * as deep as a beat of 20 permille, and into the samples of an accelerometer that replays
	 * and is at rest. */
	uint16_t movement;
	/** Counts that each reading is off by at most, at random. */
	uint16_t noise;
	/** There is skin. Without it there is a table, whatever else is set. */
	bool skin;
	/** A negative errno: a measurement ends with it at its next second, and none begins. 0 for
	 * none. */
	int error;
};

/** A second of a recording. */
struct sim_pulse_second {
	/** Counts, JANUS_SENSOR_NO_READING for none. */
	uint16_t light[SIM_PULSE_READINGS];
	/** Without light, and with the second lamp alone. */
	uint16_t dark, lamp;
	/** 1 on skin, 0 not. */
	uint16_t skin;
};

/**
 * @brief Set what it sees from the next second on.
 *
 * @param rule The rule. Its rate is brought into its range.
 */
void sim_pulse_set(const struct sim_pulse *rule);

/**
 * @brief Tell what it sees.
 *
 * @param rule Filled in with the rule.
 *
 * @return Whether its light is on.
 */
bool sim_pulse_get(struct sim_pulse *rule);

/**
 * @brief Move an accelerometer's sample as the arm swings by the rule.
 *
 * @param ms The uptime it is taken at, in ms.
 * @param mg Its x, y and z, which are changed.
 */
void sim_pulse_move(uint32_t ms, int16_t mg[3]);

/**
 * @brief Forget the recording.
 */
void sim_pulse_clear(void);

/**
 * @brief Add seconds to the recording.
 *
 * A replay of the accelerometer's recording plays them, second n at its sample 50 n. A second that
 * there is none for before the last one is played without any reading. Outside of a replay and
 * behind the last second the rule holds.
 *
 * @param at      Which one the first is.
 * @param seconds The seconds.
 * @param n       How many.
 *
 * @return 0, or -ENOSPC without room.
 */
int sim_pulse_put(uint32_t at, const struct sim_pulse_second *seconds, size_t n);

/**
 * @brief Tell what there is of a recording.
 *
 * @param crc CRC-32 (IEEE) over each second that is there, its number as 32 bits little-endian and
 *            what was put; NULL if it is not wanted.
 *
 * @return How many seconds were put, another time over an old one not counted.
 */
uint32_t sim_pulse_recorded(uint32_t *crc);

#endif /* JANUS_DRIVERS_SIM_PULSE_H */
