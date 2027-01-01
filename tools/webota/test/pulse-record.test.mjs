// SPDX-License-Identifier: GPL-3.0-only
/*
 * Copyright (c) 2026 Troy Mitchell <me@troy-y.org>
 *
 * Recorded light and movement on this machine: packed by the watch's own file
 * (tools/replay/pulse_tool.c), read from a stand-in for the command "pulse", written to a file, read
 * again and turned into the lines of a replay. tests/scripts/pulse.mjs does it with the firmware in
 * QEMU.
 */
import assert from 'node:assert/strict';
import { spawnSync } from 'node:child_process';
import { mkdtempSync, readFileSync, rmSync, writeFileSync } from 'node:fs';
import { tmpdir } from 'node:os';
import { join } from 'node:path';
import test, { after } from 'node:test';

import { COLUMNS, describe, fetchPulse, fromStart, lightChecksum, parseCsv, parsePulseStatus, parseRows, pulseStatus, READINGS, recorded,
  replayLines, SAMPLES, startPulse, toCsv, toReplay, unpackRow } from '../src/pulse-record.js';
import { crc32 } from '../src/protocol.js';
import { parseStatus } from '../src/replay.js';
import { buildPulse, packPulse, ROOT } from '../src/replay-host.js';
import { LINE_MAX } from '../src/shell.js';
import { pulses, random } from './pulses.mjs';

const dir = mkdtempSync(join(tmpdir(), 'pulse-'));
after(() => rmSync(dir, { recursive: true, force: true }));
const tool = buildPulse(dir);

const one = (ms, over = {}) => ({ ms, skin: true, held: 0, dark: 90, lamp: 5000,
  light: Array(READINGS).fill(24000), motion: Array.from({ length: SAMPLES }, () => [0, 0, 1000]), ...over });
const g = random(3), upTo = (n) => Math.floor(g.next().value * n);

// A second of each kind, and what no wrist gives
const KINDS = {
  'a pulse, at rest and walking': pulses(),
  'nothing moves': [one(0), one(1000)],
  'everything missing': [one(0, { light: Array(READINGS).fill(null), dark: null, lamp: null, skin: false, held: 50 })],
  'the largest steps there are': [one(0, { light: Array.from({ length: READINGS }, (_, i) => (i % 2 ? 0 : 65534)),
    motion: Array.from({ length: SAMPLES }, (_, i) => (i % 2 ? [32767, -32768, 0] : [-32768, 32767, -1])) })],
  'anything, at any uptime': Array.from({ length: 300 }, () => one(upTo(2 ** 32), { skin: upTo(2) === 1, held: upTo(51),
    dark: upTo(65535), lamp: upTo(65535), light: Array.from({ length: READINGS }, () => (upTo(5) ? upTo(65535) : null)),
    motion: Array.from({ length: SAMPLES }, () => [0, 1, 2].map(() => upTo(65536) - 32768)) })),
};

for (const [name, seconds] of Object.entries(KINDS)) {
  test(`what the watch packs comes out again: ${name}`, () => {
    const rows = parseRows(packPulse(tool, seconds).join('\n'));
    assert.deepEqual(rows, seconds.map(({ ms, ...s }, n) => ({ n, at: ms, ...s })));
  });
}

test('a second that is cut off, or longer, is none', () => {
  const [line] = packPulse(tool, [one(0)]);
  const bytes = Buffer.from(line.split(':')[1], 'base64');
  for (let n = 0; n < bytes.length; n++) assert.throws(() => unpackRow(bytes.subarray(0, n).toString('base64')), /cut off/, `${n} bytes`);
  assert.throws(() => unpackRow(Buffer.concat([bytes, Buffer.alloc(1)]).toString('base64')), /another length/);
});

test('the uptime may wrap within a recording', () => {
  const at = [2 ** 32 - 1500, 2 ** 32 - 500, 500, 3500];
  assert.deepEqual(fromStart(at.map((ms, n) => ({ n, at: ms }))), [{ ms: 0 }, { ms: 1000 }, { ms: 2000 }, { ms: 5000 }]);
});

// A watch that has these seconds, and answers of size bytes. trouble(line) may throw, as a lost link
function watch(seconds, { size = 2048, trouble = () => {}, status = {} } = {}) {
  const lines = packPulse(tool, seconds);
  const asked = [];
  const run = async ([line]) => {
    asked.push(line);
    trouble(line, asked.length);
    if (line === 'pulse') {
      const s = { state: 'done', format: 1, seconds: lines.length, of: lines.length, missing: 0, held: 0, error: 0, ago: 5000, ...status };
      return [{ ret: 0, output: `${Object.entries(s).map(([k, v]) => `${k}=${v}`).join(' ')}\n` }];
    }
    const from = Number(line.match(/^pulse rows (\d+)$/)?.[1]);
    let output = '';
    for (let n = from; n < lines.length && output.length + lines[n].length + 2 <= size; n++) output += `${lines[n]}\n`;
    return [{ ret: 0, output }];
  };
  return { run, asked };
}

const sleep = async () => {};

test('fetching goes on where the link broke', async () => {
  const seconds = pulses({ gaps: [7] });
  let lost = 0;
  const { run, asked } = watch(seconds, { trouble: (line, n) => {
    if (n % 3 === 2) {
      lost++;
      throw new Error('no watch is connected');
    }
  } });
  const { rows, lines } = await fetchPulse(run, { sleep });
  assert.deepEqual(fromStart(rows), seconds);
  assert.ok(lost > 2, `${lost} times`);
  // Nothing was fetched twice, but for what was lost
  assert.equal(asked.length, 1 + lines + lost);
});

test('a link that stays away ends it, and what the watch refuses is not asked again', async () => {
  const away = watch(pulses(), { trouble: () => { throw new Error('no watch is connected'); } });
  await assert.rejects(fetchPulse(away.run, { sleep, tries: 4 }), /no watch is connected/);
  assert.equal(away.asked.length, 4);
  for (const [ret, said] of [[-16, /running/], [-19, /no heart rate sensor/], [-34, /error -34/]]) {
    let n = 0;
    await assert.rejects(startPulse(async () => (n++, [{ ret, output: '' }]), 5), said);
    await assert.rejects(recorded(async () => (n++, [{ ret, output: '' }]), { sleep }), said);
    assert.equal(n, 2);
  }
  await assert.rejects(pulseStatus(async () => [{ ret: 0, output: 'pulse: command not found\n' }]), /main\/pulse_record.conf/);
  await assert.rejects(pulseStatus(watch([one(0)], { status: { format: 2 } }).run), /format 2, not 1/);
  // An answer without the second that was asked for
  await assert.rejects(fetchPulse(watch([one(0), one(1000)], { status: { seconds: 3 } }).run, { sleep }), /no second 2/);
});

test('a recording is waited for, whatever ends it', async () => {
  let n = 0;
  const waits = [];
  const run = async () => [{ ret: 0, output: `state=${n < 290 ? 'recording' : 'failed'} format=1 seconds=${n} of=300 missing=0 held=0 error=${n < 290 ? 0 : -5}\n` }];
  const s = await recorded(run, { sleep: async (ms) => { waits.push(ms); n += ms / 1000; } });
  assert.deepEqual([s.state, s.error, s.seconds], ['failed', -5, 290]);
  assert.ok(waits.every((ms) => ms >= 1000 && ms <= 5000));
});

test('a file has the same seconds again, with its gaps', () => {
  const seconds = pulses({ gaps: [3, 4, 30], bare: [10, 11] });
  seconds[5] = { ...seconds[5], dark: null, lamp: null, held: 12, light: seconds[5].light.map((l, i) => (i > 15 ? null : l)) };
  const text = toCsv(seconds, { began: '2027-01-01T10:00:00.000Z', error: 0 });
  assert.deepEqual(parseCsv(text), { notes: { began: '2027-01-01T10:00:00.000Z', error: '0' }, seconds });
  // Another program's line ends
  assert.deepEqual(parseCsv(text.replaceAll('\n', '\r\n')).seconds, seconds);
  assert.deepEqual(describe(seconds), ['37 s, 35 of them on skin, 3 s missing between them', '8 readings of the light and 12 samples of the movement missing']);
  // A line every 20 ms with the movement, the light in every other one
  const lines = text.split('\n');
  assert.equal(lines[3], COLUMNS);
  assert.equal(lines.length, 4 + seconds.length * SAMPLES + 1);
  assert.match(lines[4], /^0(,-?\d+){4},\d+,\d+,1,0$/);
  assert.match(lines[5], /^20(,-?\d+){3},$/);
});

test('a file that is none, or was changed, is refused with its line', () => {
  const text = toCsv([one(0), one(1000)]);
  const lines = text.split('\n');
  const without = (n) => lines.filter((_, i) => i !== n).join('\n');
  const changed = (n, line) => lines.map((l, i) => (i === n ? line : l)).join('\n');
  for (const [broken, said] of [['ms,x,y,z\n0,1,2,3\n', /no recording/], [without(2), /line 3: a second without/], [without(20), /line 21: a sample missing/],
    [changed(20, '360,1,,3,'), /line 21: not "ms/], [changed(20, '360,1,2.5,3,'), /line 21: not "ms/], [changed(52, lines[2]), /line 53: a second before/],
    [lines.slice(0, 80).join('\n'), /cut off/], [lines.slice(0, 2).join('\n'), /no seconds/]])
    assert.throws(() => parseCsv(broken), said);
});

test('a replay has the light and the movement at the same place', () => {
  const seconds = pulses({ gaps: [3, 4, 30] });
  const { stretches, light } = toReplay(seconds);
  assert.deepEqual(stretches.map((s) => [s.at, s.frames.length]), [[0, 150], [250, 1250], [1550, 450]]);
  const there = new Map(stretches.flatMap((s) => s.frames.map((mg, i) => [s.at + i, mg])));
  for (const s of light) assert.deepEqual(Array.from({ length: SAMPLES }, (_, i) => there.get(s.n * SAMPLES + i)), s.motion);
  // After a long time without, a second may begin between two others
  assert.deepEqual(toReplay([one(0), one(60400)]).light.map((s) => s.n), [0, 60]);

  const lines = replayLines(seconds);
  assert.deepEqual([lines[0], lines.at(-1)], ['replay clear', 'replay check']);
  assert.ok(lines.every((l) => l.length <= LINE_MAX));
  // Of each line of light: where it begins, and its seconds of 28 numbers
  const sums = new Map();
  for (const l of lines.filter((l) => l.startsWith('replay light '))) {
    const [, , at, base64] = l.split(' ');
    const bytes = Buffer.from(base64, 'base64');
    assert.equal(bytes.length % 56, 0);
    for (let i = 0; i < bytes.length; i += 56) sums.set(Number(at) + i / 56, bytes.subarray(i, i + 56));
  }
  assert.deepEqual([...sums.keys()], light.map((s) => s.n));
  let crc = 0;
  for (const s of light) {
    const b = sums.get(s.n);
    assert.deepEqual(Array.from({ length: READINGS }, (_, i) => b.readUInt16LE(i * 2)), s.light.map((l) => l ?? 0xffff));
    assert.deepEqual([50, 52, 54].map((i) => b.readUInt16LE(i)), [s.dark, s.lamp, 1]);
    const at = Buffer.alloc(4);
    at.writeUInt32LE(s.n);
    crc = crc32(b, crc32(at, crc));
  }
  assert.equal(lightChecksum(light), crc.toString(16).padStart(8, '0'));
  // As the replay's own reader has the watch's answer, a sum of digits alone too
  assert.equal(parseStatus('state=loaded samples=1 crc=00000012 light=1 lightcrc=00000034\n').lightcrc, '00000034');
  assert.equal(parsePulseStatus('x\nstate=done format=1 seconds=2 of=60 skin=1\n').seconds, 2);
});

test('the program: what is in a file, its lines for QEMU, and wrong words', () => {
  const file = join(dir, 'wear.csv'), out = join(dir, 'wear.txt');
  const seconds = pulses({ rest: 3, walk: 3 });
  writeFileSync(file, toCsv(seconds));
  const program = (...args) => spawnSync(process.execPath, [join(ROOT, 'tools/webota/pulse-record.mjs'), ...args], { encoding: 'utf8' });
  assert.match(program('show', file).stdout, /^6 s, 6 of them on skin/);
  assert.equal(program('convert', file, out).status, 0);
  assert.equal(readFileSync(out, 'utf8'), `${replayLines(seconds).join('\n')}\n`);
  assert.equal(program('convert', file, out, '--script').status, 0);
  assert.equal(readFileSync(out, 'utf8'), `${replayLines(seconds).map((l) => `x ${l}`).join('\n')}\n`);
  for (const args of [[], ['record'], ['toString'], ['fetch', 'a', 'b'], ['start', '--minutes', '21'], ['start', '--minutes', '1.5'], ['--what']])
    assert.equal(program(...args).status, 2, args.join(' '));
  writeFileSync(file, 'nothing\n');
  assert.equal(program('show', file).status, 1);
});
