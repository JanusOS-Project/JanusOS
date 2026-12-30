# SPDX-License-Identifier: GPL-3.0-only
# Copyright (c) 2026 Troy Mitchell <me@troy-y.org>
#
# Zephyr owns the LVGL library. Portable consumers get its headers and
# configuration without inheriting any kernel or device access.
add_library(janus_lvgl INTERFACE)
target_include_directories(janus_lvgl SYSTEM INTERFACE
    ${ZEPHYR_LVGL_MODULE_DIR} ${ZEPHYR_LVGL_MODULE_DIR}/include)
target_link_libraries(janus_lvgl INTERFACE janus_os_flags)

# Apply only the application-owned extension points after Zephyr has added
# its LVGL module. The module controls source selection and final linking.
function(janus_bind_renderer)
    if(NOT CONFIG_LV_Z_LIBRARY_ONLY OR NOT TARGET modules__lvgl)
        message(FATAL_ERROR "JanusOS requires Zephyr LVGL in library-only mode")
    endif()
    target_compile_definitions(modules__lvgl PRIVATE
        LV_MEM_POOL_INCLUDE="osal/mem.h" LV_MEM_POOL_ALLOC=osal_pool_alloc)
    target_include_directories(modules__lvgl PRIVATE
        ${CMAKE_CURRENT_FUNCTION_LIST_DIR}/../osal/include)
    get_property(asserts TARGET janus_lvgl PROPERTY JANUS_RENDERER_TESTS)
    if(asserts)
        target_compile_definitions(modules__lvgl PRIVATE
            LV_ASSERT_USE_CUSTOM_INCLUDE=1
            "LV_ASSERT_CUSTOM_INCLUDE=<test_lv_assert.h>")
        target_include_directories(modules__lvgl PRIVATE ${asserts})
    endif()
    if(CONFIG_JANUS_GUI AND CONFIG_LV_DRAW_SW_ASM_NONE)
        set(blend ${ZEPHYR_LVGL_MODULE_DIR}/src/draw/sw/blend/lv_draw_sw_blend_to_rgb565.c)
        set(dim ${CMAKE_CURRENT_FUNCTION_LIST_DIR}/lvgl_dim.h)
        set_source_files_properties(${blend} TARGET_DIRECTORY modules__lvgl PROPERTIES
            COMPILE_DEFINITIONS "LV_USE_DRAW_SW_ASM=LV_DRAW_SW_ASM_CUSTOM;LV_DRAW_SW_ASM_CUSTOM_INCLUDE=\"${dim}\"")
    endif()
endfunction()
cmake_language(DEFER DIRECTORY ${CMAKE_SOURCE_DIR} CALL janus_bind_renderer)
