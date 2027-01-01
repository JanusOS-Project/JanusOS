# SPDX-License-Identifier: GPL-3.0-only
# Copyright (c) 2026 Troy Mitchell <me@troy-y.org>
#
# Zephyr module build. A Zephyr application turns on CONFIG_JANUS and links the layers it
# needs, e.g. target_link_libraries(app PRIVATE janus_datacenter).

# The module supplies the QEMU board extension for both applications
add_subdirectory(boards/janus)

if(NOT CONFIG_JANUS)
    return()
endif()

include(cmake/janus_layer.cmake)
include(cmake/janus_sys.cmake)
include(cmake/janus_ftab.cmake)
if(CONFIG_JANUS_GUI)
    include(cmake/expat.cmake)
endif()
if(CONFIG_LVGL)
    include(cmake/renderer.cmake)
endif()
if(CONFIG_JANUS_GUI)
    include(cmake/tjpgd.cmake)
endif()

# Every line the firmware prints is a log line: a build fails on a print that is not
# (tools/check_prints.py)
add_custom_target(janus_check_prints ALL
    COMMAND ${PYTHON_EXECUTABLE} -I ${CMAKE_CURRENT_LIST_DIR}/tools/check_prints.py
            ${CMAKE_CURRENT_LIST_DIR}
    COMMENT "Checking that the firmware prints log lines only"
    VERBATIM)

# ---- Layers, bottom up ----
add_subdirectory(osal)
add_subdirectory(power)
add_subdirectory(trace)
add_subdirectory(resources)
add_subdirectory(runtime)
add_subdirectory(sdk)
add_subdirectory(datacenter)
add_subdirectory(drivers)
# What JBM and JanusOS share: booting, SiFli's DFU protocol and the link to the web page it
# runs over, the log RAM and the last crash kept across a reset, and a development build's
# command line on that link
if(CONFIG_JANUS_BOOT)
    add_subdirectory(boot)
endif()
if(CONFIG_JANUS_DFU)
    add_subdirectory(dfu)
endif()
if(CONFIG_JANUS_LINK)
    add_subdirectory(link)
endif()
add_subdirectory(logram)
add_subdirectory(shell)
# The sessions with a phone, on the link's endpoints
add_subdirectory(companion)
# The screen and the touch panel, under LVGL
if(CONFIG_JANUS_SCREEN)
    add_subdirectory(screen)
endif()
if(CONFIG_JANUS_SERVICES)
    add_subdirectory(services)
endif()
if(CONFIG_JANUS_GUI)
    add_subdirectory(gui)
    add_subdirectory(wm)
    add_subdirectory(apps)
    add_subdirectory(assets)
endif()
