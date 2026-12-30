#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-only
# Copyright (c) 2026 Troy Mitchell <me@troy-y.org>
#
# Draw one icon of an icon font as a square PNG: one colour on a transparent background, the
# font's em box filling the picture, so the icon sits where the font would put it at that size.
# Run by hand; the PNG is what gets committed. Needs Pillow.
#
#   tools/icon_png.py --font MaterialSymbolsRounded-janus.ttf --codepoint E334 --size 64 \
#                     --color ffffff --out assets/images/watch_icon.png
#
# The icon font and its code point table (icons.txt) are in assets/fonts/material-symbols/.

import argparse

from PIL import Image, ImageDraw, ImageFont


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--font", required=True, help="icon font (TrueType)")
    ap.add_argument("--codepoint", required=True, help="hex, e.g. E334")
    ap.add_argument("--size", type=int, required=True, help="width and height in pixels")
    ap.add_argument("--color", required=True, help="RRGGBB, e.g. ffffff")
    ap.add_argument("--out", required=True)
    args = ap.parse_args()

    font = ImageFont.truetype(args.font, args.size)
    ch = chr(int(args.codepoint, 16))
    # A code point the font lacks draws the .notdef box without complaint; U+FFFF is a
    # noncharacter, so no font has it and it shows what .notdef looks like
    mask = font.getmask(ch)
    if mask.getbbox() is None or bytes(mask) == bytes(font.getmask("\uffff")):
        raise SystemExit(f"U+{args.codepoint.upper()} is not in {args.font}")

    rgb = tuple(bytes.fromhex(args.color))
    img = Image.new("RGBA", (args.size, args.size), rgb + (0,))
    # Material Symbols draw each icon in the em square standing on the baseline, so the baseline
    # goes on the bottom edge and one em is the whole picture
    ImageDraw.Draw(img).text((0, args.size), ch, font=font, fill=rgb + (255,), anchor="ls")
    img.save(args.out, optimize=True)


if __name__ == "__main__":
    main()
