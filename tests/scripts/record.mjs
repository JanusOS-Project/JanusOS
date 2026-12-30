// SPDX-License-Identifier: GPL-3.0-only
/*
 * Copyright (c) 2026 Troy Mitchell <me@troy-y.org>
 *
 * The recorder in the whole firmware in QEMU (docs/architecture/motion-recording.md): movement is
 * replayed, with touches and changes of the screen among it, and recorded into the flash; the power
 * is cut; the next start goes on with the recording by itself. It is exported as from a watch, is
 * what was replayed to the last sample, and gives the same rows again on this machine. The flash
 * outside the window stays as it was in every byte.
 *
 *   record.mjs BUILD PYTHON    a build directory of main/ for QEMU with main/replay.conf and
 *                              main/record.conf, recording (CONFIG_JANUS_RECORD_DAY), and the
 *                              Python that builds it
 */
import assert from 'node:assert/strict';
import { spawnSync } from 'node:child_process';
import { closeSync, copyFileSync, mkdtempSync, openSync, readFileSync, rmSync, writeFileSync, writeSync } from 'node:fs';
import { tmpdir } from 'node:os';
import { join } from 'node:path';

import { BLOCK, coarse, describe, exportRecord, numbered, parseRecord, PIECE, toReplay } from '../../tools/webota/src/motion-record.js';
import { bridgeScript, compareRows, parseRecording, parseRows, summary } from '../../tools/webota/src/replay.js';
import { ROOT, runHost } from '../../tools/webota/src/replay-host.js';
import { movement } from '../../tools/webota/test/movement.mjs';

const [build, python] = process.argv.slice(2);
// The user partition and its file system (boards/janus/janus-sim.dtsi, main/fstab.dtsi), the window
const USER_AT = 0x2ea0000, USER_SIZE = 0x4d60000;
const FIRST = 704, LAST = 793;
// The fake NAND's file (janus/drivers/sim_nand_file.h): data, spare bytes, then the meta, whose
// bitmaps say which blocks are worn and which pages are written
const PAGES = 65536, SPARE = 128, DATA = PAGES * 2048, WRITTEN = DATA + PAGES * SPARE + 64 + 1024 / 8;

function run(program, args, opts = {}) {
  const r = spawnSync(program, args, { encoding: 'utf8', maxBuffer: 1 << 28, ...opts });
  if (r.error || r.status !== 0) throw new Error(`${program}: ${r.error?.message ?? r.status}\n${(r.stderr + r.stdout).slice(-3000)}`);
  return r.stdout;
}

// A chip as another image left it: /sys as this one's, and a user file system with files in it
function makeFlash(dir) {
  const flash = join(dir, 'flash.bin'), user = join(dir, 'user.img');
  const file = join(ROOT, 'main/record.conf');
  run(python, [join(ROOT, 'tools/mksys.py'), '--out', user, '--size', USER_SIZE, '--block', BLOCK, '--read', 2048, '--prog', 2048,
    '--cache', 2048, '--lookahead', 32, '--block-cycles', 512, `settings/run=${file}`, `diary=${join(build, 'zephyr/zephyr.map')}`].map(String));
  // As the plain bytes of the flash, which the tool makes a chip of
  const image = readFileSync(user);
  const fd = openSync(flash, 'w');
  writeSync(fd, image, 0, image.length, USER_AT);
  closeSync(fd);
  const [size, at, length] = ['FLASH_SIZE', 'OFFSET', 'SIZE'].map((n) =>
    readFileSync(join(build, 'sys_layout.h'), 'utf8').match(new RegExp(`JANUS_SYS_${n} (\\w+?)u`))[1]);
  run(join(build, 'sysflash/janus_sysflash'), [flash, size, join(build, 'sys.img'), at, length]);
  return flash;
}

// What is on the chip outside the window: which pages are written, and what is in those
function outside(file) {
  const all = readFileSync(file);
  const pages = new Map();
  for (let n = 0; n < PAGES; n++) {
    if (n >= FIRST * 64 && n < (LAST + 1) * 64) continue;
    if (all[WRITTEN + (n >> 3)] >> (n & 7) & 1)
      pages.set(n, Buffer.concat([all.subarray(n * 2048, (n + 1) * 2048), all.subarray(DATA + n * SPARE, DATA + (n + 1) * SPARE)]));
  }
  return pages;
}

function boot(dir, flash, name, lines) {
  const script = join(dir, `${name}.bridge`);
  writeFileSync(script, `${lines.join('\n')}\n`);
  return run(join(build, 'bridge/janus_bridge'), ['--script', script, '--flash', flash, join(build, 'zephyr/zephyr.elf')]).replaceAll('\r', '');
}

const stretches = parseRecording(movement());
const screen = (on) => `x dc set system/screen state=${on}`;

async function main(dir) {
  const flash = makeFlash(dir);
  const before = join(dir, 'before.bin');
  copyFileSync(flash, before);

  const replay = bridgeScript(stretches, { at: [[15000, 'p 200 200'], [15100, 'm 210 190'], [15200, 'm 230 150'], [15300, 'r'],
    [20000, screen(0)], [30000, 'x crown 2'], [39000, screen(1)], [60000, screen(0)]] }).split('\n');
  const first = boot(dir, flash, 'first', [replay[0], 'until 20000 record: refused:', 'x record start', 'until 20000 record: session 1', ...replay.slice(1)]);
  const played = parseRows(first);
  assert.ok(played.length > 20, `${played.length} rows`);
  // The power goes with the last page unfinished

  // The end of a line's answer is not to be told from the next one's beginning but by its order
  const asked = [`record sum ${FIRST}`, ...Array.from({ length: Math.ceil(BLOCK / PIECE) }, (_, i) => `record read ${FIRST} ${i * PIECE}`)];
  const second = boot(dir, flash, 'second', ['until 20000 record: session 2', 'wait 3000', 'x record', 'x record stop', 'wait 1000', 'x record',
    ...asked.map((l) => `x ${l}`), 'x echo all read', 'until 20000 all read', 'x record erase 704-792', `x record erase ${FIRST}-${LAST}`,
    'until 20000 record: erase:', 'wait 500', `x record sum ${FIRST}`, 'x record', 'x echo all done', 'until 20000 all done']);
  const states = second.split('\n').filter((l) => /^state=/.test(l));
  assert.match(states[0], /^state=recording .*to=flash .*session=2 /);
  assert.match(states[1], /^state=idle .*ended=stopped session=2 .*waiting=0 lost=0 errors=0 .*flash=704$/);
  assert.match(second, /record: error -22/);
  assert.match(second, /record: erase: 1 blocks erased, 90 blank/);
  assert.match(states[2], /flash=none/);

  // The page's side of an export, with the answers in their order
  const sums = second.match(/^block=704 .*$/gm);
  const pieces = second.split('\n').filter((l) => /^[A-Za-z0-9+/]{100,}=*$/.test(l));
  assert.deepEqual([sums.length, pieces.length], [2, asked.length - 1]);
  assert.match(sums[1], /pages=0 /);
  const answers = new Map(asked.map((l, i) => [l, `${i ? pieces[i - 1] : sums[0]}\n`]));
  answers.set('record', `${states[1]}\n`);
  const { bytes } = await exportRecord(async (lines) => lines.map((l) => ({ ret: 0, output: answers.get(l) })), { sleep: async () => {} });
  const file = join(dir, 'day.rec');
  writeFileSync(file, bytes);
  const record = parseRecord(bytes);
  for (const line of describe(record)) console.log(line);
  assert.deepEqual(record.sessions.map((s) => [s.session, s.ended, s.missing, s.lost]), [[1, false, 0, 0], [2, true, 0, 0]]);
  const kinds = new Set(record.sessions.flatMap((s) => s.marks.map((m) => m.kind)));
  for (const kind of ['start', 'panel', 'touch', 'crown', 'battery', 'outcome', 'stop']) assert.ok(kinds.has(kind), `no ${kind}`);

  // The replay began with a reset: its part, to the last page that was stored
  const parts = toReplay(record);
  const part = parts.find((p) => p.stretches.length > 1);
  const origin = part.stretches[0].at - stretches[0].at;
  const given = new Map(stretches.flatMap((s) => s.frames.map((mg, i) => [s.at + i, mg])));
  let same = 0;
  for (const s of part.stretches)
    s.frames.forEach((mg, i) => {
      // Between two stretches the sensor holds the last pose until the watch parks
      const mine = given.get(s.at + i - origin);
      if (!mine) return;
      assert.deepEqual(mg, mine, `sample ${s.at + i - origin}`);
      same++;
    });
  assert.ok(same > given.size / 2, `${same} samples of ${given.size}`);
  const rows = part.rows.map((r) => ({ ...r, ms: r.ms - origin * 20, extra: r.kind === 'lower' ? r.extra - origin * 20 : r.extra }));
  assert.ok(rows.length > played.length / 2, `${rows.length} of ${played.length} rows`);
  assert.deepEqual(compareRows(rows, played.slice(0, rows.length)), []);
  // And it gives them again on this machine
  const again = runHost(part.stretches, part.seen);
  assert.deepEqual(compareRows(coarse(part.rows, part.stretches), coarse(again, part.stretches)), []);
  console.log(`${same} samples of ${given.size}, ${rows.length} rows of ${played.length}, ${JSON.stringify(summary(numbered(rows)))}`);
  run(process.execPath, [join(ROOT, 'tools/webota/replay.mjs'), 'host', file, '--check', '-o', join(dir, 'rows.csv')]);

  const was = outside(before), is = outside(flash);
  assert.ok(was.size > 1000, `${was.size} pages outside the window`);
  assert.deepEqual([...is.keys()], [...was.keys()]);
  for (const [n, page] of was) assert.ok(page.equals(is.get(n)), `page ${n % 64} of block ${n >> 6} has changed`);
  console.log(`record: the same, and ${was.size} pages outside the window untouched`);
}

const dir = mkdtempSync(join(tmpdir(), 'record-'));
try {
  await main(dir);
} finally {
  rmSync(dir, { recursive: true, force: true });
}
