#!/usr/bin/env bash
# SPDX-License-Identifier: GPL-3.0-only
# Copyright (c) 2026 Troy Mitchell <me@troy-y.org>
#
# Usage: qemu.sh DIRECTORY
#
# Builds QEMU's Arm system emulator into DIRECTORY, unless it is there: bin/qemu-system-arm, at
# one version and from one tarball. Ubuntu 24.04's own, 8.2, will not do: the counter the mps2
# board takes the machine's time from runs at twice its rate there (the CTest qemu_clock_rate).
#
# Only what the tests start it with: the mps2 boards' target and the user network the board's
# Ethernet chip is plugged into (ports/mps2/bridge/bridge.c), without a display or sound. It takes
# a C compiler, Ninja, pkg-config, Python with venv, and GLib's, libslirp's and zlib's headers.

set -euo pipefail

version=11.1.4
sha256=2ec793f6eb71425797906837e05f7539df2ba580810d5bcfcbb06f2dc9b07458

to=${1:?usage: qemu.sh DIRECTORY}
if [[ -x $to/bin/qemu-system-arm ]]; then
	"$to/bin/qemu-system-arm" --version | head -1
	exit
fi
work=$(mktemp -d)
trap 'rm -rf "$work"' EXIT
curl -fsSL --retry 8 --retry-all-errors --retry-delay 2 -C - -o "$work/qemu.tar.xz" \
	"https://download.qemu.org/qemu-$version.tar.xz"
echo "$sha256  $work/qemu.tar.xz" | sha256sum --check --quiet
tar -xf "$work/qemu.tar.xz" -C "$work"
mkdir "$work/build"
cd "$work/build"
"../qemu-$version/configure" --prefix="$to" --target-list=arm-softmmu --without-default-features \
	--enable-tcg --enable-slirp --enable-fdt=internal --disable-werror --disable-debug-info
nice make -j"${JOBS:-$(nproc)}"
# The program alone: the boards the tests use load none of the files that come with it
install -D -s qemu-system-arm "$to/bin/qemu-system-arm"
"$to/bin/qemu-system-arm" --version | head -1
