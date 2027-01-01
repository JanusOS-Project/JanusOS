// SPDX-License-Identifier: GPL-3.0-only
/*
 * Copyright (c) 2026 Troy Mitchell <me@troy-y.org>
 *
 * The recorder of light and movement in the whole firmware in QEMU (docs/architecture/heart-rate.md,
 * "The recording"). A made-up recording is loaded as tools/webota/pulse-record.mjs converts it, and
 * played to the simulated sensor and the accelerometer's place while the watch records: on its
 * charger, and with its screen dark for most of it. What is fetched then, as from a watch, is what was
 * loaded, to the last reading and sample. The next recording is filled by rule and ends with its
 * minute, one is ended by the sensor, and wrong commands are refused.
 *
 *   pulse.mjs BUILD    a build directory of main/ for QEMU with main/replay.conf and
 *                      main/pulse_record.conf
 */
import assert from 'node:assert/strict';
import { spawnSync } from 'node:child_process';
import { mkdtempSync, readFileSync, rmSync, writeFileSync } from 'node:fs';
import { tmpdir } from 'node:os';
import { join } from 'node:path';

import { describe, fetchPulse, fromStart, lightChecksum, parseCsv, parsePulseStatus, toCsv, toReplay } from '../../tools/webota/src/pulse-record.js';
import { checksum, parseStatus } from '../../tools/webota/src/replay.js';
import { ROOT } from '../../tools/webota/src/replay-host.js';
import { pulses } from '../../tools/webota/test/pulses.mjs';

const build = process.argv[2];
const MINUTE = 60;
const screen = (on) => `x dc set system/screen state=${on}`;

function run(program, args) {
  const r = spawnSync(program, args, { encoding: 'utf8', maxBuffer: 1 << 28 });
  if (r.error || r.status !== 0) throw new Error(`${program}: ${r.error?.message ?? r.status}\n${(r.stderr + r.stdout).slice(-3000)}`);
  return r.stdout;
}

// The lines that ask the board, each behind its own name, as the answers are told apart by it
const ask = (name, line) => [`x echo ask ${name}`, `x ${line}`];
const asked = (name, seconds) => [...ask(`${name} pulse`, 'pulse'),
  ...Array.from({ length: seconds }, (_, n) => ask(`${name} pulse rows ${n}`, `pulse rows ${n}`)).flat()];

// What was fetched of a recording whose answers are behind name, as from a watch
async function fetched(answers, name) {
  const r = await fetchPulse(async ([line]) => [{ ret: 0, output: answers.get(`${name} ${line}`) }], { sleep: async () => {} });
  console.log(`${name}: ${r.rows.length} s, ${r.bytes} bytes in ${r.lines} answers, ${Math.round(r.bytes / r.rows.length)} a second`);
  return fromStart(r.rows);
}

async function main(dir) {
  // A gap, and a while on a table
  const seconds = pulses({ rest: 20, walk: 20, gaps: [8, 9], bare: [12, 13, 14] });
  seconds[20].light = seconds[20].light.map((l, i) => (i > 9 && i < 15 ? null : l));
  const csv = join(dir, 'made.csv'), lines = join(dir, 'made.txt'), script = join(dir, 'pulse.bridge');
  writeFileSync(csv, toCsv(seconds));
  run(process.execPath, [join(ROOT, 'tools/webota/pulse-record.mjs'), 'convert', csv, lines, '--script']);

  writeFileSync(script, [
    'wait 550', ...ask('empty', 'pulse'), ...ask('none', 'pulse rows 0'), ...ask('beyond', 'pulse rows 1'), ...ask('nothing', 'pulse start 0'),
    ...ask('long', 'pulse start 21'), ...ask('what', 'pulse begin'), ...ask('load', 'echo'), ...readFileSync(lines, 'utf8').trim().split('\n'),
    'x battery 60 charging', ...ask('start', 'pulse start 2'), 'wait 2500', 'x replay start 1', 'wait 3000', screen(0), ...ask('again', 'pulse start 1'),
    'wait 20000', ...ask('running', 'pulse'), 'until 30000 replay done', 'wait 1500', ...ask('stop', 'pulse stop'), ...asked('replayed', seconds.length + 12),
    // By rule, to its end, with the screen dark throughout
    'x heart rate 90 movement 300', ...ask('minute', 'pulse start 1'), 'wait 62500', ...asked('minute', MINUTE + 1), 'x heart',
    // The sensor ends it, and what there was stays
    ...ask('fail', 'pulse start 5'), 'wait 5500', 'x heart error 5', 'wait 1500', ...asked('failed', 8), ...ask('refused', 'pulse start 1'), ...ask('after', 'pulse'),
    screen(1), 'x echo ask end', 'until 5000 ask end', ''].join('\n'));
  const out = run(join(build, 'bridge/janus_bridge'), ['--script', script, '--flash', join(dir, 'flash.bin'), join(build, 'zephyr/zephyr.elf')]).replaceAll('\r', '');
  const answers = new Map(out.split(/^ask /m).slice(1).map((part) => [part.slice(0, part.indexOf('\n')), part.slice(part.indexOf('\n') + 1)]));
  const status = (name) => parsePulseStatus(answers.get(name) ?? '');
  const refused = (name, error) => assert.match(answers.get(name), new RegExp(`^pulse: error ${error}$`, 'm'), name);

  assert.deepEqual(status('empty'), { state: 'empty', format: 1, seconds: 0, of: 0, missing: 0, held: 0, error: 0 });
  for (const [name, error] of [['beyond', -34], ['nothing', -22], ['long', -22], ['what', -22], ['again', -16], ['refused', -5]]) refused(name, error);
  assert.doesNotMatch(answers.get('none'), /error|^\d+:/m);

  // What the simulated devices have is the file's
  const { stretches, light } = toReplay(seconds);
  const loaded = parseStatus(answers.get('load'));
  assert.deepEqual([loaded.crc, loaded.light, loaded.lightcrc], [checksum(stretches), light.length, lightChecksum(light)]);

  // And so is what was recorded, from where the replay began
  const running = status('running');
  assert.equal(running.state, 'recording');
  assert.ok(running.seconds >= 24 && running.seconds <= 26, `${running.seconds} s`);
  assert.deepEqual([running.of, running.error, running.skin], [2 * MINUTE, 0, 1]);
  assert.equal(status('replayed pulse').state, 'done');
  const got = await fetched(answers, 'replayed');
  for (const line of describe(got)) console.log(line);
  const key = (s) => JSON.stringify(s.light);
  const begin = got.findIndex((s) => key(s) === key(seconds[0]));
  assert.ok(begin >= 1 && begin <= 3, `the replay begins with second ${begin}`);
  for (const s of seconds) {
    const at = got[begin].ms + s.ms;
    assert.deepEqual(got.find((x) => x.ms === at), { ...s, ms: at }, `the second at ${s.ms} ms`);
  }
  // In the gap there is no light, and none is made up. The accelerometer's place has its last pose
  const gap = got.filter((s) => s.ms === got[begin].ms + 8000 || s.ms === got[begin].ms + 9000);
  const pose = seconds.find((s) => s.ms === 7000).motion.at(-1);
  assert.deepEqual(gap.map((s) => [s.light.every((l) => l === null), s.dark, s.lamp]), [[true, null, null], [true, null, null]]);
  for (const s of gap) assert.ok(s.motion.every((mg) => mg.join() === pose.join()));
  // Through the file and back into a replay, where it came from
  const part = got.filter((s) => s.ms >= got[begin].ms && !gap.includes(s)).slice(0, seconds.length);
  const again = toReplay(parseCsv(toCsv(part)).seconds);
  assert.deepEqual([checksum(again.stretches), lightChecksum(again.light)], [checksum(stretches), lightChecksum(light)]);

  // A minute has sixty seconds, one after another, and then the light is off
  assert.deepEqual([status('minute pulse').state, status('minute pulse').seconds, status('minute pulse').missing], ['done', MINUTE, 0]);
  const minute = await fetched(answers, 'minute');
  assert.deepEqual(minute.map((s) => s.ms), Array.from({ length: MINUTE }, (_, i) => i * 1000));
  assert.ok(minute.every((s) => s.skin && s.light.filter((l) => l === null).length === 2));
  const swings = minute.slice(1).map((s) => Math.max(...s.motion.map((mg) => mg[0])) - Math.min(...s.motion.map((mg) => mg[0])));
  assert.ok(Math.min(...swings) > 400, `the arm moves by ${Math.min(...swings)} mg`);
  assert.match(out, /^heart: off rate 90 /m);

  const failed = status('failed pulse');
  assert.deepEqual([failed.state, failed.error], ['failed', -5]);
  assert.ok(failed.seconds >= 4 && failed.seconds <= 6, `${failed.seconds} s before the error`);
  assert.equal((await fetched(answers, 'failed')).length, failed.seconds);
  assert.equal(status('after').state, 'empty');
  console.log('pulse: the same');
}

const dir = mkdtempSync(join(tmpdir(), 'pulse-'));
try {
  await main(dir);
} finally {
  rmSync(dir, { recursive: true, force: true });
}
