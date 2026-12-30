# SPDX-License-Identifier: GPL-3.0-only
# Copyright (c) 2026 Troy Mitchell <me@troy-y.org>
#
# JBM's guard: the one place it writes the flash, and its rules (region.h), the backup table in
# PRE_KERNEL_1 included (early.h); the test switches; and for the layers above it, which do not
# see Zephyr, the helpers for bytes, the chip under the flash and the program that runs (bytes.h,
# chip.h, own.h).

janus_add_layer(jbm_guard DEPS janus_boot janus_osal janus_drivers PRIVATE_DEPS zephyr_interface kernel)
