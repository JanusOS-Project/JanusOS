# SPDX-License-Identifier: GPL-3.0-only
# Copyright (c) 2026 Troy Mitchell <me@troy-y.org>
#
# Drivers for the chips Zephyr has none for, written as Zephyr drivers and bound through the
# devicetree (bindings in dts/bindings/), one directory per subsystem as Zephyr has them, each
# file where it would be upstream; and the headers in include/ the drivers share with their
# users, such as the private sensor channels of janus/drivers/sensor/health.h and the raw NAND of
# janus/drivers/nand.h. They include Zephyr, so only code that sees Zephyr links this.
# What is built is Zephyr libraries, in the image whenever their option is on, linked whole, as
# Zephyr's own, so that a device is there for whoever looks it up in the devicetree.

janus_add_layer(drivers SRC_DIRS include)
# Zephyr finds the raw NAND and blit device API classes through their
# __subsystem declarations and gives each a linker section.
zephyr_syscall_include_directories(include)

add_subdirectory(bluetooth)
add_subdirectory(charger)
add_subdirectory(display)
add_subdirectory(flash)
add_subdirectory(haptics)
add_subdirectory(hwinfo)
add_subdirectory(input)
add_subdirectory(memc)
add_subdirectory(mspi)
add_subdirectory(nand)
add_subdirectory(retained_mem)
add_subdirectory(sensor)

if(CONFIG_BLIT_SF32LB_EPIC)
    zephyr_library_named(janus_epic)
    zephyr_library_include_directories(include)
    zephyr_library_sources(graphics/epic.c graphics/transform.c)
endif()
