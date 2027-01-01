# SPDX-License-Identifier: GPL-3.0-only
# Copyright (c) 2026 Troy Mitchell <me@troy-y.org>
#
# Use the real SF32LB I2C driver with registers, pins and a chip made by the test, on QEMU.

cmake_minimum_required(VERSION 3.20.0)
set(APPLICATION_CONFIG_DIR ${CMAKE_CURRENT_LIST_DIR}/../common)
set(EXTRA_DTC_OVERLAY_FILE ${CMAKE_CURRENT_LIST_DIR}/i2c.overlay)
# The ADC test's clock
list(APPEND DTS_ROOT ${CMAKE_CURRENT_LIST_DIR}/../adc_sf32lb)
list(APPEND EXTRA_ZEPHYR_MODULES ${CMAKE_CURRENT_LIST_DIR}/../..)
find_package(Zephyr REQUIRED HINTS $ENV{ZEPHYR_BASE})
project(i2c_sf32lb_test)

target_sources(app PRIVATE main.c ../common/check.c ../common/exit.c)
get_property(warnings GLOBAL PROPERTY JANUS_C_WARNINGS)
target_compile_options(app PRIVATE ${warnings})

# Only the I2C driver and this test need the vendor's register layout.
foreach(lib app drivers__i2c)
    target_include_directories(${lib} PRIVATE ${CMAKE_CURRENT_LIST_DIR}/registers
                               ${ZEPHYR_HAL_SIFLI_MODULE_DIR}/cmsis)
endforeach()
# Each access of the driver to a register goes to the test
target_compile_options(drivers__i2c PRIVATE -include ${CMAKE_CURRENT_LIST_DIR}/registers/access.h)
# The test sees when the pins go back to the controller
zephyr_link_libraries(-Wl,--wrap=pinctrl_configure_pins)
