#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-only
# Copyright (c) 2026 Troy Mitchell <me@troy-y.org>
"""
A NAND range over Bluetooth, as the page's backup takes it (src/backup.js, dfu/backup.c),
from a machine with BlueZ: for testing the watch's side without a browser. Needs bleak.

  dump.py [--name 'Janus dump'] [--adapter hci0] OFFSET SIZE OUT

OFFSET and SIZE are bytes from the chip's start (0x prefix taken), rounded out to pages; OUT
gets the data bytes of the pages, flat, and OUT.pages a line a page: number, flags, bits
corrected. Every page's CRC-32 is checked.

It has no session (docs/architecture/link-session.md): a program that takes only a client its user
has allowed refuses it, which it says. The page's backup reads such a watch.
"""
import argparse
import asyncio
import struct
import sys
import time
import zlib

from bleak import BleakClient, BleakScanner

SERVICE = "00000000-0000-0000-6473-5f696c666973"
DATA = "00000000-0000-0200-6473-5f696c666973"
CATE = 1
INFO, INFO_RSP, READ, PAGE, DONE, END, END_RSP = 0x80, 0x81, 0x82, 0x83, 0x84, 0x86, 0x87
NOT_TRUSTED = 0x80


def message(mid, body=b""):
    return struct.pack("<HH", mid, len(body)) + body


def fragments(m, mtu):
    if len(m) + 4 <= mtu:
        return [bytes([CATE, 0]) + struct.pack("<H", len(m)) + m]
    out = [bytes([CATE, 1]) + struct.pack("<H", len(m)) + m[: mtu - 4]]
    off = mtu - 4
    while off < len(m):
        n = min(len(m) - off, mtu - 2)
        out.append(bytes([CATE, 3 if off + n == len(m) else 2]) + m[off : off + n])
        off += n
    return out


class Link:
    """Messages in and out over the characteristic, put back together from fragments"""

    def __init__(self, client, mtu):
        self.c, self.mtu = client, mtu
        self.q = asyncio.Queue()
        self.buf = None

    def on_notify(self, _, data):
        f = bytes(data)
        if len(f) < 2 or f[0] != CATE:
            return
        if f[1] == 0:
            self.q.put_nowait(f[4 : 4 + struct.unpack_from("<H", f, 2)[0]])
        elif f[1] == 1:
            self.want = struct.unpack_from("<H", f, 2)[0]
            self.buf = bytearray(f[4:])
        elif self.buf is not None:
            self.buf += f[2:]
            if f[1] == 3 or len(self.buf) >= self.want:
                self.q.put_nowait(bytes(self.buf[: self.want]))
                self.buf = None

    async def send(self, mid, body=b""):
        for f in fragments(message(mid, body), self.mtu):
            await self.c.write_gatt_char(DATA, f, response=False)

    async def next(self, timeout=10):
        m = await asyncio.wait_for(self.q.get(), timeout)
        return struct.unpack_from("<H", m)[0], m[4 : 4 + struct.unpack_from("<H", m, 2)[0]]


async def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--name", default="Janus dump")
    ap.add_argument("--adapter", default="hci0")
    ap.add_argument("--scan", type=float, default=20)
    ap.add_argument("offset", type=lambda s: int(s, 0))
    ap.add_argument("size", type=lambda s: int(s, 0))
    ap.add_argument("out")
    a = ap.parse_args()

    print(f"dump: scanning on {a.adapter} for {a.name!r}", flush=True)
    dev = await BleakScanner.find_device_by_name(a.name, timeout=a.scan, adapter=a.adapter)
    if dev is None:
        sys.exit("dump: not found")
    async with BleakClient(dev, adapter=a.adapter) as c:
        mtu = max(20, min(244, c.mtu_size - 3))
        print(f"dump: connected to {dev.address}, mtu {mtu}", flush=True)
        link = Link(c, mtu)
        await c.start_notify(DATA, link.on_notify)

        await link.send(INFO)
        mid, b = await link.next()
        if mid == INFO_RSP and b[:2] == struct.pack("<H", NOT_TRUSTED):
            sys.exit("dump: the watch takes only a client that its user has allowed, which this is not: "
                     "back it up with the page")
        code, ver, psz, ssz, ppb, blocks = struct.unpack_from("<HHIIII", b)
        if mid != INFO_RSP or code != 0:
            sys.exit(f"dump: backup refused: message {mid:#x}, code {code}")
        print(f"dump: NAND {blocks} blocks of {ppb} pages of {psz}+{ssz} bytes, id {b[21:21 + b[20]].hex()}")

        first = a.offset // psz
        end = min((a.offset + a.size + psz - 1) // psz, ppb * blocks)
        t0, at = time.monotonic(), first
        with open(a.out, "wb") as out, open(a.out + ".pages", "w") as pages:
            while at < end:
                count = min(ppb - at % ppb, end - at)
                await link.send(READ, struct.pack("<II", at, count))
                while True:
                    mid, b = await link.next()
                    if mid == PAGE:
                        idx, flags, corr, dlen, slen = struct.unpack_from("<IBBHH", b)
                        crc = struct.unpack_from("<I", b, 12)[0]
                        body = b[16 : 16 + dlen + slen]
                        if idx != at or len(body) != dlen + slen or zlib.crc32(body) != crc:
                            sys.exit(f"dump: page {idx} damaged (wanted {at})")
                        out.write(body[:dlen] if dlen == psz else b"\xff" * psz)
                        pages.write(f"{idx} {flags} {corr}\n")
                        at += 1
                        continue
                    if mid != DONE:
                        sys.exit(f"dump: answer {mid:#x} to a read")
                    code, nxt = struct.unpack_from("<H2xI", b)
                    if code != 0 or nxt != at:
                        sys.exit(f"dump: read failed, code {code}, next {nxt}, at {at}")
                    break
                s = time.monotonic() - t0
                print(f"dump: {at - first}/{end - first} pages, {(at - first) * psz / max(s, 1e-3) / 1024:.1f} KB/s", flush=True)
        await link.send(END, b"\x00\x00")
        await link.next()
        print(f"dump: {end - first} pages in {time.monotonic() - t0:.1f} s to {a.out}")


asyncio.run(main())
