/* SPDX-License-Identifier: GPL-3.0-only */
/*
 * Copyright (c) 2026 Troy Mitchell <me@troy-y.org>
 *
 * The watch's sources under test, each started from nothing over the fake MPI2.
 */
#ifndef TESTS_NAND_MPI_UNDER_TEST_H
#define TESTS_NAND_MPI_UNDER_TEST_H

#include <zephyr/device.h>

/* The early operations as before their first call: the chip is looked for again */
void early_start(void);

/* The driver started: its init's result, and its device in *dev */
int driver_start(const struct device **dev);

#endif /* TESTS_NAND_MPI_UNDER_TEST_H */
