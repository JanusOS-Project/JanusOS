# SPDX-License-Identifier: GPL-3.0-only
# Copyright (c) 2026 Troy Mitchell <me@troy-y.org>
#
# A single XML tokenizer for all Janus page loads. Keep the library's host
# utilities, default search paths and target-wide compile flags out of Zephyr.
function(janus_add_expat)
    set(src ${CMAKE_CURRENT_FUNCTION_LIST_DIR}/../third_party/libexpat/expat)
    set(config_dir ${CMAKE_CURRENT_BINARY_DIR}/expat)
    if(NOT EXISTS ${src}/lib/expat.h)
        message(FATAL_ERROR "Expat is missing. Run tools/setup.sh")
    endif()
    if(CONFIG_BIG_ENDIAN)
        set(BYTEORDER 4321)
        set(WORDS_BIGENDIAN ON)
    else()
        set(BYTEORDER 1234)
    endif()
    set(XML_CONTEXT_BYTES 0)
    set(XML_GE 0)
    set(XML_NS OFF)
    set(XML_DTD OFF)
    set(HAVE_ARC4RANDOM_BUF ON)
    configure_file(${src}/expat_config.h.cmake ${config_dir}/expat_config.h @ONLY)

    add_library(janus_expat STATIC EXCLUDE_FROM_ALL
                ${src}/lib/xmlparse.c ${src}/lib/xmlrole.c ${src}/lib/xmltok.c
                ${src}/lib/xcs.c ${src}/lib/random_arc4random_buf.c)
    add_dependencies(janus_expat zephyr_generated_headers)
    target_include_directories(janus_expat SYSTEM PUBLIC ${src}/lib PRIVATE ${config_dir})
    target_compile_definitions(janus_expat PUBLIC XML_STATIC)
    target_link_libraries(janus_expat PRIVATE zephyr_interface)
    # Only this source uses a host random API. The salt is for the parser's
    # attribute table. It is never used to generate keys.
    set_source_files_properties(${src}/lib/random_arc4random_buf.c PROPERTIES
        COMPILE_OPTIONS "-include;zephyr/random/random.h"
        COMPILE_DEFINITIONS "arc4random_buf=sys_rand_get")
endfunction()
janus_add_expat()
