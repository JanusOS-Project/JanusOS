# SPDX-License-Identifier: GPL-3.0-only
# Copyright (c) 2026 Troy Mitchell <me@troy-y.org>
#
# The screen bridge, built with the host's compiler while the firmware is cross compiled;
# ports/mps2/CMakeLists.txt builds it. The web server, the page and screenshots are those of
# ports/host/.

cmake_minimum_required(VERSION 3.20)
project(janus_bridge C)

set(CMAKE_C_STANDARD 11)
set(CMAKE_C_STANDARD_REQUIRED ON)
set(JANUS_ROOT ${CMAKE_CURRENT_SOURCE_DIR}/../../.. CACHE PATH "The JanusOS source tree")
set(host ${JANUS_ROOT}/ports/host)

find_package(PkgConfig REQUIRED)
pkg_check_modules(PNG REQUIRED IMPORTED_TARGET libpng)

# The page, with the watch's own letters and icons; Chinese comes from the browser's fonts
set(fonts ${JANUS_ROOT}/assets/fonts)
set(page_files
    ${host}/web/index.html ${host}/web/page.css ${host}/web/page.js ${host}/web/text.js
    ${fonts}/instrument-sans/InstrumentSans-w400.ttf
    ${fonts}/instrument-sans/InstrumentSans-w550.ttf
    ${fonts}/instrument-sans/InstrumentSans-w600.ttf
    ${fonts}/instrument-sans/InstrumentSans-w400-tnum.ttf
    ${fonts}/instrument-sans/InstrumentSans-w600-tnum.ttf
    ${fonts}/material-symbols/MaterialSymbolsRounded-janus.ttf)
set(page_c ${CMAKE_CURRENT_BINARY_DIR}/serve_files.c)
string(REPLACE ";" "," page_in "${page_files}")
add_custom_command(OUTPUT ${page_c}
    COMMAND ${CMAKE_COMMAND} -DIN=${page_in} -DOUT=${page_c} -P ${host}/embed.cmake
    DEPENDS ${page_files} ${host}/embed.cmake
    VERBATIM)

# Where /sys is in the board's flash: the firmware build's sys_layout.h (cmake/janus_sys.cmake)
set(JANUS_SYS_LAYOUT_DIR "" CACHE PATH "The firmware build directory, with sys_layout.h")
# hal_sifli's hal/, for sifli_bbm, which sysflash runs over the flash file (sysflash_bbm.c),
# the firmware's
set(JANUS_HAL_SIFLI "" CACHE PATH "hal_sifli's hal directory")

add_executable(janus_bridge bridge.c ${host}/serve.c ${host}/shot.c ${host}/sysflash.c
               ${host}/sysflash_bbm.c ${host}/sifli_bbm_host.c ${page_c})
target_include_directories(janus_bridge PRIVATE ${host} ${CMAKE_CURRENT_SOURCE_DIR}/..
                           ${JANUS_SYS_LAYOUT_DIR})
target_link_libraries(janus_bridge PRIVATE PkgConfig::PNG)
if(JANUS_SYSMON)
    target_compile_definitions(janus_bridge PRIVATE JANUS_SYSMON)
endif()
target_compile_options(janus_bridge PRIVATE -Wall -Wextra -Wmissing-prototypes
                       -Werror=implicit-function-declaration
                       -iquote${JANUS_ROOT}/drivers/flash/sifli_shim
                       -iquote${JANUS_HAL_SIFLI}/include -isystem${JANUS_HAL_SIFLI}/src)
