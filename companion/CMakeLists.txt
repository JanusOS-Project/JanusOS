# SPDX-License-Identifier: GPL-3.0-only
# Copyright (c) 2026 Troy Mitchell <me@troy-y.org>
#
# The companion layer (docs/architecture/companion.md), in libraries that keep its parts apart:
#
# janus_companion is the host (host/) and the features (feature/). The features see the data center
# and no transport, no protocol; only the host's own files find link/endpoint.h. What a protocol may
# use is in include/, which shows neither the data center nor the link.
#
# janus_companion_zephyr is what a feature needs of Zephyr itself (feature/zephyr/).
#
# janus_companion_janus is our own protocol (janus/). It alone links janus_companion_proto
# (proto/), and with it nanopb and the generated headers.
#
# janus_companion_start joins them to the endpoints of the link, for the firmware.

if(NOT CONFIG_JANUS_COMPANION_HOST)
    return()
endif()

janus_add_layer(companion_zephyr SRC_DIRS feature/zephyr
                PRIVATE_DEPS zephyr_interface kernel janus_resources)
target_include_directories(janus_companion_zephyr PRIVATE ${CMAKE_CURRENT_SOURCE_DIR})

janus_add_layer(companion SRC_DIRS host feature EXCLUDE "/zephyr/"
                PRIVATE_DEPS janus_datacenter janus_osal janus_resources janus_companion_zephyr)
target_include_directories(janus_companion PRIVATE ${CMAKE_CURRENT_SOURCE_DIR})
set_property(SOURCE host/host.c APPEND PROPERTY INCLUDE_DIRECTORIES
             ${CMAKE_CURRENT_SOURCE_DIR}/../link/include)

if(CONFIG_JANUS_COMPANION_PROTOCOL_JANUS)
    add_subdirectory(proto)
    janus_add_layer(companion_janus SRC_DIRS janus DEPS janus_companion
                    PRIVATE_DEPS janus_osal janus_companion_proto)
    target_include_directories(janus_companion_janus PRIVATE ${CMAKE_CURRENT_SOURCE_DIR})
endif()

if(CONFIG_JANUS_COMPANION_SERVICE)
    janus_add_layer(companion_start SRC_DIRS start DEPS janus_companion
                    PRIVATE_DEPS janus_companion_janus janus_link janus_osal)
endif()
