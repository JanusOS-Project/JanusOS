# SPDX-License-Identifier: GPL-3.0-only
# Copyright (c) 2026 Troy Mitchell <me@troy-y.org>
#
# The haptics drivers: the vibration motor switched by a GPIO.

if(CONFIG_HAPTICS_GPIO_ERM)
    zephyr_library_named(janus_haptics_gpio_erm)
    zephyr_library_sources(haptics_gpio_erm.c)
endif()
