# SPDX-License-Identifier: GPL-3.0-only
# Copyright (c) 2026 Troy Mitchell <me@troy-y.org>
#
# The runtime's test.

cmake_minimum_required(VERSION 3.20.0)
# prj.conf and the board files are shared by every test, in ../common
set(APPLICATION_CONFIG_DIR ${CMAKE_CURRENT_LIST_DIR}/../common)
# This repository is the Zephyr module with the JanusOS layers; west only knows third_party/
list(APPEND EXTRA_ZEPHYR_MODULES ${CMAKE_CURRENT_LIST_DIR}/../..)
list(APPEND EXTRA_CONF_FILE ${CMAKE_CURRENT_LIST_DIR}/../common/runtime.conf)
find_package(Zephyr REQUIRED HINTS $ENV{ZEPHYR_BASE})
project(runtime_test)

target_sources(app PRIVATE
	main.c
	test_domain.c
	test_syscall.c
	test_thread.c
	test_user.c
	test_fault.c
	test_app.c
	test_abi.c
	test_events.c
	test_publish.c
	test_wait.c
	test_turns.c
	../common/exit.c
)
# The layers' warnings: the variable is the module's, not seen here
get_property(warnings GLOBAL PROPERTY JANUS_C_WARNINGS)
target_compile_options(app PRIVATE ${warnings})
target_link_libraries(app PRIVATE janus_runtime janus_datacenter janus_osal)
# Private to the runtime: a system call stack is measured on a thread, and the runtime gives
# out no thread of an app's, so test_publish.c finds it by name, as the struct it is in
target_include_directories(app PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/../../runtime/isolation)
