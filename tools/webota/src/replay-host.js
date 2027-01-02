// SPDX-License-Identifier: GPL-3.0-only
/*
 * Copyright (c) 2026 Troy Mitchell <me@troy-y.org>
 *
 * Build and run what replays movement away from the watch: tools/replay/replay_tool.c, which is
 * the watch's own C files on this machine, and the firmware in QEMU. For Node.
 */
import { spawnSync } from 'node:child_process';
import { existsSync, mkdtempSync, readdirSync, rmSync, writeFileSync } from 'node:fs';
import { tmpdir } from 'node:os';
import { join } from 'node:path';

import { bridgeScript, checksum, hostInput, parseRows, parseStatus } from './replay.js';

export const ROOT = new URL('../../..', import.meta.url).pathname;
const COUNTER = 'third_party/espruino/libs/misc';
const SOURCES = ['tools/replay/replay_tool.c', 'drivers/sensor/accel_player.c', 'services/health/zephyr/motion.c'];
// Of services/health all but the service itself: replay_tool.c has its calls. So a new file of the
// rules comes along
const HEALTH = 'services/health';
const SERVICE = ['activity.c', 'health.c', 'heart.c', 'history.c', 'sitting.c'];
const INCLUDES = ['tools/replay', 'services', 'drivers/sensor', 'drivers/include', 'datacenter/include', 'osal/include', 'power/include'];
// As main/replay.conf has them, with room for the rows of a day
const DEFINES = ['JANUS_MOTION=1', 'JANUS_MOTION_IDLE=1', 'JANUS_MOTION_OUTCOME=1', 'JANUS_MOTION_REPLAY=1', 'JANUS_MOTION_REPLAY_ROWS=1048576',
  'JANUS_SVC_HEALTH_LOG_LEVEL=4', 'JANUS_SVC_SYSTEM_PRIO=5'];

function must(what, r) {
  if (r.error) throw new Error(`${what}: ${r.error.message}`);
  if (r.status !== 0) throw new Error(`${what}: exit ${r.status ?? r.signal}\n${r.stderr || r.stdout}`);
  return r.stdout;
}

const quiet = { encoding: 'utf8', maxBuffer: 1 << 30 };

// Whether what west fetches is there, without which there is no program
export const haveSources = (root = ROOT) => existsSync(join(root, COUNTER));

// The program, built in dir; its path
export function buildHost(dir, root = ROOT) {
  const cc = process.env.CC ?? 'cc';
  const out = join(dir, 'replay_tool');
  const flags = ['-std=gnu11', '-O2', '-g', ...DEFINES.map((d) => `-DCONFIG_${d}`),
    ...INCLUDES.flatMap((i) => ['-I', join(root, i)]),
    '-isystem', join(root, COUNTER)];
  const counter = join(dir, 'stepcount.o');
  // Its warnings are its authors'
  must(`${cc} stepcount.c`, spawnSync(cc, [...flags, '-w', '-c', join(root, COUNTER, 'stepcount.c'), '-o', counter], quiet));
  const health = readdirSync(join(root, HEALTH)).filter((n) => n.endsWith('.c') && !SERVICE.includes(n)).sort();
  const sources = [...SOURCES, ...health.map((n) => `${HEALTH}/${n}`)].map((s) => join(root, s));
  must(`${cc} replay_tool`, spawnSync(cc, [...flags, '-Wall', '-Wextra', '-Werror', ...sources, counter, '-o', out, '-lm'], quiet));
  return out;
}

// tools/replay/record_tool.c, which writes a recording as the watch's recorder does; its path
export function buildRecorder(dir, root = ROOT) {
  const cc = process.env.CC ?? 'cc';
  const out = join(dir, 'record_tool');
  const defines = ['JANUS_RECORD=1', 'JANUS_RECORD_DAY=1', 'JANUS_RECORD_WRITES=1', 'JANUS_RECORD_BLOCK=704', 'JANUS_RECORD_BLOCKS=160', 'JANUS_RECORD_PAGES=128'];
  const sources = ['tools/replay/record_tool.c', 'trace/record.c', 'services/record/window.c'].map((s) => join(root, s));
  must(`${cc} record_tool`, spawnSync(cc, ['-std=gnu11', '-O2', '-g', '-Wall', '-Wextra', '-Werror', ...defines.map((d) => `-DCONFIG_${d}`),
    ...['services', 'trace/include', 'osal/include'].flatMap((i) => ['-I', join(root, i)]), ...sources, '-o', out], quiet));
  return out;
}

// The recording that record_tool makes of its input's lines
export const writeRecord = (tool, lines) =>
  new Uint8Array(must('record_tool', spawnSync(tool, [], { maxBuffer: 1 << 30, input: `${lines.join('\n')}\n` })));

// tools/replay/pulse_tool.c, which packs seconds of light and movement as the watch does; its path
export function buildPulse(dir, root = ROOT) {
  const cc = process.env.CC ?? 'cc';
  const out = join(dir, 'pulse_tool');
  must(`${cc} pulse_tool`, spawnSync(cc, ['-std=gnu11', '-O2', '-g', '-Wall', '-Wextra', '-Werror', '-I', join(root, 'services'),
    join(root, 'tools/replay/pulse_tool.c'), join(root, 'services/health/pulse_row.c'), '-o', out], quiet));
  return out;
}

// The lines that "pulse rows" has for these seconds (pulse-record.js), the first one's number 0
export function packPulse(tool, seconds) {
  const input = seconds.map((s) => [s.ms, Number(s.skin), s.held, s.dark ?? 0xffff, s.lamp ?? 0xffff, ...s.light.map((n) => n ?? 0xffff), ...s.motion.flat()].join(' '));
  const rows = must('pulse_tool', spawnSync(tool, [], { ...quiet, input: `${input.join('\n')}\n` })).trim().split('\n');
  return rows.map((hex, n) => `${n}:${Buffer.from(hex, 'hex').toString('base64')}`);
}

// Do fn(dir) with a directory that is gone afterwards
export function withDir(fn) {
  const dir = mkdtempSync(join(tmpdir(), 'replay-'));
  try {
    return fn(dir);
  } finally {
    rmSync(dir, { recursive: true, force: true });
  }
}

// The rows of a run on this machine; seen as in changeLines()
export function runHost(stretches, seen, tool) {
  if (!tool) return withDir((dir) => runHost(stretches, seen, buildHost(dir)));
  return parseRows(must('replay_tool', spawnSync(tool, [], { ...quiet, input: hostInput(stretches, seen) })));
}

/*
 * The rows of a run of the firmware built in build, a directory of main/ for QEMU with
 * main/replay.conf, on a new flash file
 */
export function runQemu(stretches, build, opts = {}) {
  return withDir((dir) => {
    const script = join(dir, 'replay.bridge');
    writeFileSync(script, bridgeScript(stretches, opts));
    const out = must('janus_bridge', spawnSync(join(build, 'bridge/janus_bridge'),
      ['--script', script, '--flash', join(dir, 'flash.bin'), join(build, 'zephyr/zephyr.elf')], quiet));
    if (opts.log) writeFileSync(opts.log, out);
    const answers = out.split('\n').filter((l) => l.startsWith('state=')).map(parseStatus);
    const crc = checksum(stretches);
    const loaded = answers.find((s) => s.crc);
    if (loaded?.crc !== crc) throw new Error(`QEMU has another recording: ${loaded?.crc}, not ${crc}`);
    const last = answers.at(-1);
    const rows = parseRows(out);
    if (last.state !== 'done' || rows.length !== last.rows - last.lost)
      throw new Error(`QEMU gave ${rows.length} rows of ${last.rows - last.lost}, ${last.state}`);
    return rows;
  });
}
