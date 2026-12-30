#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-only
# Copyright (c) 2026 Troy Mitchell <me@troy-y.org>
#
# Keep private renderer dependencies inside the documented integration units.

from pathlib import Path
import re


ROOT = Path(__file__).resolve().parents[2]
OWNERS = {
    "gui/compositor/mosaic.c": {"lv_area_private.h", "lv_draw_private.h"},
    "gui/compositor/scene.c": {"lv_area_private.h"},
    "gui/compositor/snapshot.c": {"lv_area_private.h", "lv_draw_private.h"},
    "gui/compositor/surface.c": {
        "lv_obj_draw_private.h", "lv_refr_private.h",
        "lv_display_private.h", "lv_draw_private.h",
    },
    "gui/text/text.c": {"lv_text_private.h"},
    "screen/draw/adapter.c": {"lv_area_private.h", "lv_draw_private.h"},
}
INCLUDE = re.compile(r'^\s*#\s*include\s*[<"]([^">]+)[>"]')
MEMBER = re.compile(r"(?:\.|->)\s*(?:_clip_area|layer_head)\b")
TARGETS = ("apps", "gui", "screen", "wm", "main", "jbm", "ports", "drivers", "cmake")


def violations():
    for directory in TARGETS:
        for path in sorted((ROOT / directory).rglob("*.[ch]")):
            name = path.relative_to(ROOT).as_posix()
            for index, line in enumerate(path.read_text().splitlines(), 1):
                match = INCLUDE.match(line)
                if match:
                    header = Path(match[1]).name
                    if header.startswith("lv") and header.endswith(".c"):
                        yield name, index, "including upstream implementation " + header
                    if (header.startswith("lv") and header.endswith("_private.h")
                            and header not in OWNERS.get(name, set())):
                        yield name, index, "private renderer dependency " + header
                if MEMBER.search(line) and name not in OWNERS:
                    yield name, index, "renderer field used outside an integration unit"


if __name__ == "__main__":
    errors = list(violations())
    for filename, number, message in errors:
        print(f"{filename}:{number}: {message}")
    raise SystemExit(bool(errors))
