# SPDX-License-Identifier: GPL-3.0-only
# Copyright (c) 2026 Troy Mitchell <me@troy-y.org>
#
# Helpers that define the layer targets.

# Warnings for every target built from our own sources. With -Wmissing-prototypes a function
# that is not static must have been declared first, so one whose name is misspelled, e.g. one
# meant to replace a __weak default, shows up. -Wdeclaration-after-statement is not among them:
# Zephyr's own inline functions mix declarations and code, and its headers are not system
# headers, so every file would warn.
# A function whose frame is over 2 KB fails to build: the smallest stacks, main()'s and the
# system work queue's, are 2 KB, and a fault there is a stack overflow on the watch only, where
# the stacks are guarded.
set(JANUS_C_WARNINGS -Wall -Wextra -Werror=implicit-function-declaration -Wmissing-prototypes
    -Werror=frame-larger-than=2048)
# For janus_add_layer() wherever it is called: an application's own layers (jbm/) are defined
# in a directory that does not see this variable
set_property(GLOBAL PROPERTY JANUS_C_WARNINGS ${JANUS_C_WARNINGS})

# Zephyr's compile options, definitions and C library headers, but none of its own headers:
# above osal no layer may include the RTOS, so <zephyr/...> is not found there.
add_library(janus_os_flags INTERFACE)

# Copied at the end of the configuration, once Zephyr has added all of its flags. Not through
# $<TARGET_PROPERTY:zephyr_interface,...>: osal links zephyr_interface as well, and CMake then
# leaves out the include paths the link would have given it.
function(janus_os_flags_fill)
    foreach(prop COMPILE_OPTIONS COMPILE_DEFINITIONS)
        get_target_property(v zephyr_interface INTERFACE_${prop})
        if(v)
            set_property(TARGET janus_os_flags PROPERTY INTERFACE_${prop} "${v}")
        endif()
    endforeach()

    get_target_property(sys zephyr_interface INTERFACE_SYSTEM_INCLUDE_DIRECTORIES)
    get_target_property(dirs zephyr_interface INTERFACE_INCLUDE_DIRECTORIES)
    if(NOT sys)
        set(sys)
    endif()
    # Zephyr's additions to the C library, e.g. its own <time.h>, stay ahead of the system ones
    list(FILTER dirs INCLUDE REGEX "/lib/libc/")
    set_property(TARGET janus_os_flags PROPERTY INTERFACE_INCLUDE_DIRECTORIES ${dirs} ${sys})
    set_property(TARGET janus_os_flags PROPERTY INTERFACE_SYSTEM_INCLUDE_DIRECTORIES ${sys})
endfunction()
cmake_language(DEFER DIRECTORY ${CMAKE_SOURCE_DIR} CALL janus_os_flags_fill)

# janus_add_layer(<name> [WHOLE_ARCHIVE] [SRC_DIRS <dir>...] [EXCLUDE <regex>]
#                 [DEPS <target>...] [PRIVATE_DEPS <target>...])
#
# Defines target janus_<name> for the layer in the current directory.
#   - Sources: every .c under SRC_DIRS (default: the whole layer directory), but those whose
#     path inside the layer directory, e.g. "isolation/domain.c", matches EXCLUDE.
#   - Public headers: <layer>/include, used as #include "<name>/foo.h".
#   - DEPS: the layers below this one. Include paths only propagate through DEPS,
#     so including a header from a layer that is not a dependency fails to compile.
#   - PRIVATE_DEPS: used by this layer's sources only, never visible to the layers above.
#     Linking a Zephyr library here, as osal does, is what lets a layer include Zephyr.
#   - WHOLE_ARCHIVE: every file of the layer is linked, as Zephyr links its own libraries,
#     whether anything calls into it or not: for a layer found by section rather than by name,
#     one that registers a log backend, an init function or shell commands.
#   - Every layer gets Zephyr's build flags through janus_os_flags, without its headers.
#
# A layer is only built when something links it, or, with WHOLE_ARCHIVE, whenever it has
# sources. One without sources is an INTERFACE library, so empty layers still link.
function(janus_add_layer name)
    cmake_parse_arguments(ARG "WHOLE_ARCHIVE" "EXCLUDE" "SRC_DIRS;DEPS;PRIVATE_DEPS" ${ARGN})
    if(NOT ARG_SRC_DIRS)
        set(ARG_SRC_DIRS .)
    endif()

    set(srcs)
    foreach(dir ${ARG_SRC_DIRS})
        file(GLOB_RECURSE found CONFIGURE_DEPENDS ${CMAKE_CURRENT_SOURCE_DIR}/${dir}/*.c)
        list(APPEND srcs ${found})
    endforeach()
    if(ARG_EXCLUDE)
        set(kept)
        foreach(src ${srcs})
            file(RELATIVE_PATH rel ${CMAKE_CURRENT_SOURCE_DIR} ${src})
            if(NOT rel MATCHES "${ARG_EXCLUDE}")
                list(APPEND kept ${src})
            endif()
        endforeach()
        set(srcs ${kept})
    endif()

    if(srcs)
        add_library(janus_${name} STATIC EXCLUDE_FROM_ALL ${srcs})
        # autoconf.h, which every file takes in through the flags, is generated
        add_dependencies(janus_${name} zephyr_generated_headers)
        get_property(warnings GLOBAL PROPERTY JANUS_C_WARNINGS)
        target_compile_options(janus_${name} PRIVATE ${warnings})
        if(ARG_WHOLE_ARCHIVE)
            zephyr_append_cmake_library(janus_${name})
        endif()
        set(scope PUBLIC)
    else()
        add_library(janus_${name} INTERFACE)
        set(scope INTERFACE)
    endif()

    target_include_directories(janus_${name} ${scope} include)
    target_link_libraries(janus_${name} ${scope} janus_os_flags ${ARG_DEPS})
    if(ARG_PRIVATE_DEPS)
        if(NOT srcs)
            message(FATAL_ERROR "janus_${name}: PRIVATE_DEPS needs sources")
        endif()
        target_link_libraries(janus_${name} PRIVATE ${ARG_PRIVATE_DEPS})
    endif()
endfunction()
