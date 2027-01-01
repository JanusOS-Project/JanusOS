# SPDX-License-Identifier: GPL-3.0-only
# Copyright (c) 2026 Troy Mitchell <me@troy-y.org>
#
# The mps2 port, the host's screen bridge, and the targets that run them:
#   serve       (west build -t serve) the firmware in QEMU, its screen on a web page at
#               JANUS_QEMU_SERVE
#   qemu_hello  (ctest) boots it without a page and checks that the screen shows something
#   qemu_touch_burst (ctest) more touch points at once than the board's ring holds
#   qemu_face_pick_close (ctest) the face picker closed by a tap after a face is put on
#   qemu_sys_broken (ctest) /sys broken and mended again, as the page's button does it
#   qemu_sim_keys, qemu_sim_page (ctest) the crown and the side key as the page moves them, and
#               every control of the page
#   qemu_clock_rate (ctest) the board's clock goes at the host's
#   qemu_watchdog (ctest) a hang ends in a reset by the watchdog JanusOS starts
#   qemu_edge_back (ctest) in place of the others in a build with the tests' applications
#               (JANUS_TEST_APPS): drives it with a script of the page's lines, see
#               tests/scripts/edge_back.bridge
#   qemu_page_motion (ctest) there too: pages follow a finger that goes by the board's clock
#   qemu_link_* (ctest) in place of the others in a build with a radio: a phone on the air beside it

target_sources(app PRIVATE screen.c finger.c keys.c)
target_sources_ifdef(CONFIG_HWINFO app PRIVATE device_id.c)
target_include_directories(app PRIVATE .)
add_subdirectory(../sim sim)

set(fw ${CMAKE_BINARY_DIR}/zephyr/zephyr.elf)

# The bridge runs on the host, so it is a project of its own, built with the host's compiler;
# optimised, with its symbols: it turns every frame the page gets into PNG, pixel by pixel
include(ExternalProject)
set(bridge ${CMAKE_BINARY_DIR}/bridge/janus_bridge)
ExternalProject_Add(janus_bridge
    SOURCE_DIR ${CMAKE_CURRENT_SOURCE_DIR}/bridge
    BINARY_DIR ${CMAKE_BINARY_DIR}/bridge
    CMAKE_ARGS -DCMAKE_BUILD_TYPE=RelWithDebInfo -DJANUS_ROOT=${janus_root}
               -DJANUS_SYS_LAYOUT_DIR=${CMAKE_BINARY_DIR}
               -DJANUS_SYSMON:BOOL=${CONFIG_LV_USE_SYSMON}
               -DJANUS_HAL_SIFLI=${ZEPHYR_HAL_SIFLI_MODULE_DIR}/hal
    INSTALL_COMMAND ""
    BUILD_ALWAYS ON
    BUILD_BYPRODUCTS ${bridge})

# Not "run": Zephyr's own run target starts QEMU without the bridge
set(JANUS_QEMU_SERVE 8081 CACHE STRING
    "Where the screen bridge serves its page: [ADDR:]PORT, without ADDR 127.0.0.1")
add_custom_target(serve
    COMMAND ${bridge} --serve ${JANUS_QEMU_SERVE} ${fw}
    USES_TERMINAL
    VERBATIM)
add_dependencies(serve ${logical_target_for_zephyr_elf} janus_bridge)

# The tests of this build. What goes by an edge of the screen or by its middle they work out from
# the size, as the scripts do with {w} and {h} (bridge/bridge.c)
dt_nodelabel(panel NODELABEL sim_panel REQUIRED)
dt_prop(screen_w PATH ${panel} PROPERTY width)
dt_prop(screen_h PATH ${panel} PROPERTY height)
if(CONFIG_BT)
    include(${janus_root}/tests/scripts/companion_tests.cmake)
elseif(CONFIG_JANUS_TEST_APPS)
    include(${janus_root}/tests/scripts/mps2_app_tests.cmake)
else()
    include(${janus_root}/tests/scripts/mps2_tests.cmake)
endif()
# None may send the panel an area that it does not take (screen.c)
get_property(tests DIRECTORY PROPERTY TESTS)
set_property(TEST ${tests} APPEND PROPERTY
             FAIL_REGULAR_EXPRESSION "is not on [0-9]+ pixels")
