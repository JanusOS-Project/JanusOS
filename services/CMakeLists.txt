# SPDX-License-Identifier: GPL-3.0-only
# Copyright (c) 2026 Troy Mitchell <me@troy-y.org>
#
# Background system services without UI, and the storage subsystem they keep their values with,
# in three libraries.
#
# janus_services_zephyr is the backends, the C files under every */zephyr/ directory: the only
# code of the services that sees Zephyr, through zephyr_interface. Each backend implements a
# small header of its service's, e.g. storage/kv_backend.h; that header includes no Zephyr.
#
# janus_storage is the storage subsystem, storage/storage.c and its logs, storage/log.c, on their
# backends in storage/zephyr/, part of janus_services_zephyr; its thread also publishes
# system/storage. Of services/ it shows only storage/storage.h, to the services and to the one
# user outside them, the watch face engine (gui/watchface), which keeps its own values: that
# header alone is in its public include directory, a link to it in the build. Every other part of
# the gui, wm and apps does not link it, and does not find the header.
#
# janus_services is the rest, the same on every board: like runtime, <zephyr/...> is not found
# there. It links the backends and storage, so linking janus_services is all the firmware does.
# The program that links it gives it janus_version.h, the version system/device publishes
# (system/device.c) and the web page's link tells: main/CMakeLists.txt, and
# tests/common/version.cmake for the tests.
#
# The services see the directories inside services/ (core/svc.h, settings/settings.h), which
# the layers above do not: only services/include is public, and in it services_start(),
# services_wait_ready(), services_stopping(), a RAM image's services_fill_user() and the simulator's
# services_erase_storage() and services_flush_storage(), for main and the ports.

file(GLOB backend_dirs CONFIGURE_DEPENDS LIST_DIRECTORIES true RELATIVE ${CMAKE_CURRENT_SOURCE_DIR}
     ${CMAKE_CURRENT_SOURCE_DIR}/*/zephyr)
# The confirmation is built with the boot record only, below
list(REMOVE_ITEM backend_dirs confirm/zephyr)

janus_add_layer(services_zephyr SRC_DIRS ${backend_dirs} DEPS janus_datacenter janus_osal
                PRIVATE_DEPS zephyr_interface kernel janus_drivers janus_resources janus_power)
target_include_directories(janus_services_zephyr PRIVATE ${CMAKE_CURRENT_SOURCE_DIR})
target_include_directories(janus_services_zephyr PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/include)
# What the heart rate's backend and its recorder calculate, which sees no Zephyr itself
target_sources(janus_services_zephyr PRIVATE health/align.c health/pulse_row.c)

set(storage_include ${CMAKE_CURRENT_BINARY_DIR}/storage_include)
file(MAKE_DIRECTORY ${storage_include}/storage)
file(CREATE_LINK ${CMAKE_CURRENT_SOURCE_DIR}/storage/storage.h
     ${storage_include}/storage/storage.h SYMBOLIC COPY_ON_ERROR)

janus_add_layer(storage SRC_DIRS storage EXCLUDE "/zephyr/" DEPS janus_services_zephyr
                janus_datacenter janus_osal)
target_include_directories(janus_storage PUBLIC ${storage_include})
# storage/kv_backend.h, for storage.c, and storage/log_backend.h, for log.c
target_include_directories(janus_storage PRIVATE ${CMAKE_CURRENT_SOURCE_DIR})

# Only this upstream translation unit participates in the firmware.
# Its per-stream types are private to the collector and its direct tests.
set(filter_dir ${CMAKE_CURRENT_SOURCE_DIR}/../third_party/espruino/libs/misc)
add_library(janus_motion_algorithms STATIC EXCLUDE_FROM_ALL ${filter_dir}/stepcount.c)
target_include_directories(janus_motion_algorithms SYSTEM PUBLIC ${filter_dir})
target_link_libraries(janus_motion_algorithms PRIVATE janus_os_flags)
add_dependencies(janus_motion_algorithms zephyr_generated_headers)

janus_add_layer(services EXCLUDE "^storage/|/zephyr/|^health/(align|pulse_row)|^weblink/|^phone/|^confirm/|^usage/" DEPS janus_storage janus_services_zephyr
                janus_datacenter janus_osal PRIVATE_DEPS janus_power janus_motion_algorithms)
target_include_directories(janus_services PRIVATE ${CMAKE_CURRENT_SOURCE_DIR})
# Two transforms and a loop over every rate in each second of measuring: for speed, not for size
set_source_files_properties(health/pulse.c PROPERTIES COMPILE_OPTIONS -O2)
# system/reboot's request for JBM's menu, through the boot state
# and JanusOS's confirmation of a trial (services/confirm.h), on the board's partitions. A RAM image
# has none, nor the code that erases them
if(CONFIG_JANUS_BOOT)
    if(CONFIG_JANUS_RAM_IMAGE)
        target_sources(janus_services PRIVATE confirm/from_ram.c)
    else()
        target_sources(janus_services PRIVATE confirm/confirm.c)
        target_sources(janus_services_zephyr PRIVATE confirm/zephyr/confirm_hw.c)
    endif()
    target_link_libraries(janus_services PRIVATE janus_boot)
endif()
# The web page's link, JBM's own, and the question whether somebody may connect
if(CONFIG_JANUS_WEBLINK)
    target_sources(janus_services PRIVATE weblink/weblink.c phone/ask.c)
    target_link_libraries(janus_services PRIVATE janus_link janus_dfu)
endif()
# Pairing with a phone, which the same link does
if(CONFIG_JANUS_COMPANION)
    target_sources(janus_services PRIVATE phone/phone.c)
endif()
# The sessions with a phone, started with the services; they see each other through the data center
if(CONFIG_JANUS_COMPANION_SERVICE)
    target_link_libraries(janus_services PRIVATE janus_companion_start)
endif()
# The power diary's clock and storage; the diary itself is trace's, linked below
if(CONFIG_JANUS_USAGE)
    target_sources(janus_services PRIVATE usage/usage.c)
endif()
# The recorder walks the file system of the user partition
if(CONFIG_JANUS_RECORD)
    target_link_libraries(janus_services_zephyr PRIVATE LITTLEFS)
endif()
if(CONFIG_JANUS_POWER_MONITOR OR CONFIG_JANUS_TRACE_COMMANDS)
    target_link_libraries(janus_services PRIVATE janus_trace)
    target_link_libraries(janus_services_zephyr PRIVATE janus_trace)
endif()
