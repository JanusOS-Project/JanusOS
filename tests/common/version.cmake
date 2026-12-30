# SPDX-License-Identifier: GPL-3.0-only
# Copyright (c) 2026 Troy Mitchell <me@troy-y.org>
#
# janus_version.h for a test that links the services: they publish JANUS_VERSION_FULL in
# system/device (services/system/device.c), which the program's build generates. Generated here
# as the firmware's is (main/CMakeLists.txt), at every build, by cmake/janus_version.cmake. A test
# has no CONFIG_JANUS_VERSION: its number is a stand-in, longer than system/device's version
# field, so that the tests see it cut short. Included after project(); the test's sources see the
# header too.

set(test_version_dir ${ZEPHYR_BINARY_DIR}/include/generated/janus)
add_custom_target(janus_version
    COMMAND ${CMAKE_COMMAND} -DPROGRAM=janusos -DVERSION=0.0.1-test-version-longer-than-its-field
            -DMACRO=JANUS_VERSION_FULL -DROOT=${CMAKE_CURRENT_LIST_DIR}/../..
            -DOUT=${test_version_dir}/janus_version.h
            -P ${CMAKE_CURRENT_LIST_DIR}/../../cmake/janus_version.cmake
    BYPRODUCTS ${test_version_dir}/janus_version.h)
foreach(target app janus_services)
    add_dependencies(${target} janus_version)
    target_include_directories(${target} PRIVATE ${test_version_dir})
endforeach()
