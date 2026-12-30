# SPDX-License-Identifier: GPL-3.0-only
# Copyright (c) 2026 Troy Mitchell <me@troy-y.org>
#
# janus_screen: the screen and the touch panel under LVGL, JanusOS's and JBM's: the display
# chosen or the first that comes up, through Zephyr's drivers, and the queue of points the
# ports' screens report into (pointer.c). The default port (ports/port_default.c) brings it up
# from screen_start(); its flush goes through the display's driver.

janus_add_layer(screen EXCLUDE "^draw/" DEPS janus_osal janus_trace janus_lvgl
                PRIVATE_DEPS zephyr_interface kernel)

if(CONFIG_JANUS_EPIC_DRAW)
    target_sources(janus_screen PRIVATE draw/adapter.c draw/transfer.c)
    target_link_libraries(janus_screen PRIVATE janus_drivers)
endif()
