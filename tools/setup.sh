#!/usr/bin/env bash
# SPDX-License-Identifier: GPL-3.0-only
# Copyright (c) 2026 Troy Mitchell <me@troy-y.org>
#
# Usage: tools/setup.sh
#
# Gets a fresh clone ready to build, and can be run again at any time:
#   - .venv: a Python environment with west and the packages Zephyr builds and tests with;
#   - the west workspace, rooted at this repository, with every repository listed in
#     manifest/west.yml checked out under third_party/ at its pinned version, LVGL included,
#     the blobs of the modules that have them (hal_sifli's Bluetooth controller), and the
#     patches of zephyr/patches.yml on top.
#
# WEST_UPDATE_OPTIONS are west update's, for a workspace that is not kept: "--narrow -o=--depth=1"
# leaves out the repositories' history, most of what there is to fetch.
#
# Install the Arm GNU toolchain and a host C compiler separately: the QEMU bridge, the /sys
# image's page check (tools/repeat_source.py) and the fonts check build with the latter.

set -euo pipefail

cd "$(dirname "$0")/.."

# Report clean modules after checking the entire series. A new dependency
# may be clean while existing modules already carry their patches. Verify
# patched modules by replaying their ordered series in a scratch index.
patches_state() {
	python3 - <<'EOF'
import os, subprocess, tempfile, yaml

top = os.getcwd()
mods = {}
for p in yaml.safe_load(open('zephyr/patches.yml'))['patches']:
    mods.setdefault(p['module'], []).append(os.path.join(top, 'zephyr/patches', p['path']))
clean = []
for mod, patches in mods.items():
    git = ['git', '-C', mod]
    if not subprocess.run(git + ['status', '--porcelain', '--untracked-files=no'],
                          capture_output=True, text=True, check=True).stdout:
        clean.append(mod)
        continue
    with tempfile.TemporaryDirectory() as d:
        env = dict(os.environ, GIT_INDEX_FILE=os.path.join(d, 'index'))
        ok = subprocess.run(git + ['read-tree', 'HEAD'], env=env).returncode == 0
        for p in patches:
            ok = ok and subprocess.run(git + ['apply', '--cached', p], env=env,
                                       capture_output=True).returncode == 0
        subprocess.run(git + ['update-index', '-q', '--refresh'], env=env, capture_output=True)
        ok = ok and subprocess.run(git + ['diff', '--quiet'], env=env).returncode == 0
    if not ok:
        raise SystemExit(f"{mod} differs from the pinned tree and patch series. See zephyr/AGENTS.md")
print('\n'.join(clean))
EOF
}

[[ -d .venv ]] || python3 -m venv .venv
. .venv/bin/activate
pip install -q --disable-pip-version-check --upgrade west

[[ -d .west ]] || west init -l manifest
# Unquoted: each word is an option
west update ${WEST_UPDATE_OPTIONS:-}
# Inactive on purpose (see manifest/west.yml), so only updated when named
west update --narrow espruino libexpat
# Zephyr's packages, before west's commands that use them (blobs needs requests)
zreq=third_party/zephyr/scripts
pip install -q --disable-pip-version-check -r $zreq/requirements-base.txt -r $zreq/requirements-build-test.txt \
	-r $zreq/requirements-run-test.txt
west blobs fetch hal_sifli
# Our changes to Zephyr and its modules (zephyr/patches.yml), on top of the pinned versions;
# left as they are when a run before applied them
clean=$(patches_state)
if [[ -n $clean ]]; then
	modules=()
	while IFS= read -r mod; do
		modules+=(-dm "$mod")
	done <<<"$clean"
	west patch -l ../zephyr/patches.yml -b ../zephyr/patches "${modules[@]}" apply
else
	echo "zephyr/patches.yml: every patch is applied already"
fi

# What tools/mksys.py builds the /sys image with: littlefs-python at a release built on the
# littlefs Zephyr pins (v2.11, disk version 2.1), and what LVGL's image converter needs
pip install -q --disable-pip-version-check littlefs-python==0.19.0 pypng==0.20220715.0 lz4==4.4.5
# The C files' layout (.clang-format), at one release: another lays the same code out
# differently. tools/check/ takes the release from this line and runs .venv/bin/clang-format
pip install -q --disable-pip-version-check clang-format==23.1.5
# protoc and the runtime of its Python output: nanopb's generator, which a build with the companion
# link runs on companion/proto/, tools/companion/ and the tests' vectors
pip install -q --disable-pip-version-check grpcio-tools==1.86.1
# What the font tools' tests build their synthetic fonts with (tools/test_gen_font_family.py,
# tools/test_gen_font_subset.py), what tools/gen_icon_font.py instances the icon font with, and
# what tools/gen_font_subset.py cuts a RAM image's fonts with, in a build with
# -DJANUS_RAM_IMAGE=ON only. tools/gen_font_family.py, which every build runs, needs only
# Python
pip install -q --disable-pip-version-check fonttools==4.69.1

echo "Ready. Before building: . .venv/bin/activate"
