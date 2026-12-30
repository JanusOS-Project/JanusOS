# SPDX-License-Identifier: GPL-3.0-only
# Copyright (c) 2026 Troy Mitchell <me@troy-y.org>
#
# For the tests that use LVGL, included by their CMakeLists.txt: an assertion in LVGL, in its
# sources or in its headers in ours, ends the test as failed and says where, rather than spinning
# for ever as LVGL's own handler does (lvgl/test_lv_assert.h). The firmware keeps LVGL's.

set_property(TARGET janus_lvgl PROPERTY JANUS_RENDERER_TESTS ${CMAKE_CURRENT_LIST_DIR}/lvgl)
target_compile_definitions(janus_lvgl INTERFACE LV_ASSERT_USE_CUSTOM_INCLUDE=1
                           "LV_ASSERT_CUSTOM_INCLUDE=<test_lv_assert.h>")
target_include_directories(janus_lvgl INTERFACE ${CMAKE_CURRENT_LIST_DIR}/lvgl)
target_sources(app PRIVATE ${CMAKE_CURRENT_LIST_DIR}/lv_assert.c)
