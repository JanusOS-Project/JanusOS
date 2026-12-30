# SPDX-License-Identifier: GPL-3.0-only
# Copyright (c) 2026 Troy Mitchell <me@troy-y.org>
#
# What apps and the kernel agree on, headers only: the system calls and their error codes,
# runtime/abi.h, and the entry they are made through, runtime/isolation/syscall.h. What is
# linked into an app or speaks to one depends on this library alone, and then sees no other
# header of the runtime's; rtm_syscall() itself is in janus_isolation.

janus_add_layer(abi)
