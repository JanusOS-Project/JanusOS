#!/usr/bin/env node
// SPDX-License-Identifier: GPL-3.0-only
/*
 * Copyright (c) 2026 Troy Mitchell <me@troy-y.org>
 *
 * Replay recorded movement (docs/architecture/motion-recording.md): on this machine, in QEMU or on
 * a watch. RECORDING has a line "ms,x,y,z" for each sample, 20 ms apart, in mg, or is what
 * motion-record.mjs has exported from the watch's recorder. The rows go to standard output or to
 * FILE, and a summary to standard error.
 *
 *   replay.mjs host RECORDING [-o FILE] [--seen on|off|ROWS.csv] [--check]
 *       the watch's own files built for this machine. The screen and the wrist gestures are on or
 *       off throughout, or as another run's rows have them; by default as the recorder saw them, or
 *       on. --check compares the gestures and steps with what the watch made of them as it recorded
 *   replay.mjs qemu RECORDING --build DIR [-o FILE] [--speed N] [--check] [--at 'MS LINE']...
 *       the firmware in DIR, built for QEMU with main/replay.conf. --at gives the board a line of a
 *       bridge script (ports/mps2/bridge/bridge.c) at a time of the recording, such as
 *       'x dc set system/screen state=0'; one before the first sample comes before the start
 *   replay.mjs watch RECORDING [-o FILE] [--speed N] [--check] [--port PORT]
 *       a watch with such a build, through the web page that is open and connected in the Chrome
 *       with DevTools on PORT (9333), as cdp/walk.mjs leaves it
 *   replay.mjs compare A.csv B.csv
 *       the rows of two runs of a recording
 *
 * qemu and watch --check run the recording on this machine too, with the screen as the run saw it, and compare.
 * Exits 1 if two runs differ or one failed, and 2 for a wrong command line.
 */
import { readFileSync, writeFileSync } from 'node:fs';
import { parseArgs } from 'node:util';

import { sleep } from './cdp/cdp.mjs';
import { counter, withWatch } from './cdp/watch.mjs';
import { coarse, describe as describeRecord, isRecord, numbered, oneReplay, parseRecord, toReplay } from './src/motion-record.js';
import { buildHost, runHost, runQemu, withDir } from './src/replay-host.js';
import { compareRows, durationMs, formatRows, loadRecording, parseRecording, parseRows, play, sampleCount,
  summary } from './src/replay.js';

const USAGE = `usage: replay.mjs host RECORDING [-o FILE] [--seen on|off|ROWS.csv] [--check]
       replay.mjs qemu RECORDING --build DIR [-o FILE] [--speed N] [--check] [--at 'MS LINE']...
       replay.mjs watch RECORDING [-o FILE] [--speed N] [--check] [--port PORT]
       replay.mjs compare A.csv B.csv`;
// The differences shown
const SHOWN = 20;

const say = (text) => console.error(text);

const inFile = (file, read) => {
  try {
    return read(readFileSync(file, 'utf8'));
  } catch (e) {
    throw new Error(`${file}: ${e.message}`);
  }
};

const describe = (rows) => Object.entries(summary(rows)).map(([k, n]) => `${k} ${n}`).join(', ');
const rowText = (r) => (r ? `${r.ms} ${r.kind} ${r.value} ${r.extra}` : 'nothing');

// Say where two runs differ: how many places
function differ(a, b, names) {
  const d = compareRows(a, b);
  say(d.length ? `${d.length} differences between ${names[0]} and ${names[1]}:` : `the same: ${a.length} rows`);
  for (const x of d.slice(0, SHOWN)) say(`  ${names[0]}: ${rowText(x.a)}; ${names[1]}: ${rowText(x.b)}`);
  if (d.length > SHOWN) say(`  and ${d.length - SHOWN} more`);
  return d.length;
}

const runWatch = (stretches, { speed, port }) => withWatch(port, 'Replaying movement', async (run) => {
  await loadRecording(run, stretches, { progress: counter('loaded: line') });
  say(`loaded; it plays for ${Math.ceil(durationMs(stretches) / speed / 1000)} s`);
  const { rows, lost } = await play(run, { speed, sleep, progress: counter('played: sample') });
  if (lost) throw new Error(`the first ${lost} rows are lost: play a shorter piece`);
  return rows;
});

const seenBy = (what) => (what === 'on' || what === 'off' ? { screen: what === 'on', wrist: what === 'on' } : inFile(what, parseRows));

/*
 * The recording in parts, [{ stretches, seen, rows }], each to be run from a start of its own; seen
 * and rows are there for one of the watch's recorder only
 */
function readRecording(file) {
  const bytes = readFileSync(file);
  if (!isRecord(bytes)) return [{ stretches: inFile(file, parseRecording) }];
  const record = parseRecord(bytes);
  for (const line of describeRecord(record)) say(`${file}: ${line}`);
  if (record.wrong) say(`${file}: ${record.wrong} pages damaged`);
  return toReplay(record);
}

// The rows on this machine, part by part
function runParts(parts, seen) {
  return withDir((dir) => {
    const tool = buildHost(dir);
    return numbered(parts.flatMap((p) => runHost(p.stretches, seen ?? p.seen ?? seenBy('on'), tool)));
  });
}

async function main() {
  let args;
  try {
    args = parseArgs({ allowPositionals: true, options: {
      out: { type: 'string', short: 'o' }, seen: { type: 'string' }, build: { type: 'string' },
      speed: { type: 'string', default: '1' }, check: { type: 'boolean' }, at: { type: 'string', multiple: true, default: [] },
      port: { type: 'string', default: '9333' } } });
  } catch (e) {
    return say(`replay.mjs: ${e.message}\n${USAGE}`), 2;
  }
  const { values: v, positionals: [where, file, other, ...more] } = args;
  const speed = Number(v.speed);
  const at = v.at.map((a) => a.match(/^(\d+) (.+)$/)).map((m) => m && [Number(m[1]), m[2]]);
  if (!['host', 'qemu', 'watch', 'compare'].includes(where) || !file || more.length || !!other !== (where === 'compare') ||
      (where === 'qemu') !== !!v.build || !Number.isInteger(speed) || speed < 1 || speed > 100 || at.includes(null) ||
      (at.length && (where !== 'qemu' || speed !== 1)))
    return say(USAGE), 2;
  if (where === 'compare') return differ(inFile(file, parseRows), inFile(other, parseRows), [file, other]) ? 1 : 0;
  const parts = readRecording(file);
  const stretches = oneReplay(parts);
  if (!stretches.length) throw new Error(`${file}: no samples`);
  say(`${file}: ${sampleCount(stretches)} samples in ${stretches.length} stretches, ${durationMs(stretches) / 1000} s`);
  if (where === 'host' && v.check && !parts[0].rows) throw new Error(`${file} has no rows of a watch to compare with`);
  const start = stretches[0].at * 20;
  const rows = where === 'host' ? runParts(parts, v.seen && seenBy(v.seen)) :
    where === 'watch' ? await runWatch(stretches, { speed, port: Number(v.port) }) :
      runQemu(stretches, v.build, { speed, at: at.filter(([ms]) => ms >= start), before: at.filter(([ms]) => ms < start).map(([, l]) => l) });
  if (v.out) writeFileSync(v.out, formatRows(rows));
  else process.stdout.write(formatRows(rows));
  say(`${where}: ${describe(rows)}`);
  if (!v.check) return 0;
  if (where !== 'host') return differ(rows, runHost(stretches, rows), [where, 'host']) ? 1 : 0;
  const recorded = numbered(parts.flatMap((p) => p.rows));
  say(`recorded: ${describe(recorded)}`);
  return differ(coarse(recorded, stretches), coarse(rows, stretches), ['recorded', 'host']) ? 1 : 0;
}

main().then((status) => { process.exitCode = status; }, (e) => {
  say(`replay.mjs: ${e.message}`);
  process.exitCode = 1;
});
