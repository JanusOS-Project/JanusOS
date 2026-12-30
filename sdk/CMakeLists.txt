# SPDX-License-Identifier: GPL-3.0-only
# Copyright (c) 2026 Troy Mitchell <me@troy-y.org>
#
# The library apps are written with. It runs in an app, in user mode, on the system calls of
# runtime/abi.h, and has no global variables: an app's memory is only what its domain holds,
# and the library's own variables would be in none of it. The build checks for them.
#
# Of the runtime's headers it sees only those of janus_abi, runtime/abi.h and
# runtime/isolation/syscall.h, so including any other fails to build. rtm_syscall() itself is
# in janus_isolation, linked without its headers.

janus_add_layer(sdk DEPS janus_abi)
target_link_libraries(janus_sdk PUBLIC $<LINK_ONLY:janus_isolation>)

add_custom_command(TARGET janus_sdk POST_BUILD
    COMMAND ${CMAKE_COMMAND} -DNM=${CMAKE_NM} -DLIB=$<TARGET_FILE:janus_sdk>
            -P ${CMAKE_CURRENT_SOURCE_DIR}/no_globals.cmake
    VERBATIM)
