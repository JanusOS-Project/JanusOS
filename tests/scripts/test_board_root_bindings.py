#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-only
# Copyright (c) 2026 Troy Mitchell <me@troy-y.org>
#
# Controlled test for the board-root devicetree bindings (hk,hk10promax and janus,mps2-an521)
# using Zephyr's pinned devicetree Python library (edtlib / dtlib), plus verification of the
# generated devicetree and header in real board builds.
#
# Note on dts/AGENTS.md criteria: the devicetree root node has no default value for model
# (model is required with no default) and cannot be disabled (status = "disabled" does not
# apply to "/"), so defaults and disabled-instance cases do not apply here.

import os
from pathlib import Path
import sys
import tempfile
import unittest

ROOT = Path(__file__).resolve().parents[2]
sys.path.insert(0, str(ROOT / "third_party/zephyr/scripts/dts/python-devicetree/src"))

from devicetree import dtlib, edtlib  # noqa: E402

BINDING_DIRS = [
    str(ROOT / "dts/bindings"),
    str(ROOT / "third_party/zephyr/dts/bindings"),
]

ROOT_BINDINGS = (
    ("hk,hk10promax", "HK10 Pro Max"),
    ("janus,mps2-an521", "QEMU MPS2-AN521"),
)

REAL_BOARDS = (
    ("main", "mps2/an521/cpu0/janus", ["janus,mps2-an521", "arm,mps2"], "QEMU MPS2-AN521"),
    ("watch", "hk10promax/sf32lb525uc6", ["hk,hk10promax"], "HK10 Pro Max"),
    ("plus", "hk10promax/sf32lb525uc6/plus", ["hk,hk10promax"], "HK10 Pro Max+"),
    ("ultra3", "hk10promax/sf32lb525uc6/ultra3", ["hk,hk10promax"], "HK10 ULTRA3"),
)


class BoardRootBindings(unittest.TestCase):
    """Fixture checks for dts/bindings/board/{hk,hk10promax,janus,mps2-an521}.yaml."""

    def setUp(self):
        self.dir = tempfile.TemporaryDirectory(prefix="dts-root-binding-")

    def tearDown(self):
        self.dir.cleanup()

    def _parse(self, body):
        dts = Path(self.dir.name) / "fixture.dts"
        dts.write_text(f"/dts-v1/;\n/ {{\n{body}\n}};\n", encoding="utf-8")
        return edtlib.EDT(str(dts), BINDING_DIRS)

    def test_valid_model(self):
        for compat, model in ROOT_BINDINGS:
            with self.subTest(compat=compat):
                edt = self._parse(f'\tcompatible = "{compat}";\n\tmodel = "{model}";')
                root = edt.get_node("/")
                self.assertEqual(root.matching_compat, compat)
                self.assertEqual(root.props["model"].val, model)

    def test_missing_model_rejected(self):
        for compat, _ in ROOT_BINDINGS:
            with self.subTest(compat=compat):
                with self.assertRaisesRegex(edtlib.EDTError, "required"):
                    self._parse(f'\tcompatible = "{compat}";')

    def test_non_string_model_rejected(self):
        for compat, _ in ROOT_BINDINGS:
            with self.subTest(compat=compat):
                with self.assertRaises((edtlib.EDTError, dtlib.DTError)):
                    self._parse(f'\tcompatible = "{compat}";\n\tmodel = <42>;')


class RealBoardBuilds(unittest.TestCase):
    """Verify generated devicetree and header in named board build directories."""

    def test_board_generated_root(self):
        for key, board, expected_compats, expected_model in REAL_BOARDS:
            with self.subTest(board=board):
                var = f"JANUS_BOARD_BUILD_{key.upper()}"
                env_dir = os.environ.get(var)
                if not env_dir:
                    self.skipTest(f"{var} not set")

                build_dir = Path(env_dir)
                dts_path = build_dir / "zephyr/zephyr.dts"
                hdr_path = build_dir / "zephyr/include/generated/zephyr/devicetree_generated.h"
                self.assertTrue(dts_path.is_file(), f"missing {dts_path}")
                self.assertTrue(hdr_path.is_file(), f"missing {hdr_path}")

                dt = dtlib.DT(str(dts_path))
                root = dt.get_node("/")
                self.assertEqual(root.props["compatible"].to_strings(), expected_compats)
                self.assertEqual(root.props["model"].to_string(), expected_model)

                header = hdr_path.read_text(encoding="utf-8")
                self.assertIn(f'#define DT_N_P_model "{expected_model}"', header)


if __name__ == "__main__":
    unittest.main()
