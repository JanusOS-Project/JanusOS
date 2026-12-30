// SPDX-License-Identifier: GPL-3.0-only
/*
 * Copyright (c) 2026 Troy Mitchell <me@troy-y.org>
 *
 * The place in the browser for the session's key (keep.js): IndexedDB, the only one that takes a CryptoKey
 * nobody can read out. A browser that keeps nothing, as in a private window, loses it with the page, and
 * that is all.
 */
const DB = 'janus', STORE = 'link', ONE = 'key';

const done = (r) => new Promise((yes, no) => {
  r.onsuccess = () => yes(r.result);
  r.onerror = () => no(r.error);
});

export class KeyStore {
  async _do(mode, fn) {
    const open = indexedDB.open(DB, 1);
    open.onupgradeneeded = () => open.result.createObjectStore(STORE);
    const db = await done(open);
    try {
      return await done(fn(db.transaction(STORE, mode).objectStore(STORE)));
    } finally {
      db.close();
    }
  }

  get() { return this._do('readonly', (s) => s.get(ONE)); }
  set(value) { return this._do('readwrite', (s) => s.put(value, ONE)); }
  delete() { return this._do('readwrite', (s) => s.delete(ONE)); }
}
