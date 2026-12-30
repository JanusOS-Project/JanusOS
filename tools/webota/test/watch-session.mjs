// SPDX-License-Identifier: GPL-3.0-only
/*
 * Copyright (c) 2026 Troy Mitchell <me@troy-y.org>
 *
 * The watch's side of the link's session, from docs/architecture/link-session.md, with node's
 * cryptography and none of the page's: session.test.mjs holds it, as it does the page's side
 * (src/session.js), against the vectors both share. WatchTrust is what the watch has over connections and
 * restarts, WatchSession one connection.
 */
import { createCipheriv, createDecipheriv, createECDH, createHash, createHmac, hkdfSync, randomBytes } from 'node:crypto';

const sha = (...p) => createHash('sha256').update(Buffer.concat(p.map((x) => Buffer.from(x)))).digest();
const hmac = (k, ...p) => createHmac('sha256', k).update(Buffer.concat(p.map((x) => Buffer.from(x)))).digest();
const le = (n, v) => { const b = Buffer.alloc(n); b.writeUIntLE(v, 0, n); return b; };
const msg = (id, ...body) => { const b = Buffer.concat(body); return new Uint8Array(Buffer.concat([le(2, id), le(2, b.length), b])); };
const ID = { PAIR: 0x99, PAIR_REPLY: 0x9a, PAIR_NONCE: 0x9b, PAIR_NUMBER: 0x9c, SESSION: 0x9d, RESUME: 0x9e, RESUME_REPLY: 0x9f };
const INVALID = 2, NOT_READY = 4, REJECT = 11, UNEXPECTED = 12, UNTRUSTED = 0x80, NOBODY = 0x81;
const ASK_S = 29, KEEP_S = 600;

export class WatchTrust {
  /**
   * @param o  clock; user, what they do with a question: 'allows', 'refuses' or 'nothing', or a function
   *           of its number that says so, after userMs; random(n), the watch's random bytes
   */
  constructor(o) {
    Object.assign(this, { clock: o.clock, user: o.user ?? 'allows', userMs: o.userMs ?? 1500, random: o.random ?? randomBytes });
    // K and until when; the time from which it may ask again; those not allowed in a row; every number asked
    this.key = null;
    this.until = 0;
    this.restarts = 0;
    this.askFrom = 0;
    this.not = 0;
    this.resumeOnly = 0;
    this.asking = false;
    this.numbers = [];
  }

  // The seconds until it can ask, 0 if it can now
  wait() {
    const now = this.clock.now();
    return Math.ceil(Math.max(this.askFrom - now, this.resumeOnly - now, this.asking ? ASK_S * 1000 : 0, 0) / 1000);
  }

  over(allowed) {
    const now = this.clock.now();
    this.asking = false;
    this.not = allowed ? 0 : this.not + 1;
    this.askFrom = now + (this.not >= 3 ? 600000 : 3000);
    if (this.not >= 3) this.not = 0;
  }

  // K good at this moment; trusted, it does not grow old
  has(id) {
    if (!this.key || (this.until && this.clock.now() > this.until) || this.restarts > 4) return false;
    return hmac(this.key, 'id').subarray(0, 8).equals(Buffer.from(id));
  }

  restarted(kept = true) {
    this.asking = false;
    this.not = 0;
    this.askFrom = 0;
    if (!kept) this.key = null;
    this.restarts++;
    this.resumeOnly = this.key ? this.clock.now() + 120000 : 0;
  }
}

export class WatchSession {
  /**
   * @param t  WatchTrust
   * @param o  send(message, sealed), what goes out; end(), the connection to be ended
   */
  constructor(t, o) {
    Object.assign(this, { t, clock: t.clock, ...o, state: 'open', bad: 0, last: 0, sent: 0, ended: false });
  }

  get trusted() { return this.state === 'trusted'; }

  _keys(na, nb) {
    const k = this.k;
    this.toWatch = hmac(k, 'to watch', na, nb);
    this.toClient = hmac(k, 'to client', na, nb);
  }

  // One of the session's own messages: the answer, or null if it is none of them
  plain(id, body) {
    if (this.trusted || this.state === 'refused') return [];
    switch (id) {
    case ID.PAIR: return this._pair(body);
    case ID.PAIR_NONCE: return this._nonce(body);
    case ID.RESUME: return this._resume(body);
    default: return null;
    }
  }

  _pair(b) {
    const no = (code, s = 0) => [msg(ID.PAIR_REPLY, le(2, code), Buffer.from([1, 0]), le(2, s))];
    if (b.length < 67 || b[0] !== 1 || b[2] !== 4) return no(INVALID);
    if (this.state === 'asking') return no(NOT_READY, ASK_S);
    const wait = this.t.wait();
    if (wait) return no(NOT_READY, wait);
    const e = createECDH('prime256v1');
    e.setPrivateKey(this.t.random(32));
    this.B = e.getPublicKey();
    this.nb = this.t.random(16);
    this.pair = Buffer.from(b.subarray(0, 67));
    try {
      this.z = e.computeSecret(Buffer.from(b.subarray(2, 67)));
    } catch {
      return no(INVALID);
    }
    this.state = 'paired';
    this.t.askFrom = this.clock.now() + 3000;
    return [msg(ID.PAIR_REPLY, le(2, 0), Buffer.from([1, 0, 0, 0]), this.B, sha('commit', this.pair, this.B, this.nb))];
  }

  _nonce(b) {
    const no = (code) => [msg(ID.PAIR_NUMBER, le(2, code), le(2, 0))];
    if (this.state !== 'paired') return no(UNEXPECTED);
    if (b.length < 16) return no(INVALID);
    const na = Buffer.from(b.subarray(0, 16));
    const t = sha('janus link 1', this.pair, this.B, na, this.nb);
    this.number = String(sha('number', t).readUInt32LE(0) % 1000000).padStart(6, '0');
    this.k = Buffer.from(hkdfSync('sha256', this.z, t, 'janus link 1 key', 32));
    this._keys(na, this.nb);
    this.state = 'asking';
    this.t.asking = true;
    this.t.numbers.push(this.number);
    const user = typeof this.t.user === 'function' ? this.t.user(this.number) : this.t.user;
    if (user !== 'by hand') this.timer = this.clock.setTimeout(() => this.answered(user), user === 'nothing' ? ASK_S * 1000 : this.t.userMs);
    return [msg(ID.PAIR_NUMBER, le(2, 0), le(2, ASK_S), this.nb)];
  }

  // The question is over
  answered(user) {
    if (this.state !== 'asking' || this.ended) return;
    const allowed = user === 'allows';
    this.t.over(allowed);
    if (allowed) {
      this.t.key = this.k;
      this.trust();
    } else {
      this.state = 'refused';
      this.clock.setTimeout(() => this.end(), 2000);
    }
    this.send(msg(ID.SESSION, le(2, allowed ? 0 : user === 'nothing' ? NOBODY : REJECT), le(2, allowed ? KEEP_S : 0)), true);
  }

  trust() {
    this.state = 'trusted';
    this.t.until = 0;
    this.t.restarts = 0;
    this.t.resumeOnly = 0;
  }

  _resume(b) {
    const no = (code) => [msg(ID.RESUME_REPLY, le(2, code), Buffer.from([1, 0]))];
    if (b.length < 25 || b[0] !== 1) return no(INVALID);
    if (this.state === 'asking') return no(NOT_READY);
    if (!this.t.has(b.subarray(1, 9))) return no(UNTRUSTED);
    const na = b.subarray(9, 25);
    this.nb = this.t.random(16);
    this.k = this.t.key;
    this._keys(na, this.nb);
    this.state = 'resuming';
    return [msg(ID.RESUME_REPLY, le(2, 0), Buffer.from([1, 0]), this.nb, hmac(this.k, 'proof', na, this.nb))];
  }

  // A sealed message that came: opened, or null if it is not taken
  open(s) {
    if (this.state !== 'trusted' && this.state !== 'resuming') return null;
    const m = this._open(Buffer.from(s));
    if (!m) {
      if (++this.bad >= 8) this.end();
      return null;
    }
    this.bad = 0;
    if (this.state === 'resuming') this.trust();
    return new Uint8Array(m);
  }

  _open(s) {
    if (s.length < 28) return null;
    const n = Number(s.readBigUInt64LE(0));
    if (n <= this.last) return null;
    const d = createDecipheriv('aes-256-gcm', this.toWatch, Buffer.concat([Buffer.alloc(4), s.subarray(0, 8)]));
    d.setAuthTag(s.subarray(-16));
    try {
      const m = Buffer.concat([d.update(s.subarray(8, -16)), d.final()]);
      this.last = n;
      return m;
    } catch {
      return null;
    }
  }

  seal(m) {
    const n = Buffer.alloc(8);
    n.writeBigUInt64LE(BigInt(++this.sent));
    const c = createCipheriv('aes-256-gcm', this.toClient, Buffer.concat([Buffer.alloc(4), n]));
    return new Uint8Array(Buffer.concat([n, c.update(m), c.final(), c.getAuthTag()]));
  }

  // The connection ended
  lost() {
    this.ended = true;
    this.clock.clearTimeout(this.timer);
    if (this.state === 'asking') this.t.over(false);
    if (this.trusted) this.t.until = this.clock.now() + KEEP_S * 1000;
  }
}

// The answer of a program with the session to a message without trust, by its id: the two bytes, but one
// in END_IND. None to the others
const REFUSED = { 6: 7, 8: 9, 10: 11, 12: 13, 21: 22, 32: 33, 0x80: 0x81, 0x82: 0x84, 0x86: 0x87, 0x8a: 0x8b, 0x8c: 0x8d,
  0x8e: 0x8f, 0x90: 0x91, 0x93: 0x94, 0x95: 0x96, 0x97: 0x98 };
export const untrusted = (id) => (REFUSED[id] === undefined ? [] : [msg(REFUSED[id], id === 12 ? Buffer.from([UNTRUSTED]) : le(2, UNTRUSTED))]);
