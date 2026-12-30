# SPDX-License-Identifier: GPL-3.0-only
# Copyright (c) 2026 Troy Mitchell <me@troy-y.org>
#
# Applications, one directory each. janus_apps is the kernel's part of them: their
# descriptions and topics (apps/apps.h). Each app's code, in its app/ directory, is a library
# of its own, run in user mode: janus_app(<name>) below.

# Which applications there are is in one file: the firmware's own, or a test firmware's
set(others "/app/")
if(CONFIG_JANUS_TEST_APPS)
    string(APPEND others "|^builtin\\.c$")
endif()
janus_add_layer(apps EXCLUDE "${others}" DEPS janus_runtime janus_datacenter)

# Each app's pages, in /sys at apps/<app>/<page>.xml: on drive S:, S:apps/<app>/<page>.xml
file(GLOB pages CONFIGURE_DEPENDS ${CMAKE_CURRENT_SOURCE_DIR}/*/*.xml)
if(pages)
    janus_sys_files(BASE ${CMAKE_CURRENT_SOURCE_DIR}/.. FILES ${pages})
endif()

# janus_app(<name> [CODE <dir>])
#
# The code of app <name>, apps/<dir>/app/*.c, as janus_app_<name>, linked into janus_apps; <dir>
# is <name> unless given, so that apps can share one code. The code is built with
# JANUS_APP_NAME defined as <name>, an identifier, for what each app needs of its own, such as
# where it starts. It sees the sdk's header and its code's directory, and nothing else of
# ours: it links the sdk without the sdk's usage requirements. The application gives each app
# named in janus_apps_memory its own memory, with janus_app_memory() (runtime/CMakeLists.txt).
function(janus_app name)
    cmake_parse_arguments(ARG "" "CODE" "" ${ARGN})
    if(NOT ARG_CODE)
        set(ARG_CODE ${name})
    endif()
    file(GLOB srcs CONFIGURE_DEPENDS ${CMAKE_CURRENT_SOURCE_DIR}/${ARG_CODE}/app/*.c)
    add_library(janus_app_${name} STATIC EXCLUDE_FROM_ALL ${srcs})
    add_dependencies(janus_app_${name} zephyr_generated_headers)
    target_compile_options(janus_app_${name} PRIVATE ${JANUS_C_WARNINGS})
    target_compile_definitions(janus_app_${name} PRIVATE JANUS_APP_NAME=${name})
    # The sdk's own directory only: as a generator expression the property would bring in
    # those of the layers the sdk depends on as well
    get_target_property(sdk_include janus_sdk INTERFACE_INCLUDE_DIRECTORIES)
    target_include_directories(janus_app_${name} PRIVATE ${sdk_include}
                               ${CMAKE_CURRENT_SOURCE_DIR}/${ARG_CODE})
    target_link_libraries(janus_app_${name} PRIVATE janus_os_flags $<LINK_ONLY:janus_sdk>)
    target_link_libraries(janus_apps PRIVATE janus_app_${name})
    target_include_directories(janus_apps PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/${ARG_CODE})
    set_property(GLOBAL APPEND PROPERTY janus_apps_memory ${name})
endfunction()

if(CONFIG_JANUS_TEST_APPS)
    add_subdirectory(${CMAKE_CURRENT_SOURCE_DIR}/../tests/apps ${CMAKE_CURRENT_BINARY_DIR}/tests)
endif()
