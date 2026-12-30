// SPDX-License-Identifier: GPL-3.0-only
/*
 * Copyright (c) 2026 Troy Mitchell <me@troy-y.org>
 *
 * The watch's log and its last crash on the page (dfu/log.c): subscribed once, the log
 * comes from the byte asked for, what the watch's log RAM still holds of it first, then each
 * line as it is logged, whatever else is going on over the link. Bytes are numbered from the
 * first logged since the RAM last lost power; a message that starts past where the last one
 * ended says how many were lost, gone round the ring before they could be sent.
 */
import { DfuError, Endpoint, ERR, MSG, sendMessage, u16, u32 } from './protocol.js';

// Subscribe to what is logged from now on only
export const NEW = 'new';

// A crash record's kinds, logram/include/logram/crash.h
export const KIND = { 1: 'fault', 2: 'hang', 3: 'reset by the watchdog' };

// A crash record's bytes ahead of its stack, as link/link_log.c lays it out
const CRASH_HEAD = 120;

const u64 = (b, o) => u32(b, o) + u32(b, o + 4) * 2 ** 32;

function put64(b, o, v) {
  for (let i = 0; i < 8; i++) {
    b[o + i] = Number(BigInt(v) >> BigInt(8 * i) & 0xffn);
  }
}

const text = (b, o, n) => {
  let end = o;
  while (end < o + n && b[end] !== 0) end++;
  return String.fromCharCode(...b.subarray(o, end));
};

// LOG_SUBSCRIBE's body: on, then the first byte wanted, NEW for none of what was before
export function subscribeBody(from, on = true) {
  const b = new Uint8Array(9);
  b[0] = on ? 1 : 0;
  put64(b, 1, from === NEW ? 0xffffffffffffffffn : from);
  return b;
}

// LOG_SUBSCRIBE_RSP's body: { session, oldest, end }, or null from a program with no log RAM
export function parseSubscribed(b) {
  if (b.length < 24 || u16(b, 0) !== ERR.NONE) return null;
  return { session: u32(b, 4), oldest: u64(b, 8), end: u64(b, 16) };
}

// LOG_DATA's body: { seq, bytes }
export function parseData(b) {
  return { seq: u64(b, 0), bytes: b.subarray(8) };
}

/*
 * CRASH's body: the record, null if there is none, or undefined from a program with no log
 * RAM
 */
export function parseCrash(b) {
  if (b.length < 4 || u16(b, 0) !== ERR.NONE) return undefined;
  const r = b.subarray(4);
  if (r.length < CRASH_HEAD) return null;
  const regs = Array.from({ length: 8 }, (_, i) => u32(r, 64 + 4 * i));
  const fsr = Array.from({ length: 4 }, (_, i) => u32(r, 96 + 4 * i));
  const stackLen = Math.min(u32(r, 116), r.length - CRASH_HEAD);
  const flags = u32(r, 12);
  return {
    session: u32(r, 0), kind: u32(r, 4), kindName: KIND[u32(r, 4)] ?? `kind ${u32(r, 4)}`,
    reason: u32(r, 8), said: !!(flags & 1),
    program: text(r, 16, 24), thread: text(r, 40, 16), seq: u64(r, 56),
    regs: { r0: regs[0], r1: regs[1], r2: regs[2], r3: regs[3], r12: regs[4], lr: regs[5],
      pc: regs[6], xpsr: regs[7] },
    fsr: { cfsr: fsr[0], hfsr: fsr[1], mmfar: fsr[2], bfar: fsr[3] },
    sp: u32(r, 112),
    stack: r.slice(CRASH_HEAD, CRASH_HEAD + stackLen),
    raw: r.slice(),
  };
}

const h32 = (v) => '0x' + v.toString(16).padStart(8, '0');

// A crash record as text: what it was, its registers, and its stack as a hex dump from sp
export function crashText(c) {
  const out = [
    `session ${c.session} (${c.program || '?'}): ${c.kindName} in ${c.thread || '?'}, reason ${c.reason}`,
    `at byte ${c.seq} of the log; ${c.said ? 'told' : 'not told'} at the next start`,
    Object.entries(c.regs).map(([k, v]) => `${k} ${h32(v)}`).join('  '),
    Object.entries(c.fsr).map(([k, v]) => `${k} ${h32(v)}`).join('  ') + `  sp ${h32(c.sp)}`,
    `stack, ${c.stack.length} bytes from sp:`,
  ];
  for (let o = 0; o < c.stack.length; o += 16) {
    const words = [];
    for (let i = o; i + 4 <= Math.min(o + 16, c.stack.length); i += 4) words.push(h32(u32(c.stack, i)));
    out.push(`  ${h32(c.sp + o)}: ${words.join(' ')}`);
  }
  return out.join('\n') + '\n';
}

/*
 * The log as the page keeps it: lines, and a note where bytes were lost or the watch's log
 * started over. push() each LOG_DATA; lines() the lines whole and the one under way.
 */
export class LogBook {
  constructor(opts = {}) {
    this.max = opts.maxLines ?? 20000;
    this.done = [];
    this.partial = '';
    this.next = null;
    this.decoder = new TextDecoder('utf-8', { fatal: false });
    // Lines dropped off the front to keep max
    this.dropped = 0;
  }

  // Where the bytes are expected from: the byte subscribed from, or the end the watch gave
  expect(seq) {
    this.next = seq;
  }

  _line(l) {
    this.done.push(l);
    if (this.done.length > this.max) {
      this.done.splice(0, this.done.length - this.max);
      this.dropped++;
    }
  }

  _note(t) {
    if (this.partial) {
      this._line({ text: this.partial });
      this.partial = '';
    }
    this._line({ text: t, note: true });
  }

  push(seq, bytes) {
    if (this.next !== null && seq > this.next) this._note(`… ${seq - this.next} bytes lost`);
    else if (this.next !== null && seq < this.next) this._note('… the watch\'s log started over');
    this.next = seq + bytes.length;
    const parts = (this.partial + this.decoder.decode(bytes, { stream: true })).split('\n');
    this.partial = parts.pop();
    for (const t of parts) this._line({ text: t });
  }

  lines() {
    return this.partial ? [...this.done, { text: this.partial }] : this.done;
  }

  // The lines that have q in them, case aside, notes always
  find(q) {
    if (!q) return this.lines();
    const k = q.toLowerCase();
    return this.lines().filter((l) => l.note || l.text.toLowerCase().includes(k));
  }

  // The whole of it, to save
  text() {
    return this.lines().map((l) => l.text).join('\n') + '\n';
  }
}

export class LogFollower {
  /**
   * @param link    as Endpoint has it
   * @param onData  called with (seq, bytes) of each LOG_DATA
   */
  constructor(link, onData, opts = {}) {
    this.link = link;
    this.onData = onData;
    this.timeoutMs = opts.timeoutMs ?? 10000;
    this.waiters = {};
  }

  _listen() {
    this.link.listeners = { ...this.link.listeners,
      [MSG.LOG_DATA]: (m) => { const d = parseData(m.body); this.onData(d.seq, d.bytes); },
      [MSG.LOG_SUBSCRIBE_RSP]: (m) => this._take(MSG.LOG_SUBSCRIBE_RSP, m.body),
      [MSG.CRASH]: (m) => this._take(MSG.CRASH, m.body) };
    // Something must take the link's notifications even before a backup or a send starts
    if (!this.link.onNotify) new Endpoint(this.link);
  }

  _take(id, body) {
    const w = this.waiters[id];
    delete this.waiters[id];
    w?.resolve(body);
  }

  async _ask(id, body, rsp) {
    this._listen();
    const p = new Promise((resolve, reject) => {
      const t = setTimeout(() => { delete this.waiters[rsp]; reject(new DfuError('no answer')); },
        this.timeoutMs);
      this.waiters[rsp] = {
        resolve: (b) => { clearTimeout(t); resolve(b); },
        reject: (e) => { clearTimeout(t); reject(e); },
      };
    });
    await sendMessage(this.link, id, body);
    return p;
  }

  /*
   * Subscribe from the byte from, NEW for what comes next only: { session, oldest, end }; throws
   * with the program's code if it has no log RAM
   */
  async start(from = 0) {
    const b = await this._ask(MSG.LOG_SUBSCRIBE, subscribeBody(from), MSG.LOG_SUBSCRIBE_RSP);
    const s = parseSubscribed(b);
    if (!s) throw new DfuError('the watch keeps no log', u16(b, 0));
    return s;
  }

  async stop() {
    await this._ask(MSG.LOG_SUBSCRIBE, subscribeBody(0, false), MSG.LOG_SUBSCRIBE_RSP);
  }

  // The crash record, null if there is none; throws if the program keeps none
  async crash() {
    const b = await this._ask(MSG.CRASH_GET, new Uint8Array(0), MSG.CRASH);
    const c = parseCrash(b);
    if (c === undefined) throw new DfuError('the watch keeps no crash record', u16(b, 0));
    return c;
  }

  // The link went: what was asked gets no answer
  gone() {
    for (const id of Object.keys(this.waiters)) {
      const w = this.waiters[id];
      delete this.waiters[id];
      w.reject(new DfuError('the watch went'));
    }
  }
}
