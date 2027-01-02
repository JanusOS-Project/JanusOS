# SPDX-License-Identifier: GPL-3.0-only
# Copyright (c) 2026 Troy Mitchell <me@troy-y.org>
#
# Exercise device power constraints on the virtual HCI transport.

cmake_minimum_required(VERSION 3.20.0)
# Reuse the pinned host's virtual controller, including its delayed
# command completion, disconnect and teardown tests.
set(hci_fixture $ENV{ZEPHYR_BASE}/tests/bluetooth/host_disable)
list(APPEND DTS_ROOT ${hci_fixture})
list(APPEND EXTRA_ZEPHYR_MODULES ${CMAKE_CURRENT_LIST_DIR}/../..)
list(APPEND DTC_OVERLAY_FILE ${hci_fixture}/test.overlay ${CMAKE_CURRENT_LIST_DIR}/app.overlay)
find_package(Zephyr REQUIRED HINTS $ENV{ZEPHYR_BASE})
project(bluetooth_pm)
target_sources(app PRIVATE main.c ../../link/peer.c ${hci_fixture}/src/main.c)
target_include_directories(app PRIVATE ${ZEPHYR_BASE}/drivers/bluetooth/hci)
zephyr_link_libraries(-Wl,--wrap=pm_policy_device_power_lock_get
                      -Wl,--wrap=bt_hci_disconnect)
# Zephyr's ztest descriptors use writable input sections in ROM.
# Restrict this linker workaround to the virtual controller fixture.
zephyr_link_libraries($<TARGET_PROPERTY:linker,no_warn_rwx_segments>)
