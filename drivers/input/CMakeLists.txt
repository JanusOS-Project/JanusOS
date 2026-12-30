# SPDX-License-Identifier: GPL-3.0-only
# Copyright (c) 2026 Troy Mitchell <me@troy-y.org>
#
# The input drivers: the crown on two GPIOs and the FT3168 touch controller, and its emulation
# for the simulator.

if(CONFIG_INPUT_GPIO_CROWN)
    zephyr_library_named(janus_input_gpio_crown)
    zephyr_library_sources(input_gpio_crown.c)
endif()

if(CONFIG_INPUT_FT3168)
    zephyr_library_named(janus_input_ft3168)
    zephyr_library_sources(input_ft3168.c)
    zephyr_library_include_directories(../include)
endif()

if(CONFIG_EMUL_FT3168)
    zephyr_library_named(janus_emul_ft3168)
    zephyr_library_sources(emul_ft3168.c)
    zephyr_library_include_directories(../include)
endif()
