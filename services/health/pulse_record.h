/* SPDX-License-Identifier: GPL-3.0-only */
/*
 * Copyright (c) 2026 Troy Mitchell <me@troy-y.org>
 *
 * The recorder of light and movement (docs/architecture/heart-rate.md, "The recording"), for the
 * service to start: a development facility of an image in RAM (CONFIG_JANUS_PULSE_RECORD).
 */
#ifndef JANUS_HEALTH_PULSE_RECORD_H
#define JANUS_HEALTH_PULSE_RECORD_H

/* Once, as the services start, on a thread below the GUI: the sensor is looked for and the command
 * "pulse" is there from then on. Nothing is recorded until somebody asks for it. */
void pulse_record_start(void);

#endif
