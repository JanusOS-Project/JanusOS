# SPDX-License-Identifier: GPL-3.0-only
# Copyright (c) 2026 Troy Mitchell <me@troy-y.org>
#
# The applications of the tests, which stand in the catalog where the firmware's own do and are
# built the same way (apps/CMakeLists.txt, which includes this directory with JANUS_TEST_APPS).
# They are the example of the guides too: docs/guides/writing-an-application.md.

target_sources(janus_apps PRIVATE builtin.c hello/hello.c spare/spare.c)

# One code for the four, each in its own memory
janus_app(hello0 CODE hello)
janus_app(hello1 CODE hello)
janus_app(hello2 CODE hello)
janus_app(hello3 CODE hello)

# Their pages, in /sys at apps/<app>/<page>.xml as those of any application
file(GLOB pages CONFIGURE_DEPENDS ${CMAKE_CURRENT_SOURCE_DIR}/*/*.xml)
janus_sys_files(BASE ${CMAKE_CURRENT_SOURCE_DIR}/.. FILES ${pages})
