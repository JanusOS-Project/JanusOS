# SPDX-License-Identifier: GPL-3.0-only
# Copyright (c) 2026 Troy Mitchell <me@troy-y.org>
#
# Fail unless FILE is at most MAX bytes: cmake -DFILE=zephyr.bin -DMAX=BYTES -P fits.cmake

file(SIZE ${FILE} size)
math(EXPR max "${MAX}")
if(size GREATER max)
    message(FATAL_ERROR "fits: ${FILE} is ${size} bytes, more than ${max}")
endif()
message("fits: ${size} of ${max} bytes")
