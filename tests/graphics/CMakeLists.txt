# SPDX-License-Identifier: GPL-3.0-only
# Copyright (c) 2026 Troy Mitchell <me@troy-y.org>
#
# Build the blit geometry contract tests.

cmake_minimum_required(VERSION 3.20.0)
set(APPLICATION_CONFIG_DIR ${CMAKE_CURRENT_LIST_DIR}/../common)
list(APPEND EXTRA_ZEPHYR_MODULES ${CMAKE_CURRENT_LIST_DIR}/../..)
find_package(Zephyr REQUIRED HINTS $ENV{ZEPHYR_BASE})
project(graphics_test)
target_sources(app PRIVATE main.c ../common/exit.c ../../drivers/graphics/transform.c)
target_include_directories(app PRIVATE ../../drivers/graphics ../../drivers/include
                               ../../screen/draw)
