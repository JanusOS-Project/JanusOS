#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-only
# Copyright (c) 2026 Troy Mitchell <me@troy-y.org>
#
# Usage: mksys.py --out sys.img --size BYTES --block BYTES --read BYTES --prog BYTES
#                 --cache BYTES --lookahead BYTES --block-cycles N PATH=SOURCE...
#
# Makes the littlefs image of the /sys partition: each SOURCE file at PATH inside it, the
# directories made on the way, and every block nothing uses left erased (0xff). The parameters
# are the devicetree's, which cmake/janus_sys.cmake reads, so that the firmware mounts what this
# makes. The image is only rewritten when it changed. Putting it into a simulator's flash is
# ports/host/sysflash.c's. With --check-pages, each page must be a Janus Page of the supported
# version, and the source each of its Repeats names a file of the image the page reader takes
# (repeat_source.py).
#
# littlefs-python is pinned in tools/setup.sh to a release built on the same littlefs, and so
# the same on-disk version, as the one Zephyr's manifest pins (v2.11, disk version 2.1).

import argparse
import os
import sys
import xml.parsers.expat as expat

import littlefs

from repeat_source import SourceError, read as read_source


def check_page(data):
    """Reject obsolete or malformed page envelopes before packaging, and return the
    (line, source) of each Repeat, for check_sources().

    The firmware owns the widget grammar. This check only enforces the
    transport limits and the independent version of the source format.
    """
    if len(data) > 65536 or b"\0" in data:
        raise ValueError("invalid page size or NUL")
    first = True
    sources = []

    def start(tag, attrs):
        nonlocal first
        if first and (tag != "Page" or attrs.get("version") != "2"):
            raise ValueError("expected Janus Page version 2")
        first = False
        if tag == "Repeat":
            sources.append((parser.CurrentLineNumber, attrs.get("source", "")))

    def unsupported(*_):
        raise ValueError("unsupported XML declaration or instruction")

    def declaration(version, encoding, _):
        if version != "1.0" or (encoding and encoding.lower() != "utf-8"):
            unsupported()

    parser = expat.ParserCreate("UTF-8")
    parser.StartElementHandler = start
    parser.StartDoctypeDeclHandler = unsupported
    parser.ProcessingInstructionHandler = unsupported
    parser.XmlDeclHandler = declaration
    try:
        parser.Parse(data, True)
    except expat.ExpatError as exc:
        raise ValueError(str(exc)) from exc
    return sources


def check_sources(pages, files):
    """Reject a page whose Repeat names a source the image does not have, or one the page
    reader rejects, as it would fail to load. pages is (path, [(line, source)]) of each page,
    files maps each path of the image to its file."""
    for page, sources in pages:
        for line, source in sources:
            path = source[2:] if source.startswith("S:") else None
            if path not in files:
                raise ValueError(f"{page}:{line}: the Repeat's source \"{source}\" is not in "
                                 "the image")
            with open(files[path], "rb") as f:
                data = f.read()
            try:
                read_source(data)
            except SourceError as exc:
                raise ValueError(f"{path}:{exc.line}: the source of {page}:{line}: "
                                 f"{exc.message}") from exc


def build(args, files):
    fs = littlefs.LittleFS(
        block_size=args.block,
        block_count=args.size // args.block,
        read_size=args.read,
        prog_size=args.prog,
        cache_size=args.cache,
        lookahead_size=args.lookahead,
        block_cycles=args.block_cycles,
    )
    for path, source in sorted(files):
        parent = os.path.dirname(path)
        if parent:
            fs.makedirs(parent, exist_ok=True)
        with open(source, "rb") as src, fs.open(path, "wb") as dst:
            dst.write(src.read())
    fs.unmount()
    return bytes(fs.context.buffer)


def write_if_changed(path, data):
    try:
        with open(path, "rb") as f:
            if f.read() == data:
                return
    except FileNotFoundError:
        pass
    tmp = path + ".tmp"
    with open(tmp, "wb") as f:
        f.write(data)
    os.replace(tmp, path)


def main():
    p = argparse.ArgumentParser(description="Make the littlefs image of /sys")
    p.add_argument("--out", required=True)
    p.add_argument("--check-pages", action="store_true",
                   help="check that each packaged page is a Janus Page of the supported version")
    for name in ("size", "block", "read", "prog", "cache", "lookahead", "block-cycles"):
        p.add_argument("--" + name, type=lambda v: int(v, 0), required=True)
    p.add_argument("files", nargs="*", metavar="PATH=SOURCE")
    args = p.parse_args()

    if args.size % args.block:
        sys.exit(f"mksys: the size {args.size} is not a whole number of {args.block} B blocks")
    files, pages = [], []
    for spec in args.files:
        path, sep, source = spec.partition("=")
        if not sep or not path or path.startswith("/"):
            sys.exit(f"mksys: '{spec}' is not PATH=SOURCE, with PATH inside /sys")
        if args.check_pages and path.endswith(".xml"):
            try:
                with open(source, "rb") as f:
                    pages.append((path, check_page(f.read(65537))))
            except (OSError, ValueError) as exc:
                sys.exit(f"mksys: {path}: {exc}")
        files.append((path, source))
    try:
        check_sources(pages, dict(files))
    except (OSError, ValueError) as exc:
        sys.exit(f"mksys: {exc}")

    image = build(args, files)
    write_if_changed(args.out, image)


if __name__ == "__main__":
    main()
