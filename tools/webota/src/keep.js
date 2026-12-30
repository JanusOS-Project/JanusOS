// SPDX-License-Identifier: GPL-3.0-only
/*
 * Copyright (c) 2026 Troy Mitchell <me@troy-y.org>
 *
 * K of the session (session.js) between two connections: kept as long as the watch keeps it, ten
 * minutes at the most from the end of the last connection it was used for, over a reload of the
 * page too. There is one, as a watch has one for its client; a new one takes its place.
 *
 * When a connection ends cannot always be written down, as when the browser is closed: so it is
 * written down every now and then while it lasts that it does.
 */
const KEEP_S = 600;
const SEEN_MS = 20000;

export class Keeper {
  /**
   * @param store  { get(), set(value), delete() }, as promises: a place for one object with a
   *               CryptoKey in it that cannot be read out (store.js)
   */
  constructor(store) {
    Object.assign(this, { store, held: null, timer: null });
  }

  // K and its id, null if there is none or its time is over
  async load() {
    const k = await this.store.get().catch(() => null);
    if (!k) return null;
    const age = Date.now() - k.seen;
    // A clock put back tells nothing of its age
    if (age < 0 || age > k.seconds * 1000) {
      await this.drop();
      return null;
    }
    this.held = k;
    return { key: k.key, id: k.id };
  }

  async save(key, id, seconds) {
    this.held = { key, id, seconds: Math.min(seconds, KEEP_S), seen: Date.now() };
    await this._write();
  }

  // Not wanted any more: the user disconnected, or the watch does not know it
  async drop() {
    this.ended();
    this.held = null;
    await this.store.delete().catch(() => {});
  }

  // A connection it is used for lasts, until ended()
  lasts() {
    clearTimeout(this.timer);
    this.timer = setTimeout(() => this.lasts(), SEEN_MS);
    this.seen();
  }

  // The connection ended: its time runs from now on
  ended() {
    if (this.timer === null) return;
    clearTimeout(this.timer);
    this.timer = null;
    this.seen();
  }

  seen() {
    if (!this.held) return;
    this.held = { ...this.held, seen: Date.now() };
    this._write();
  }

  // Without a place to keep it K lasts as long as the page
  _write() { return this.store.set(this.held).catch(() => {}); }
}
