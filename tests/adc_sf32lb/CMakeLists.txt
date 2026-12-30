# SPDX-License-Identifier: GPL-3.0-only
# Copyright (c) 2026 Troy Mitchell <me@troy-y.org>
#
# Use the real SF32LB ADC driver with RAM registers on QEMU.

cmake_minimum_required(VERSION 3.20.0)
set(APPLICATION_CONFIG_DIR ${CMAKE_CURRENT_LIST_DIR}/../common)
set(EXTRA_DTC_OVERLAY_FILE ${CMAKE_CURRENT_LIST_DIR}/adc.overlay)
list(APPEND EXTRA_ZEPHYR_MODULES ${CMAKE_CURRENT_LIST_DIR}/../..)
find_package(Zephyr REQUIRED HINTS $ENV{ZEPHYR_BASE})
project(adc_sf32lb_test)

target_sources(app PRIVATE main.c ../common/check.c ../common/exit.c)
get_property(warnings GLOBAL PROPERTY JANUS_C_WARNINGS)
target_compile_options(app PRIVATE ${warnings})

# Only the ADC driver and this test need the two vendor register layouts.
foreach(lib app drivers__adc)
    target_include_directories(${lib} PRIVATE ${CMAKE_CURRENT_LIST_DIR}/registers
                               ${ZEPHYR_HAL_SIFLI_MODULE_DIR}/cmsis)
endforeach()
