# SPDX-License-Identifier: GPL-3.0-only
# Copyright (c) 2026 Troy Mitchell <me@troy-y.org>
#
# The schemas as C, by nanopb, for companion/janus/ alone: whoever links this sees the generated
# headers and pb.h. The limits are in the .options file next to each schema. The drafts are not
# built.

list(APPEND CMAKE_MODULE_PATH ${ZEPHYR_BASE}/modules/nanopb)
include(nanopb)

add_library(janus_companion_proto STATIC EXCLUDE_FROM_ALL)
add_dependencies(janus_companion_proto zephyr_generated_headers)
target_link_libraries(janus_companion_proto PRIVATE janus_os_flags)
target_include_directories(janus_companion_proto SYSTEM PUBLIC ${ZEPHYR_NANOPB_MODULE_DIR})
# The imports are by the path from here, as in the phone app's build
zephyr_nanopb_sources(janus_companion_proto
                      janus/companion/v1/activity.proto
                      janus/companion/v1/core.proto
                      janus/companion/v1/device.proto
                      janus/companion/v1/media.proto
                      janus/companion/v1/phone.proto
                      janus/companion/v1/settings.proto
                      janus/companion/v1/time.proto
                      janus/companion/v1/update.proto)
