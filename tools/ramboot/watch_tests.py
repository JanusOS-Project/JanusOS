#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-only
# Copyright (c) 2026 Troy Mitchell <me@troy-y.org>
"""Run the tests twister built for the HK10 on the watch itself, loaded from RAM.

twister builds them, on the build machine, with -p hk10promax/sf32lb525uc6 --build-only; this
runs, from a machine that reaches both the build machine and the one the watch is wired to, each
test it built: its image is put on the watch's machine and loaded into the PSRAM with
tools/ramboot/run.sh, and what the watch prints is checked as twister's console harness checks
it, against the test's testcase.yaml (one_line, or multi_line in order). The NAND is only read.

  watch_tests.py --build-host HOST --out /path/on/HOST/to/twister-outdir [--tests DIR]
                 --watch-host HOST [--watch-dir janus-ramboot/rib] [--sftool PATH] [-k PATTERN]
                 [--seconds N] [--logs DIR]

Each test's lines go to LOGS/<test>.log here; exits 1 unless every test passed. A test whose end
is not seen, its last line ("exit: status", tests/common/exit.c) missing, as when bytes are lost
on the serial line, is run once more. A test that faults fails, as under twister, unless its
testcase.yaml has ignore_faults; one twister did not build for the watch fails too. The watch is
taken for one run at a time: its host's /tmp/hk10.lock, waited for 10 minutes at most.
"""

import argparse
import json
import os
import re
import shlex
import subprocess
import sys

import yaml

PLATFORM = "hk10promax/sf32lb525uc6"


def harness_of(tests_dir, path, name):
    """The test's console harness: (type, regexes, ignore_faults), from its testcase.yaml"""
    rel = path.split("/tests/", 1)[1]
    with open(os.path.join(tests_dir, rel, "testcase.yaml")) as f:
        tc = yaml.safe_load(f)
    common, own = tc.get("common") or {}, tc["tests"].get(name) or {}
    conf = dict(common.get("harness_config") or {})
    conf.update(own.get("harness_config") or {})
    faults = own.get("ignore_faults", common.get("ignore_faults", False))
    return conf.get("type", "one_line"), conf.get("regex", []), faults


def passed(kind, regexes, lines):
    """As twister's console harness: one regex on a line, or every one, in order"""
    if not regexes:
        return False
    want = [re.compile(r) for r in regexes]
    if kind == "one_line":
        return any(want[0].search(l) for l in lines)
    i = 0
    for l in lines:
        if i < len(want) and want[i].search(l):
            i += 1
    return i == len(want)


def main():
    ap = argparse.ArgumentParser(description=__doc__.splitlines()[0])
    ap.add_argument("--build-host", required=True, help="the machine twister built on")
    ap.add_argument("--out", required=True, help="twister's outdir on the build machine")
    ap.add_argument("--tests", default=os.path.join(os.path.dirname(__file__), "../../tests"))
    ap.add_argument("--watch-host", required=True, help="the machine the watch's UART is on")
    ap.add_argument("--watch-dir", default="janus-ramboot/rib")
    ap.add_argument("--sftool", default="sftool", help="sftool on the watch's machine (run.sh)")
    ap.add_argument("-k", default="", help="only the tests whose name has this")
    ap.add_argument("--seconds", type=int, default=60, help="how long a test may run")
    ap.add_argument("--logs", default="watch-tests", help="where each test's lines go")
    a = ap.parse_args()

    plan = json.loads(subprocess.run(["ssh", a.build_host, f"cat {a.out}/twister.json"],
                                     check=True, capture_output=True, text=True).stdout)
    os.makedirs(a.logs, exist_ok=True)
    failed = []
    for t in plan["testsuites"]:
        if t["platform"] != PLATFORM or a.k not in t["name"] or t.get("status") in ("filtered",):
            continue
        if t.get("status") not in ("not run", "passed"):
            print(f"{t['name']}: FAILED, not built: {t.get('status')} {t.get('reason')}")
            failed.append(t["name"])
            continue
        kind, regexes, ignore_faults = harness_of(a.tests, t["path"], t["name"])
        build = f"{a.out}/{t['platform'].replace('/', '_')}/{t['toolchain']}/{t['path'].split('../')[-1]}/{t['name']}"
        image = subprocess.run(["ssh", a.build_host, f"cat {build}/zephyr/zephyr.bin"],
                               check=True, capture_output=True).stdout
        # The image put down and loaded while the watch is held, under a name of this run's
        bin = f"/tmp/watch-test-{os.getpid()}.bin"
        # The last line any test prints: the runner leaves as soon as it is out
        run = (f"n=0; until mkdir /tmp/hk10.lock 2>/dev/null; do sleep 2; n=$((n+1)); "
               f"[ $n -lt 300 ] || {{ echo 'watch_tests: the watch stays taken'; exit 1; }}; done; "
               f"trap 'rm -rf /tmp/hk10.lock {bin}' EXIT INT TERM HUP; cat > {bin}; "
               f"cd {a.watch_dir} && SFTOOL={shlex.quote(a.sftool)} UNTIL='exit: status' "
               f"timeout {a.seconds + 60} ./run.sh {bin} {a.seconds} 2>&1")
        for attempt in range(2):
            out = subprocess.run(["ssh", a.watch_host, run], input=image,
                                 capture_output=True).stdout
            out = out.decode(errors="replace").replace("\r", "")
            lines = out.splitlines()
            ok = passed(kind, regexes, lines)
            if ok and not ignore_faults and any("ZEPHYR FATAL ERROR" in l for l in lines):
                ok = False
            if ok or any("exit: status" in l for l in lines):
                break
            print(f"{t['name']}: its end not seen, once more", flush=True)
        with open(os.path.join(a.logs, t["name"] + ".log"), "w") as f:
            f.write(out)
        print(f"{t['name']}: {'passed' if ok else 'FAILED'} ({len(image)} B)", flush=True)
        if not ok:
            failed.append(t["name"])
            for l in lines[-15:]:
                print("    " + l)
    print(f"{len(failed)} failed" + (": " + ", ".join(failed) if failed else ""))
    sys.exit(1 if failed else 0)


if __name__ == "__main__":
    main()
