# SPDX-License-Identifier: GPL-3.0-only
# Copyright (c) 2026 Troy Mitchell <me@troy-y.org>
#
# Runtime: what keeps apps apart and runs them, in two libraries; apps' data goes through the
# datacenter.
#
# janus_isolation, isolation/, is written straight on Zephyr's userspace. Besides osal it is the
# only library that sees the RTOS: zephyr_interface gives its sources Zephyr's headers, while
# its public headers, runtime/isolation/*.h, include none and the layers above get none.
# Linking the kernel library here puts it after janus_isolation on the link line, as for osal.
#
# janus_runtime is the rest of runtime. Like the layers above, it sees only the headers of
# isolation, the datacenter and osal, and <zephyr/...> is not found there: the Zephyr libraries
# janus_isolation links come with it to the link line, but not their headers.
#
# janus_abi, abi/, is the two headers apps and the kernel agree on, a library of their own
# so that others can see them and nothing else of the runtime's; both libraries here use it.

add_subdirectory(abi)

janus_add_layer(isolation SRC_DIRS isolation DEPS janus_abi janus_osal
                PRIVATE_DEPS zephyr_interface kernel)
# Zephyr generates the system call's entry from this header, and numbers it with its own
zephyr_syscall_header(isolation/rtm_zcall.h)

janus_add_layer(runtime EXCLUDE "^isolation/" DEPS janus_abi janus_isolation janus_datacenter
                janus_osal)

# janus_app_memory(<target> <app>...)
#
# For the application, target app: gives each app its own memory, a partition with all the
# variables of the app's code, library janus_app_<app>, and defines rtm_app_memory() to find
# it. Only with userspace: without, nothing is kept apart, and no app has any. Only the
# application calls it: a library mapped to a partition nobody defines fails the build.
function(janus_app_memory target)
    set(APP_MEMORY_DEFINES "")
    set(APP_MEMORY_TABLE "")
    foreach(app ${ARGN})
        string(APPEND APP_MEMORY_DEFINES "K_APPMEM_PARTITION_DEFINE(janus_app_mem_${app});\n")
        string(APPEND APP_MEMORY_TABLE "\t{ \"${app}\", &janus_app_mem_${app} },\n")
        if(CONFIG_USERSPACE)
            set_property(TARGET zephyr_property_target APPEND PROPERTY COMPILE_OPTIONS
                         -l $<TARGET_FILE_NAME:janus_app_${app}> janus_app_mem_${app})
        endif()
    endforeach()
    set(out ${CMAKE_CURRENT_BINARY_DIR}/janus_app_memory.c)
    configure_file(${CMAKE_CURRENT_FUNCTION_LIST_DIR}/app_memory.c.in ${out} @ONLY)
    target_sources(${target} PRIVATE ${out})
endfunction()
