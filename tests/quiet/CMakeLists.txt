# SPDX-License-Identifier: GPL-3.0-only
# Copyright (c) 2026 Troy Mitchell <me@troy-y.org>
#
# The test of Do Not Disturb's rules (services/quiet/rules.c), without the service around them:
# tests/services has that.

cmake_minimum_required(VERSION 3.20.0)
# prj.conf and the board files are shared by every test, in ../common
set(APPLICATION_CONFIG_DIR ${CMAKE_CURRENT_LIST_DIR}/../common)
# This repository is the Zephyr module with the JanusOS layers; west only knows third_party/
list(APPEND EXTRA_ZEPHYR_MODULES ${CMAKE_CURRENT_LIST_DIR}/../..)
find_package(Zephyr REQUIRED HINTS $ENV{ZEPHYR_BASE})
project(quiet_test)

# The rules, the zones they ask and the test itself see no Zephyr, no data center and no other
# service: an include of one fails here
set(services ${CMAKE_CURRENT_SOURCE_DIR}/../../services)
add_library(quiet_rules_test STATIC
	table.c
	random.c
	replay.c
	oracle.c
	${services}/quiet/rules.c
	${services}/time/zones.c
	${services}/time/civil.c
)
target_include_directories(quiet_rules_test PUBLIC
	${services}
	${CMAKE_CURRENT_SOURCE_DIR}/../../datacenter/include
	${CMAKE_CURRENT_SOURCE_DIR}/../../osal/include
)
add_dependencies(quiet_rules_test zephyr_generated_headers)
target_link_libraries(quiet_rules_test PRIVATE janus_os_flags)

target_sources(app PRIVATE main.c ../common/exit.c)
target_link_libraries(app PRIVATE quiet_rules_test)
