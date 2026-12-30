# SPDX-License-Identifier: GPL-3.0-only
# Copyright (c) 2026 Troy Mitchell <me@troy-y.org>
#
# What the watch motor timing test needs in the link and in the one file that calls it
# (tests/support/haptics_replay.c). main/CMakeLists.txt has checked the configuration; none of
# this is in a default image.

target_sources(app PRIVATE ${CMAKE_CURRENT_LIST_DIR}/haptics_replay.c)
# main.c polls the test (JANUS_TEST_RAM_HAPTICS is this option, not a Kconfig symbol)
get_filename_component(main_c ${CMAKE_CURRENT_LIST_DIR}/../../main/main.c ABSOLUTE)
set_source_files_properties(${main_c} PROPERTIES COMPILE_DEFINITIONS JANUS_TEST_RAM_HAPTICS=1)

# Every call the haptics service makes into its backend, and every event wm_input() hands on to the
# layer on top (layer_input()), reaches the test's wrapper first, which notes it and forwards it
# exactly once. app is a static library (libapp.a): its own link options never reach the
# executable, so these are interface options, which every link of app carries.
target_link_options(app INTERFACE
                    LINKER:--wrap=haptics_hw_start
                    LINKER:--wrap=haptics_hw_started
                    LINKER:--wrap=haptics_hw_stop
                    LINKER:--wrap=layer_input)

# Only the haptics service's dc_read() goes to the test's copy: it reads the real topic and,
# while the test asks for a critical reading, changes nothing but the level of the service's
# own copy of power/battery. No other source sees the name, and nothing is published.
#
# The rename is a define on that one source. A source property set here does not reach the
# compile of a source another directory added (it reads back, but the generator does not use
# it), so it is set in the directory of janus_services, which goes on compiling the file with
# the layer's own flags and include paths (as cmake/renderer.cmake does for LVGL's blend
# file). CMake knows the source by its absolute path, without the /main/.. of janus_root or
# the ./ of the layer's own glob.
get_filename_component(haptics_c ${janus_root}/services/haptics/haptics.c ABSOLUTE)

# Checked at configure time: janus_services alone compiles the file, once. Its sources are
# named relative to its own source directory, app's to app's, and the property read back in
# the directory of janus_services says nothing about which target compiles the file, so the
# targets' own source lists decide.
get_target_property(services_sources janus_services SOURCES)
get_target_property(services_dir janus_services SOURCE_DIR)
get_target_property(app_sources app SOURCES)
get_target_property(app_dir app SOURCE_DIR)
set(services_haptics)
foreach(src ${services_sources})
    get_filename_component(src_abs ${src} ABSOLUTE BASE_DIR ${services_dir})
    if(src_abs STREQUAL haptics_c)
        list(APPEND services_haptics ${src})
    endif()
endforeach()
set(app_haptics)
foreach(src ${app_sources})
    get_filename_component(src_abs ${src} ABSOLUTE BASE_DIR ${app_dir})
    if(src_abs STREQUAL haptics_c)
        list(APPEND app_haptics ${src})
    endif()
endforeach()
list(LENGTH services_haptics services_count)
if(app_haptics)
    message(FATAL_ERROR "app compiles the haptics service itself (${app_haptics}); only "
                        "janus_services may, with the layer's own flags and the test's rename "
                        "(janus_services lists it ${services_count} times)")
elseif(NOT services_haptics)
    message(FATAL_ERROR "janus_services does not compile the haptics service: ${haptics_c} is "
                        "in none of its sources, so the timing test cannot rename its dc_read()")
elseif(services_count GREATER 1)
    message(FATAL_ERROR "janus_services compiles the haptics service ${services_count} times "
                        "(${services_haptics}); the test's rename is a property of one compile")
endif()
set_source_files_properties(${haptics_c} TARGET_DIRECTORY janus_services
                            PROPERTIES COMPILE_DEFINITIONS dc_read=test_haptics_read)
get_source_file_property(haptics_define ${haptics_c} TARGET_DIRECTORY janus_services
                         COMPILE_DEFINITIONS)
if(NOT haptics_define STREQUAL "dc_read=test_haptics_read")
    message(FATAL_ERROR "The haptics service's dc_read() was not routed to the timing test: "
                        "janus_services compiles ${haptics_c} with [${haptics_define}]")
endif()
