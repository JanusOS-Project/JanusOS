# SPDX-License-Identifier: GPL-3.0-only
# Copyright (c) 2026 Troy Mitchell <me@troy-y.org>
#
# TJpgDec, the baseline JPEG decoder LVGL brings, on its own, for gui/core/jpeg.c. The renderer is
# built without LVGL's option for it: that adds an image decoder, which every picture LVGL opens
# is shown to, and which decodes on the GUI thread with 4 KB of its stack.
add_library(janus_tjpgd STATIC EXCLUDE_FROM_ALL ${ZEPHYR_LVGL_MODULE_DIR}/src/libs/tjpgd/tjpgd.c)
add_dependencies(janus_tjpgd zephyr_generated_headers)
target_compile_definitions(janus_tjpgd PRIVATE LV_USE_TJPGD=1)
target_link_libraries(janus_tjpgd PRIVATE janus_lvgl)
