// SPDX-License-Identifier: GPL-3.0-only
/*
 * Copyright (c) 2026 Troy Mitchell <me@troy-y.org>
 *
 * The two layers of SiFli's BLE DFU protocol, as the stock Wearfit Pro app speaks them and
 * dfu answers them (see dfu/dfu_internal.h for the same in C):
 *
 *   a write or notification is a fragment: [category 1][flag][length, 2 bytes][bytes], flag 0
 *   whole and 1 first with the length, 2 middle and 3 last without it;
 *   a message is [id, 2 bytes][length of the body, 2 bytes][body].
 *
 * Numbers are little-endian. Runs in a browser and in node alike.
 */

export const CATE_DFU = 1;

export const MSG = {
  IMAGE_START: 6, IMAGE_START_RSP: 7,
  IMAGE_END: 8, IMAGE_END_RSP: 9,
  IMAGE_PACKET: 10, IMAGE_PACKET_RSP: 11,
  TRANSMISSION_END: 12, END_IND: 13,
  FILE_INIT: 21, FILE_INIT_RSP: 22,
  INIT_EXT: 32, INIT_EXT_RSP: 33, INIT_COMPLETED_EXT: 34,
  LINK_LOSE_CHECK: 35, LINK_LOSE_CHECK_RSP: 36,
  ABORT: 37,
  // Ours: the backup
  BACKUP_INFO: 0x80, BACKUP_INFO_RSP: 0x81,
  BACKUP_READ: 0x82, BACKUP_PAGE: 0x83, BACKUP_READ_DONE: 0x84,
  BACKUP_END: 0x86, BACKUP_END_RSP: 0x87,
  // Ours too: what the watch is
  DEVICE_INFO: 0x88, DEVICE_INFO_RSP: 0x89,
  // And JBM's screen and buttons
  VIEW_GET: 0x8a, VIEW: 0x8b, ANSWER: 0x8c, ANSWER_RSP: 0x8d,
  // And the program restarted
  REBOOT: 0x8e, REBOOT_RSP: 0x8f,
  // And its log and last crash
  LOG_SUBSCRIBE: 0x90, LOG_SUBSCRIBE_RSP: 0x91, LOG_DATA: 0x92, CRASH_GET: 0x93, CRASH: 0x94,
  // And a development build's command line
  SHELL_RUN: 0x95, SHELL_RESULT: 0x96,
  RESOURCE: 0x97, RESOURCE_RSP: 0x98,
  // And who may use all this (session.js)
  PAIR: 0x99, PAIR_REPLY: 0x9a, PAIR_NONCE: 0x9b, PAIR_NUMBER: 0x9c, SESSION: 0x9d, RESUME: 0x9e, RESUME_REPLY: 0x9f,
};

// SiFli's result codes
export const ERR = {
  NONE: 0, GENERAL: 1, PARAMETER_INVALID: 2, SPACE_NOT_ENOUGH: 3, NOT_READY: 4, HW_VERSION: 5,
  FW_INVALID: 8, CONTROL_INVALID: 9, USER_REJECT: 11, UNEXPECT_STATE: 12, UPDATING: 14,
  MISS_PACKET: 15, FLASH: 16,
  // Ours: no trust in this connection, or no such key; nobody answered the question
  NOT_TRUSTED: 0x80, NOBODY: 0x81,
};

// SiFli's image ids for a NAND part
// JBM's own program is ours, in SiFli's range (dfu/include/dfu/dfu.h)
export const IMG = { HCPU: 0, RES: 3, JBM: 9, RAM: 10, SYS_SPARSE: 11 };

// Data bytes of a packet, and the hash and offset ahead of them
export const PACKET_DATA = 2048;
export const PACKET_HEAD = 36;

export const u16 = (b, o) => b[o] | (b[o + 1] << 8);
export const u32 = (b, o) => (b[o] | (b[o + 1] << 8) | (b[o + 2] << 16) | (b[o + 3] << 24)) >>> 0;
export function put16(b, o, v) { b[o] = v & 0xff; b[o + 1] = (v >> 8) & 0xff; }
export function put32(b, o, v) {
  b[o] = v & 0xff; b[o + 1] = (v >>> 8) & 0xff; b[o + 2] = (v >>> 16) & 0xff; b[o + 3] = (v >>> 24) & 0xff;
}

export function message(id, body = new Uint8Array(0)) {
  const m = new Uint8Array(4 + body.length);
  put16(m, 0, id);
  put16(m, 2, body.length);
  m.set(body, 4);
  return m;
}

export function parseMessage(m) {
  return { id: u16(m, 0), body: m.subarray(4, 4 + u16(m, 2)), raw: m };
}

// A message in the fragments a link of mtu bytes takes, of the category: a sealed one is 2 (session.js)
export function fragments(m, mtu, category = CATE_DFU) {
  if (m.length + 4 <= mtu) {
    const f = new Uint8Array(m.length + 4);
    f[0] = category; f[1] = 0; put16(f, 2, m.length); f.set(m, 4);
    return [f];
  }
  const out = [];
  const first = new Uint8Array(mtu);
  first[0] = category; first[1] = 1; put16(first, 2, m.length);
  first.set(m.subarray(0, mtu - 4), 4);
  out.push(first);
  for (let off = mtu - 4; off < m.length;) {
    const n = Math.min(m.length - off, mtu - 2);
    const f = new Uint8Array(n + 2);
    f[0] = category; f[1] = off + n === m.length ? 3 : 2;
    f.set(m.subarray(off, off + n), 2);
    out.push(f);
    off += n;
  }
  return out;
}

// Puts messages back together from fragments; push() gives a whole message, or null
export class Reassembler {
  constructor() { this.buf = null; }

  push(f) {
    if (f.length < 2 || f[0] !== CATE_DFU) return null;
    const flag = f[1];
    if (flag === 0) {
      this.buf = null;
      return f.length >= 4 ? f.slice(4, 4 + u16(f, 2)) : null;
    }
    if (flag === 1) {
      if (f.length < 4) return null;
      this.buf = new Uint8Array(u16(f, 2));
      this.have = 0;
      return this._add(f.subarray(4), false);
    }
    if ((flag === 2 || flag === 3) && this.buf) return this._add(f.subarray(2), flag === 3);
    this.buf = null;
    return null;
  }

  _add(bytes, last) {
    if (this.have + bytes.length > this.buf.length) { this.buf = null; return null; }
    this.buf.set(bytes, this.have);
    this.have += bytes.length;
    if (!last && this.have < this.buf.length) return null;
    const m = this.have === this.buf.length ? this.buf : null;
    this.buf = null;
    return m;
  }
}

// IEEE 802.3 CRC-32, as zlib and dfu compute it, carried on from crc
let crcTable = null;
export function crc32(data, crc = 0) {
  if (!crcTable) {
    crcTable = new Uint32Array(256);
    for (let i = 0; i < 256; i++) {
      let c = i;
      for (let k = 0; k < 8; k++) c = c & 1 ? 0xedb88320 ^ (c >>> 1) : c >>> 1;
      crcTable[i] = c >>> 0;
    }
  }
  crc = ~crc >>> 0;
  for (let i = 0; i < data.length; i++) crc = crcTable[(crc ^ data[i]) & 0xff] ^ (crc >>> 8);
  return ~crc >>> 0;
}

/*
 * Send a message on the link, its fragments one after the other: messages sent meanwhile, by
 * another endpoint on the same link, wait for it, as the watch puts a message back together
 * only from fragments that come in a row.
 */
export function sendMessage(link, id, body) {
  const prev = link.txChain || Promise.resolve();
  const done = prev.catch(() => {}).then(async () => {
    for (const f of fragments(message(id, body), link.mtu)) await link.write(f);
  });
  link.txChain = done;
  return done;
}

export class DfuError extends Error {
  constructor(what, code) {
    super(code === undefined ? what : `${what}: code ${code}`);
    this.code = code;
  }
}

/*
 * What the sender and the backup receiver share: a link to the watch, one write at a time,
 * and a queue of the whole messages that came back. Messages the link has a listener for
 * (link.listeners, by id: JBM's view, see remote.js) go to it instead, whichever
 * endpoint is on the link.
 *
 * link: { mtu, write(bytes) -> Promise, onNotify: set to a function of the bytes, by us,
 *         listeners: { [msgId]: function of the message }, optional }
 */
export class Endpoint {
  constructor(link, opts = {}) {
    this.log = opts.log || (() => {});
    this.timeoutMs = opts.timeoutMs ?? 60000;
    this.attach(link);
  }

  /*
   * Go on over another link, after the last one was lost: what came over that one is dropped,
   * a wait for it fails at once, and the next ones are over the new link
   */
  attach(link) {
    this.lost(new DfuError('the link changed'));
    this.link = link;
    this.queue = [];
    this.rx = new Reassembler();
    link.onNotify = (bytes) => this._notify(bytes);
    // The one on the link now, for whoever sees the link go to fail its wait (lost())
    link.endpoint = this;
  }

  // The link went: a wait for it fails at once with e, rather than at its timeout
  lost(e) {
    const w = this.waiter;
    this.waiter = null;
    w?.(e);
  }

  _notify(bytes) {
    const m = this.rx.push(bytes);
    if (!m) return;
    const msg = parseMessage(m);
    const l = this.link.listeners?.[msg.id];
    if (l) { l(msg); return; }
    this.queue.push(msg);
    if (this.waiter) { const w = this.waiter; this.waiter = null; w(); }
  }

  async send(id, body) {
    await sendMessage(this.link, id, body);
  }

  // The next message the watch sent, waiting up to the timeout for it
  async next(timeoutMs = this.timeoutMs) {
    if (!this.queue.length) {
      await new Promise((resolve, reject) => {
        let w = null;
        const t = setTimeout(() => {
          if (this.waiter === w) this.waiter = null;
          reject(new DfuError('no answer'));
        }, timeoutMs);
        // Called with an error to fail the wait
        w = (e) => { clearTimeout(t); if (e) reject(e); else resolve(); };
        this.waiter = w;
      });
    }
    return this.queue.shift();
  }

  /*
   * Send, and take the answer, which must be of id. One that comes again, byte for byte the
   * answer taken last, is dropped: once the page reported "answer 22 to message 32", the
   * answer to FILE_INIT taken a second time as INIT_EXT's
   */
  async request(id, body, expect, timeoutMs) {
    await this.send(id, body);
    for (;;) {
      const r = await this.next(timeoutMs);
      if (r.id !== expect && this.last && r.raw.length === this.last.length && r.raw.every((b, i) => b === this.last[i])) {
        this.log(15, `the watch sent answer ${r.id} again: dropped`);
        continue;
      }
      // An ABORT's reason, what the watch's own firmware refused for, is all the page learns of it
      if (r.id === MSG.ABORT) {
        const reason = r.body.length >= 2 ? u16(r.body, 0) : 'none';
        const hex = [...r.body].map((b) => b.toString(16).padStart(2, '0')).join(' ');
        throw new DfuError(`answer ${r.id} (ABORT, reason ${reason}; body ${hex || 'empty'}) to message ${id}, not ${expect}`);
      }
      if (r.id !== expect) throw new DfuError(`answer ${r.id} to message ${id}, not ${expect}`);
      this.last = r.raw;
      return r;
    }
  }
}
