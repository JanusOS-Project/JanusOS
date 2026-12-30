// SPDX-License-Identifier: GPL-3.0-only
/*
 * Copyright (c) 2026 Troy Mitchell <me@troy-y.org>
 *
 * Recorded movement replayed by the firmware in QEMU and by its own C files on this machine
 * (docs/architecture/motion-recording.md): both must give the same rows, in real time with the
 * screen going off and on, and faster in the dark.
 *
 *   replay.mjs BUILD    a build directory of main/ for QEMU with main/replay.conf
 */
import assert from 'node:assert/strict';

import { compareRows, durationMs, parseRecording, summary } from '../../tools/webota/src/replay.js';
import { runHost, runQemu } from '../../tools/webota/src/replay-host.js';
import { movement } from '../../tools/webota/test/movement.mjs';

const stretches = parseRecording(movement());
const screen = (on) => `x dc set system/screen state=${on}`;
const CASES = [
  ['real time', { at: [[20000, screen(0)], [39000, screen(1)], [60000, screen(0)]] }, { screen: 4, resume: 2, steps: 20, raise: 1, lower: 1 }],
  ['fast, in the dark', { speed: 50, before: [screen(0)] }, { screen: 1, resume: 2, steps: 20, raise: 2 }],
];
console.log(`${durationMs(stretches) / 1000} s of movement`);
for (const [name, opts, least] of CASES) {
  const rows = runQemu(stretches, process.argv[2], opts);
  const seen = { ...summary(rows), screen: rows.filter((r) => r.kind === 'screen').length };
  console.log(`${name}: ${rows.length} rows, ${JSON.stringify(seen)}`);
  assert.deepEqual(compareRows(rows, runHost(stretches, rows)), [], `${name}: QEMU and this machine differ`);
  // Something of each kind was in it, or they would agree on nothing
  for (const [kind, n] of Object.entries(least)) assert.ok(seen[kind] >= n, `${name}: ${seen[kind]} ${kind}, less than ${n}`);
}
console.log('replay: the same');
