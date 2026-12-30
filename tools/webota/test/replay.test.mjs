// SPDX-License-Identifier: GPL-3.0-only
/*
 * Copyright (c) 2026 Troy Mitchell <me@troy-y.org>
 *
 * Recorded movement for the watch: read from CSV, sent in lines to a stand-in for the command,
 * its rows read back and compared, and the same recording run by the watch's own C files on this
 * machine. tests/scripts/replay.mjs does it in QEMU.
 */
import assert from 'node:assert/strict';
import test from 'node:test';

import { bridgeScript, changeLines, checksum, compareRows, formatRows, loadRecording, parseRecording, parseRows,
  parseStatus, play, putLines, sampleCount, summary } from '../src/replay.js';
import { buildHost, haveSources, runHost, withDir } from '../src/replay-host.js';
import { crc32 } from '../src/protocol.js';
import { LINE_MAX } from '../src/shell.js';
import { movement } from './movement.mjs';

const csv = (rows) => ['ms,x,y,z', ...rows.map((r) => r.join(','))].join('\n');

test('a recording: names, comments and stretches', () => {
  const s = parseRecording('# a night\nms,x,y,z\n1000,1,-2,3\n1020,4,5,6\n\n# parked\n3000,7,8,9\n3020,0,0,1000\n');
  assert.deepEqual(s, [{ at: 50, frames: [[1, -2, 3], [4, 5, 6]] }, { at: 150, frames: [[7, 8, 9], [0, 0, 1000]] }]);
  assert.equal(sampleCount(s), 4);
  assert.deepEqual(parseRecording('0,1,2,3'), [{ at: 0, frames: [[1, 2, 3]] }]);
});

test('times that move by less than a sample are no gap, and one sample missing is', () => {
  const one = parseRecording(csv([[0, 0, 0, 0], [31, 1, 0, 0], [51, 2, 0, 0], [60, 3, 0, 0], [80, 4, 0, 0]]));
  assert.deepEqual(one.map((s) => [s.at, s.frames.length]), [[0, 5]]);
  const two = parseRecording(csv([[0, 0, 0, 0], [20, 1, 0, 0], [60, 2, 0, 0]]));
  assert.deepEqual(two.map((s) => [s.at, s.frames.length]), [[0, 2], [3, 1]]);
  // A sensor that runs fast has more samples than its time: the gap stays one
  const fast = parseRecording(csv([...[...Array(10).keys()].map((i) => [i * 15, 0, 0, 0]), [175, 1, 0, 0]]));
  assert.deepEqual(fast.map((s) => [s.at, s.frames.length]), [[0, 10], [11, 1]]);
});

test('no recording: other text, back in time, numbers of more than 16 bits, too late, none', () => {
  assert.throws(() => parseRecording('0,1,2,3\nhello'), /line 2/);
  assert.throws(() => parseRecording('0,1,2'), /line 1/);
  assert.throws(() => parseRecording('0,1,,3'), /line 1/);
  assert.throws(() => parseRecording('0,1,2.5,3'), /16 bits/);
  assert.throws(() => parseRecording('0,1,2,32768'), /16 bits/);
  assert.throws(() => parseRecording('100,1,2,3\n100,1,2,3'), /no sample after 100/);
  assert.throws(() => parseRecording('4294967300,1,2,3'), /later than/);
  assert.throws(() => parseRecording('ms,x,y,z\n'), /no samples/);
});

// The command as the watch answers it, in little: run(lines) as the page gives it
class FakeWatch {
  constructor({ room = 1000, rows = [], drop = () => false } = {}) {
    Object.assign(this, { size: room, rows, drop, frames: new Map(), state: 'empty', lines: 0, polls: 0 });
  }

  spans() {
    const at = [...this.frames.keys()];
    return at.filter((a, i) => a !== at[i - 1] + 1);
  }

  status(crc) {
    const end = Math.max(0, ...this.frames.keys()) + 1;
    let sum = 0;
    if (crc) {
      for (const [at, bytes] of this.frames) {
        if (!this.frames.has(at - 1)) sum = crc32(new Uint8Array(new Uint32Array([at]).buffer), sum);
        sum = crc32(bytes, sum);
      }
    }
    return `state=${this.state} samples=${this.frames.size} spans=${this.spans().length} room=${this.size - this.frames.size} ` +
      `end=${end} at=0 speed=1 rows=${this.rows.length} lost=0${crc ? ` crc=${(sum >>> 0).toString(16).padStart(8, '0')}` : ''}\n`;
  }

  one(line) {
    assert.ok(line.length <= LINE_MAX);
    const [, what, ...args] = line.split(' ');
    if (!what && this.state === 'running' && ++this.polls === 3) this.state = 'done';
    if (!what || what === 'check') return this.status(!!what);
    if (what === 'clear') this.frames.clear();
    if (what === 'start') this.state = 'running';
    if (what === 'rows') return formatRows(this.rows.slice(Number(args[0]), Number(args[0]) + 64));
    if (what === 'put') {
      const bytes = Uint8Array.from(atob(args[1]), (c) => c.charCodeAt(0));
      assert.equal(bytes.length % 6, 0);
      for (let i = 0; i < bytes.length / 6; i++) this.frames.set(Number(args[0]) + i, bytes.slice(i * 6, i * 6 + 6));
    }
    return '';
  }

  run = async (lines) => lines.map((line) => {
    if (this.drop(this.lines++)) throw new Error('no answer');
    return { ret: 0, cut: false, output: this.one(line) };
  });
}

const long = () => parseRecording(csv([...Array(300).keys()].map((i) => [i < 200 ? i * 20 : i * 20 + 5000, i - 150, -i * 100, 32767 - i])));

test('a recording loaded in lines, whole, and again where the link lost some', async () => {
  const s = long();
  for (const drop of [() => false, (n) => n === 5 || n === 9]) {
    const w = new FakeWatch({ drop });
    await loadRecording(w.run, s);
    assert.equal(w.frames.size, 300);
    assert.deepEqual(w.spans(), [0, 450]);
    assert.deepEqual([...new Int16Array(w.frames.get(450).buffer)], [50, -20000, 32567]);
    assert.equal(parseStatus(w.status(true)).crc, checksum(s));
  }
});

test('a recording that does not fit, a watch that stays away, another sum, an error of the command', async () => {
  await assert.rejects(loadRecording(new FakeWatch({ room: 299 }).run, long()), /300 samples, and room for 299/);
  await assert.rejects(loadRecording(new FakeWatch({ drop: (n) => n > 3 }).run, long()), /no answer/);
  const other = new FakeWatch();
  other.status = (crc) => new FakeWatch().status(crc);
  await assert.rejects(loadRecording(other.run, long()), /another recording/);
  await assert.rejects(loadRecording(async (lines) => lines.map(() => ({ ret: -22, output: '' })), long()), /"replay": error -22/);
});

test('a line has the longest position too, and none is over the limit', () => {
  const last = Math.floor(0xffffffff / 20) - 40;
  const lines = putLines(parseRecording(csv([...Array(40).keys()].map((i) => [(last + i) * 20, 1, 2, 3]))));
  assert.equal(lines.length, 2);
  assert.ok(lines.every((l) => l.length <= LINE_MAX));
});

const row = (seq, ms, kind, value = 0, extra = 0) => ({ seq, ms, kind, value, extra });

test('a replay played to its end, and its rows from several answers', async () => {
  const rows = [...Array(150).keys()].map((i) => row(i, i * 20, 'steps', 1));
  const w = new FakeWatch({ rows });
  let slept = 0;
  assert.deepEqual(await play(w.run, { sleep: async () => { slept++; } }), { rows, lost: 0 });
  assert.equal(slept, 2);
});

test('rows between other lines; one missing or of an unknown kind', () => {
  assert.deepEqual(parseRows('[    1.0] <inf> x: y\nseq,ms,kind,value,extra\n3,20,raise,0,0\nseq,ms,kind,value,extra\n4,40,steps,2,0\n'),
    [row(3, 20, 'raise'), row(4, 40, 'steps', 2)]);
  assert.throws(() => parseRows('3,20,raise,0,0\n5,40,steps,2,0'), /row 5 after row 3/);
  assert.throws(() => parseRows('3,20,jump,0,0'), /unknown kind/);
});

test('two runs compared: when a panel changed does not count, and the rest lines up again', () => {
  const a = [row(0, 0, 'screen', 1), row(1, 40, 'screen', 0, 33), row(2, 60, 'steps', 1), row(3, 100, 'raise'), row(4, 200, 'steps', 2)];
  assert.deepEqual(compareRows(a, structuredClone(a).map((r) => (r.kind === 'screen' ? { ...r, extra: 0 } : r))), []);
  const less = a.filter((r) => r.kind !== 'raise');
  assert.deepEqual(compareRows(a, less), [{ a: a[3], b: null }]);
  assert.deepEqual(compareRows(less, a), [{ a: null, b: a[3] }]);
  const other = a.map((r) => (r.seq === 4 ? { ...r, value: 3 } : r));
  assert.deepEqual(compareRows(a, other), [{ a: a[4], b: other[4] }]);
  assert.equal(compareRows(a, []).length, 5);
  assert.deepEqual(summary(a), { steps: 3, raise: 1, lower: 0, cancel: 0, resume: 0 });
});

test('the script for QEMU: the board gets its lines at their times', () => {
  const s = parseRecording(csv([[1000, 0, 0, 1000], [1020, 0, 0, 1000]]));
  const lines = bridgeScript(s, { before: ['x a'], at: [[1000, 'x b'], [1500, 'x c']] }).split('\n');
  const start = lines.indexOf('x replay start 1');
  assert.ok(lines.indexOf('x a') < lines.findIndex((l) => l.startsWith('x replay put')));
  assert.deepEqual(lines.slice(start + 1, start + 4), ['x b', 'wait 500', 'x c']);
  assert.throws(() => bridgeScript(s, { at: [[2000, 'x b'], [1500, 'x c']] }), /too early/);
});

test('what the rules see besides the samples', () => {
  assert.deepEqual(changeLines({ screen: false, wrist: true }), ['screen 0 0', 'wrist 0 1']);
  assert.deepEqual(changeLines([row(0, 0, 'wrist', 1), row(1, 20, 'steps', 1), row(2, 40, 'screen', 1), row(3, 60, 'worn', 1)]),
    ['wrist 0 1', 'screen 40 1', 'worn 60 1']);
});

test('the watch\'s files on this machine', { skip: !haveSources() && 'third_party/ is not there: west update' }, () => withDir((dir) => {
  const tool = buildHost(dir);
  const s = parseRecording(movement());
  const dark = runHost(s, { screen: false, wrist: true }, tool);
  // What it saw comes first. It parks on the table and in the gap, and goes on where it was moved
  assert.deepEqual(dark.slice(0, 3).map((r) => [r.ms, r.kind, r.value]), [[0, 'reset', 0], [0, 'wrist', 1], [0, 'screen', 0]]);
  const resumes = dark.filter((r) => r.kind === 'resume');
  assert.ok(resumes.some((r) => r.ms >= 8000 && r.ms < 9000), 'woken from the table');
  assert.ok(resumes.some((r) => r.ms === s[1].at * 20), 'woken at the end of the gap');
  assert.ok(resumes.every((r) => r.extra > 0 && r.extra % 20 === 0));
  assert.ok(summary(dark).steps > 20);
  // Its own rows give it the same screen again
  assert.deepEqual(compareRows(dark, runHost(s, dark, tool)), []);
  // Without the setting no gesture, and the steps as before
  const off = runHost(s, { screen: true, wrist: false }, tool);
  assert.deepEqual({ ...summary(off), resume: 0 }, { steps: summary(dark).steps, raise: 0, lower: 0, cancel: 0, resume: 0 });
  // A recording again and again: nothing is left of the one before
  assert.deepEqual(runHost(s, { screen: true, wrist: false }, tool), off);
}));
