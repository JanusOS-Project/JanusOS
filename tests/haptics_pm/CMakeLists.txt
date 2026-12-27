# SPDX-License-Identifier: GPL-3.0-only
# Copyright (c) 2026 Troy Mitchell <me@troy-y.org>
#
# Exercise the power constraint of the vibration motor's driver.

cmake_minimum_required(VERSION 3.20.0)
list(APPEND EXTRA_ZEPHYR_MODULES ${CMAKE_CURRENT_LIST_DIR}/../..)
find_package(Zephyr REQUIRED HINTS $ENV{ZEPHYR_BASE})
project(haptics_pm)
target_sources(app PRIVATE main.c)
# Zephyr's ztest descriptors use writable input sections in ROM
zephyr_link_libraries($<TARGET_PROPERTY:linker,no_warn_rwx_segments>)
