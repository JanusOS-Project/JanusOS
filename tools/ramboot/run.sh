#!/bin/sh
# SPDX-License-Identifier: GPL-3.0-only
# Copyright (c) 2026 Troy Mitchell <me@troy-y.org>
#
# usage: [UNTIL=text] [WHEN=text SAY=line] [STAGE1=file] run.sh [--write] <image.bin> [seconds]
# Loads an image into the watch's PSRAM and starts it, on the machine its debug UART is wired to,
# in a directory with this, send.py and stage1.bin (stage1/'s build), sftool 0.2.5 as $SFTOOL
# (sftool on the PATH by default), the UART as $PORT (/dev/ttyUSB0). Nothing writes the NAND here:
# sftool's stub is our stage1, which has no NAND driver and never takes sftool's commands; the read
# sftool is asked for only gets it to load the stub.
# While Janus (stage1, JBM) runs, just run it: sftool takes the SoC over by itself.
# While the watch's own firmware runs, sftool cannot: power the watch on and run this right after,
# within its boot ROM's 2 s window (started first, sftool's probing of the UART keeps the watch
# from starting cleanly). stage1 goes into the SRAM, then send.py sends the image to the PSRAM
# and stays on the port as a terminal (^C to leave), for seconds if given, until a line with
# $UNTIL if set. If the window was missed, it says so. $STAGE1 is another first stage's build,
# stage1.bin by default: stage1/'s with vendor.overlay leaves the clocks as the boot
# loader leaves them.
# A program that writes the NAND (tests/nand_hw, tools/nandput) asks first whether to
# (tools/common/ask_write.c): it is answered "write" with --write, "end" without, unless WHEN and
# SAY are given.
write=
if [ "$1" = --write ]; then
	write=1
	shift
fi
if [ -z "$WHEN" ]; then
	WHEN='write? send "write" to write'
	SAY=${write:+write}
	SAY=${SAY:-end}
fi
# A first stage given relative to where this was run from
port=${PORT:-/dev/ttyUSB0}
stage1=$(realpath "${STAGE1:-$(dirname "$0")/stage1.bin}")
cd "$(dirname "$0")"
while :; do
	echo "run: loading the first stage..."
	"${SFTOOL:-sftool}" -c SF32LB52 -m nand -p "$port" --connect-attempts 0 \
		--after no_reset --stub "$stage1" \
		read_flash /tmp/x.bin@0x62000000:0x800 > /tmp/run-sftool.log 2>&1
	# Loaded only if stage1 itself says so: sftool's own messages do not tell
	if python3 -c '
import serial, sys, time
p = serial.Serial(sys.argv[1], 1000000, timeout=0.1, exclusive=True)
end = time.monotonic() + 3
buf = b""
while time.monotonic() < end:
    buf += p.read(256)
    if b"stage1: ready" in buf:
        sys.exit(0)
sys.exit(1)
' "$port"; then
		break
	fi
	echo "run: missed it, the vendor's firmware is running: power the watch off and on, then run this again"
	exit 1
done
echo "run: first stage loaded; do not touch the power now"
python3 send.py -p "$port" --seconds "${2:-0}" ${UNTIL:+--until "$UNTIL"} \
	${WHEN:+--when "$WHEN"} ${SAY:+--say "$SAY"} "$1"
