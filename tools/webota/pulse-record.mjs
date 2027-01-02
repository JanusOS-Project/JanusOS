#!/usr/bin/env node
// SPDX-License-Identifier: GPL-3.0-only
/*
 * Copyright (c) 2026 Troy Mitchell <me@troy-y.org>
 *
 * The watch's recorder of light and movement (docs/architecture/heart-rate.md, "The recording"),
 * for an image in RAM with main/pulse_record.conf.
 *
 *   pulse-record.mjs record FILE.csv [--minutes N]
 *       begin a recording of N minutes, 20 if not said and at most, wait for its end and write it
 *   pulse-record.mjs start [--minutes N] | status | stop
 *       the same by hand: the watch goes on by itself, also out of reach
 *   pulse-record.mjs fetch FILE.csv
 *       write what there is, of a recording that still runs too
 *   pulse-record.mjs show FILE.csv
 *       how long it is, how much of it on skin, and what is missing
 *   pulse-record.mjs convert FILE.csv LINES.txt [--script]
 *       the command lines that load it into an image with main/replay.conf, and "replay start" plays
 *       it. With --script as a script has them for QEMU (ports/mps2/bridge/bridge.c)
 *
 * It reaches the watch through the web page that is open and connected in the Chrome with DevTools on
 * --port PORT (9333), as cdp/walk.mjs leaves it. What a wearer's wrist gave is the wearer's: FILE.csv
 * never goes into a repository. Exits 1 if something failed, and 2 for a wrong command line.
 */
import { readFileSync, renameSync, writeFileSync } from 'node:fs';
import { parseArgs } from 'node:util';

import { sleep } from './cdp/cdp.mjs';
import { counter, withWatch } from './cdp/watch.mjs';
import { describe, fetchPulse, fromStart, parseCsv, pulseStatus, recorded, replayLines, startPulse, stopPulse, toCsv } from './src/pulse-record.js';

const USAGE = `usage: pulse-record.mjs record FILE.csv [--minutes N] [--port PORT]
       pulse-record.mjs start [--minutes N] | status | stop [--port PORT]
       pulse-record.mjs fetch FILE.csv [--port PORT]
       pulse-record.mjs show FILE.csv
       pulse-record.mjs convert FILE.csv LINES.txt [--script]`;
// The command, and how many files it takes
const COMMANDS = { record: 1, start: 0, status: 0, stop: 0, fetch: 1, show: 1, convert: 2 };
const MOST = 20;

const say = (text) => console.error(text);
const showStatus = (s) => console.log(Object.entries(s).map(([k, v]) => `${k}=${v}`).join(' '));

// Never half a file
function save(file, text) {
  writeFileSync(`${file}.part`, text);
  renameSync(`${file}.part`, file);
}

async function fetchTo(run, file) {
  const began = Date.now();
  const { ago, error } = await pulseStatus(run);
  if (ago === undefined) throw new Error(error ? `the sensor failed before the first second: error ${error}` : 'nothing is recorded');
  const { rows, lines, bytes } = await fetchPulse(run, { sleep, say, progress: counter('read: second') });
  const seconds = fromStart(rows);
  save(file, toCsv(seconds, { began: new Date(began - ago).toISOString(), error }));
  say(`${file}: ${bytes} bytes in ${lines} answers, ${((Date.now() - began) / 1000).toFixed(1)} s`);
  if (error) say(`the sensor failed after ${seconds.length} s: error ${error}`);
  for (const line of describe(seconds)) say(line);
}

async function record(run, file, minutes) {
  await startPulse(run, minutes);
  say(`recording ${minutes} min. The watch does it by itself: if this is stopped, "fetch" writes the file`);
  const show = counter('recorded: second');
  await recorded(run, { sleep, say, progress: (s) => show(s.seconds, s.of) });
  await fetchTo(run, file);
}

async function onWatch(run, what, file, minutes) {
  if (what === 'record') return record(run, file, minutes);
  if (what === 'fetch') return fetchTo(run, file);
  if (what === 'start') await startPulse(run, minutes);
  if (what === 'stop') await stopPulse(run);
  showStatus(await pulseStatus(run));
}

async function main() {
  let args;
  try {
    args = parseArgs({ allowPositionals: true, options: { port: { type: 'string', default: '9333' },
      minutes: { type: 'string', default: String(MOST) }, script: { type: 'boolean' } } });
  } catch (e) {
    return say(`pulse-record.mjs: ${e.message}\n${USAGE}`), 2;
  }
  const { values: v, positionals: [what, ...files] } = args;
  const minutes = Number(v.minutes);
  if (!Object.hasOwn(COMMANDS, what ?? '') || files.length !== COMMANDS[what]) return say(USAGE), 2;
  if (!Number.isInteger(minutes) || minutes < 1 || minutes > MOST) return say(`pulse-record.mjs: 1 to ${MOST} minutes`), 2;
  if (what === 'show' || what === 'convert') {
    const { notes, seconds } = parseCsv(readFileSync(files[0], 'utf8'));
    for (const line of [...Object.entries(notes).map(([k, n]) => `${k}=${n}`), ...describe(seconds)]) console.log(line);
    if (what === 'convert') save(files[1], `${replayLines(seconds).map((l) => (v.script ? `x ${l}` : l)).join('\n')}\n`);
    return 0;
  }
  await withWatch(Number(v.port), 'Recording light and movement', (run) => onWatch(run, what, files[0], minutes));
  return 0;
}

main().then((status) => { process.exitCode = status; }, (e) => {
  say(`pulse-record.mjs: ${e.message}`);
  process.exitCode = 1;
});
