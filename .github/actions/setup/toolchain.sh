#!/usr/bin/env bash
# SPDX-License-Identifier: GPL-3.0-only
# Copyright (c) 2026 Troy Mitchell <me@troy-y.org>
#
# Usage: toolchain.sh DIRECTORY
#
# Gets the Arm GNU toolchain the firmware is built with into DIRECTORY, unless it is there:
# bin/arm-none-eabi-gcc, at one release and from one tarball, x86-64 Linux's.

set -euo pipefail

release=14.3.rel1
sha256=8f6903f8ceb084d9227b9ef991490413014d991874a1e34074443c2a72b14dbd

to=${1:?usage: toolchain.sh DIRECTORY}
if [[ ! -x $to/bin/arm-none-eabi-gcc ]]; then
	name=arm-gnu-toolchain-$release-x86_64-arm-none-eabi
	work=$(mktemp -d)
	trap 'rm -rf "$work"' EXIT
	curl -fsSL --retry 8 --retry-all-errors --retry-delay 2 -C - -o "$work/$name.tar.xz" \
		"https://developer.arm.com/-/media/Files/downloads/gnu/$release/binrel/$name.tar.xz"
	echo "$sha256  $work/$name.tar.xz" | sha256sum --check --quiet
	mkdir -p "$to"
	tar -xf "$work/$name.tar.xz" -C "$to" --strip-components=1
fi
"$to/bin/arm-none-eabi-gcc" --version | head -1
