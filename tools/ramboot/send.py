#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-only
# Copyright (c) 2026 Troy Mitchell <me@troy-y.org>
"""Send a Zephyr image linked at the HK10's PSRAM to tools/ramboot/stage1 over the debug UART.

The first stage must be running, started by sftool as its stub; this writes the header and the
image in the stage's protocol (stage1/src/main.c), and once the stage says GO stays on the port
as a terminal, printing what the image logs, until ^C, --seconds run out, or the image logs a
line with --until's text, which lets the next run.sh catch the boot ROM as the watch restarts.
With --say TEXT, the line TEXT is written to the image once it logs a line with --when's text, as
a test that waits for a command is told what to do.

  send.py [-p /dev/ttyUSB0] [--seconds N] [--until TEXT] [--when TEXT --say TEXT]
          build/<app>/zephyr/zephyr.bin
"""

import argparse
import binascii
import struct
import sys
import time

import serial

MAGIC = b"JRB1"
CHUNK = 4096
ACK = 0x06
NAK = 0x15


def read_line(port, deadline):
    """A line from the stage, its bytes before \\n; None when the deadline passes first."""
    buf = bytearray()
    while time.monotonic() < deadline:
        c = port.read(1)
        if not c:
            continue
        if c == b"\n":
            return buf.decode(errors="replace").rstrip("\r")
        buf += c
    return None


def wait_for(port, prefixes, timeout):
    """Print the stage's lines until one starts with one of @prefixes; that line, or None."""
    deadline = time.monotonic() + timeout
    while True:
        line = read_line(port, deadline)
        if line is None:
            return None
        print(line)
        if line.startswith(prefixes):
            return line


def main():
    ap = argparse.ArgumentParser(description=__doc__.splitlines()[0])
    ap.add_argument("-p", "--port", default="/dev/ttyUSB0")
    ap.add_argument("-b", "--baud", type=int, default=1000000)
    ap.add_argument("--seconds", type=float, default=0,
                    help="how long to stay as a terminal after GO, 0 for until ^C")
    ap.add_argument("--until", help="leave the port as soon as a line has this text")
    ap.add_argument("--when", help="once a line has this text, write --say's line")
    ap.add_argument("--say", help="the line to write, without its end")
    ap.add_argument("image")
    args = ap.parse_args()

    with open(args.image, "rb") as f:
        image = f.read()
    crc = binascii.crc32(image) & 0xffffffff

    # Alone on the port: another reader there, a terminal or an earlier send.py, takes the
    # stage's answers and the transfer stops with no answer to a chunk
    try:
        port = serial.Serial(args.port, args.baud, timeout=0.05, exclusive=True)
    except serial.SerialException as e:
        sys.exit(f"send: {args.port}: {e}; is a terminal or another send.py on it?")
    port.reset_input_buffer()
    if wait_for(port, ("stage1: ready",), 5) is None:
        sys.exit("send: no \"stage1: ready\" from the first stage: is it running?")

    port.write(MAGIC + struct.pack("<III", 0, len(image), crc))
    line = wait_for(port, ("OK", "ERR"), 10)
    if line is None or not line.startswith("OK"):
        sys.exit("send: the first stage did not set the PSRAM up")

    start = time.monotonic()
    for off in range(0, len(image), CHUNK):
        port.write(image[off:off + CHUNK])
        deadline = time.monotonic() + 2
        while True:
            c = port.read(1)
            if c and c[0] in (ACK, NAK):
                break
            if c:
                sys.stdout.write(c.decode(errors="replace"))
            if time.monotonic() > deadline:
                sys.exit(f"send: no answer to the chunk at {off:#x}")
        if c[0] == NAK:
            sys.exit(f"send: the chunk at {off:#x} was cut short")
    print(f"send: {len(image)} B in {time.monotonic() - start:.1f} s, crc {crc:08x}")

    line = wait_for(port, ("GO", "ERR"), 10)
    if line is None or not line.startswith("GO"):
        sys.exit("send: the image did not start")

    end = time.monotonic() + args.seconds if args.seconds else None
    until = args.until.encode() if args.until else None
    when = args.when.encode() if args.when and args.say else None
    line = b""
    try:
        while end is None or time.monotonic() < end:
            data = port.read(256)
            if not data:
                continue
            sys.stdout.write(data.decode(errors="replace"))
            sys.stdout.flush()
            line += data
            if when is not None and when in line:
                port.write(args.say.encode() + b"\n")
                when = None
            if until is not None and until in line:
                return
            line = line[line.rfind(b"\n") + 1:]
    except KeyboardInterrupt:
        pass


if __name__ == "__main__":
    main()
