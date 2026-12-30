#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-only
# Copyright (c) 2026 Troy Mitchell <me@troy-y.org>
#
# Verify that the volatile /user seed manifest matches the ordinary /sys littlefs image,
# excluding only exact fonts/<id>/ directories listed in JANUS_RAM_IMAGE_SKIP_FONTS and their
# script.* assignments in fonts/stack.txt, and checking the fonts/<id>/ directories listed in
# JANUS_RAM_IMAGE_SUBSET_FONTS on their own: the same files as on /sys, each font cut down
# (tools/gen_font_subset.py) but still mapping, with the original glyph metrics, every code point
# its original maps that the system's text can show, and the head, hhea and OS/2 tables and the
# family's description of the original but for what describes the glyph set. What the text can
# show is computed here from the image, not taken from the generator: every character of the
# non-comment lines of each .txt, of the attributes and text of each .xml outside fonts/ and of
# the items of each Repeat's source those pages name, whatever its file name, control and format
# characters aside, the printable ASCII and DRAWN. The generator's fixed set besides is not
# required here.

import argparse
import os
import re
import struct
import sys
import unicodedata
import xml.parsers.expat as expat

import littlefs

sys.path.insert(0, os.path.join(os.path.dirname(os.path.abspath(__file__)), "..", "..", "tools"))

import gen_font_family as gen  # noqa: E402

FAMILY_ID = re.compile(r"^[a-z0-9][a-z0-9-]*$")
STACK_LINE = re.compile(rb"[^\n]*\n|[^\n]+")
STACK_SCRIPT = re.compile(
    rb"^[ \t\r]*script\.([A-Za-z0-9]+)[ \t\r]*=[ \t\r]*([a-z0-9-]+)[ \t\r]*$"
)


# Drawn by the text path whatever the text: the box of an emoji without a face, the ellipsis and
# the dash, which is also the value of a fact that cannot be read. Kept here as well as in
# tools/gen_font_subset.py on purpose: this check does not take the generator's word for what a
# cut must cover.
DRAWN = (0x25A1, 0x2026, 0x2014)
# Characters no font draws: controls, format characters (default ignorable), surrogates,
# private use, line and paragraph separators, and the variation selectors
NOT_DRAWN = ("Cc", "Cf", "Cs", "Co", "Zl", "Zp")
SELECTORS = ((0xFE00, 0xFE0F), (0xE0100, 0xE01EF))
# The bytes of each table that describe the glyph set, not the metrics: head
# checkSumAdjustment and indexToLocFormat, hhea numberOfHMetrics, OS/2 usFirstCharIndex and
# usLastCharIndex. A cut may change these and nothing else of the three.
GLYPH_SET_FIELDS = {"head": ((8, 12), (50, 52)), "hhea": ((34, 36),), "OS/2": ((64, 68),)}


class ReadOnlyContext(littlefs.UserContext):
    """In-memory littlefs backing that rejects writes and erases."""

    def prog(self, cfg, block, off, data):
        raise RuntimeError("unexpected write to sys.img while reading")

    def erase(self, cfg, block):
        raise RuntimeError("unexpected erase of sys.img while reading")


def parse_fonts(raw_values, what):
    ids = set()
    for raw in raw_values:
        for item in raw.split(";"):
            if not item:
                continue
            if not FAMILY_ID.match(item) or len(item) > 31:
                raise ValueError(f"invalid {what} font family id: {item!r}")
            ids.add(item)
    return ids


def read_sys_image(path, args):
    with open(path, "rb") as fp:
        image = fp.read()
    if args.size <= 0 or args.block <= 0 or args.size % args.block:
        raise ValueError(f"invalid littlefs geometry: size={args.size} block={args.block}")
    if len(image) != args.size:
        raise ValueError(f"{path}: size {len(image)} does not match expected {args.size}")

    fs = littlefs.LittleFS(
        context=ReadOnlyContext(buffer=bytearray(image)),
        mount=False,
        block_size=args.block,
        block_count=args.size // args.block,
        read_size=args.read,
        prog_size=args.prog,
        cache_size=args.cache,
        lookahead_size=args.lookahead,
        block_cycles=args.block_cycles,
    )
    fs.mount()
    files = {}
    try:
        for root, dirs, names in fs.walk("/"):
            dirs.sort()
            prefix = root.rstrip("/")
            for name in sorted(names):
                full = f"{prefix}/{name}"
                rel = full.lstrip("/")
                if rel in files:
                    raise ValueError(f"{path}: duplicate path {rel}")
                with fs.open(full, "rb") as fp:
                    files[rel] = fp.read()
    finally:
        fs.unmount()
    if not files:
        raise ValueError(f"{path}: littlefs image contains no files")
    return files


def expected_stack(data, skip):
    if not skip:
        return data
    skip_bytes = {font_id.encode("ascii") for font_id in skip}
    kept = []
    for line in STACK_LINE.findall(data):
        match = STACK_SCRIPT.match(line.rstrip(b"\r\n"))
        if match and match.group(2) in skip_bytes:
            continue
        kept.append(line)
    return b"".join(kept)


def expected_seed(sys_files, skip, subset):
    """(files the seed has as on /sys, files of the cut families as on /sys, families seen)"""
    expected = {}
    cut = {}
    seen = set()
    for rel, data in sorted(sys_files.items()):
        parts = rel.split("/")
        if len(parts) >= 3 and parts[0] == "fonts" and parts[1] in skip | subset:
            seen.add(parts[1])
            if parts[1] in subset:
                cut[rel] = data
            continue
        if rel == "fonts/stack.txt":
            expected[rel] = expected_stack(data, skip)
        else:
            expected[rel] = data
    return expected, cut, seen


def shown_code_points(sys_files):
    """{code point: rel of a file it is in}: what the system's text on the image can show."""
    shown = {}
    sources = set()

    def take(rel, text):
        for ch in text:
            cp = ord(ch)
            if unicodedata.category(ch) in NOT_DRAWN or any(a <= cp <= b for a, b in SELECTORS):
                continue
            shown.setdefault(cp, rel)

    for rel, data in sorted(sys_files.items()):
        if rel.startswith("fonts/"):
            continue
        if rel.endswith(".txt"):
            for line in data.decode("utf-8").splitlines():
                if line.strip() and not line.strip().startswith("#"):
                    take(rel, line)
        elif rel.endswith(".xml"):

            def start(tag, attrs, rel=rel):
                for value in attrs.values():
                    take(rel, value)
                if tag == "Repeat" and attrs.get("source", "").startswith("S:"):
                    sources.add(attrs["source"][2:].lstrip("/"))

            parser = expat.ParserCreate("UTF-8")
            parser.StartElementHandler = start
            parser.CharacterDataHandler = lambda text: take(rel, text)
            parser.Parse(data, True)
    # A Repeat's source is its header line, then an item a line (docs/architecture/ui-format.md,
    # "Repeated rows"), whose values its template's attributes take; one not on the image is
    # the packaging's to reject (tools/mksys.py)
    for rel in sorted(sources):
        if rel in sys_files:
            for line in sys_files[rel].decode("utf-8").splitlines()[1:]:
                take(rel, line)
    for cp in range(0x20, 0x7F):
        shown.setdefault(cp, "U+0020 to U+007E")
    for cp in DRAWN:
        shown.setdefault(cp, "drawn by the text path")
    return shown


def glyph_map(data):
    """{code point: glyph} of the cmap subtable stb_truetype reads (tools/gen_font_family.py)."""
    tables = gen.table_directory(data)
    sub = gen.cmap_subtable(data, tables["cmap"][0])
    if sub is None:
        raise ValueError("no Unicode cmap where stb_truetype looks")
    out = {}
    fmt = gen._u16(data, sub)
    if fmt == 4:
        seg = gen._u16(data, sub + 6) // 2
        ends, starts = sub + 14, sub + 16 + 2 * seg
        deltas, offsets = starts + 2 * seg, starts + 4 * seg
        for i in range(seg):
            first, last = gen._u16(data, starts + 2 * i), gen._u16(data, ends + 2 * i)
            delta, ro = gen._s16(data, deltas + 2 * i), gen._u16(data, offsets + 2 * i)
            for cp in range(first, last + 1):
                if ro == 0:
                    glyph = (cp + delta) & 0xFFFF
                else:
                    glyph = gen._u16(data, offsets + 2 * i + ro + 2 * (cp - first))
                if glyph:
                    out[cp] = glyph
    elif fmt == 12:
        for g in range(gen._u32(data, sub + 12)):
            rec = sub + 16 + 12 * g
            first, last, start = (gen._u32(data, rec + k) for k in (0, 4, 8))
            for cp in range(first, last + 1):
                if start + cp - first:
                    out[cp] = start + cp - first
    else:
        raise ValueError(f"cmap format {fmt}, not 4 or 12")
    return out


def table(data, tag):
    offset, length = gen.table_directory(data)[tag]
    return data[offset:offset + length]


def horizontal(data, glyph):
    """(advance width, left side bearing) of a glyph from hhea and hmtx."""
    count = gen._u16(table(data, "hhea"), 34)
    hmtx = table(data, "hmtx")
    if glyph < count:
        return gen._u16(hmtx, 4 * glyph), gen._s16(hmtx, 4 * glyph + 2)
    return gen._u16(hmtx, 4 * (count - 1)), gen._s16(hmtx, 4 * count + 2 * (glyph - count))


def masked(data, fields):
    out = bytearray(data)
    for start, end in fields:
        out[start:end] = bytes(end - start)
    return bytes(out)


def check_cut_font(rel, whole, cut, shown):
    """(errors, code points required) of the cut font cut of the font whole."""
    errors = []
    try:
        whole_map, cut_map = glyph_map(whole), glyph_map(cut)
        for tag, fields in GLYPH_SET_FIELDS.items():
            a, b = table(whole, tag), table(cut, tag)
            if len(a) != len(b) or masked(a, fields) != masked(b, fields):
                at = next((i for i, (x, y) in enumerate(zip(masked(a, fields), masked(b, fields)))
                           if x != y), min(len(a), len(b)))
                errors.append(f"{rel}: its {tag.strip()} table differs from the original's at "
                              f"byte {at}")
        need = sorted(cp for cp in shown if cp in whole_map)
        lost = [cp for cp in need if cp not in cut_map]
        for cp in lost[:8]:
            errors.append(f"{rel}: lacks U+{cp:04X}, which the original maps and "
                          f"{shown[cp]} can show")
        if len(lost) > 8:
            errors.append(f"{rel}: lacks {len(lost) - 8} more code points the text can show")
        for cp in sorted(cut_map.keys() - whole_map.keys()):
            errors.append(f"{rel}: maps U+{cp:04X}, which the original does not")
        for cp in sorted(cut_map.keys() & whole_map.keys()):
            if horizontal(cut, cut_map[cp]) != horizontal(whole, whole_map[cp]):
                errors.append(f"{rel}: the advance and side bearing of U+{cp:04X} are "
                              f"{horizontal(cut, cut_map[cp])}, not the original's "
                              f"{horizontal(whole, whole_map[cp])}")
                break
        if not gen.stage_font_layout(cut):
            errors.append(f"{rel}: not streamable: its index does not precede glyf")
    except (KeyError, ValueError, IndexError, struct.error) as exc:
        errors.append(f"{rel}: cannot read it: {exc}")
        return errors, 0
    return errors, len(need)


def description(data):
    """{key: value} of a family.txt, comments aside."""
    out = {}
    for line in data.decode("utf-8").splitlines():
        if line.strip() and not line.startswith("#"):
            key, _, value = line.partition("=")
            out[key.strip()] = value.strip()
    return out


def check_cut_family(rel, whole, cut):
    """The cut family's family.txt: the original's but for the scripts, which a cut covers too
    little of to count, and which the catalog reads only to tell an icon family."""
    a, b = description(whole), description(cut)
    errors = []
    for key in sorted(a.keys() | b.keys()):
        if key.endswith(".scripts") and key in a and key in b:
            if not set(b[key].split()) <= set(a[key].split()):
                errors.append(f"{rel}: {key} is {b[key]!r}, not among {a[key]!r}")
        elif a.get(key) != b.get(key):
            errors.append(f"{rel}: {key} is {b.get(key)!r}, not the original's {a.get(key)!r}")
    return errors


def valid_rel_path(rel):
    if not rel or rel.startswith("/") or rel.endswith("/") or "//" in rel:
        return False
    return all(part not in ("", ".", "..") for part in rel.split("/"))


def read_manifest(path):
    entries = {}
    errors = []
    with open(path, encoding="utf-8") as fp:
        for line_no, raw in enumerate(fp, 1):
            line = raw.rstrip("\r\n")
            rel, sep, payload = line.partition("|")
            if not sep or not payload or "|" in payload or not valid_rel_path(rel):
                errors.append(f"{path}:{line_no}: malformed manifest entry: {line!r}")
                continue
            if rel in entries:
                errors.append(f"{path}:{line_no}: duplicate seed path: {rel}")
                continue
            entries[rel] = payload
    if not entries and not errors:
        errors.append(f"{path}: manifest is empty")
    return entries, errors


def verify(args):
    skip = parse_fonts(args.skip_fonts, "skipped")
    subset = parse_fonts(args.subset_fonts, "cut")
    sys_files = read_sys_image(args.sys_img, args)
    expected, cut, seen = expected_seed(sys_files, skip, subset)
    manifest, errors = read_manifest(args.manifest)

    for font_id in sorted(skip & subset):
        errors.append(f"font family both skipped and cut: {font_id}")
    for font_id in sorted((skip | subset) - seen):
        errors.append(f"skipped or cut font family not found in {args.sys_img}: fonts/{font_id}/")
    for rel in sorted((expected.keys() | cut.keys()) - manifest.keys()):
        errors.append(f"missing seed file: {rel}")
    for rel in sorted(manifest.keys() - expected.keys() - cut.keys()):
        errors.append(f"unexpected seed file: {rel}")

    total_bytes = 0
    cut_bytes = 0
    cut_fonts = 0
    required = set()
    shown = shown_code_points(sys_files) if cut else {}
    for rel in sorted((expected.keys() | cut.keys()) & manifest.keys()):
        payload = manifest[rel]
        try:
            with open(payload, "rb") as fp:
                actual = fp.read()
        except OSError as exc:
            errors.append(f"cannot read seed payload for {rel} ({payload}): {exc}")
            continue
        if rel in cut and rel.endswith(".ttf"):
            found, need = check_cut_font(rel, cut[rel], actual, shown)
            errors += found
            required.add(need)
            cut_fonts += 1
            cut_bytes += len(actual)
            total_bytes += len(actual)
            continue
        if rel in cut and rel.endswith("/family.txt"):
            errors += check_cut_family(rel, cut[rel], actual)
            cut_bytes += len(actual)
            total_bytes += len(actual)
            continue
        want = expected[rel] if rel in expected else cut[rel]
        if actual != want:
            if len(actual) != len(want):
                errors.append(
                    f"seed payload mismatch for {rel}: expected {len(want)} bytes, "
                    f"got {len(actual)} bytes ({payload})"
                )
            else:
                offset = next(i for i, (a, b) in enumerate(zip(want, actual)) if a != b)
                errors.append(
                    f"seed payload mismatch for {rel}: {len(actual)} bytes differ "
                    f"at offset {offset} ({payload})"
                )
            continue
        total_bytes += len(actual)

    if errors:
        for err in errors:
            print(f"ram_image_seed: {err}", file=sys.stderr)
        return 1

    report = (f"ram_image_seed: {len(sys_files)} ordinary -> {len(expected) + len(cut)} seed, "
              f"{total_bytes} bytes")
    if cut:
        report += (f"; cut {' '.join(sorted(subset))}: {cut_fonts} fonts, {cut_bytes} bytes with "
                   f"the description, each mapping the "
                   f"{'/'.join(str(n) for n in sorted(required))} code points of its original "
                   f"the text can show")
    print(report)
    return 0


def parse_args(argv):
    parser = argparse.ArgumentParser(
        description="Compare the volatile /user seed manifest against ordinary sys.img"
    )
    parser.add_argument("--sys-img", required=True, help="path to ordinary built sys.img")
    parser.add_argument("--manifest", required=True, help="path to user_seed/manifest.txt")
    for name in ("size", "block", "read", "prog", "cache", "lookahead", "block-cycles"):
        parser.add_argument("--" + name, type=lambda v: int(v, 0), required=True)
    parser.add_argument(
        "--skip-fonts",
        action="append",
        default=[],
        help="semicolon-separated font family IDs from JANUS_RAM_IMAGE_SKIP_FONTS",
    )
    parser.add_argument(
        "--subset-fonts",
        action="append",
        default=[],
        help="semicolon-separated font family IDs from JANUS_RAM_IMAGE_SUBSET_FONTS",
    )
    return parser.parse_args(argv)


def main(argv=None):
    args = parse_args(argv)
    try:
        return verify(args)
    except (OSError, ValueError, RuntimeError, littlefs.LittleFSError, expat.ExpatError) as exc:
        print(f"ram_image_seed: {exc}", file=sys.stderr)
        return 1


if __name__ == "__main__":
    raise SystemExit(main())
