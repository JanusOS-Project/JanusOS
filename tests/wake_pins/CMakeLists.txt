# SPDX-License-Identifier: GPL-3.0-only
# Copyright (c) 2026 Troy Mitchell <me@troy-y.org>
#
# Exercise SF32LB52x AON wake-pin and RTC PBR register configuration on QEMU.

cmake_minimum_required(VERSION 3.20.0)
set(APPLICATION_CONFIG_DIR ${CMAKE_CURRENT_LIST_DIR}/../common)
list(APPEND EXTRA_ZEPHYR_MODULES ${CMAKE_CURRENT_LIST_DIR}/../..)
find_package(Zephyr REQUIRED HINTS $ENV{ZEPHYR_BASE})
project(wake_pins_test)

target_sources(app PRIVATE main.c ../common/exit.c)
get_property(warnings GLOBAL PROPERTY JANUS_C_WARNINGS)
target_compile_options(app PRIVATE ${warnings})
target_include_directories(app PRIVATE ${ZEPHYR_BASE}/soc/sifli/sf32
                           ${ZEPHYR_HAL_SIFLI_MODULE_DIR}/cmsis)
