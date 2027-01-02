/* SPDX-License-Identifier: GPL-3.0-only */
/*
 * Copyright (c) 2026 Troy Mitchell <me@troy-y.org>
 *
 * The heart rate's backend, in zephyr/heart.c: a second of light after the other, each with the
 * movement of the arm in it, as pulse.h wants them. It is there on every board, and those without
 * the sensor have none (heart_hw_present()).
 *
 * A second comes as soon as its movement is there, within 100 ms of its end: while a heart rate is
 * measured the accelerometer gives batches of 80 ms and does not pause (motion_hw_stay()). What is
 * missing the second waits for, for at most 2 s, and then has the last pose in place of it. Those
 * after it do not wait, until the accelerometer gives something again.
 */
#ifndef SERVICES_HEALTH_HEART_HW_H
#define SERVICES_HEALTH_HEART_HW_H

#include "health/pulse.h"

#include <stdbool.h>
#include <stdint.h>

struct heart_second {
	/* Light and movement of the same second, sample 0 of each from the same moment */
	struct pulse_second pulse;
	/* Uptime of its first sample, ms modulo 2^32. The next second's is 1000 more: one that is
	 * further away follows a gap in the light, and the pulse does not go on over it */
	uint32_t at_ms;
	/* The sensor was on skin in that second */
	bool skin;
};

/*
 * A second of readings, once a second and in order, on the backend's own thread: below the GUI,
 * and never on the system work queue. s is borrowed for the call.
 *
 * NULL for s: the sensor failed, with err, a negative errno. It is off now and nothing more comes
 * until the next start. Otherwise err is 0.
 *
 * It may call heart_hw_stop() and heart_hw_start(). It must not wait for a thread that may be in
 * one of them, such as the system work queue's: they wait for it.
 */
typedef void (*heart_sink_t)(const struct heart_second *s, int err, void *user);

/*
 * Whether the watch has the sensor. The first call looks for it and the answer never changes. That
 * takes 5 ms, and on a bus that hangs 130 ms of the processor: once at boot, before the services
 * start, on a thread below the GUI. It also puts out a light that was left on by a crash.
 */
bool heart_hw_present(void);

/*
 * Light on, and a second of readings to sink from then on. The first one comes a good second later.
 * From any thread, but not from an interrupt: it talks to the chip.
 *
 * Returns 0, -ENODEV without a sensor, -EBUSY if it is started already, or the bus's error, and
 * then it is off.
 */
int heart_hw_start(heart_sink_t sink, void *user);

/*
 * Light off. When it returns the sink is not running and is not called again, but for the call it
 * was itself made from. Nothing happens if it is not started. From any thread, as above.
 */
void heart_hw_stop(void);

#endif /* SERVICES_HEALTH_HEART_HW_H */
