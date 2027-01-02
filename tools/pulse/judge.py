#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-only
# Copyright (c) 2026 Troy Mitchell <me@troy-y.org>
#
# How good the pulse module is, by recordings with an electrocardiogram (recordings.py makes them).
# It builds the watch's own services/health/pulse.c for this computer, gives it each recording as
# the watch's sensors would, and compares (docs/development/pulse.md):
#
#   python3 -I judge.py RECORDINGS                       the people never used for tuning
#   python3 -I judge.py RECORDINGS --people tune         those the numbers were chosen with
#   python3 -I judge.py RECORDINGS --module OTHER.c      another module behind health/pulse.h
#   python3 -I judge.py RECORDINGS --set NAME=VALUE      another value for one of its #defines
#   python3 -I judge.py RECORDINGS --starts              how long it takes to the first rate
#   python3 -I judge.py RECORDINGS --no-pulse            light without a pulse, which has no rate

import argparse
import concurrent.futures
import pathlib
import re
import subprocess
import sys
import tempfile
import zlib

import numpy as np

HERE = pathlib.Path(__file__).resolve().parent
ROOT = HERE.parents[1]
LIGHT_HZ, MOTION_HZ, MISSING, SURE, NEAR = 25, 50, 0xffff, 50, 5
# The light of a reading is counted for so long (docs/architecture/heart-rate.md)
COUNTING_S = 0.0285
# The sensor's converter is full there
FULL = 58367
SECOND = np.dtype([("begin", "u1"), ("light", "<u2", LIGHT_HZ), ("motion", "<i2", (MOTION_HZ, 3))])
RATE = np.dtype([("bpm", "u1"), ("confidence", "u1"), ("moving", "u1")])

# What is done, by what the table in the design calls it
GROUPS = [
    ("at rest", ["sitting", "baseline", "rest", "meditation", "screen-reading"]),
    ("walking", ["walking"]),
    ("running", ["running", "jogging"]),
    ("cycling", ["cycling"]),
]


def tuned_on(person):
    """People with an odd number are for tuning, the others only for the report"""
    return int(person) % 2 == 1


def counts(rec, args):
    """The light as the sensor's counts, two of each second missing"""
    light, hz = rec["light"].astype(float), float(rec["light_hz"])
    seconds = len(rec["truth"])
    hole = np.isnan(light)
    light = np.interp(np.arange(len(light)), np.flatnonzero(~hole), light[~hole])
    # As counted by the chip: the mean of the light over the time a reading takes
    total = np.concatenate([[0], np.cumsum(light)])
    at = np.arange(seconds * LIGHT_HZ) / LIGHT_HZ
    edges = np.arange(len(total)) / hz
    got = (np.interp(at + COUNTING_S, edges, total) - np.interp(at, edges, total)) / \
        (COUNTING_S * hz)
    # The recordings have no mean, or one that is not the light's: a usual pulse is given a
    # usual part of the light. What a pulse is there: the middle of the range of each two seconds
    parts = got[:len(got) // 50 * 50].reshape(-1, 50)
    usual = np.percentile(np.ptp(parts, axis=1), 30)
    got = args.level * (1 + args.depth / 100 * (got - np.median(got)) / max(usual, 1e-9))
    rng = np.random.default_rng(zlib.crc32(str(rec["person"]).encode()))
    got = got + rng.normal(0, args.noise * np.sqrt(args.level / 2931), len(got))
    got = np.clip(np.rint(got), 0, FULL).astype(np.uint16)
    got[hole[np.minimum((at * hz).astype(int), len(hole) - 1)]] = MISSING
    got = got.reshape(seconds, LIGHT_HZ)
    got[:, args.missing] = MISSING
    return got


def stream(path, args):
    with np.load(path, allow_pickle=False) as rec:
        rec = dict(rec)
    seconds = len(rec["truth"])
    s = np.zeros(seconds, SECOND)
    s["light"] = counts(rec, args)
    s["motion"] = rec["motion"][:seconds * MOTION_HZ].reshape(seconds, MOTION_HZ, 3)
    s["begin"][0] = 1
    return rec, s


def build(module, sets, directory):
    """The module with pulse_tool.c, with other values for its #defines if asked for"""
    source = pathlib.Path(module).read_text()
    for one in sets:
        name, value = one.split("=", 1)
        source, n = re.subn(rf"(?m)^(#define\s+{re.escape(name)}\s+)\S+", rf"\g<1>{value}", source)
        if n != 1:
            raise SystemExit(f"{module} has no #define {name}")
    changed = pathlib.Path(directory, "pulse.c")
    changed.write_text(source)
    tool = pathlib.Path(directory, "pulse_tool")
    subprocess.run(["cc", "-std=c11", "-O2", "-Wall", "-Wextra", "-Werror", "-fwrapv",
                    "-I", ROOT / "services", "-o", tool, changed, HERE / "pulse_tool.c", "-lm"],
                   check=True)
    return tool


def run(tool, seconds):
    done = subprocess.run([tool], input=seconds.tobytes(), stdout=subprocess.PIPE, check=True)
    return np.frombuffer(done.stdout, RATE)


def steps_of(motion, at):
    """The strongest rhythm of the movement in the seconds up to this one, 0 for an arm at rest"""
    part = motion[max(at - 7, 0):at + 1].reshape(-1, 3).astype(float)
    part -= part.mean(axis=0)
    if (part ** 2).sum(axis=1).mean() < 80 ** 2:
        return 0
    lines = np.fft.rfft(part * np.hanning(len(part))[:, None], 4096, axis=0)
    rates = np.arange(len(lines)) * 60 * MOTION_HZ / 4096
    strong = (np.abs(lines) ** 2).sum(axis=1)
    strong[(rates < 35) | (rates > 220)] = 0
    return rates[strong.argmax()]


def of_steps(s, got, truth):
    """Seconds in which it is sure of a wrong rate that is the steps', or of half of them, twice
    or one and a half times as many"""
    out = np.zeros(len(truth), bool)
    bpm = got["bpm"].astype(float)
    wrong = (got["confidence"] >= SURE) & (np.abs(bpm - truth) > 8)
    for i in np.flatnonzero(wrong):
        steps = steps_of(s["motion"], i)
        out[i] = steps > 0 and min(abs(bpm[i] - steps * x) for x in (0.5, 1, 1.5, 2)) < NEAR
    return out


def judged(tool, path, args):
    """A row for each second with a known rate: truth, rate, confidence, moving, and what it is"""
    rec, s = stream(path, args)
    got = run(tool, s)
    known = np.isfinite(rec["truth"])
    out = {"truth": rec["truth"][known].astype(float), "bpm": got["bpm"][known].astype(float),
           "confidence": got["confidence"][known].astype(int), "moving": got["moving"][known],
           "does": rec["does"][known],
           "steps": of_steps(s, got, rec["truth"].astype(float))[known]}
    out["kind"] = np.full(known.sum(), str(rec["kind"]))
    out["person"] = np.full(known.sum(), f"{rec['kind']} {rec['person']}")
    return out


LATEST_S = 10


def late(tool, path, args):
    """Where it is sure at rest: how far off the rate of now, and of each so many seconds ago"""
    rec, s = stream(path, args)
    got, now = run(tool, s), rec["now"].astype(float)
    sure = (got["confidence"] >= SURE) & np.isin(rec["does"], GROUPS[0][1])
    sure[:LATEST_S] = False
    at = np.flatnonzero(sure)
    off = np.abs(got["bpm"][at, None] - now[at[:, None] - np.arange(LATEST_S)])
    return off[np.isfinite(off).all(axis=1)]


STARTS_S, START_S = 60, 30


def starts(tool, path, args):
    """Begun anew once a minute at rest: after how many seconds it is sure, and how far off then"""
    rec, s = stream(path, args)
    rest = np.isin(rec["does"], GROUPS[0][1])
    out = []
    for a in range(0, len(s) - START_S, STARTS_S):
        if not rest[a:a + START_S].all():
            continue
        part = s[a:a + START_S].copy()
        part["begin"] = np.arange(START_S) == 0
        got = run(tool, part)
        sure = np.flatnonzero(got["confidence"] >= SURE)
        first = int(sure[0]) if len(sure) else None
        out.append((first + 1 if sure.size else np.inf,
                    abs(float(got["bpm"][first]) - rec["truth"][a + first]) if sure.size
                    else np.nan))
    return out


NOTHING_S = 7200


def nothing(paths, args):
    """Two hours each of light without a pulse: what there is, and the seconds"""
    n = NOTHING_S * LIGHT_HZ
    t = np.arange(n) / LIGHT_HZ
    rng = np.random.default_rng(1)

    def case(light, motion=None):
        """light is how much more than usual it is, 1 for twice"""
        s = np.zeros(NOTHING_S, SECOND)
        noise = rng.normal(0, args.noise * np.sqrt(args.level / 2931), n)
        got = np.clip(np.rint(args.level * (1 + light) + noise), 0, FULL).astype(np.uint16)
        s["light"] = got.reshape(-1, LIGHT_HZ)
        s["light"][:, args.missing] = MISSING
        if motion is None:
            motion = np.rint(rng.normal(0, 4, (NOTHING_S, MOTION_HZ, 3)) + [0, 0, 1000])
        s["motion"] = motion
        s["begin"][0] = 1
        return s

    def coloured(power):
        lines = np.fft.rfft(rng.normal(0, 1, n))
        lines[0] = 0
        lines[1:] *= np.arange(1, len(lines)) ** (-power / 2)
        x = np.fft.irfft(lines, n)
        return 0.01 * x / x.std()

    def flicker(hz, drift):
        """Of lamps on the mains, whose frequency wanders by so much"""
        knots = np.cumsum(rng.normal(0, drift / 3, NOTHING_S // 60 + 2)).clip(-drift, drift)
        at = hz + np.interp(t, np.arange(len(knots)) * 60, knots)
        return 0.01 * np.sin(2 * np.pi * np.cumsum(at) / LIGHT_HZ)

    yield "noise of the sensor", case(0 * t)
    yield "noise, 1 %", case(rng.normal(0, 0.01, n))
    for power in (1, 2, 3):
        yield f"noise, 1 / f^{power}", case(coloured(power))
    for hz, drift in ((50, 0.05), (100, 0.1), (100, 0.4), (120, 0.1)):
        yield f"flicker, {hz} Hz +- {drift}", case(flicker(hz, drift))
    for every in (1, 3):
        steps = np.repeat(rng.uniform(-0.5, 1, NOTHING_S // every), every * LIGHT_HZ)
        yield f"lamp, new each {every} s", case(steps)
    yield "full", case(0 * t + 9)
    yield "nearly full", case(FULL / args.level - 1 + rng.normal(0, 0.05, n))
    breath = np.cumsum(0.3 + 0.1 * np.sin(t / 50)) / LIGHT_HZ
    yield "breathing", case(sum(0.02 / k ** 1.5 * np.sin(2 * np.pi * k * breath)
                                for k in (1, 2, 3)))
    # The movement of the recordings alone, as the light may follow it
    for kind in ("dalia", "galaxy", "wrist"):
        recs = [dict(np.load(p, allow_pickle=False)) for p in paths if p.name.startswith(kind)]
        for what in ("walking", "running", "football", "lunch", "working"):
            parts = [r["motion"][:len(r["does"]) * MOTION_HZ].reshape(-1, MOTION_HZ, 3)
                     [r["does"] == what] for r in recs]
            motion = np.concatenate(parts) if parts else np.zeros((0, MOTION_HZ, 3))
            if len(motion) < 300:
                continue
            motion = np.tile(motion, (NOTHING_S // len(motion) + 1, 1, 1))[:NOTHING_S]
            g = motion.reshape(-1, 2, 3).mean(axis=1) / 1000
            for axis in range(3):
                g[:, axis] -= np.convolve(g[:, axis], np.ones(50) / 50, "same")
            for how in range(1, 7):
                # Another direction each half minute, a little late, and not in proportion
                part = np.repeat(rng.normal(0, 0.02, (NOTHING_S // 30, 3)), 30 * LIGHT_HZ, axis=0)
                light = np.roll((part * g).sum(axis=1), how % 3)
                light = light + (15 * light * np.abs(light) if how % 2 else 0)
                yield f"moves, {kind} {what} {how}", case(light, motion)


def no_pulse(tool, paths, args, pool):
    def one(what):
        name, s = what
        got = run(tool, s)
        sure = got["confidence"] >= SURE
        edges = np.flatnonzero(np.diff(np.concatenate([[0], sure, [0]])))
        longest = (edges[1::2] - edges[::2]).max() if len(edges) else 0
        return name, 100 * sure.mean(), longest
    print(f"{'':<32}{'sure %':>8}{'longest':>10}")
    for name, share, longest in pool.map(one, nothing(paths, args)):
        print(f"{name:<32}{share:>8.2f}{longest:>8} s")


def line(name, rows):
    n = len(rows["truth"])
    if not n:
        return
    error = np.abs(rows["bpm"] - rows["truth"])
    sure = rows["confidence"] >= SURE
    if sure.any():
        e = error[sure]
        print(f"{name:<24}{n:>8}{100 * sure.mean():>8.1f}{e.mean():>8.2f}"
              f"{np.percentile(e, 95):>8.1f}{100 * (e <= NEAR).mean():>8.1f}"
              f"{rows['confidence'][sure].mean():>8.1f}{100 * rows['steps'][sure].mean():>8.1f}")
    else:
        print(f"{name:<24}{n:>8}{0:>8.1f}")


def pick(rows, mask):
    return {k: v[mask] for k, v in rows.items()}


def table(title, rows, names):
    print(f"\n{title:<24}{'seconds':>8}{'sure %':>8}{'error':>8}{'95 %':>8}"
          f"{'near %':>8}{'says':>8}{'steps %':>8}")
    for name, mask in names:
        line(name, pick(rows, mask))


def report(rows, args):
    does, kind, person = rows["does"], rows["kind"], rows["person"]
    for k in sorted(set(kind)):
        of = kind == k
        names = [(n, of & np.isin(does, w)) for n, w in GROUPS]
        if args.all:
            named = {x for _, w in GROUPS for x in w}
            names += [(n, of & (does == n)) for n in sorted(set(does[of]) - named)]
        names += [("arm still", of & (rows["moving"] == 0)), ("everything", of)]
        table(k, rows, [x for x in names if x[1].any()])
    if args.persons:
        for p in sorted(set(person)):
            of = person == p
            names = [(n, of & np.isin(does, w)) for n, w in GROUPS] + [("everything", of)]
            table(p, rows, [x for x in names if x[1].any()])
    print("\nOf the seconds that say so sure, how many % are within "
          f"{NEAR} beats (and of how many seconds)")
    print(f"{'':<12}" + "".join(f"{f'{a} to {a + 9 if a < 90 else 100}':>16}"
                               for a in range(0, 100, 10)))
    near = np.abs(rows["bpm"] - rows["truth"]) <= NEAR
    for k in sorted(set(kind)):
        cells = []
        for a in range(0, 100, 10):
            of = (kind == k) & (rows["confidence"] >= a) & \
                (rows["confidence"] < (a + 10 if a < 90 else 101)) & (rows["bpm"] > 0)
            cells.append(f"{100 * near[of].mean():.0f} ({of.sum()})" if of.any() else "-")
        print(f"{k:<12}" + "".join(f"{c:>16}" for c in cells))


def main():
    parser = argparse.ArgumentParser()
    parser.add_argument("recordings", type=pathlib.Path)
    parser.add_argument("--module", default=ROOT / "services/health/pulse.c")
    parser.add_argument("--set", action="append", default=[], metavar="NAME=VALUE")
    parser.add_argument("--people", choices=["report", "tune", "all"], default="report")
    parser.add_argument("--only", default="", help="recordings whose name begins so")
    parser.add_argument("--persons", action="store_true", help="a table for each person too")
    parser.add_argument("--all", action="store_true", help="every kind of activity by itself")
    parser.add_argument("--starts", action="store_true", help="the time to the first sure value")
    parser.add_argument("--late", action="store_true", help="how far behind the heart it is")
    parser.add_argument("--no-pulse", action="store_true", help="light in which there is none")
    parser.add_argument("--level", type=float, default=12000, help="counts of the light")
    parser.add_argument("--depth", type=float, default=1, help="%% of it that a usual pulse moves")
    parser.add_argument("--noise", type=float, default=1.2, help="counts, of a light of 2931")
    parser.add_argument("--missing", type=lambda x: [int(i) for i in x.split(",") if i],
                        default=[6, 18], help="the readings of a second that there are not")
    parser.add_argument("--jobs", type=int, default=8)
    args = parser.parse_args()
    paths = [p for p in sorted(args.recordings.glob(f"{args.only}*.npz"))
             if args.people == "all" or
             tuned_on(p.name.split("-")[1]) == (args.people == "tune")]
    if not paths:
        raise SystemExit("no recordings")
    with tempfile.TemporaryDirectory() as directory, \
            concurrent.futures.ThreadPoolExecutor(args.jobs) as pool:
        tool = build(args.module, args.set, directory)
        if args.starts:
            all_ = [x for r in pool.map(lambda p: starts(tool, p, args), paths) for x in r]
            when, off = np.array(all_).T
            print(f"{len(when)} starts at rest: sure within 10 s in "
                  f"{100 * (when <= 10).mean():.1f} %, within 30 s in "
                  f"{100 * np.isfinite(when).mean():.1f} %, the middle one after "
                  f"{np.median(when):.0f} s, 90 % after {np.sort(when)[len(when) * 9 // 10]:.0f} s; the "
                  f"first sure value is {np.nanmean(off):.2f} off, within {NEAR} in "
                  f"{100 * (off[np.isfinite(off)] <= NEAR).mean():.1f} %")
            return
        if args.late:
            off = np.concatenate(list(pool.map(lambda p: late(tool, p, args), paths)))
            ago = off.mean(axis=0)
            print(f"{len(off)} sure seconds at rest: {ago[0]:.2f} off the rate of now, within 3 in "
                  f"{100 * (off[:, 0] <= 3).mean():.1f} %; it is most like the rate "
                  f"{ago.argmin()} s ago, {ago.min():.2f} off")
            return
        if args.no_pulse:
            no_pulse(tool, paths, args, pool)
            return
        parts = list(pool.map(lambda p: judged(tool, p, args), paths))
    report({k: np.concatenate([p[k] for p in parts]) for k in parts[0]}, args)


if __name__ == "__main__":
    sys.exit(main())
