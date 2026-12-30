# SPDX-License-Identifier: GPL-3.0-only
# Copyright (c) 2026 Troy Mitchell <me@troy-y.org>
#
# JBM on the HK10 Pro Max: the board's tests, of its layout and of the order of its start, and
# the link to the web page over Bluetooth. The port functions use the defaults in
# ports/port_default.c; there is no board C file.

# JBM laid out as it is to be, and failing to build when it is too large: 1.5 MB more
# of code is more than its slot's 2 MB, 2 MB more of data more than the 2.25 MB between its slot
# and the room at the top
enable_testing()
include(${janus_root}/cmake/janus_layout.cmake)
janus_layout_tests(jbm 1572864 2097152)
# Nothing that may hang before the start is counted, and the way back with it (start/fallback.c)
add_test(NAME jbm_start_order
         COMMAND ${PYTHON_EXECUTABLE} -I ${CMAKE_CURRENT_LIST_DIR}/../tests/start_order.py
                 ${ZEPHYR_BINARY_DIR}/zephyr.elf)
set_tests_properties(jbm_start_order PROPERTIES PASS_REGULAR_EXPRESSION "start order: passed"
                     FAIL_REGULAR_EXPRESSION "FAILED|Traceback")
# The touch controller has JanusOS's driver, and nothing starts it but the screen once it is up; in
# a build without the touch panel (hk10promax-dev.conf) there is no driver
if(CONFIG_JANUS_SCREEN_TOUCH)
    set(touch_driver "touch: touch@38, driver input_ft3168.c, init[(][)]\n")
else()
    set(touch_driver "touch: no driver, none is started\n")
endif()
add_test(NAME jbm_touch_start
         COMMAND ${PYTHON_EXECUTABLE} -I ${CMAKE_CURRENT_LIST_DIR}/../tests/start_order.py --touch
                 ${ZEPHYR_BINARY_DIR}/zephyr.elf)
set_tests_properties(jbm_touch_start PROPERTIES
                     PASS_REGULAR_EXPRESSION "${touch_driver}touch: passed"
                     FAIL_REGULAR_EXPRESSION "FAILED|Traceback")
