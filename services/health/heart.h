/* SPDX-License-Identifier: GPL-3.0-only */
/*
 * Copyright (c) 2026 Troy Mitchell <me@troy-y.org>
 *
 * The heart rate, inside services/health only: turns the sensor on and off by the rules in
 * measure.c, has its seconds read by pulse.c, and says what goes on in health/hr_measure. What
 * it finds goes to activity.c. docs/architecture/heart-rate.md.
 */
#ifndef SERVICES_HEALTH_HEART_H
#define SERVICES_HEALTH_HEART_H

/*
 * Called once by health_start() after activity_start() and sitting_start(), on the thread that
 * starts the services. A watch without the sensor gets nothing: no topic has a value, no command an
 * answer, and no memory is taken. Nor does one that has no memory left for it.
 */
void heart_start(void);

/*
 * The system restarts or turns off: the light goes out and stays so. On the system work queue, for
 * as long as the sensor's bus takes.
 */
void heart_stopping(void);

#endif /* SERVICES_HEALTH_HEART_H */
