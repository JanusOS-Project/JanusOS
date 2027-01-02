/* SPDX-License-Identifier: GPL-3.0-only */
/*
 * Copyright (c) 2026 Troy Mitchell <me@troy-y.org>
 *
 * The day's activity, inside services/health only: the one place that steps are counted into,
 * whatever counted them, the motion stream or a sensor with a counter of its own, and that heart
 * rates are told to. It publishes health/steps, health/hr and health/hr_day, and keeps the
 * histories that health/history and health/hr_history give out.
 */
#ifndef SERVICES_HEALTH_ACTIVITY_H
#define SERVICES_HEALTH_ACTIVITY_H

#include <stdbool.h>
#include <stdint.h>

/* Called once by health_start(), before anything that counts: 0, or -1 */
int activity_start(void);

/*
 * So many steps more were counted just now. From any thread but an interrupt. 0 says that there is
 * something that counts: health/steps is published from then on.
 */
void activity_steps(uint32_t steps);

/*
 * What a sensor that counts by itself reads: the steps since the reading before are new, and all of
 * them if it is a smaller one, as the sensor has started again then. The first reading of a session
 * is compared with the last one stored: the sensor may have gone on counting while the system
 * restarted. If it started again with the system, it has counted nothing yet that matters, and that
 * reading is where it counts from. On the system work queue.
 */
void activity_counter(uint32_t count);

/*
 * A heart rate was measured just now, and it is sure enough to be told (PULSE_SURE): health/hr.
 * From any thread but an interrupt.
 */
void activity_heart(uint8_t bpm, uint8_t confidence);

/*
 * And it counts for the history and the day, which not every one of a page does. still: the arm
 * was; it is a rate at rest if there was no step in the five minutes before it either.
 */
void activity_heart_count(uint8_t bpm, bool still);

/*
 * Whether the clock shows a time that somebody has set, in this session or one before, and the
 * stored history is there. From any thread but an interrupt.
 */
bool activity_clock_set(void);

#endif /* SERVICES_HEALTH_ACTIVITY_H */
