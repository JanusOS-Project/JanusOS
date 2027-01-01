# SPDX-License-Identifier: GPL-3.0-only
# Copyright (c) 2026 Troy Mitchell <me@troy-y.org>
#
# UI mechanism: loading packages, binding data, text, themes and materials, the watch face
# engine, transitions and widgets.

# The source reader must compile without LVGL and Zephyr headers. It takes the length of a text
# style's or family's name from fonts/fonts.h, a header with no code: it never links the catalog.
janus_add_layer(gui_source SRC_DIRS loader/source DEPS janus_resources PRIVATE_DEPS janus_expat)
target_include_directories(janus_gui_source PRIVATE ${CMAKE_CURRENT_SOURCE_DIR})

# The font catalog and resolver, fonts/: pure like the source reader, with no dependency at all.
# Only zephyr/font_catalog.c, which reads its inputs on the resource worker, links it, privately;
# tests/fonts builds it on its own.
janus_add_layer(gui_fonts SRC_DIRS fonts)
target_include_directories(janus_gui_fonts PRIVATE ${CMAKE_CURRENT_SOURCE_DIR})

# janus_gui_zephyr is zephyr/, drive S: on Zephyr's file system: the only code of the gui that
# sees Zephyr, through zephyr_interface. It implements zephyr/sysfs.h, which includes no Zephyr,
# and gui_sys_mounted() of the public gui/gui.h, and reads the font catalog's descriptions for
# the resource worker (zephyr/font_catalog.c), the only caller of the pure catalog.
# janus_gui is the rest, where <zephyr/...> is not found.
janus_add_layer(gui_zephyr SRC_DIRS zephyr DEPS janus_abi janus_datacenter janus_osal janus_trace janus_lvgl
                PRIVATE_DEPS zephyr_interface kernel janus_resources janus_gui_source janus_gui_fonts)
target_include_directories(janus_gui_zephyr PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}
                           ${CMAKE_CURRENT_SOURCE_DIR}/include)

janus_add_layer(gui EXCLUDE "^(zephyr|watchface|loader/source|fonts)/" DEPS janus_gui_source janus_resources janus_gui_zephyr janus_abi
                janus_datacenter janus_osal janus_lvgl PRIVATE_DEPS janus_tjpgd)
# Writes every pixel of the breathing flower in each frame: for speed, not for size
set_source_files_properties(widgets/petals.c PROPERTIES COMPILE_OPTIONS -O2)
# Sources include each other's internal headers as "<module>/<header>.h"
target_include_directories(janus_gui PRIVATE ${CMAKE_CURRENT_SOURCE_DIR})
# Its loops go over each pixel of a screen while a press waits: built for speed, not for size
set_source_files_properties(core/blur.c PROPERTIES COMPILE_OPTIONS -O2)
# And these in each frame of a motion: copied, sampled and darkened
set_source_files_properties(compositor/snapshot.c PROPERTIES COMPILE_OPTIONS -O2)
# No part of janus_gui links janus_storage: core/no_storage.c fails the build if its header
# becomes visible here

# janus_gui_watchface is watchface/, the watch face engine, gui/face.h: the one part of the gui
# that keeps values of its own, the faces' choices, and so the one that links janus_storage.
# Built on janus_gui and its internal headers, never the other way round. The storage subsystem
# is the services': built without them, as some tests are, the engine keeps nothing.
janus_add_layer(gui_watchface SRC_DIRS watchface DEPS janus_gui janus_datacenter janus_osal janus_lvgl)
target_include_directories(janus_gui_watchface PRIVATE ${CMAKE_CURRENT_SOURCE_DIR})
if(CONFIG_JANUS_SERVICES)
    target_link_libraries(janus_gui_watchface PRIVATE janus_storage)
    # On the gui thread: the storage's calls that may wait do not compile (storage/storage.h)
    target_compile_definitions(janus_gui_watchface PRIVATE STO_NEVER_WAIT)
endif()
