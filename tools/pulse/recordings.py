#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-only
# Copyright (c) 2026 Troy Mitchell <me@troy-y.org>
#
# Public recordings of the light at the wrist, of movement and of an electrocardiogram, each made
# into one small file that judge.py reads (docs/development/pulse.md says where to get them, under
# which licence, and that neither they nor these files go into the repository):
#
#   python3 -I recordings.py dalia  ppg+dalia.zip  OUT
#   python3 -I recordings.py galaxy GalaxyPPG.zip  OUT
#   python3 -I recordings.py wrist  DIRECTORY      OUT
#
# A file has the light and its rate, the movement at 50 Hz in mg, and for each second the heart
# rate by the electrocardiogram over the eight seconds that end with it, and what was done.
# What is downloaded is data and never code: nothing of it is run, and of a pickle only arrays of
# numbers are taken.

import argparse
import collections
import io
import pathlib
import pickle
import re
import sys
import zipfile

import numpy as np

MOTION_HZ = 50
# The rate the module is judged by is that of the same last seconds that it looks at
TRUTH_S = 8
# And that of the last ones, for how late the module is: three beats of a slow heart
NOW_S = 4
# Two beats further apart than this, or closer together, are a beat missed or made up in the truth,
# and so are two whose distance is so far from the usual one of those eight seconds
GAP_S, CLOSE_S = 2.2, 0.25
ODD = 1.7


def resample(signal, hz, to_hz, seconds):
    """A signal at other moments, each column by itself. Going down, the mean around each one"""
    signal = np.asarray(signal, float)
    if signal.ndim == 1:
        signal = signal[:, None]
    at = np.arange(seconds * to_hz) / to_hz
    if hz > to_hz:
        total = np.vstack([np.zeros(signal.shape[1]), np.cumsum(signal, axis=0)])
        edges = np.arange(len(total)) / hz
        half = 0.5 / to_hz

        def upto(t):
            return np.stack([np.interp(t, edges, c) for c in total.T], axis=1)
        # A sample stands for the time around its moment, 1/hz long
        low = np.clip(at - half + 0.5 / hz, 0, edges[-1])
        high = np.clip(at + half + 0.5 / hz, 0, edges[-1])
        return (upto(high) - upto(low)) / np.maximum((high - low) * hz, 1)[:, None]
    have = np.arange(len(signal)) / hz
    return np.stack([np.interp(at, have, c) for c in signal.T], axis=1)


def truth(beats, seconds, over=TRUTH_S):
    """For each second the mean rate over as many up to its end; nan where the beats are unsure"""
    beats = np.unique(np.asarray(beats, float))
    out = np.full(seconds, np.nan)
    for s in range(seconds):
        end = s + 1
        b = beats[np.searchsorted(beats, end - over):np.searchsorted(beats, end)]
        if end < over or len(b) < 3:
            continue
        between = np.diff(b)
        usual = np.median(between)
        if between.max() > min(GAP_S, usual * ODD) or between.min() < max(CLOSE_S, usual / ODD):
            continue
        # The beats must span the time, or it is the rate of another one
        if b[0] - (end - over) > GAP_S or end - b[-1] > GAP_S:
            continue
        out[s] = 60 * (len(b) - 1) / (b[-1] - b[0])
    return out


def beats_of(ecg, hz):
    """The moments of the beats in an electrocardiogram, in s: where it stands out of what is 30 ms
    before and after, which the narrow wave of a beat does and no other, by at least half of
    what is usual around it. What is missed or made up in noise shows as an odd distance, which
    truth() takes for unsure"""
    ecg, aside, block = np.asarray(ecg, float), round(0.03 * hz), round(1.5 * hz)
    blocks = len(ecg) // block
    found = []
    for way in (ecg, -ecg):  # the wave points down with some people
        out = np.zeros(len(ecg))
        middle = way[aside:-aside]
        out[aside:-aside] = np.minimum(middle - way[:-2 * aside], middle - way[2 * aside:])
        # The usual height of a beat there: the middle one of the highest of each second and a
        # half, of nine of them
        around = np.pad(out[:blocks * block].reshape(blocks, block).max(1), 4, mode="edge")
        usual = np.median(np.lib.stride_tricks.sliding_window_view(around, 9), axis=1)
        found.append((np.median(usual), out, usual))
    _, out, usual = max(found, key=lambda x: x[0])
    level = np.interp(np.arange(len(out)), (np.arange(blocks) + 0.5) * block, usual) / 2
    beats, apart = [], round(0.26 * hz)
    for i in np.flatnonzero((out > level) & (out >= np.roll(out, 1)) & (out > np.roll(out, -1))):
        if beats and i - beats[-1] < apart:
            if out[i] > out[beats[-1]]:
                beats[-1] = i
            continue
        beats.append(i)
    return np.array(beats) / hz


def store(out, kind, person, name, light, light_hz, motion, beats, does):
    """light is raw where it has its mean (kind "raw") and inverted to light that comes back"""
    path = out / f"{kind}-{person}-{name}.npz"
    bpm, now = (truth(beats, len(does), over) for over in (TRUTH_S, NOW_S))
    np.savez_compressed(path, kind=kind, person=person, name=name,
                        light=np.asarray(light, np.float32), light_hz=light_hz,
                        motion=np.clip(np.rint(motion), -32768, 32767).astype(np.int16),
                        truth=np.asarray(bpm, np.float32),
                        now=np.asarray(now, np.float32), does=np.asarray(does))
    known = np.isfinite(bpm)
    print(f"{path.name}: {len(bpm)} s, {known.sum()} with a known rate, "
          f"{np.nanmin(bpm) if known.any() else 0:.0f} to "
          f"{np.nanmax(bpm) if known.any() else 0:.0f}", flush=True)


# ---------------------------------------------------------------- PPG-DaLiA

class Arrays(pickle.Unpickler):
    """Takes arrays, numbers, texts and their containers out of a pickle, and runs nothing else"""
    def find_class(self, module, name):
        core = np._core.multiarray
        known = {("numpy.core.multiarray", "_reconstruct"): core._reconstruct,
                 ("numpy.core.multiarray", "scalar"): core.scalar,
                 ("numpy", "ndarray"): np.ndarray, ("numpy", "dtype"): np.dtype}
        if (module, name) not in known:
            raise pickle.UnpicklingError(f"{module}.{name} is no array")
        return known[module, name]


DALIA_DOES = ["between", "sitting", "stairs", "football", "cycling", "driving", "lunch",
              "walking", "working"]
DALIA_ECG_HZ, DALIA_LIGHT_HZ, DALIA_MOTION_HZ, DALIA_DOES_HZ = 700, 64, 32, 4


def dalia(source, out):
    with zipfile.ZipFile(source) as outer:
        inner = [n for n in outer.namelist() if n.endswith("data.zip")]
        # The archive has all in another one, as it is or stored at the top
        hold = outer.open(inner[0]) if inner else None
        archive = zipfile.ZipFile(hold) if hold else outer
        for name in sorted(n for n in archive.namelist() if re.search(r"/S\d+\.pkl$", n)):
            person = re.search(r"/S(\d+)\.pkl$", name).group(1).zfill(2)
            with archive.open(name) as f:
                data = Arrays(io.BufferedReader(f, 1 << 20), encoding="latin1").load()
            wrist = data["signal"]["wrist"]
            seconds = min(len(wrist["BVP"]) // DALIA_LIGHT_HZ,
                          len(wrist["ACC"]) // DALIA_MOTION_HZ,
                          len(data["signal"]["chest"]["ECG"]) // DALIA_ECG_HZ)
            doing = np.ravel(data["activity"]).astype(int)
            does = [DALIA_DOES[doing[min(s * DALIA_DOES_HZ + 2, len(doing) - 1)]]
                    for s in range(seconds)]
            # The wristband gives blood volume without its mean: more blood is less light
            store(out, "dalia", person, "day", -np.ravel(wrist["BVP"]), DALIA_LIGHT_HZ,
                  resample(wrist["ACC"] * 1000, DALIA_MOTION_HZ, MOTION_HZ, seconds),
                  np.ravel(data["rpeaks"]) / DALIA_ECG_HZ, does)


# ---------------------------------------------------------------- GalaxyPPG

# The chest strap's clock is that of Korea, the others are UTC. Its own list of beats is of no use:
# with some people the times in it run away from the electrocardiogram by up to two minutes
POLAR_AHEAD_MS = 9 * 3600 * 1000
E4_LIGHT_HZ, E4_MOTION_HZ, GALAXY_HZ = 64, 32, 25
# Samples further apart than this are a hole
HOLE_S = 0.2


def table(archive, name, *columns):
    """Columns of a table by their names: their order is not the one its description has"""
    with archive.open(name) as f:
        text = io.TextIOWrapper(f)
        names = text.readline().strip().split(",")
        return np.loadtxt(text, delimiter=",", usecols=[names.index(c) for c in columns], ndmin=2)


def placed(at, values, hz, seconds):
    """Samples with a time each, in s, at even moments; nan where there is a hole"""
    keep = np.concatenate([[True], np.diff(at) > 0])
    at, values = at[keep], values[keep]
    even = np.arange(seconds * hz) / hz
    after = np.searchsorted(at, even).clip(1, len(at) - 1)
    hole = (at[after] - at[after - 1] > HOLE_S) | (even < at[0]) | (even > at[-1])
    out = np.stack([np.interp(even, at, c) for c in values.T], axis=1)
    out[hole] = np.nan
    return out


def galaxy(source, out):
    with zipfile.ZipFile(source) as archive:
        names = set(archive.namelist())
        for n in range(1, 25):
            at = f"Dataset/P{n:02}/"
            if at + "GalaxyWatch/PPG.csv" not in names:
                continue
            light = table(archive, at + "GalaxyWatch/PPG.csv", "timestamp", "ppg")
            motion = table(archive, at + "GalaxyWatch/ACC.csv", "timestamp", *"xyz")
            band = table(archive, at + "E4/BVP.csv", "timestamp", "value")
            band_motion = table(archive, at + "E4/ACC.csv", "timestamp", *"xyz")
            strap = table(archive, at + "PolarH10/ECG.csv", "phoneTimestamp", "ecg")
            first = light[0, 0]
            seconds = int((light[-1, 0] - first) / 1000)
            does = np.full(seconds, "between", dtype="U16")
            with archive.open(at + "Event.csv") as f:
                rows = [x.strip().split(",") for x in io.TextIOWrapper(f)][1:]
            since = {}
            for when, what, status in (r for r in rows if len(r) == 3):
                second = int((int(when) - first) / 1000)
                if status == "ENTER":
                    since[what] = max(second, 0)
                elif what in since and second > 0:
                    does[since[what]:second] = re.sub(r"-\d+$", "", what)
            strap[:, 0] = (strap[:, 0] - POLAR_AHEAD_MS - first) / 1000
            strap_hz = (len(strap) - 1) / (strap[-1, 0] - strap[0, 0])
            beats = strap[0, 0] + beats_of(strap[:, 1], strap_hz)
            for kind, lit, hz, moved, scale, unit in (
                    ("galaxy", light, GALAXY_HZ, motion, 1, 1000 / 9.80665),
                    ("band", band, E4_LIGHT_HZ, band_motion, 1000, 1000 / 64)):
                # The watch gives the light that comes back, the band the blood
                value = lit[:, 1:] if kind == "galaxy" else -lit[:, 1:]
                moves = placed((moved[:, 0] / scale - first) / 1000, moved[:, 1:] * unit,
                               MOTION_HZ, seconds)
                # Without movement there is nothing to judge: an arm that seems to lie still
                store(out, kind, f"{n:02}", "hour",
                      placed((lit[:, 0] / scale - first) / 1000, value, hz, seconds)[:, 0], hz,
                      np.nan_to_num(moves), beats, does)


# ---------------------------------------------------------------- Wrist PPG During Exercise

WRIST_DOES = {"walk": "walking", "run": "running", "low_resistance_bike": "cycling",
              "high_resistance_bike": "cycling"}


def wfdb_signals(header):
    """The signals of a WFDB record in format 16, in their units"""
    lines = [x for x in header.read_text().splitlines() if x and not x.startswith("#")]
    first = lines[0].split()
    count, hz = int(first[1]), float(first[2])
    raw = np.fromfile(header.with_suffix(".dat"), "<i2")
    raw = raw[:len(raw) // count * count].reshape(-1, count)
    signals = {}
    for i, line in enumerate(lines[1:count + 1]):
        part = line.split()
        if part[1] != "16":
            raise SystemExit(f"{header.name}: format {part[1]}")
        m = re.match(r"([\d.eE+-]+)\((-?\d+)\)", part[2])
        signals[part[8]] = (raw[:, i] - float(m.group(2))) / float(m.group(1))
    return signals, hz


def wfdb_beats(path):
    """The sample numbers of a WFDB annotation file"""
    words = np.fromfile(path, "<u2")
    at, i, beats = 0, 0, []
    while i < len(words) and words[i]:
        kind, value = words[i] >> 10, int(words[i] & 0x3ff)
        i += 1
        if kind == 59:  # SKIP: the time in the next two words, the high one first
            skip = int(words[i]) << 16 | int(words[i + 1])
            at += skip - (1 << 32 if skip >> 31 else 0)
            i += 2
        elif kind == 63:  # AUX: a text
            i += (value + 1) // 2
        elif kind < 59:
            at += value
            if 1 <= kind <= 13:  # the kinds of beats; what else there is are remarks
                beats.append(at)
    return np.array(beats)


def pieces(clock):
    """Where the sensor's clock, which begins anew each minute, goes on without a hole, and the
    time of each of its samples"""
    step = np.diff(clock)
    step = np.where(step < -30, step + 60, step)
    last = len(clock) - 1
    while last > 0 and not 0 < step[last - 1] < 1:  # filled up with zeros at the end
        last -= 1
    at = np.concatenate([[0], np.cumsum(step[:last])])
    cuts = [0, *(np.flatnonzero(step[:last] > 0.5) + 1), last + 1]
    return [(a, b, at[a:b]) for a, b in zip(cuts, cuts[1:])]


def wrist(source, out):
    for header in sorted(pathlib.Path(source).rglob("s*.hea")):
        person, what = re.match(r"s(\d+)_(.+)", header.stem).groups()
        signals, hz = wfdb_signals(header)
        beats = wfdb_beats(header.with_suffix(".atr")) / hz
        axes = np.stack([signals[f"wrist_wide_range_accelerometer_{a}"] for a in "xyz"], axis=1)
        clock = signals["sample_times_for_all_signals_apart_from_ecg"]
        for n, (a, b, at) in enumerate(pieces(clock)):
            seconds = int(at[-1] - at[0])
            if seconds < 60:
                continue
            # The rate the sensor really had; the electrocardiogram has a clock of its own
            real = (b - a - 1) / (at[-1] - at[0])
            store(out, "wrist", person.zfill(2), f"{what}-{n}", signals["wrist_ppg"][a:b], real,
                  resample(axes[a:b] / 9.80665 * 1000, real, MOTION_HZ, seconds),
                  beats - at[0], [WRIST_DOES[what]] * seconds)


def main():
    parser = argparse.ArgumentParser()
    parser.add_argument("set", choices=["dalia", "galaxy", "wrist"])
    parser.add_argument("source")
    parser.add_argument("out", type=pathlib.Path)
    args = parser.parse_args()
    args.out.mkdir(parents=True, exist_ok=True)
    {"dalia": dalia, "galaxy": galaxy, "wrist": wrist}[args.set](args.source, args.out)


if __name__ == "__main__":
    sys.exit(main())
