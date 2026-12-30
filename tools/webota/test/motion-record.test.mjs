// SPDX-License-Identifier: GPL-3.0-only
/*
 * Copyright (c) 2026 Troy Mitchell <me@troy-y.org>
 *
 * The recorder's pages read on this machine: written by the watch's own packing
 * (tools/replay/record_tool.c), exported from a stand-in for the command "record", and replayed.
 * tests/scripts/record.mjs does it with the firmware in QEMU.
 */
import assert from 'node:assert/strict';
import { mkdtempSync, rmSync } from 'node:fs';
import { tmpdir } from 'node:os';
import { join } from 'node:path';
import test, { after } from 'node:test';

import { BLOCK, PAGE, PIECE, blockList, coarse, describe, exportRecord, isRecord, marksCsv, numbered, oneReplay, parsePage,
  parseRecord, samplesCsv, settled, toReplay } from '../src/motion-record.js';
import { crc32 } from '../src/protocol.js';
import { compareRows, parseRecording, summary } from '../src/replay.js';
import { buildHost, buildRecorder, haveSources, runHost, writeRecord } from '../src/replay-host.js';
import { LINE_MAX } from '../src/shell.js';
import { movement } from './movement.mjs';

const dir = mkdtempSync(join(tmpdir(), 'record-'));
after(() => rmSync(dir, { recursive: true, force: true }));
const recorder = buildRecorder(dir);

const NEXT = 0, RESET = 1, RESUME = 2, AGAIN = 3;
const START = 1, CLOCK = 2, PANEL = 3, TOUCH = 4, OUTCOME = 8;
const bytes = (...parts) => parts.map(([value, size]) => {
  const b = Buffer.alloc(4);
  b.writeInt32LE(value | 0);
  return b.toString('hex').slice(0, size * 2);
}).join('');
const batch = (join, ms, mg) => `batch ${join} ${ms} ${mg.flat().join(' ')}`;
const mark = (kind, ms, ...parts) => `mark ${kind} ${ms} ${bytes(...parts) || '-'}`;
const clock = (ms, epoch, offset) => mark(CLOCK, ms, [epoch, 4], [offset, 2]);
const outcome = (kind, ms, value = 0, extra = 0) => mark(OUTCOME, ms, [kind, 2], [value, 2], [extra, 4]);
const lying = (n) => Array.from({ length: n }, () => [0, 0, 1000]);

function* random(seed) {
  for (let x = seed; ;) {
    x = (x * 1103515245 + 12345) % 2147483648;
    yield x / 2147483648;
  }
}

// A sample of each kind of movement, and what no arm does
const KINDS = {
  still: () => [12, -3, 1001],
  noise: (i, r) => [1000 + Math.round(r() * 20), Math.round(r() * 20) - 10, Math.round(r() * 20)],
  swing: (i) => [0, 1, 2].map((k) => Math.round(1500 * Math.sin(i / 7 + k)) || 0),
  extremes: (i) => (i % 2 ? [32767, -32768, 0] : [-32768, 32767, -1]),
  anything: (i, r) => [0, 1, 2].map(() => Math.floor(r() * 65536) - 32768),
};

for (const [name, make] of Object.entries(KINDS)) {
  test(`what the watch packs comes out again: ${name}`, () => {
    const g = random(3), r = () => g.next().value;
    const lines = [], told = [];
    let ms = 5000;
    for (let i = 0; told.length < 6000; i++) {
      // Batches of any length, with boundaries and corrections of the time among them
      const join = i === 0 || r() < 0.02 ? RESET : r() < 0.02 ? RESUME : NEXT;
      if (join !== NEXT) ms += 20 * Math.floor(r() * 1000);
      else if (r() < 0.05) ms += r() < 0.5 ? 11 : -11;
      const mg = Array.from({ length: 1 + Math.floor(r() * 32) }, (_, k) => make(told.length + k, r));
      lines.push(batch(join, ms, mg));
      if (r() < 0.1) lines.push(mark(TOUCH, ms + 5, [1, 1], [-i, 2], [i, 2]));
      mg.forEach((v, k) => told.push({ ms: ms + k * 20, mg: v, join: k ? NEXT : join }));
      ms += mg.length * 20;
    }
    const all = writeRecord(recorder, [...lines, 'stop']);
    assert.ok(isRecord(all));
    const record = parseRecord(all);
    assert.equal(record.wrong, 0);
    assert.equal(record.sessions.length, 1);
    const [s] = record.sessions;
    assert.deepEqual([s.session, s.missing, s.lost, s.ended, s.full], [1, 0, 0, true, false]);
    const read = s.blocks.flatMap((b) => b.mg.map((mg, k) => ({ ms: b.ms + k * 20, mg, join: k ? 'next' : b.join })));
    assert.equal(read.length, told.length);
    read.forEach((x, i) => {
      assert.deepEqual([x.ms, x.mg], [told[i].ms, told[i].mg]);
      const want = ['next', 'reset', 'resume'][told[i].join];
      // A block and a page may begin anywhere
      assert.ok(x.join === want || (want === 'next' && x.join === 'again'), `${want} came out as ${x.join}`);
    });
    const touches = lines.filter((l) => l.startsWith('mark'));
    assert.equal(s.marks.length, touches.length);
    // Each page by itself, as after a loss of all the others
    for (let at = 0; at < record.pages * PAGE; at += PAGE) assert.ok(parsePage(all.subarray(at, at + PAGE)).blocks.length);
  });
}

// Pages of a second of movement each, more or less
function day({ sessions = 1, seconds = 600, end = 'cut' } = {}) {
  const lines = [];
  const g = random(5), r = () => g.next().value;
  for (let s = 0; s < sessions; s++) {
    lines.push(`mark ${START} 1000 ${Buffer.from('v1-2').toString('hex')}`, clock(1000, 1800000000 + s * 7200, 480));
    for (let i = 0; i < seconds; i++)
      lines.push(batch(i ? NEXT : RESET, 2000 + i * 1000, Array.from({ length: 50 }, (_, k) => KINDS.noise(k, r))));
    lines.push(end);
  }
  return lines;
}

test('a cut takes the page that was begun; the next session is behind it, at its own time', () => {
  const all = writeRecord(recorder, day({ sessions: 3 }));
  const record = parseRecord(all);
  assert.deepEqual(record.sessions.map((s) => s.session), [1, 2, 3]);
  for (const s of record.sessions) {
    const samples = s.blocks.reduce((n, b) => n + b.mg.length, 0);
    assert.ok(samples > 28500 && samples < 30000, `${samples} samples`);
    assert.deepEqual([s.version, s.ended, s.missing], ['v1-2', false, 0]);
  }
  // Two hours apart by the clock
  const parts = toReplay(record);
  assert.deepEqual(parts.map((p) => p.stretches.length), [1, 1, 1]);
  const at = parts.map((p) => p.stretches[0].at);
  assert.deepEqual([at[1] - at[0], at[2] - at[1]], [360000, 360000]);
  assert.match(describe(record)[1], /^session 2: \d+ samples \(0\.1\d h\).*cut off$/);
});

test('pages that a cut has torn, that are lost, or are something else', () => {
  const all = writeRecord(recorder, day({ end: 'stop' }));
  const whole = parseRecord(all);
  assert.ok(whole.pages > 20);
  const torn = all.slice();
  torn[3 * PAGE + 100] ^= 4;
  torn.fill(0xff, 5 * PAGE, 7 * PAGE);
  torn.fill(0x55, 9 * PAGE, 10 * PAGE);
  const record = parseRecord(torn);
  assert.deepEqual([record.pages, record.wrong, record.sessions[0].missing], [whole.pages - 4, 2, 4]);
  // What is left is where it was: the holes are gaps
  const csv = (r) => samplesCsv(oneReplay(toReplay(r))).trim().split('\n');
  const before = new Set(csv(whole)), left = csv(record);
  assert.ok(left.length < before.size && left.every((l) => before.has(l)));
  assert.equal(toReplay(record)[0].stretches.length, 4);
  assert.throws(() => parseRecord(new Uint8Array(4 * PAGE).fill(0xff)), /no page/);
  assert.throws(() => parseRecord(new Uint8Array(PAGE)), /no page/);
});

test('a later version of the format is said to be one', () => {
  const all = writeRecord(recorder, day({ seconds: 60 }));
  all[4] = 2;
  const v = new DataView(all.buffer);
  v.setUint32(28, crc32(all.subarray(32, PAGE), crc32(all.subarray(0, 28))), true);
  assert.throws(() => parseRecord(all), /version 2, not 1/);
});

test('a replay\'s time: parks, lost samples, corrections and what the watch made of it', () => {
  const lines = [
    batch(RESET, 10003, lying(10)),
    outcome(0, 10003), outcome(2, 10003, 1), outcome(3, 10003, 1, 10003),
    // The sensor runs slow: corrected by half a period, no gap
    batch(NEXT, 10214, lying(10)),
    outcome(7, 10394, 2),
    // Parked for some seconds
    batch(RESUME, 20214, lying(10)), outcome(1, 20214, 0, 9800),
    outcome(3, 20214, 0, 15000), outcome(4, 20254), outcome(5, 20314, 0, 20274),
    // Samples lost: the collector starts over
    batch(RESET, 21000, lying(10)), outcome(0, 21000, 0, 600), outcome(7, 21180, 3),
    'stop'];
  const parts = toReplay(parseRecord(writeRecord(recorder, lines)));
  assert.deepEqual(parts.map((p) => p.stretches.map((s) => [s.at, s.frames.length])), [[[0, 20], [511, 10]], [[550, 10]]]);
  assert.deepEqual(parts[0].rows.map((r) => [r.ms, r.kind, r.value, r.extra]), [
    [0, 'reset', 0, 0], [0, 'wrist', 1, 0], [0, 'screen', 1, 0], [380, 'steps', 2, 0], [10220, 'resume', 0, 9820],
    [10220, 'screen', 0, 0], [10260, 'raise', 0, 0], [10320, 'lower', 0, 10280]]);
  // The second part begins with what still held
  assert.deepEqual(parts[1].seen.map((r) => [r.ms, r.kind, r.value]), [[11000, 'wrist', 1], [11000, 'screen', 0]]);
  assert.deepEqual(parts[1].rows.map((r) => [r.ms, r.kind, r.value]), [[11000, 'reset', 0], [11180, 'steps', 3]]);
  // The same samples as CSV are the same stretches
  const all = oneReplay(parts);
  assert.deepEqual(parseRecording(samplesCsv(all)), all);
  assert.deepEqual(coarse(parts.flatMap((p) => p.rows), all).map((r) => [r.ms, r.kind, r.value]),
    [[0, 'steps', 2], [11000, 'steps', 3], [10260, 'raise', 0], [10320, 'lower', 0]]);
});

test('what came of samples that a cut took is left out', () => {
  // The step is in the page that was finished, its samples were on their way to the next one
  const lines = [batch(RESET, 1000, lying(10)), batch(AGAIN, 1200, lying(10)), outcome(7, 1380, 1), outcome(7, 1580, 2), outcome(3, 1600, 1, 1550), 'stop'];
  const [part] = toReplay(parseRecord(writeRecord(recorder, lines)));
  assert.deepEqual(part.rows.map((r) => [r.ms, r.kind, r.value]), [[380, 'steps', 1], [380, 'screen', 1]]);
});

test('a comparison leaves out what a cut makes uncertain', () => {
  const row = (ms, kind, value = 0) => ({ ms, kind, value, extra: 0 });
  const rows = [row(380, 'steps', 2), row(500, 'raise'), row(10200, 'steps', 3), row(10780, 'raise'), row(10800, 'lower')];
  const stretches = (cut) => [{ at: 0, frames: lying(30) }, { at: 510, frames: lying(40), cut }];
  const left = (cut) => coarse(rows, stretches(cut)).map((r) => [r.ms, r.kind]);
  assert.deepEqual(left(false), [[0, 'steps'], [10200, 'steps'], [500, 'raise'], [10780, 'raise'], [10800, 'lower']]);
  assert.deepEqual(left(true), [[0, 'steps'], [500, 'raise'], [10780, 'raise']]);
  // Stopped, or broken off
  for (const end of ['stop', 'cut'])
    assert.equal(!!toReplay(parseRecord(writeRecord(recorder, day({ seconds: 60, end }))))[0].stretches.at(-1).cut, end === 'cut');
});

test('the marks as text, in local time', () => {
  const lines = [batch(RESET, 1000, lying(10)), clock(61000, 1800000000, -90), mark(PANEL, 62000, [1, 1], [4, 1]),
    mark(TOUCH, 62500, [1, 1], [-3, 2], [200, 2]), mark(6, 62600, [1, 1], [0, 1]), mark(7, 62700, [81, 1], [1, 1], [4012, 2]), 'stop'];
  assert.deepEqual(marksCsv(parseRecord(writeRecord(recorder, lines))).split('\n').slice(0, 6), [
    'ms,time,kind,a,b,c',
    '60000,2027-01-15T06:30:00.000,clock,1800000000,-90,',
    '61000,2027-01-15T06:30:01.000,panel,1,wrist,',
    '61500,2027-01-15T06:30:01.500,touch,1,-3,200',
    '61600,2027-01-15T06:30:01.600,key,crown,0,',
    '61700,2027-01-15T06:30:01.700,battery,81,charging,4012']);
});

test('the minute that the clock tells may have begun before the watch', () => {
  const lines = [`mark ${START} 1000 00`, clock(2 ** 32 - 20000, 1800000000, 0), batch(RESET, 1000, lying(10)), mark(PANEL, 2000, [1, 1], [4, 1]), 'stop'];
  assert.match(marksCsv(parseRecord(writeRecord(recorder, lines))), /^1000,2027-01-15T08:00:22\.000,panel,1,wrist,$/m);
});

// The command "record" as the watch answers it, over blocks of the flash that hold a recording
class FakeRecorder {
  constructor(recording, { first = 704, ruin = () => null } = {}) {
    Object.assign(this, { recording, first, ruin, lines: 0, busy: 2, sums: 0, pieces: 0 });
  }

  one(line) {
    assert.ok(line.length <= LINE_MAX);
    const [, what, block, offset] = line.split(' ');
    const blocks = Math.ceil(this.recording.length / BLOCK);
    if (!what)
      return `state=${this.busy-- > 0 ? 'busy' : 'idle'} job=none flash=${this.first}-${this.first + blocks - 1} memory=none\nchip: x\n`;
    const at = (Number(block) - this.first) * BLOCK;
    const all = new Uint8Array(BLOCK).fill(0xff);
    all.set(this.recording.subarray(at, at + BLOCK));
    if (what === 'sum') {
      this.sums++;
      let pages = BLOCK / PAGE;
      while (pages && all.subarray((pages - 1) * PAGE, pages * PAGE).every((b) => b === 0xff)) pages--;
      return `block=${block} pages=${pages} crc=${crc32(all.subarray(0, pages * PAGE)).toString(16).padStart(8, '0')}\n`;
    }
    this.pieces++;
    return `${Buffer.from(all.subarray(Number(offset), Number(offset) + PIECE)).toString('base64')}\n`;
  }

  run = async (lines) => lines.map((line) => {
    const ruined = this.ruin(this.lines++, line);
    if (ruined instanceof Error) throw ruined;
    return { ret: 0, cut: false, output: ruined ?? this.one(line) };
  });
}

const sleep = async () => {};
// Three blocks and a piece of the fourth, without the 0xff behind its last page
const long = () => {
  const all = writeRecord(recorder, day({ seconds: 8000, end: 'stop' }));
  const { pages } = parseRecord(all);
  assert.ok(pages > 3 * 64 && pages % 64);
  return { all, whole: all.subarray(0, pages * PAGE) };
};

test('an export, whole and again after the link broke', async () => {
  const { all, whole } = long();
  const w = new FakeRecorder(all);
  const got = await exportRecord(w.run, { sleep });
  assert.deepEqual(got.bytes, new Uint8Array(whole));
  assert.deepEqual([got.blocks.length, got.read], [Math.ceil(whole.length / BLOCK), got.blocks.length]);

  let saved = new Uint8Array(0);
  const breaks = new FakeRecorder(all, { ruin: (n) => (n === 200 ? new Error('no answer') : null) });
  await assert.rejects(exportRecord(breaks.run, { sleep, save: (b) => { saved = b.slice(); } }), /no answer/);
  assert.ok(saved.length >= BLOCK && saved.length % BLOCK === 0);
  const again = new FakeRecorder(all);
  const rest = await exportRecord(again.run, { sleep, have: saved });
  assert.deepEqual(rest.bytes, new Uint8Array(whole));
  assert.equal(rest.read, got.blocks.length - saved.length / BLOCK);
  // All there: only the sums are asked for
  const none = new FakeRecorder(all);
  assert.equal((await exportRecord(none.run, { sleep, have: whole })).read, 0);
  assert.equal(none.pieces, 0);
});

test('an export of a recording that has grown fetches what is new', async () => {
  const { all, whole } = long();
  const have = whole.slice(0, whole.length - 5 * PAGE);
  const w = new FakeRecorder(all);
  const got = await exportRecord(w.run, { sleep, have });
  assert.deepEqual(got.bytes, new Uint8Array(whole));
  assert.equal(got.read, 1);
  assert.ok(w.pieces <= Math.ceil(5 * PAGE / PIECE) + 1, `${w.pieces} pieces`);
});

test('an export of what came through wrong, or of a file of another recording', async () => {
  const { all, whole } = long();
  let once = true;
  const w = new FakeRecorder(all, { ruin: (n, line) => (once && line === 'record read 705 2976' ? (once = false, `${btoa('\0'.repeat(PIECE))}\n`) : null) });
  assert.deepEqual((await exportRecord(w.run, { sleep })).bytes, new Uint8Array(whole));
  const other = writeRecord(recorder, day({ seconds: 3000 }));
  assert.deepEqual((await exportRecord(new FakeRecorder(all).run, { sleep, have: other })).bytes, new Uint8Array(whole));
  const never = new FakeRecorder(all, { ruin: (n, line) => (line === 'record read 705 2976' ? `${btoa('\0'.repeat(PIECE))}\n` : null) });
  await assert.rejects(exportRecord(never.run, { sleep }), /block 705 comes out different/);
  const none = async () => [{ ret: 0, output: 'state=idle flash=none memory=none\n' }];
  await assert.rejects(exportRecord(none, { sleep }), /no recording in the flash/);
  await assert.rejects(exportRecord(none, { sleep, memory: true }), /no recording in the memory/);
  await assert.rejects(exportRecord(async () => [{ ret: -22, output: '' }], { sleep }), /"record": error -22/);
});

test('the blocks and the end of a job', async () => {
  assert.deepEqual(blockList('704-706,720'), [704, 705, 706, 720]);
  assert.deepEqual(blockList('none'), []);
  assert.throws(() => blockList('704,706,...'), /more pieces/);
  let slept = 0;
  const s = await settled(new FakeRecorder(new Uint8Array(PAGE)).run, async () => { slept++; });
  assert.deepEqual([s.state, s.flash, s.report], ['idle', '704-704', ['chip: x']]);
  assert.equal(slept, 2);
});

/*
 * What the watch would have written of a replay: the samples its collector read, in batches at some
 * uptime, and each row as a mark. While it was parked it read none, and where the recording has
 * none it read the last pose until it parked.
 */
const KIND_NAMES = ['reset', 'resume', 'wrist', 'screen', 'raise', 'lower', 'cancel', 'steps', 'turn', 'worn'];
function recordedAs(stretches, rows, uptime) {
  const given = new Map(stretches.flatMap((s) => s.frames.map((mg, i) => [s.at + i, mg])));
  const parks = rows.filter((r) => r.kind === 'resume').map((r) => [(r.ms - r.extra) / 20, r.ms / 20]);
  const lines = [], end = stretches.at(-1).at + stretches.at(-1).frames.length;
  let mg = null, join = RESET, held = [], first = 0;
  const flush = () => {
    if (held.length) lines.push(batch(join, uptime + first * 20, held));
    if (held.length) join = NEXT;
    held = [];
  };
  for (let at = stretches[0].at; at < end; at++) {
    mg = given.get(at) ?? mg;
    if (parks.some(([from, to]) => at >= from && at < to)) {
      flush();
      join = RESUME;
      continue;
    }
    if (!held.length) first = at;
    if (held.push(mg) === 10) flush();
  }
  flush();
  for (const r of rows) {
    const extra = r.kind === 'lower' || r.kind === 'screen' ? uptime + r.extra : r.extra;
    lines.push(outcome(KIND_NAMES.indexOf(r.kind), uptime + r.ms, r.value, extra));
  }
  return [...lines, 'stop'];
}

test('a recording replayed on this machine', { skip: !haveSources() && 'third_party/ is not there: west update' }, () => {
  const tool = buildHost(dir);
  const stretches = parseRecording(movement());
  const seen = [[0, 'wrist', 1], [0, 'screen', 1], [20000, 'screen', 0], [30000, 'worn', 1], [39000, 'screen', 1], [60000, 'screen', 0]]
    .map(([ms, kind, value], seq) => ({ seq, ms, kind, value, extra: 0 }));
  const rows = runHost(stretches, seen, tool);
  assert.ok(summary(rows).steps > 20 && summary(rows).raise >= 1);
  const parts = toReplay(parseRecord(writeRecord(recorder, recordedAs(stretches, rows, 71234))));
  assert.equal(parts.length, 1);
  assert.equal(parts[0].stretches.length, 1 + summary(rows).resume);
  assert.deepEqual(compareRows(numbered(parts[0].rows), rows), []);
  const again = runHost(parts[0].stretches, parts[0].seen, tool);
  assert.deepEqual(compareRows(again, rows), []);
  assert.deepEqual(compareRows(coarse(parts[0].rows, parts[0].stretches), coarse(again, parts[0].stretches)), []);
});
