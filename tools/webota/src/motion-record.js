// SPDX-License-Identifier: GPL-3.0-only
/*
 * Copyright (c) 2026 Troy Mitchell <me@troy-y.org>
 *
 * The watch's recorder of movement and touches (docs/architecture/motion-recording.md): its pages
 * read from the watch block by block, and read apart by the format of trace/include/trace/record.h,
 * for a replay (replay.js) and as text. What carries a line to the watch is the caller's.
 */
import { crc32 } from './protocol.js';
import { SAMPLE_MS, SEEN } from './replay.js';

export const PAGE = 2048;
export const HEAD = 32;
export const BLOCK_PAGES = 64;
export const BLOCK = BLOCK_PAGES * PAGE;
// The bytes "record read" gives at once (PIECE, services/record/record.c)
export const PIECE = 1488;
const MAGIC = 0x4345524a;
const VERSION = 1;
export const FIRST = 1, ENDED = 2, FULL = 4;
// How a block of samples follows the one before it
const JOINS = ['next', 'reset', 'resume', 'again'];
// enum outcome_kind, services/health/outcome.h: the kinds of a replay's rows
const OUTCOMES = ['reset', 'resume', 'wrist', 'screen', 'raise', 'lower', 'cancel', 'steps', 'turn', 'worn'];
const WHY = ['other', 'crown', 'lower', 'touch', 'wrist', 'asked', 'timeout'];
const KEYS = ['?', 'crown', 'lower'];
const CHARGE = ['none', 'charging', 'full', 'unknown'];

const name = (names, i) => names[i] ?? String(i);
const u16 = (v, at) => v.getUint16(at, true);
const s16 = (v, at) => v.getInt16(at, true);
const u32 = (v, at) => v.getUint32(at, true);

// enum record_mark: its name, the bytes it has at least, and its data as { name: value }
const MARKS = {
  1: ['start', 0, (v) => ({ version: new TextDecoder().decode(v) })],
  2: ['clock', 6, (v) => ({ epoch: u32(v, 0), offset: s16(v, 4) })],
  3: ['panel', 2, (v) => ({ on: v.getUint8(0), why: name(WHY, v.getUint8(1)) })],
  4: ['touch', 5, (v) => ({ down: v.getUint8(0), x: s16(v, 1), y: s16(v, 3) })],
  5: ['crown', 4, (v) => ({ steps: s16(v, 0), phases: s16(v, 2) })],
  6: ['key', 2, (v) => ({ key: name(KEYS, v.getUint8(0)), down: v.getUint8(1) })],
  7: ['battery', 4, (v) => ({ percent: v.getUint8(0), charge: name(CHARGE, v.getUint8(1)), mv: u16(v, 2) })],
  8: ['outcome', 8, (v) => ({ row: name(OUTCOMES, v.getUint8(0)), value: u16(v, 2), extra: u32(v, 4) })],
  9: ['stop', 0, () => ({})],
};

class WrongVersion extends Error {}

// The samples of a block, from at in body: where it ends. last is the sample before it, if any.
function readBlock(body, view, at, last) {
  const head = body[at++];
  const join = JOINS[head >> 5 & 3];
  const count = (head & 31) + 1;
  const mg = [];
  let ms = null;
  if (join === 'next' && !last) throw new Error('a block that goes on from none');
  if (join !== 'next') {
    ms = u32(view, at);
    last = [s16(view, at + 4), s16(view, at + 6), s16(view, at + 8)];
    mg.push(last);
    at += 10;
  }
  const widths = u16(view, at);
  at += 2;
  const w = [0, 5, 10].map((shift) => widths >> shift & 31);
  if (Math.max(...w) > 16) throw new Error('a difference of more than 16 bits');
  let held = 0, bits = 0;
  while (mg.length < count) {
    last = last.map((before, axis) => {
      for (; bits < w[axis]; bits += 8) {
        if (at >= body.length) throw new Error('cut off');
        held |= body[at++] << bits;
      }
      const raw = held & (1 << w[axis]) - 1;
      held >>>= w[axis];
      bits -= w[axis];
      const d = w[axis] && raw >> w[axis] - 1 ? raw - (1 << w[axis]) : raw;
      return (before + d) << 16 >> 16;
    });
    mg.push(last);
  }
  return { at, block: { join, ms, mg } };
}

/*
 * A page: null if it is erased, else { flags, session, number, ms, lost, blocks, marks } with the
 * samples as { join, ms, mg: [[x, y, z], ...] } and the marks as { ms, kind, ... }, both with their
 * places in the page as seq. Throws for one that is damaged, or is no page of a recording.
 */
export function parsePage(bytes) {
  if (bytes.every((b) => b === 0xff)) return null;
  const v = new DataView(bytes.buffer, bytes.byteOffset, PAGE);
  if (u32(v, 0) !== MAGIC) throw new Error('no page of a recording');
  if (crc32(bytes.subarray(HEAD, PAGE), crc32(bytes.subarray(0, HEAD - 4))) !== u32(v, 28)) throw new Error('damaged');
  if (v.getUint8(4) !== VERSION) throw new WrongVersion(`a recording of version ${v.getUint8(4)}, not ${VERSION}`);
  const used = u16(v, 6);
  if (used > PAGE - HEAD) throw new Error('damaged');
  const body = bytes.subarray(HEAD, HEAD + used);
  const view = new DataView(body.buffer, body.byteOffset, body.length);
  const page = { flags: v.getUint8(5), session: u32(v, 8), number: u32(v, 12), ms: u32(v, 16), lost: u32(v, 20), blocks: [], marks: [] };
  let last = null, next = 0;
  for (let at = 0, seq = 0; at < body.length; seq++) {
    if (body[at] & 0x80) {
      const r = readBlock(body, view, at, last);
      at = r.at;
      last = r.block.mg.at(-1);
      r.block.ms ??= next;
      next = r.block.ms + r.block.mg.length * SAMPLE_MS;
      page.blocks.push({ ...r.block, seq });
      continue;
    }
    const size = body[at + 1], ms = u32(view, at + 2);
    const data = new DataView(body.buffer, body.byteOffset + at + 6, size);
    const [kind, least, read] = MARKS[body[at]] ?? [`mark${body[at]}`, 0, () => ({})];
    if (size < least) throw new Error(`a ${kind} of ${size} bytes`);
    // The clock is told with the uptime at which its minute began, which may lie before the start
    page.marks.push({ ms: kind === 'clock' ? ms | 0 : ms, kind, ...read(data), seq });
    at += 6 + size;
  }
  return page;
}

/*
 * A recording from its pages, as exported or as in the flash: { sessions, pages, wrong, lost }, a
 * session { session, version, ended, full, lost, missing, blocks, marks }. Pages that are damaged,
 * as a power cut leaves one, are counted in wrong, and those between two others that are not there
 * in the session's missing.
 */
export function parseRecord(bytes) {
  const pages = [];
  let wrong = 0;
  for (let at = 0; at + PAGE <= bytes.length; at += PAGE) {
    try {
      const page = parsePage(bytes.subarray(at, at + PAGE));
      if (page) pages.push(page);
    } catch (e) {
      if (e instanceof WrongVersion) throw e;
      wrong++;
    }
  }
  if (!pages.length) throw new Error('no page of a recording');
  pages.sort((a, b) => a.number - b.number);
  const sessions = [];
  let before = null;
  for (const p of pages) {
    let s = sessions.at(-1);
    if (s?.session !== p.session) {
      s = { session: p.session, ended: false, full: false, lost: 0, missing: 0, blocks: [], marks: [] };
      sessions.push(s);
    } else {
      s.missing += p.number - before.number - 1;
    }
    for (const b of p.blocks) s.blocks.push(b);
    for (const m of p.marks) s.marks.push(m);
    s.ended ||= !!(p.flags & ENDED);
    s.full ||= !!(p.flags & FULL);
    s.lost = p.lost;
    s.version ??= p.marks.find((m) => m.kind === 'start')?.version;
    before = p;
  }
  return { sessions, pages: pages.length, wrong, lost: sessions.reduce((n, s) => n + s.lost, 0) };
}

export const isRecord = (bytes) => bytes.length >= PAGE && new DataView(bytes.buffer, bytes.byteOffset).getUint32(0, true) === MAGIC;

// The wall clock at an uptime, by the session's clock mark before it, or its first: ms since 1970
function wallAt(session, ms) {
  const clocks = session.marks.filter((m) => m.kind === 'clock');
  const c = clocks.findLast((m) => m.ms <= ms) ?? clocks[0];
  return c ? c.epoch * 1000 + (ms - c.ms) : null;
}

const begin = (s) => Math.min(s.blocks[0]?.ms ?? Infinity, s.marks.find((m) => m.kind === 'start')?.ms ?? s.marks[0]?.ms ?? 0);
const finish = (s) => Math.max((s.blocks.at(-1)?.ms ?? 0) + (s.blocks.at(-1)?.mg.length ?? 0) * SAMPLE_MS, s.marks.at(-1)?.ms ?? 0);

/*
 * Where each session begins on the recording's own time, which starts with the first one: by the
 * wall clock if it is known for both, else a second behind the one before
 */
export function sessionStarts(sessions) {
  const starts = [];
  sessions.forEach((s, i) => {
    const before = sessions[i - 1];
    if (!before) return starts.push(0);
    const end = starts[i - 1] + finish(before) - begin(before) + 1000;
    const from = wallAt(before, begin(before)), to = wallAt(s, begin(s));
    starts.push(Math.max(end, from !== null && to !== null ? starts[i - 1] + to - from : 0));
  });
  return starts;
}

/*
 * What a replay takes of it: [{ stretches, seen, rows }, ...], a part from each reset of the
 * collector to the next, on one time in ms. A replay begins with a reset too, so each part by
 * itself comes out as on the watch. stretches are parseRecording()'s, with cut where the recording
 * broke off; seen what the rules saw besides the samples, and rows what the watch made of them, as
 * rows of a replay without seq.
 */
export function toReplay(record) {
  const parts = [];
  const starts = sessionStarts(record.sessions);
  let end = 0;
  record.sessions.forEach((s, i) => {
    const origin = starts[i] - begin(s);
    const mine = [];
    let part = null, next = null;
    for (const b of s.blocks) {
      if (!part || b.join === 'reset') {
        part = { stretches: [], places: [], outcomes: [], from: b.ms };
        mine.push(part);
        next = null;
      }
      // As parseRecording() has it: a time that moves by less than two periods is no gap
      if (next === null || b.join === 'resume' || b.ms - (next - SAMPLE_MS) >= 2 * SAMPLE_MS) {
        const at = Math.max(Math.round((origin + b.ms) / SAMPLE_MS), end + (end ? 1 : 0));
        part.stretches.push({ at, frames: [] });
        end = at;
      }
      const stretch = part.stretches.at(-1);
      part.places.push({ ms: b.ms, n: b.mg.length, at: end, stretch });
      for (const mg of b.mg) stretch.frames.push(mg);
      end += b.mg.length;
      next = b.ms + b.mg.length * SAMPLE_MS;
    }
    if (part && !s.ended) part.stretches.at(-1).cut = true;
    // Told on the collector's thread after the samples they are of
    let k = 0;
    for (const m of s.marks) {
      if (m.kind !== 'outcome') continue;
      if (m.row === 'reset') while (k + 1 < mine.length && mine[k].from < m.ms) k++;
      mine[k]?.outcomes.push(m);
    }
    parts.push(...mine);
  });
  const state = {};
  return parts.map(({ stretches, places, outcomes }) => {
    const known = { ...state };
    const rows = outcomes.map((m) => outcomeRow(m, stretches, places)).filter(Boolean);
    const first = stretches[0].at * SAMPLE_MS;
    for (const r of rows) if (r.kind === 'screen' || r.kind === 'wrist') state[r.kind] = r.value;
    // What was told before this part still holds
    const seen = ['wrist', 'screen'].filter((kind) => known[kind] !== undefined).map((kind) => ({ ms: first, kind, value: known[kind] }));
    seen.push(...rows.filter((r) => SEEN.includes(r.kind)));
    return { stretches, seen, rows };
  });
}

// The time of a replay for the sample that was at uptime ms, or the nearest there is
function placed(places, ms) {
  let low = 0, high = places.length - 1;
  while (low < high) {
    const mid = (low + high + 1) >> 1;
    if (places[mid].ms <= ms) low = mid;
    else high = mid - 1;
  }
  const p = places[low];
  const at = Math.round((ms - p.ms) / SAMPLE_MS);
  return { at: p.at + Math.max(0, Math.min(p.n - 1, at)), stretch: p.stretch, there: at >= 0 && at < p.n };
}

// What came of a sample
const GESTURES = ['raise', 'lower', 'cancel'];
const OF_SAMPLE = [...GESTURES, 'steps', 'turn'];
// The samples of the collector's longest batch, services/health/zephyr/motion.c
const LONGEST_BATCH = 10;

/*
 * Null for what came of a sample that is not there: it is told at once, and its sample may have waited
 * for the next page, which a power cut took. A replay cannot give it either.
 */
function outcomeRow(m, stretches, places) {
  const { at, stretch, there } = placed(places, m.ms);
  if (!there && OF_SAMPLE.includes(m.row)) return null;
  const row = { ms: at * SAMPLE_MS, kind: m.row, value: m.value, extra: 0 };
  if (m.row === 'lower') row.extra = placed(places, m.extra).at * SAMPLE_MS;
  if (m.row === 'resume') {
    const before = stretches[stretches.indexOf(stretch) - 1];
    row.extra = before ? (stretch.at - before.at - before.frames.length) * SAMPLE_MS : 0;
  }
  return row;
}

// All parts as one recording, the resets among them as gaps, for a replay on a board
export const oneReplay = (parts) => parts.flatMap((p) => p.stretches);

/*
 * What a comparison of a day with its replay is about: each gesture, and the steps of each stretch
 * as one row at its beginning. The collector's batches are not in a recording, so a replay has the
 * same steps in other portions, and a turn that began and ended within one of its batches is not told.
 * Where the recording broke off, what came of the last batch may be missing though its samples are
 * there: neither the steps of that stretch nor its end are compared.
 */
export function coarse(rows, stretches) {
  const out = [];
  const steps = stretches.map((s) => ({ ms: s.at * SAMPLE_MS, kind: 'steps', value: 0, extra: 0 }));
  const known = stretches.map((s) => (s.at + s.frames.length - (s.cut ? LONGEST_BATCH : 0)) * SAMPLE_MS);
  let k = 0;
  for (const { ms, kind, value, extra } of rows) {
    while (k + 1 < steps.length && steps[k + 1].ms <= ms) k++;
    if (kind === 'steps') steps[k].value += value;
    else if (GESTURES.includes(kind) && ms < known[k]) out.push({ ms, kind, value, extra });
  }
  return [...steps.filter((r, i) => r.value && !stretches[i].cut), ...out].map((r, seq) => ({ seq, ...r }));
}

// The rows as of one run: wrist and screen only where they change
export function numbered(rows) {
  const state = {};
  return rows.filter((r) => {
    if (r.kind !== 'wrist' && r.kind !== 'screen') return true;
    const told = state[r.kind] === r.value;
    state[r.kind] = r.value;
    return !told;
  }).map((r, seq) => ({ ...r, seq }));
}

export const samplesCsv = (stretches) =>
  ['ms,x,y,z', ...stretches.flatMap((s) => s.frames.map((mg, i) => `${(s.at + i) * SAMPLE_MS},${mg.join(',')}`))].join('\n') + '\n';

/*
 * The marks as CSV "ms,time,kind,a,b,c", ms on the time of toReplay() to within the sensor's drift,
 * time local where the clock is known
 */
export function marksCsv(record) {
  const starts = sessionStarts(record.sessions);
  const lines = ['ms,time,kind,a,b,c'];
  record.sessions.forEach((s, i) => {
    let offset = s.marks.find((m) => m.kind === 'clock')?.offset ?? 0;
    for (const { ms, kind, seq, ...data } of s.marks) {
      if (kind === 'outcome') continue;
      if (kind === 'clock') offset = data.offset;
      const wall = wallAt(s, ms);
      const time = wall === null ? '' : new Date(wall + offset * 60000).toISOString().slice(0, 23);
      lines.push([starts[i] + ms - begin(s), time, kind, ...Object.values(data), '', '', ''].slice(0, 6).join(','));
    }
  });
  return lines.join('\n') + '\n';
}

export function describe(record) {
  return record.sessions.map((s) => {
    const samples = s.blocks.reduce((n, b) => n + b.mg.length, 0);
    const count = (kind) => s.marks.filter((m) => m.kind === kind).length;
    return `session ${s.session}: ${samples} samples (${(samples * SAMPLE_MS / 3600000).toFixed(2)} h) in ` +
      `${((finish(s) - begin(s)) / 3600000).toFixed(2)} h, ${count('touch')} touches, ${count('panel')} changes of the panel, ` +
      `${s.missing} pages missing, ${s.lost} records dropped, ${s.full ? 'the window was full' : s.ended ? 'stopped' : 'cut off'}`;
  });
}

/*
 * What follows talks to a watch through run(lines), which gives what each line did, as shell.js's
 * runCommand() does, and throws if the watch is out of reach.
 */
async function ask(run, line) {
  const [r] = await run([line]);
  if (r.ret < 0) throw new Error(`"${line}": error ${r.ret}`);
  return r.output;
}

// "record": its first line as { name: value }, and the report below it
export async function recorderStatus(run) {
  const [line, ...report] = (await ask(run, 'record')).split('\n');
  if (!line.startsWith('state=')) throw new Error('no answer to "record"');
  return { ...Object.fromEntries(line.trim().split(' ').map((w) => w.split('='))), report: report.filter(Boolean) };
}

// Until its job is over
export async function settled(run, sleep) {
  for (;;) {
    const s = await recorderStatus(run);
    if (s.state !== 'busy') return s;
    await sleep(500);
  }
}

// "704-706,720" as the blocks
export function blockList(text) {
  if (text === 'none') return [];
  if (text.includes('...')) throw new Error('more pieces of the window than the watch can tell');
  return text.split(',').flatMap((part) => {
    const [from, to = from] = part.split('-').map(Number);
    return Array.from({ length: to - from + 1 }, (_, i) => from + i);
  });
}

function fromBase64(text) {
  const raw = atob(text.trim());
  return Uint8Array.from(raw, (c) => c.charCodeAt(0));
}

const sumOf = (bytes) => crc32(bytes).toString(16).padStart(8, '0');

// The lines sent together
const GROUP = 16;

/*
 * The recording as one array of whole pages, a block after the other, the last one as far as it is
 * written. have is what an earlier call gave, or as much of it as was saved: a block whose sum is the
 * watch's is not read again. save(bytes) is called after each block with all there is so far.
 */
export async function exportRecord(run, { have = new Uint8Array(0), memory = false, tries = 3, progress = () => {}, save = () => {}, sleep }) {
  const s = await settled(run, sleep);
  const blocks = blockList(memory ? s.memory : s.flash);
  if (!blocks.length) throw new Error(`no recording in the ${memory ? 'memory' : 'flash'}`);
  let bytes = new Uint8Array(blocks.length * BLOCK).fill(0xff);
  bytes.set(have.subarray(0, bytes.length));
  let end = 0, read = 0;
  for (const [i, block] of blocks.entries()) {
    const start = i * BLOCK;
    for (let n = 1; ; n++) {
      const m = (await ask(run, `record sum ${block}`)).match(/^block=(\d+) pages=(\d+) crc=([0-9a-f]{8})$/m);
      if (!m || Number(m[1]) !== block) throw new Error(`no sum of block ${block}`);
      const size = Number(m[2]) * PAGE;
      const part = bytes.subarray(start, start + size);
      end = start + size;
      if (sumOf(part) === m[3]) break;
      if (n > tries) throw new Error(`block ${block} comes out different each time`);
      // Pages are only ever added: what an earlier try has of the block may do
      const from = n === 1 ? Math.floor(Math.max(0, Math.min(have.length - start, size)) / PIECE) * PIECE : 0;
      const lines = [];
      for (let at = from; at < size; at += PIECE) lines.push(`record read ${block} ${at}`);
      for (let k = 0; k < lines.length; k += GROUP) {
        const group = lines.slice(k, k + GROUP);
        const results = await run(group);
        results.forEach((r, j) => {
          if (r.ret < 0) throw new Error(`"${group[j]}": error ${r.ret}`);
          const piece = fromBase64(r.output);
          const at = from + (k + j) * PIECE;
          part.set(piece.subarray(0, Math.max(0, part.length - at)), at);
        });
        progress(i, blocks.length, Math.min(size, from + (k + group.length) * PIECE), size);
      }
      read++;
    }
    save(bytes.subarray(0, end));
  }
  return { bytes: bytes.subarray(0, end), blocks, read };
}
