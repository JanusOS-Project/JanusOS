/* SPDX-License-Identifier: GPL-3.0-only */
/*
 * Copyright (c) 2026 Troy Mitchell <me@troy-y.org>
 *
 * An emulated SC7A20H that takes its samples at 50 Hz by a clock of its own, fills its FIFO and
 * sets its interrupt. Each sample says when it was taken, unless the arm is still.
 */
#ifndef TESTS_HEART_ACCEL_H
#define TESTS_HEART_ACCEL_H

#include "health/motion_hw.h"

/* The ms of the uptime, modulo 2^24, that a sample was taken at, rounded down */
uint32_t accel_taken(const struct motion_sample *s);

/* How long there is from one sample to the next, in permille of 20 ms */
void accel_speed(unsigned permille);

/* Every sample the same from now on, or telling its time again: that is a movement, which ends
 * the wait for one */
void accel_still(bool on);

/* So many us for a transfer besides its bytes at 400 kHz, with the bus to itself; 0 for none */
void accel_takes(unsigned us);

/* No transfer succeeds from now on */
void accel_gone(void);

/* Waiting for a movement, by its registers */
bool accel_waits(void);

/* So many samples at which it tells of them */
unsigned accel_batch(void);

/* Its transfers until now */
unsigned accel_transfers(void);

#endif
