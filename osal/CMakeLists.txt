# SPDX-License-Identifier: GPL-3.0-only
# Copyright (c) 2026 Troy Mitchell <me@troy-y.org>
#
# OS abstraction layer, the only layer that sees the RTOS: zephyr_interface gives the backend
# Zephyr's headers, and the layers above get neither. Linking the kernel library here puts it
# after janus_osal on the link line, so the kernel calls in the backend resolve.

janus_add_layer(osal SRC_DIRS zephyr PRIVATE_DEPS zephyr_interface kernel)

# The C library's malloc() is osal's (zephyr/mem.c), in a static library the linker scans once: a
# library after it on the line that calls malloc(), as PSA Crypto does, would find none unless
# something earlier happened to take mem.c in. Asked for up front, it is in every program that
# links osal.
if(NOT CONFIG_COMMON_LIBC_MALLOC)
    target_link_options(janus_osal INTERFACE -Wl,--undefined=malloc)
endif()
