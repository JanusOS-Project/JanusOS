#!/usr/bin/env node
// SPDX-License-Identifier: GPL-3.0-only
/*
 * Copyright (c) 2026 Troy Mitchell <me@troy-y.org>
 *
 * The watch's recorder of movement and touches (docs/architecture/motion-recording.md), for a build
 * with main/record.conf.
 *
 *   motion-record.mjs watch [COMMAND...]
 *       give the watch "record COMMAND", such as check, start, stop or erase 704-793, wait for it to
 *       be done and show its state
 *   motion-record.mjs export FILE.rec [--memory]
 *       read the recording in the flash, or the one in memory, with a check of each block. FILE.rec
 *       is written after each block: the same line again goes on with it, and fetches what a
 *       recording still running has added
 *   motion-record.mjs show FILE.rec [--samples FILE.csv] [--marks FILE.csv] [--rows FILE.csv]
 *       what is in it: the samples as "ms,x,y,z", the touches, keys, turns of the crown, changes of
 *       the panel, the battery and the clock as "ms,time,kind,a,b,c", and what the watch made of the
 *       samples as replay.mjs has it, all on one time
 *
 * watch and export reach the watch through the web page that is open and connected in the Chrome
 * with DevTools on --port PORT (9333), as cdp/walk.mjs leaves it. replay.mjs host FILE.rec replays it.
 * Exits 1 if something failed, and 2 for a wrong command line.
 */
import { existsSync, readFileSync, renameSync, writeFileSync } from 'node:fs';
import { parseArgs } from 'node:util';

import { sleep } from './cdp/cdp.mjs';
import { counter, withWatch } from './cdp/watch.mjs';
import { BLOCK, describe, exportRecord, marksCsv, numbered, oneReplay, parseRecord, recorderStatus, samplesCsv,
  settled, toReplay } from './src/motion-record.js';
import { formatRows } from './src/replay.js';

const USAGE = `usage: motion-record.mjs watch [COMMAND...] [--port PORT]
       motion-record.mjs export FILE.rec [--memory] [--port PORT]
       motion-record.mjs show FILE.rec [--samples FILE.csv] [--marks FILE.csv] [--rows FILE.csv]`;

const say = (text) => console.error(text);

const showStatus = ({ report, ...s }) =>
  console.log([Object.entries(s).map(([k, v]) => `${k}=${v}`).join(' '), ...report].join('\n'));

async function command(run, words) {
  if (words.length) {
    const line = ['record', ...words].join(' ');
    // Another job, as after a start of the watch
    await settled(run, sleep);
    const [r] = await run([line]);
    if (r.ret < 0) throw new Error(`"${line}": error ${r.ret}`);
    await settled(run, sleep);
  }
  showStatus(await recorderStatus(run));
}

// Never half a file
function save(file, bytes) {
  writeFileSync(`${file}.part`, bytes);
  renameSync(`${file}.part`, file);
}

async function exportTo(run, file, memory) {
  const have = existsSync(file) ? new Uint8Array(readFileSync(file)) : undefined;
  const began = Date.now();
  const show = counter('read: byte');
  const { bytes, blocks, read } = await exportRecord(run, { have, memory, sleep, save: (b) => save(file, b),
    progress: (i, n, done, size) => show(i * BLOCK + done, i + 1 === n ? i * BLOCK + size : n * BLOCK) });
  save(file, bytes);
  say(`${file}: ${blocks.length} blocks, ${read} of them read in ${Math.round((Date.now() - began) / 1000)} s`);
  for (const line of describe(parseRecord(bytes))) say(line);
}

function show(file, { samples, marks, rows }) {
  const record = parseRecord(new Uint8Array(readFileSync(file)));
  console.log(`${record.pages} pages, ${record.wrong} damaged`);
  for (const line of describe(record)) console.log(line);
  const parts = toReplay(record);
  if (samples) writeFileSync(samples, samplesCsv(oneReplay(parts)));
  if (marks) writeFileSync(marks, marksCsv(record));
  if (rows) writeFileSync(rows, formatRows(numbered(parts.flatMap((p) => p.rows))));
}

async function main() {
  let args;
  try {
    args = parseArgs({ allowPositionals: true, options: { port: { type: 'string', default: '9333' }, memory: { type: 'boolean' },
      samples: { type: 'string' }, marks: { type: 'string' }, rows: { type: 'string' } } });
  } catch (e) {
    return say(`motion-record.mjs: ${e.message}\n${USAGE}`), 2;
  }
  const { values: v, positionals: [what, ...rest] } = args;
  if (!['watch', 'export', 'show'].includes(what) || (what !== 'watch' && rest.length !== 1)) return say(USAGE), 2;
  if (what === 'show') show(rest[0], v);
  else if (what === 'export') await withWatch(Number(v.port), 'Reading the recording', (run) => exportTo(run, rest[0], v.memory));
  else await withWatch(Number(v.port), 'Asking the recorder', (run) => command(run, rest));
  return 0;
}

main().then((status) => { process.exitCode = status; }, (e) => {
  say(`motion-record.mjs: ${e.message}`);
  process.exitCode = 1;
});
