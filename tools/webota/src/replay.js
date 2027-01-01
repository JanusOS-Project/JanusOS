// SPDX-License-Identifier: GPL-3.0-only
/*
 * Copyright (c) 2026 Troy Mitchell <me@troy-y.org>
 *
 * Recorded movement for the watch's "replay" (docs/architecture/motion-recording.md): a recording
 * read from CSV and turned into the command's lines, the command's answers read, and the rows of
 * two runs compared. What carries a line to the watch, or to QEMU, is the caller's.
 */
import { crc32 } from './protocol.js';
import { LINE_MAX } from './shell.js';

export const SAMPLE_MS = 20;
// The samples of a line: with the longest position it has 254 bytes, of LINE_MAX
export const LINE_SAMPLES = 29;
// The rows of an answer (REPLAY_PAGE, services/health/replay.h)
export const PAGE_ROWS = 64;
export const COLUMNS = 'seq,ms,kind,value,extra';
const KINDS = ['reset', 'resume', 'wrist', 'screen', 'raise', 'lower', 'cancel', 'steps', 'turn', 'worn'];
// What the rules see besides the samples
export const SEEN = ['wrist', 'screen', 'worn'];
// The last position whose time fits the 32 bits of a row
const LAST_AT = Math.floor(0xffffffff / SAMPLE_MS);

/*
 * A recording from CSV of "ms,x,y,z", in mg, with or without a line of names and with # comments:
 * [{ at, frames: [[x, y, z], ...] }, ...], a stretch for each run without a gap, at in samples. A
 * sample less than two periods after the last one is the next: the collector's times are estimates,
 * and move by more than half a period when it corrects them for the sensor's own clock. Anything
 * later starts a stretch at its own time.
 */
export function parseRecording(text) {
  const stretches = [];
  let last = -Infinity, end = 0, line = 0;
  for (const raw of text.split('\n')) {
    line++;
    const l = raw.trim();
    if (!l || l.startsWith('#')) continue;
    const cells = l.split(',').map((c) => c.trim());
    if (!stretches.length && !Number.isFinite(Number(cells[0]))) continue;
    const [ms, ...mg] = cells.map((c) => (c === '' ? NaN : Number(c)));
    if (cells.length !== 4 || !(ms >= 0) || !mg.every((v) => Number.isInteger(v) && v >= -32768 && v <= 32767))
      throw new Error(`line ${line}: not "ms,x,y,z" with mg of 16 bits: ${l}`);
    if (ms <= last) throw new Error(`line ${line}: ${ms} ms is no sample after ${last} ms`);
    if (ms < last + 2 * SAMPLE_MS) {
      stretches.at(-1).frames.push(mg);
      end++;
    } else {
      // Behind the one before, which may have more samples than its time by this clock
      const at = Math.max(Math.round(ms / SAMPLE_MS), stretches.length ? end + 1 : 0);
      stretches.push({ at, frames: [mg] });
      end = at + 1;
    }
    if (end - 1 > LAST_AT) throw new Error(`line ${line}: later than ${LAST_AT * SAMPLE_MS} ms`);
    last = ms;
  }
  if (!stretches.length) throw new Error('no samples');
  return stretches;
}

export const sampleCount = (stretches) => stretches.reduce((n, s) => n + s.frames.length, 0);
export const durationMs = (stretches) =>
  (stretches.at(-1).at + stretches.at(-1).frames.length - stretches[0].at) * SAMPLE_MS;

function frameBytes(frames) {
  const b = new Uint8Array(frames.length * 6);
  const v = new DataView(b.buffer);
  frames.flat().forEach((mg, i) => v.setInt16(i * 2, mg, true));
  return b;
}

// The command lines that load it
export function putLines(stretches) {
  const lines = [];
  for (const s of stretches)
    for (let i = 0; i < s.frames.length; i += LINE_SAMPLES) {
      const line = `replay put ${s.at + i} ${btoa(String.fromCharCode(...frameBytes(s.frames.slice(i, i + LINE_SAMPLES))))}`;
      if (line.length > LINE_MAX) throw new Error(`a line of ${line.length} bytes`);
      lines.push(line);
    }
  return lines;
}

// What "replay check" gives for it
export function checksum(stretches) {
  let crc = 0;
  for (const s of stretches) {
    const at = new Uint8Array(4);
    new DataView(at.buffer).setUint32(0, s.at, true);
    crc = crc32(frameBytes(s.frames), crc32(at, crc));
  }
  return (crc >>> 0).toString(16).padStart(8, '0');
}

// The line "replay" answers, or null: the numbers as such, state and the sums as text
export function parseStatus(text) {
  const line = text.split('\n').find((l) => l.startsWith('state='));
  if (!line) return null;
  return Object.fromEntries(line.trim().split(' ').map((w) => {
    const [k, v] = w.split('=');
    return [k, ['state', 'crc', 'lightcrc'].includes(k) ? v : Number(v)];
  }));
}

/*
 * The rows of a run, from a saved file or from the answers of "replay rows" one after another,
 * between any other lines: [{ seq, ms, kind, value, extra }, ...]. Throws where one is missing.
 */
export function parseRows(text) {
  const rows = [];
  for (const raw of text.split('\n')) {
    const m = raw.trim().match(/^(\d+),(\d+),([a-z]+),(\d+),(\d+)$/);
    if (!m) continue;
    const row = { seq: Number(m[1]), ms: Number(m[2]), kind: m[3], value: Number(m[4]), extra: Number(m[5]) };
    if (!KINDS.includes(row.kind)) throw new Error(`a row of an unknown kind: ${raw.trim()}`);
    if (row.seq !== (rows.at(-1)?.seq ?? row.seq - 1) + 1) throw new Error(`row ${row.seq} after row ${rows.at(-1).seq}`);
    rows.push(row);
  }
  return rows;
}

export const formatRows = (rows) =>
  [COLUMNS, ...rows.map((r) => [r.seq, r.ms, r.kind, r.value, r.extra].join(','))].join('\n') + '\n';

/*
 * What the rules see besides the samples, from another run's rows or as { screen, wrist }, true
 * for on throughout: the lines tools/replay/replay_tool.c takes
 */
export function changeLines(seen) {
  if (!Array.isArray(seen)) return [`screen 0 ${Number(seen.screen)}`, `wrist 0 ${Number(seen.wrist)}`];
  return seen.filter((r) => SEEN.includes(r.kind)).map((r) => `${r.kind} ${r.ms} ${r.value}`);
}

// The whole input of tools/replay/replay_tool.c
export function hostInput(stretches, seen) {
  const lines = changeLines(seen);
  for (const s of stretches) s.frames.forEach((mg, i) => lines.push(`${s.at + i} ${mg.join(' ')}`));
  return lines.join('\n') + '\n';
}

/*
 * Where two runs of a recording differ: [{ a, b }, ...], a row and the one in its place, or null
 * where one run has no more. When a panel changed is real time, and no part of the result. After
 * a row that only one run has the others line up again.
 */
export function compareRows(a, b) {
  const key = (r) => [r.ms, r.kind, r.value, r.kind === 'screen' ? 0 : r.extra].join(',');
  const differences = [];
  let i = 0, j = 0;
  while (i < a.length || j < b.length) {
    const x = a[i] ?? null, y = b[j] ?? null;
    if (x && y && key(x) === key(y)) {
      i++;
      j++;
      continue;
    }
    if (x && y && x.ms === y.ms && x.kind === y.kind) {
      differences.push({ a: x, b: y });
      i++;
      j++;
    } else if (!y || (x && b.slice(j).findIndex((r) => key(r) === key(x)) < 0) || (x && y && x.ms < y.ms)) {
      differences.push({ a: x, b: null });
      i++;
    } else {
      differences.push({ a: null, b: y });
      j++;
    }
  }
  return differences;
}

export function summary(rows) {
  const of = (kind) => rows.filter((r) => r.kind === kind);
  return {
    steps: of('steps').reduce((n, r) => n + r.value, 0),
    ...Object.fromEntries(['raise', 'lower', 'cancel', 'resume'].map((k) => [k, of(k).length])),
  };
}

/*
 * What follows talks to a watch through run(lines), which gives what each line did, as
 * shell.js's runCommand() does, and throws if the watch is out of reach.
 */
async function ask(run, lines) {
  const results = await run(lines);
  results.forEach((r, i) => {
    if (r.ret < 0) throw new Error(`"${lines[i].slice(0, 40)}": error ${r.ret}`);
  });
  return results.map((r) => r.output);
}

async function askStatus(run, line) {
  const s = parseStatus((await ask(run, [line]))[0]);
  if (!s) throw new Error(`no answer to "${line}"`);
  return s;
}

// The lines sent together
const GROUP = 32;

/*
 * Load a recording and make sure that it is there whole. Lines that did not come through are sent
 * again: the same samples again change nothing.
 */
export async function loadRecording(run, stretches, { progress = () => {}, tries = 3 } = {}) {
  const lines = putLines(stretches);
  let s = await askStatus(run, 'replay');
  if (s.state === 'running') throw new Error('a replay is running');
  if (s.samples + s.room < sampleCount(stretches))
    throw new Error(`${sampleCount(stretches)} samples, and room for ${s.samples + s.room}`);
  await ask(run, ['replay clear']);
  for (let i = 0; i < lines.length; i += GROUP) {
    const group = lines.slice(i, i + GROUP);
    for (let n = 1; ; n++) {
      try {
        await ask(run, group);
        break;
      } catch (e) {
        if (n === tries) throw e;
      }
    }
    progress(i + group.length, lines.length);
  }
  s = await askStatus(run, 'replay check');
  const crc = checksum(stretches);
  if (s.crc !== crc) throw new Error(`the watch has another recording: ${s.crc}, not ${crc}`);
}

// All rows of the last replay that are left, and how many are not
export async function readRows(run) {
  const { rows, lost } = await askStatus(run, 'replay');
  const lines = [];
  for (let n = lost; n < rows; n += PAGE_ROWS) lines.push(`replay rows ${n}`);
  const all = parseRows((await ask(run, lines)).join(''));
  if (all.length !== rows - lost) throw new Error(`${all.length} rows of ${rows - lost}`);
  return { rows: all, lost };
}

// Play what is loaded and give its rows. sleep(ms) waits; asked for no more often than every pollMs.
export async function play(run, { speed = 1, sleep, progress = () => {}, pollMs = 5000 }) {
  await ask(run, [`replay start ${speed}`]);
  for (;;) {
    const s = await askStatus(run, 'replay');
    progress(s.at, s.end);
    if (s.state === 'done') break;
    if (s.state !== 'running') throw new Error(`the replay is ${s.state}`);
    await sleep(pollMs);
  }
  return readRows(run);
}

/*
 * The script that has QEMU do it (ports/mps2/bridge/bridge.c --script): at gives, for a time of the
 * recording in ms, a line for the board then, in real time only
 */
export function bridgeScript(stretches, { speed = 1, before = [], at = [] } = {}) {
  const ms = durationMs(stretches);
  // Nothing gives more rows for long; runQemu() finds any that are missing
  const rows = 2 * PAGE_ROWS + ms / 1000 * 5;
  const start = stretches[0].at * SAMPLE_MS;
  const lines = ['wait 550', ...before, 'x replay clear', ...putLines(stretches).map((l) => `x ${l}`),
    'x replay check', `x replay start ${speed}`];
  let now = start;
  for (const [when, line] of at) {
    if (when < now) throw new Error(`"${line}" at ${when} ms is too early`);
    if (when > now) lines.push(`wait ${when - now}`);
    lines.push(line);
    now = when;
  }
  lines.push(`until ${ms - (now - start) + 20000} replay done`, 'x replay');
  for (let n = 0; n < rows; n += PAGE_ROWS) lines.push(`x replay rows ${n}`);
  return [...lines, 'x echo replay read', 'until 5000 replay read', ''].join('\n');
}
