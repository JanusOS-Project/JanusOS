// SPDX-License-Identifier: GPL-3.0-only
/*
 * Copyright (c) 2026 Troy Mitchell <me@troy-y.org>
 *
 * A stand-in for the watch, for node: a link that answers as dfu should, and writes down
 * what was sent and what was answered, as a recording dfu_replay() plays (format in
 * dfu/include/dfu/dfu.h). Its answers are what the C receiver is checked against; the
 * backup's pages are those of a made-up NAND the C test has the same of (tests/dfu/nand.c).
 */
import { Reassembler, fragments, message, parseMessage, MSG, ERR, crc32, put16, put32, u16, u32 } from '../src/protocol.js';

const REC = { WRITE: 1, EXPECT: 2, EXPECT_MSG: 3, DISCONNECT: 4 };

// ---- the made-up NAND, as tests/dfu/nand.c has it

const K = 1024, M = 1024 * 1024;

// A Pro Max's original layout: a
// real watch's flash for the fake ones, now that the page itself knows no model
export const PRO_MAX_LAYOUT = [
  { name: 'ftab', base: 0x0, size: 128 * K, ftab: 0 },
  { name: 'ftab backup', base: 0x20000, size: 128 * K },
  { name: 'bootloader', base: 0x60000, size: 64 * K, ftab: 3 },
  { name: 'sys', base: 0xc0000, size: 2 * M },
  { name: 'slot A', base: 0x2c0000, size: 0x389000, ftab: 4 },
  { name: 'slot B', base: 0x660000, size: 0x389000, ftab: 8 },
];

// And an ULTRA3's, which differs in its slots alone
export const ULTRA3_LAYOUT = PRO_MAX_LAYOUT.map((p) => ({ ...p,
  ...{ 4: { size: 0x360000 }, 8: { base: 0x620000, size: 0x360000 } }[p.ftab] }));

export const NAND = {
  pageSize: 2048, spareSize: 64, pagesPerBlock: 4, blocks: 3,
  id: Uint8Array.of(0xef, 0xaa, 0x21),
  // Block 1 is marked bad; page 5 reads with 2 bits corrected, page 9 with too many, page 10 not
  badBlock: 1, correctedPage: 5, eccFailPage: 9, readErrPage: 10,
};

// A 4 Gbit chip of 256 KB blocks
// one: block 1023 bad, every page read right
export const NAND_4G = {
  pageSize: 2048, spareSize: 128, pagesPerBlock: 128, blocks: 2048,
  id: Uint8Array.of(0x5e, 0x44, 0x5e),
  badBlock: 1023, correctedPage: -1, eccFailPage: -1, readErrPage: -1,
};

// What JBM of tests/dfu says of the watch: the ftab a pattern of 260 bytes, the chip
// the made-up NAND
export const DEVICE = {
  model: 'hk10promax', version: 'test 1', nandId: NAND.id,
  ftab: Uint8Array.from({ length: 260 }, (_, i) => (i * 5 + 1) & 0xff),
  nand: { pageSize: NAND.pageSize, spareSize: NAND.spareSize, pagesPerBlock: NAND.pagesPerBlock, blocks: NAND.blocks },
  // DFU_INFO_RAM_LOAD: JBM loads a program into RAM
  flags: 1,
};

// DEVICE_INFO_RSP as dfu/info.c sends it, version 7: the chip's geometry past the ftab,
// then the flags, the whole version, and what JBM read of the watch's own firmware, its
// name, number and version and its partitions (vendor: { name, typeId, version, parts }), none
// in tests/dfu's; and past version 6's 962 bytes the version of the JBM beside a JanusOS
export function deviceInfoMessage(ready = true, janus = false, vendor = null, bootManager = '') {
  const b = new Uint8Array(1010);
  const text = (at, t) => { for (let i = 0; i < t.length; i++) b[at + i] = t.charCodeAt(i); };
  put16(b, 0, ready ? ERR.NONE : ERR.NOT_READY); put16(b, 2, 7);
  if (ready) {
    text(4, DEVICE.model);
    text(28, DEVICE.version.slice(0, 31));
    text(349, DEVICE.version);
    if (vendor) {
      text(397, vendor.name); put32(b, 429, vendor.typeId); text(433, vendor.version);
      b[449] = vendor.parts.length;
      vendor.parts.forEach((p, i) => { text(450 + 32 * i, p.name); put32(b, 474 + 32 * i, p.base); put32(b, 478 + 32 * i, p.size); });
    }
    text(962, bootManager);
    b[60] = DEVICE.nandId.length; b.set(DEVICE.nandId, 61);
    b[69] = janus ? 1 : 0;
    put16(b, 70, DEVICE.ftab.length); b.set(DEVICE.ftab, 72);
    // JanusOS reads no chip
    if (!janus) {
      const n = DEVICE.nand;
      [n.pageSize, n.spareSize, n.pagesPerBlock, n.blocks].forEach((v, i) => put32(b, 332 + 4 * i, v));
      b[348] = DEVICE.flags;
    }
  }
  return message(MSG.DEVICE_INFO_RSP, b);
}

// JBM's view tests/dfu's remote test has: the menu, JanusOS installed
export const VIEW = { seq: 7, screen: 11, battery: 80, flags: 0x0e, percent: 0, done: 0, total: 0, why: 'asked' };

/*
 * A VIEW as dfu/remote.c sends it, version 2: the blocks erased, done of total; or as
 * version 1 had it, the seconds of a wait in their place (leftS)
 */
export function viewMessage(v = VIEW, version = 2) {
  const b = new Uint8Array(v ? 80 : 4);
  put16(b, 0, v ? ERR.NONE : ERR.NOT_READY); put16(b, 2, version);
  if (v) {
    put32(b, 4, v.seq); b[8] = v.screen; b[9] = v.battery ?? 0xff; b[10] = v.flags; b[11] = v.percent;
    if (version >= 2) { put16(b, 12, v.done ?? 0); put16(b, 14, v.total ?? 0); } else put32(b, 12, v.leftS ?? 0);
    for (let i = 0; i < v.why.length; i++) b[16 + i] = v.why.charCodeAt(i);
  }
  return message(MSG.VIEW, b);
}

// The made-up log tests/dfu's has the same of: line k is "line kkkk\n", 10 bytes; the log RAM
// holds bytes oldest to end, of the program's session
export const LOG = { session: 3, oldest: 100, end: 1300 };

export function logBytes(from, to) {
  const b = new Uint8Array(to - from);
  for (let i = from; i < to; i++) {
    b[i - from] = `line ${String(Math.floor(i / 10)).padStart(4, '0')}\n`.charCodeAt(i % 10);
  }
  return b;
}

// Its crash record, as link/link_log.c lays it out: a fault in gui, 16 stack bytes
export const CRASH = { session: 2, kind: 1, reason: 4, flags: 1, program: 'JanusOS 0.1',
  thread: 'gui', seq: 1234, sp: 0x20001000, stack: 16 };

export function crashRecord() {
  const r = new Uint8Array(120 + CRASH.stack);
  put32(r, 0, CRASH.session); put32(r, 4, CRASH.kind); put32(r, 8, CRASH.reason);
  put32(r, 12, CRASH.flags);
  for (let i = 0; i < CRASH.program.length; i++) r[16 + i] = CRASH.program.charCodeAt(i);
  for (let i = 0; i < CRASH.thread.length; i++) r[40 + i] = CRASH.thread.charCodeAt(i);
  put32(r, 56, CRASH.seq);
  for (let i = 0; i < 8; i++) put32(r, 64 + 4 * i, 0x1000 + i);
  for (let i = 0; i < 4; i++) put32(r, 96 + 4 * i, 0x100 + i);
  put32(r, 112, CRASH.sp); put32(r, 116, CRASH.stack);
  for (let i = 0; i < CRASH.stack; i++) r[120 + i] = (i * 3 + 1) & 0xff;
  return r;
}

// What tests/dfu's shell answers a line with, as dfu/shell.c lays it out: "ran: LINE",
// "nosuch" not found; with shell 'none', no shell at all
export function shellResult(shell, line) {
  const short = (code) => { const b = new Uint8Array(2); put16(b, 0, code); return message(MSG.SHELL_RESULT, b); };
  if (shell === 'none') return short(ERR.NOT_READY);
  if (!line.length || line.length > 255) return short(ERR.PARAMETER_INVALID);
  const text = String.fromCharCode(...line);
  const out = new TextEncoder().encode(text === 'nosuch' ? 'nosuch: command not found\n' : `ran: ${text}\n`);
  const b = new Uint8Array(8 + out.length);
  put32(b, 2, text === 'nosuch' ? -8 >>> 0 : 0);
  b.set(out, 8);
  return message(MSG.SHELL_RESULT, b);
}

// ---- a development JanusOS's power diary (docs/architecture/power-usage.md)

const USAGE_HOUR = ['seq', 'utc', 'offset_min', 'flags', 'span_ms', 'mv0', 'mv1', 'pct0', 'pct1', 'supply_ms',
  'lit_ms', 'light', 'frames', 'run0_ms', 'run1_ms', 'run2_ms', 'run3_ms', 'idle_ms', 'deep_ms', 'deep_n',
  'gpu_us', 'touch_ms', 'motion_ms', 'motor_ms', 'adv_slow_ms', 'adv_fast_ms', 'conn_idle_ms', 'conn_fast_ms', 'sent',
  'received', 'flash_read', 'flash_written', 'flash_erased', 'wake_crown', 'wake_lower', 'wake_touch', 'wake_wrist',
  'wake_other', 'raises', 'unused', 'unused_ms', 'dark_deep_ms', 'wait_timer_ms', 'wait_radio_ms', 'wait_device_ms', 'wait_cost_ms', 'wait_other_ms', 'build'];
const USAGE_COLUMNS = { hours: USAGE_HOUR,
  apps: ['hour', 'app', 'visits', 'lit_ms', 'light', 'run_ms', 'kcycles', 'gpu_us', 'frames', 'inputs', 'tail_ms'],
  threads: ['hour', 'thread', 'kcycles', 'dark_kcycles'], wakes: ['hour', 'source', 'deep', 'idle'],
  events: ['seq', 'utc', 'ms', 'kind', 'detail', 'extra', 'end', 'tail_ms'] };
// What a watch before the wakes were told gives: those columns, and no table of wakes
export const OLD_USAGE = { columns: { hours: USAGE_HOUR.slice(0, USAGE_HOUR.indexOf('unused_ms')), apps: USAGE_COLUMNS.apps.slice(0, 8),
  threads: ['hour', 'thread', 'kcycles'], events: USAGE_COLUMNS.events.slice(0, 6) }, tables: ['hours', 'apps', 'threads', 'events'] };
const ERANGE = -34, EINVAL = -22, ENOSPC = -28;
const bytes = (text) => new TextEncoder().encode(text).length;

// An hour's row, every column 0 but those given
export const usageHour = (o) => ({ ...Object.fromEntries(USAGE_HOUR.map((k) => [k, 0])), span_ms: 3600000, ...o });

/*
 * Some days on the wrist, made up but the same each time: nights in deep sleep, an hour of each day
 * connected and out of it for a while, a restart into another version in the second morning, a
 * charge in its evening, the last hour under way. days whole ones from local midnight, start in
 * UTC, offset in minutes; then hours of the day after.
 */
export function usageDays({ days = 2, hours: more = 15, offset = 60, start = 1797634800 } = {}) {
  let seed = 7;
  const rnd = (n) => { seed = (seed * 1103515245 + 12345) % 2147483648; return Math.floor((seed / 2147483648) * n); };
  // Ids are the watch's: one for a name of any kind but a rate
  const d = { session: 4, offset, names: { app: ['face', 'launcher', 'weather', 'Mail, "new" <b>&amp;</b>', '天气', 'other'],
    thread: { 6: 'gui', 7: 'main', 8: 'BT RX', 9: 'system', 10: 'storage', 11: 'weather', 12: 'Mail, "new" <b>&amp;</b>', 13: 'idle' },
    rate: [240000000, 144000000, 48000000, 24000000], wait: { 20: 'system', 21: 'link' },
    irq: { 22: 'bluetooth', 23: 'key-crown', 24: 'accelerometer@19', 25: 'gpio@500a0000' },
    wake: { 26: 'timer', 27: 'several', 28: 'unknown' }, build: { 30: '0.1.0-a1b2c3d', 31: '0.1.0-e4f5a6b' } },
  hours: [], apps: [], threads: [], wakes: [], events: [] };
  const event = (utc, ms, kind, detail, extra, end = 0, tail_ms = 0) => d.events.push({ seq: d.events.length, utc, ms, kind, detail, extra, end, tail_ms });
  let charge = 98;
  let build = 30;
  const part = (utc, span, busy, o = {}) => {
    const seq = d.hours.length;
    const wake = [2, 1, 1, 6, 0].map((n) => (busy ? rnd(n * busy + 1) : 0));
    const on = wake.reduce((a, b) => a + b, 0);
    const lit = on ? Math.min(on * (5000 + rnd(9000)) + (busy > 1 ? rnd(300000) : 0), span / 2) : 0;
    const [crown, lower, touch, wrist, other] = wake;
    const supply = o.supply ?? 0, conn = o.connected ? Math.round(span * 0.6) : 0;
    const dark = span - lit;
    // Awake, at each rate: while lit, then in the dark
    const runLit = [0.12, 0.06, 0.04, 0].map((k) => Math.round(lit * k)), runDark = [0, 0, 0.001, 0.003].map((k) => Math.round(dark * k));
    const run = runLit.map((v, i) => v + runDark[i]);
    const wait = (conn ? [0.03, 0.14, 0.002, 0.01, 0] : [0.0005, 0, 0, 0.0005, 0]).map((k) => Math.round(dark * k));
    const pct0 = Math.floor(charge);
    charge = Math.min(100, charge + (supply ? (supply / 3600000) * 70 : -(span * 0.0000001 + lit * 0.0000022)));
    // Each stretch lit as long as the others: what the inputs left of it is its tail
    const each = on ? Math.floor(lit / on) : 0;
    const unused = Math.floor(wrist / 2);
    const h = usageHour({ seq, utc, offset_min: offset, flags: o.flags ?? 0, span_ms: span, mv0: 3500 + pct0 * 8, mv1: 3500 + Math.floor(charge) * 8,
      pct0, pct1: Math.floor(charge), supply_ms: supply, lit_ms: lit, light: Math.round((lit * 45) / 1000),
      frames: Math.round(lit / 90), run0_ms: run[0], run1_ms: run[1], run2_ms: run[2], run3_ms: run[3],
      gpu_us: Math.round(lit * 130), touch_ms: lit, motion_ms: busy ? Math.round(span / 3) : 0,
      motor_ms: (crown + lower) * 40, adv_slow_ms: Math.max(span - conn - 60000 * on, 0), adv_fast_ms: Math.min(60000 * on, span - conn),
      conn_idle_ms: Math.round(conn * 0.9), conn_fast_ms: conn - Math.round(conn * 0.9), sent: conn ? 90 + rnd(40) : 0, received: conn ? 20 + rnd(9) : 0,
      flash_read: lit ? 40 + rnd(800) : 2, flash_written: 4 + rnd(12), flash_erased: rnd(3),
      wake_crown: crown, wake_lower: lower, wake_touch: touch, wake_wrist: wrist, wake_other: other, raises: wrist * 2, unused, unused_ms: unused * each,
      wait_timer_ms: wait[0], wait_radio_ms: wait[1], wait_device_ms: wait[2], wait_cost_ms: wait[3], wait_other_ms: wait[4], build });
    h.idle_ms = lit - runLit.reduce((a, b) => a + b, 0) + wait.reduce((a, b) => a + b, 0);
    h.deep_ms = span - run.reduce((a, b) => a + b, 0) - h.idle_ms;
    h.dark_deep_ms = dark - Math.round(dark * 0.004) - wait.reduce((a, b) => a + b, 0);
    d.hours.push(h);
    const shares = lit ? [[0, 0.5], [1, 0.1], [2 + (seq % 3), 0.3]] : [];
    let inputs = 0, tail = 0;
    let at = utc + 30;
    wake.forEach((n, i) => {
      for (let k = 0; k < n; k++) {
        const said = i === 3 && k < unused ? 0 : 1 + rnd(5), left = said ? Math.min(10000, Math.floor(each / 2)) : each;
        const end = i === 3 && k % 2 ? 2 : 1;
        event(at, each, 'front', shares[k % 3][0], 0);
        event(at, each, 'lit', [1, 2, 3, 4, 0][i], said, end, left);
        inputs += said;
        tail += left;
        at += Math.floor((span / 1000 - 60) / on);
      }
    });
    for (const [app, k] of shares) {
      d.apps.push({ hour: seq, app, visits: 1 + rnd(on), lit_ms: Math.round(lit * k), light: Math.round(h.light * k),
        run_ms: Math.round(lit * 0.22 * k), kcycles: Math.round(runLit[0] * k * 200), gpu_us: Math.round(h.gpu_us * k), frames: Math.round(h.frames * k),
        inputs: Math.round(inputs * k), tail_ms: Math.round(tail * k) });
    }
    // The cycles of each: while lit, and in the dark. The apps with a thread are 2 and 3
    const inFront = shares[2]?.[0];
    for (const [thread, k, night] of [[6, 30, 0], [7, 8, 0], [8, 5, 2], [9, 2, 5], [10, 1, 2], [11, inFront === 2 ? 6 : 0, 1], [12, inFront === 3 ? 4 : 0, 0], [13, 3, 9]]) {
      const awake = Math.round(runLit[0] * k * 2), dimmed = Math.round((dark * night) / 2000);
      if (awake + dimmed) d.threads.push({ hour: seq, thread, kcycles: awake + dimmed, dark_kcycles: dimmed });
    }
    const minutes = Math.round(dark / 60000);
    for (const [source, deep, idle] of [[20, minutes, 0], [21, conn ? minutes * 2 : 0, conn ? minutes : 0], [22, conn ? minutes : Math.round(minutes / 20), conn ? minutes * 3 : 0],
      [23, crown, 0], [24, wrist * 2, 0], [25, busy, 0], [26, Math.round(minutes / 10), conn ? minutes : 1], [27, 1, 0], [28, busy ? 2 : 0, 0]]) {
      if (deep + idle) d.wakes.push({ hour: seq, source, deep, idle });
    }
    h.deep_n = d.wakes.reduce((n, w) => n + (w.hour === seq ? w.deep : 0), 0);
  };
  event(start, 0, 'start', 1, d.session);
  const total = days * 24 + more;
  for (let i = 0; i < total; i++) {
    const utc = start + i * 3600, hour = i % 24;
    const busy = hour < 7 || hour > 22 ? 0 : hour % 5 === 3 ? 3 : 1;
    if (i === 34) {
      part(utc, 1200000, 1, { flags: 2 });
      event(utc + 1210, 0, 'start', 2, ++d.session);
      build = 31;
      part(utc + 1210, 2390000, 2, { flags: 1 });
    } else if (i === 43) {
      event(utc + 600, 0, 'supply', 1, 3920);
      part(utc, 3600000, 1, { supply: 2400000 });
      event(utc + 3000, 0, 'supply', 0, 4240);
    } else part(utc, i === total - 1 ? 1500000 : 3600000, busy, { flags: i === total - 1 ? 8 : 0, connected: hour === 13 });
  }
  d.utc = start + (total - 1) * 3600 + 1500;
  return d;
}

/*
 * The watch's answers to "usage" over a diary such as usageDays()'s, as trace/usage.h gives them:
 * whole rows in at most room bytes, an hour's rows never split between two answers. first is the
 * oldest hour and event left, firstRows the oldest hour whose apps, threads and wakes are: the
 * hours before it are refused, or with silent passed over. moreNames: "usage names N" goes on
 * after the first N of them. columns and tables are those the version has, as OLD_USAGE.
 */
export class UsageModel {
  constructor(diary = usageDays(), opts = {}) {
    Object.assign(this, { diary, room: 2047, first: { hours: 0, events: 0 }, firstRows: { apps: 0, threads: 0, wakes: 0 }, silent: false, moreNames: true, tables: Object.keys(USAGE_COLUMNS),
      sources: 'panel+touch+motion+motor+advertising+connection+supply+gpu+frames+sent+received+flash_read+flash_written+flash_erased+raises' }, opts);
    this.asked = [];
  }

  end(table) { return this.diary[table].length ? this.diary[table].at(-1).seq + 1 : 0; }

  run(line) {
    this.asked.push(line);
    const d = this.diary;
    const good = (output) => ({ ret: 0, cut: false, output });
    if (line === 'usage') {
      return good(`version=1 session=${d.session} utc=${d.utc} offset=${d.offset} hours=${this.first.hours}-${this.end('hours')} `
        + `events=${this.first.events}-${this.end('events')} pending=0 errors=0 sources=${this.sources}\n`);
    }
    const names = /^usage names(?: (\d+))?$/.exec(line);
    if (names && (!names[1] || this.moreNames)) {
      const rows = Object.entries(d.names).flatMap(([kind, list]) => Object.entries(list).map(([id, name]) => `${kind},${id},${name}\n`));
      if (Number(names[1] ?? 0) > rows.length) return { ret: ERANGE, cut: false, output: '' };
      let list = 'kind,id,name\n';
      for (const r of rows.slice(Number(names[1] ?? 0))) {
        if (bytes(list + r) > this.room) break;
        list += r;
      }
      return good(list);
    }
    const [, table, n] = /^usage (\w+) (\d+)$/.exec(line) ?? [];
    if (!this.tables.includes(table)) return { ret: EINVAL, cut: false, output: '' };
    const key = table === 'hours' || table === 'events' ? 'seq' : 'hour';
    const from = Number(n);
    const first = key === 'seq' ? this.first[table] : this.silent ? this.first.hours : Math.max(this.first.hours, this.firstRows[table]);
    if (from < first || from > this.end(key === 'hour' ? 'hours' : table)) return { ret: ERANGE, cut: false, output: '' };
    const columns = this.columns?.[table] ?? USAGE_COLUMNS[table];
    let out = `${columns.join(',')}\n`;
    const groups = Map.groupBy(d[table].filter((r) => r[key] >= from && (key === 'seq' || r.hour >= this.firstRows[table])), (r) => r[key]);
    let any = false;
    for (const rows of groups.values()) {
      const text = rows.map((r) => `${columns.map((c) => r[c] ?? 0).join(',')}\n`).join('');
      if (bytes(out + text) > this.room) {
        if (!any) return { ret: ENOSPC, cut: true, output: '' };
        break;
      }
      out += text;
      any = true;
    }
    return good(out);
  }

  // SHELL_RESULT's message, as dfu/shell.c lays it out
  result(line) {
    if (!line.length || line.length > 255) return shellResult('', line);
    const r = this.run(new TextDecoder().decode(line));
    const text = new TextEncoder().encode(r.output);
    const b = new Uint8Array(8 + text.length);
    put32(b, 2, r.ret >>> 0);
    b[6] = r.cut ? 1 : 0;
    b.set(text, 8);
    return message(MSG.SHELL_RESULT, b);
  }
}

export function nandPage(index, nand = NAND) {
  const data = new Uint8Array(nand.pageSize), spare = new Uint8Array(nand.spareSize);
  for (let i = 0; i < data.length; i++) data[i] = (index * 7 + i * 13 + (i >> 8)) & 0xff;
  for (let j = 0; j < spare.length; j++) spare[j] = (index * 3 + j) & 0xff;
  if (index === nand.badBlock * nand.pagesPerBlock) spare[0] = 0;
  return { data, spare };
}

export function pageMessage(index, nand = NAND) {
  const bad = Math.floor(index / nand.pagesPerBlock) === nand.badBlock;
  let flags = bad ? 1 : 0, corrected = 0;
  let { data, spare } = nandPage(index, nand);
  if (index === nand.correctedPage) corrected = 2;
  if (index === nand.eccFailPage) flags |= 2;
  if (index === nand.readErrPage) { flags |= 4; data = data.subarray(0, 0); spare = spare.subarray(0, 0); }
  const b = new Uint8Array(16 + data.length + spare.length);
  put32(b, 0, index); b[4] = flags; b[5] = corrected;
  put16(b, 6, data.length); put16(b, 8, spare.length);
  b.set(data, 16); b.set(spare, 16 + data.length);
  put32(b, 12, crc32(b.subarray(16)));
  return message(MSG.BACKUP_PAGE, b);
}

// ---- test images

export function pattern(len, seed) {
  const d = new Uint8Array(len);
  for (let i = 0; i < len; i++) d[i] = (i * 7 + seed + (i >> 11)) & 0xff;
  return d;
}

// ---- the link

export class ModelLink {
  /**
   * @param mtu   bytes a write or notification carries
   * @param opts  answers: { [msgId]: code or function(msg) returning a list of messages },
   *              version: the sender's, backup: 'ready', 'declined' or 'wait', device:
   *              'none' for a JBM not ready to say, 'janus' for JanusOS answering,
   *              usage: a UsageModel, whose diary the command line reads,
   *              late: { id, messages }, the first answer of that id seen by the sender only
   *              after as many messages more, as one on its way while packets go out
   */
  constructor(mtu, opts = {}) {
    this.mtu = mtu;
    this.opts = opts;
    this.records = [];
    this.onNotify = null;
    this.held = [];
    this.reset();
  }

  reset() {
    this.rx = new Reassembler();
    this.images = {};
    this.cur = null;
  }

  disconnect() {
    this.records.push([REC.DISCONNECT, new Uint8Array(0)]);
    this.reset();
  }

  async write(bytes) {
    this.records.push([REC.WRITE, bytes.slice()]);
    const m = this.rx.push(bytes);
    if (!m) return;
    const held = this.held.splice(0);
    for (const a of this._answer(parseMessage(m))) this._notify(a);
    for (const h of held) {
      if (--h.messages > 0) this.held.push(h);
      else for (const f of h.frags) this.onNotify(f);
    }
  }

  _notify(a) {
    if (a.exact) this.records.push([REC.EXPECT_MSG, a.msg]);
    else {
      const e = new Uint8Array(6);
      put16(e, 0, a.id); e[2] = a.size; put16(e, 4, a.code);
      this.records.push([REC.EXPECT, e]);
    }
    const msg = a.msg || message(a.id, a.body);
    const late = this.opts.late;
    if (late && u16(msg, 0) === late.id) {
      this.opts.late = null;
      this.held.push({ messages: late.messages, frags: fragments(msg, this.mtu) });
      return;
    }
    for (const f of fragments(msg, this.mtu)) this.onNotify(f);
  }

  // What the receiver answers m with: [{ id, size, code, body }] or exact messages
  _answer(m) {
    const o = this.opts.answers?.[m.id];
    if (typeof o === 'function') return o(m, this);
    const code = typeof o === 'number' ? o : ERR.NONE;
    const plain = (id, len, size = 2) => {
      const body = new Uint8Array(len);
      if (size === 1) body[0] = code; else put16(body, 0, code);
      return [{ id, size, code, body }];
    };
    switch (m.id) {
    case MSG.FILE_INIT: {
      const r = plain(MSG.FILE_INIT_RSP, 12);
      r[0].body[8] = 2;
      return r;
    }
    case MSG.INIT_EXT: return plain(MSG.INIT_EXT_RSP, 12);
    case MSG.IMAGE_START:
      this.cur = { id: m.body[9], packets: u32(m.body, 4), rsp: m.body[8] };
      (this.started ??= []).push(this.cur);
      return plain(MSG.IMAGE_START_RSP, 4);
    case MSG.IMAGE_PACKET: {
      const index = (this.opts.version ?? 100) >= 102 ? u32(m.body, 0) : u16(m.body, 2);
      if (index === this.cur.packets || (this.cur.rsp && index % this.cur.rsp === 0))
        return plain(MSG.IMAGE_PACKET_RSP, 2);
      return [];
    }
    case MSG.IMAGE_END: return plain(MSG.IMAGE_END_RSP, 2);
    case MSG.TRANSMISSION_END: return plain(MSG.END_IND, 1, 1);
    case MSG.BACKUP_INFO: return [this._info()];
    case MSG.BACKUP_READ: return this._read(u32(m.body, 0), u32(m.body, 4));
    case MSG.REBOOT: {
      // As dfu/control.c: JanusOS takes it, JBM has none to take
      const r = new Uint8Array(2);
      const code = m.body.length < 1 || m.body[0] > 1 ? ERR.PARAMETER_INVALID :
        this.opts.device !== 'janus' ? ERR.NOT_READY : ERR.NONE;
      if (code === ERR.NONE) (this.reboots ??= []).push(m.body[0]);
      put16(r, 0, code);
      return [{ exact: true, msg: message(MSG.REBOOT_RSP, r) }];
    }
    case MSG.DEVICE_INFO:
      return [{ exact: true, msg: deviceInfoMessage(this.opts.device !== 'none', this.opts.device === 'janus') }];
    case MSG.BACKUP_END:
      // As dfu: given up, the backup is no longer offered, until the user retries
      if (m.body[0] !== 0) this.opts.backup = 'wait';
      return [{ exact: true, msg: message(MSG.BACKUP_END_RSP, new Uint8Array(2)) }];
    case MSG.LOG_SUBSCRIBE: return this._subscribe(m.body);
    case MSG.CRASH_GET: {
      // As dfu/log.c: NOT_READY without a log RAM, the record, or nothing past the version
      const rec = this.opts.log === 'none' || this.opts.crash === 'none' ? new Uint8Array(0) : crashRecord();
      const b = new Uint8Array(4 + rec.length);
      put16(b, 0, this.opts.log === 'none' ? ERR.NOT_READY : ERR.NONE); put16(b, 2, 1);
      b.set(rec, 4);
      return [{ exact: true, msg: message(MSG.CRASH, b) }];
    }
    case MSG.SHELL_RUN:
      return [{ exact: true, msg: this.opts.usage ? this.opts.usage.result(m.body) : shellResult(this.opts.shell, m.body) }];
    case MSG.VIEW_GET: return [{ exact: true, msg: viewMessage(this.opts.view === undefined ? VIEW : this.opts.view) }];
    case MSG.ANSWER: {
      // As tests/dfu's JBM: the answers of install.h, up to 11, and 0x80, on its screen;
      // the restart, powering off and the menu on any
      const r = new Uint8Array(2);
      const v = this.opts.view === undefined ? VIEW : this.opts.view;
      const a = m.body[0];
      const control = a >= 9 && a <= 11;
      put16(r, 0, m.body.length < 2 || (a > 11 && a !== 0x80) ? ERR.PARAMETER_INVALID :
        !control && (!v || m.body[1] !== v.screen) ? ERR.UNEXPECT_STATE : ERR.NONE);
      return [{ exact: true, msg: message(MSG.ANSWER_RSP, r) }];
    }
    default: return [];
    }
  }

  // As dfu/log.c, and what it sends at once: the log from where asked, in messages of
  // as much as a notification carries
  _subscribe(body) {
    if (this.opts.log === 'none' || body.length < 9) {
      const r = new Uint8Array(4);
      put16(r, 0, this.opts.log === 'none' ? ERR.NOT_READY : ERR.PARAMETER_INVALID); put16(r, 2, 1);
      return [{ exact: true, msg: message(MSG.LOG_SUBSCRIBE_RSP, r) }];
    }
    const lo = u32(body, 1), hi = u32(body, 5);
    let from = hi === 0xffffffff && lo === 0xffffffff ? LOG.end : hi * 2 ** 32 + lo;
    if (from > LOG.end || from < LOG.oldest) from = LOG.oldest;
    const r = new Uint8Array(24);
    put16(r, 2, 1); put32(r, 4, LOG.session); put32(r, 8, LOG.oldest); put32(r, 16, LOG.end);
    const out = [{ exact: true, msg: message(MSG.LOG_SUBSCRIBE_RSP, r) }];
    if (body[0] === 0) return out;
    const room = Math.min(480, this.mtu - 16);
    for (let s = from; s < LOG.end; s += room) {
      const n = Math.min(room, LOG.end - s);
      const d = new Uint8Array(8 + n);
      put32(d, 0, s);
      d.set(logBytes(s, s + n), 8);
      out.push({ exact: true, msg: message(MSG.LOG_DATA, d) });
    }
    return out;
  }

  _info() {
    const b = new Uint8Array(32);
    const state = this.opts.backup ?? 'ready';
    put16(b, 0, state === 'ready' ? ERR.NONE : state === 'declined' ? ERR.USER_REJECT : ERR.NOT_READY);
    put16(b, 2, 1);
    const nand = this.opts.nand ?? NAND;
    if (state === 'ready') {
      put32(b, 4, nand.pageSize); put32(b, 8, nand.spareSize);
      put32(b, 12, nand.pagesPerBlock); put32(b, 16, nand.blocks);
      b[20] = nand.id.length; b.set(nand.id, 21);
    }
    return { exact: true, msg: message(MSG.BACKUP_INFO_RSP, b) };
  }

  _read(first, count) {
    const nand = this.opts.nand ?? NAND;
    const total = nand.pagesPerBlock * nand.blocks;
    const state = this.opts.backup ?? 'ready';
    if (state !== 'ready') {
      const d = new Uint8Array(8);
      put16(d, 0, state === 'declined' ? ERR.USER_REJECT : ERR.NOT_READY);
      put32(d, 4, first);
      return [{ exact: true, msg: message(MSG.BACKUP_READ_DONE, d) }];
    }
    count = Math.min(count, nand.pagesPerBlock, total - first);
    const out = [];
    for (let i = first; i < first + count; i++) out.push({ exact: true, msg: pageMessage(i, nand) });
    const d = new Uint8Array(8);
    put32(d, 4, first + count);
    out.push({ exact: true, msg: message(MSG.BACKUP_READ_DONE, d) });
    return out;
  }

  // The recording, as dfu_replay() takes it
  recording() {
    const size = 8 + this.records.reduce((s, [, b]) => s + 4 + b.length, 0);
    const out = new Uint8Array(size);
    out.set([0x4a, 0x44, 0x46, 0x52, 1, 0], 0);
    put16(out, 6, this.mtu);
    let o = 8;
    for (const [type, b] of this.records) {
      out[o] = type; put16(out, o + 2, b.length); out.set(b, o + 4);
      o += 4 + b.length;
    }
    return out;
  }
}
