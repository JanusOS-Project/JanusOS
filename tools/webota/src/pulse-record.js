// SPDX-License-Identifier: GPL-3.0-only
/*
 * Copyright (c) 2026 Troy Mitchell <me@troy-y.org>
 *
 * The watch's recorder of light and movement (docs/architecture/heart-rate.md, "The recording"):
 * started and read over the command "pulse", its seconds read apart by the format of
 * services/health/pulse_row.h, written to a file and read from it, and turned into what a replay
 * loads (replay.js). What carries a line to the watch is the caller's.
 *
 * A second is { ms, skin, held, dark, lamp, light: [25], motion: [[x, y, z], ... 50] }, ms from the
 * beginning of the recording, and null for a reading there is not.
 */
import { crc32 } from './protocol.js';
import { putLines, SAMPLE_MS } from './replay.js';
import { LINE_MAX } from './shell.js';

const FORMAT = 1;
const SECOND_MS = 1000;
export const READINGS = 25, SAMPLES = 50;
const NONE = 0xffff;
// The readings that a second gives up for the two others (docs/architecture/heart-rate.md)
const ALWAYS_MISSING = 2;
// Seconds of light in a line of "replay light" (LINE_SECONDS, services/health/zephyr/replay.c)
const LINE_SECONDS = 3;
const MAGIC = '# janus pulse 1';
export const COLUMNS = 'ms,x,y,z,light,dark,lamp,skin,held';

const orNull = (n) => (n === NONE ? null : n);

// A packed second as it came, with the uptime it began at as at
export function unpackRow(base64) {
  const b = Uint8Array.from(atob(base64), (c) => c.charCodeAt(0));
  const v = new DataView(b.buffer);
  if (b.length < 9) throw new Error('a second cut off');
  let half = 0;
  const number = () => {
    for (let n = 0, shift = 0; ; shift += 3, half++) {
      const byte = b[9 + (half >> 1)];
      if (byte === undefined || shift > 18) throw new Error('a second cut off');
      const bits = half & 1 ? byte >> 4 : byte & 15;
      n |= (bits & 7) << shift;
      if (!(bits & 8)) return half++, n;
    }
  };
  const unfold = (n) => (n & 1 ? -(n + 1) / 2 : n / 2);
  let last = 0;
  const light = Array.from({ length: READINGS }, () => {
    const n = number();
    return n ? last += unfold(n - 1) : null;
  });
  const axes = [0, 1, 2].map(() => {
    last = 0;
    return Array.from({ length: SAMPLES }, () => last += unfold(number()));
  });
  if (half + 1 >> 1 !== b.length - 9) throw new Error('a second of another length');
  return { at: v.getUint32(0, true), skin: !!(b[4] & 1), held: b[4] >> 1, dark: orNull(v.getUint16(5, true)), lamp: orNull(v.getUint16(7, true)),
    light, motion: axes[0].map((x, i) => [x, axes[1][i], axes[2][i]]) };
}

// The line "pulse" answers, or null: the numbers as such, state as text
export function parsePulseStatus(text) {
  const line = text.split('\n').find((l) => /^state=\w+ format=/.test(l));
  if (!line) return null;
  const s = Object.fromEntries(line.trim().split(' ').map((w) => {
    const [k, v] = w.split('=');
    return [k, k === 'state' ? v : Number(v)];
  }));
  if (s.format !== FORMAT) throw new Refused(`seconds of format ${s.format}, not ${FORMAT}`);
  return s;
}

// The seconds of an answer to "pulse rows", by their numbers
export const parseRows = (text) =>
  [...text.matchAll(/^(\d+):([A-Za-z0-9+/=]+)\r?$/gm)].map((m) => ({ n: Number(m[1]), ...unpackRow(m[2]) }));

// With ms in place of the uptime, which wraps after 49 days
export const fromStart = (rows) => rows.map(({ n, at, ...s }) => ({ ms: at - rows[0].at >>> 0, ...s }));

/*
 * What follows talks to a watch through run(lines), which gives what each line did, as
 * shell.js's runCommand() does, and throws if the watch is out of reach.
 */
// The watch has answered, and asking again changes nothing
class Refused extends Error {}
const REASONS = { [-5]: 'the sensor does not answer', [-12]: 'the watch has not enough memory',
  [-16]: 'a recording is running, or the sensor measures for something else', [-19]: 'this watch has no heart rate sensor' };

async function ask(run, line) {
  const [r] = await run([line]);
  if (r.ret < 0) throw new Refused(`"${line}": ${REASONS[r.ret] ?? `error ${r.ret}`}`);
  return r.output;
}

export async function pulseStatus(run) {
  const s = parsePulseStatus(await ask(run, 'pulse'));
  if (!s) throw new Refused('no answer to "pulse": is this an image with main/pulse_record.conf?');
  return s;
}

export const startPulse = (run, minutes) => ask(run, `pulse start ${minutes}`);
export const stopPulse = (run) => ask(run, 'pulse stop');

// fn() until it goes well: a link that is gone may come back
async function patiently(fn, { tries = 60, sleep, say = () => {} }) {
  for (let n = 1; ; n++) {
    try {
      return await fn();
    } catch (e) {
      if (n === tries || e instanceof Refused) throw e;
      if (n === 1) say(`${e.message.split('\n')[0]}: trying again`);
      await sleep(5000);
    }
  }
}

// Until nothing is recorded any more: the last status
export async function recorded(run, { sleep, say, tries, progress = () => {} }) {
  for (;;) {
    const s = await patiently(() => pulseStatus(run), { sleep, say, tries });
    progress(s);
    if (s.state !== 'recording') return s;
    await sleep(Math.min(5000, Math.max(1000, (s.of - s.seconds) * 1000)));
  }
}

// All the seconds there are: { rows, lines, bytes }, and how much came over for them
export async function fetchPulse(run, { sleep, say, tries, progress = () => {} }) {
  const { seconds } = await patiently(() => pulseStatus(run), { sleep, say, tries });
  const rows = [];
  let lines = 0, bytes = 0;
  while (rows.length < seconds) {
    const text = await patiently(() => ask(run, `pulse rows ${rows.length}`), { sleep, say, tries });
    const some = parseRows(text);
    if (!some.length || some.some((r, i) => r.n !== rows.length + i)) throw new Refused(`no second ${rows.length}`);
    rows.push(...some);
    lines++;
    bytes += text.length;
    progress(rows.length, seconds);
  }
  return { rows, lines, bytes };
}

/*
 * The file: a line for each sample of the accelerometer, 50 in a second, with a reading of the
 * light in every other one, empty for none, and what there is once a second in its first. A second
 * that is missing is not there. notes are lines about it, { name: value }.
 */
export function toCsv(seconds, notes = {}) {
  const lines = [MAGIC, ...Object.entries(notes).map(([k, v]) => `# ${k}=${v}`), COLUMNS];
  for (const s of seconds)
    s.motion.forEach((mg, i) => {
      const light = i % 2 ? '' : s.light[i / 2] ?? '';
      const once = i ? [] : [s.dark ?? '', s.lamp ?? '', Number(s.skin), s.held];
      lines.push([s.ms + i * SAMPLE_MS, ...mg, light, ...once].join(','));
    });
  return lines.join('\n') + '\n';
}

// { notes, seconds } of a file
export function parseCsv(text) {
  const lines = text.split('\n').map((l) => l.trim());
  if (lines[0] !== MAGIC) throw new Error(`no recording of light and movement: its first line is not "${MAGIC}"`);
  const notes = {}, seconds = [];
  let second = null;
  lines.forEach((l, at) => {
    const wrong = (what) => new Error(`line ${at + 1}: ${what}: ${l}`);
    if (l.startsWith('#')) {
      const m = l.match(/^# (\w+)=(.*)$/);
      if (m) notes[m[1]] = m[2];
      return;
    }
    if (!l || l === COLUMNS) return;
    const cells = l.split(',').map((c) => (c === '' ? null : Number(c)));
    const [ms, x, y, z, light = null, dark = null, lamp = null, skin = null, held = null] = cells;
    if (cells.some((c) => c !== null && !Number.isInteger(c)) || [ms, x, y, z].includes(null)) throw wrong(`not "${COLUMNS}"`);
    if (!second || second.motion.length === SAMPLES) {
      if (skin === null) throw wrong('a second without its first line');
      if (ms < (seconds.at(-1)?.ms ?? -SECOND_MS) + SECOND_MS) throw wrong('a second before the end of the last one');
      second = { ms, skin: !!skin, held: held ?? 0, dark, lamp, light: [], motion: [] };
      seconds.push(second);
    }
    if (ms !== second.ms + second.motion.length * SAMPLE_MS) throw wrong('a sample missing within a second');
    if (second.motion.length % 2 === 0) second.light.push(light);
    second.motion.push([x, y, z]);
  });
  if (second && second.motion.length !== SAMPLES) throw new Error('the last second is cut off');
  if (!seconds.length) throw new Error('no seconds');
  return { notes, seconds };
}

// What is in it, as lines of text. Nothing of the wearer's but whether the watch was worn
export function describe(seconds) {
  const gaps = (seconds.at(-1).ms - seconds[0].ms) / SECOND_MS + 1 - seconds.length;
  const missing = seconds.reduce((n, s) => n + Math.max(0, s.light.filter((l) => l === null).length - ALWAYS_MISSING), 0);
  const held = seconds.reduce((n, s) => n + s.held, 0);
  return [`${seconds.length} s, ${seconds.filter((s) => s.skin).length} of them on skin, ${Math.round(gaps)} s missing between them`,
    `${missing} readings of the light and ${held} samples of the movement missing`];
}

/*
 * What a replay loads: { stretches } for replay.js and { light: [{ n, ... }] }, second n at sample 50 n
 */
export function toReplay(seconds) {
  const stretches = [], light = [];
  for (const s of seconds) {
    const n = Math.round((s.ms - seconds[0].ms) / SECOND_MS);
    if (light.length && n <= light.at(-1).n) throw new Error(`two seconds at ${s.ms} ms`);
    if (light.at(-1)?.n === n - 1) stretches.at(-1).frames.push(...s.motion);
    else stretches.push({ at: n * SAMPLES, frames: [...s.motion] });
    light.push({ n, ...s });
  }
  return { stretches, light };
}

function secondBytes(s) {
  const b = new Uint8Array((READINGS + 3) * 2);
  const v = new DataView(b.buffer);
  [...s.light, s.dark, s.lamp, Number(s.skin)].forEach((n, i) => v.setUint16(i * 2, n ?? NONE, true));
  return b;
}

// The command lines that load the light
export function lightLines(light) {
  const lines = [];
  for (let i = 0; i < light.length;) {
    const group = [light[i]];
    while (group.length < LINE_SECONDS && light[i + group.length]?.n === light[i].n + group.length) group.push(light[i + group.length]);
    const bytes = group.flatMap((s) => [...secondBytes(s)]);
    const line = `replay light ${light[i].n} ${btoa(String.fromCharCode(...bytes))}`;
    if (line.length > LINE_MAX) throw new Error(`a line of ${line.length} bytes`);
    lines.push(line);
    i += group.length;
  }
  return lines;
}

// What "replay check" gives for it as lightcrc
export function lightChecksum(light) {
  let crc = 0;
  for (const s of light) {
    const at = new Uint8Array(4);
    new DataView(at.buffer).setUint32(0, s.n, true);
    crc = crc32(secondBytes(s), crc32(at, crc));
  }
  return (crc >>> 0).toString(16).padStart(8, '0');
}

// All the lines that load a recording into an image with main/replay.conf
export function replayLines(seconds) {
  const { stretches, light } = toReplay(seconds);
  return ['replay clear', ...putLines(stretches), ...lightLines(light), 'replay check'];
}
