// SPDX-License-Identifier: GPL-3.0-only
/*
 * Copyright (c) 2026 Troy Mitchell <me@troy-y.org>
 *
 * The page, src/app.js, run in node: elements that only keep what is set on them, localStorage and
 * IndexedDB in memory, navigator.bluetooth of the made-up watch and the tests' clock in place of the
 * browser. Its buttons are pressed as a user would, never one that is disabled.
 */
import { webcrypto } from 'node:crypto';

const real = { setTimeout, clearTimeout, performance, navigator: Object.getOwnPropertyDescriptor(globalThis, 'navigator'),
  crypto: Object.getOwnPropertyDescriptor(globalThis, 'crypto'), now: Date.now };

class Element {
  constructor() {
    this.children = [];
    this.dataset = {};
    this.style = {};
    this.hidden = false;
    this.disabled = false;
    this.textContent = '';
    this.value = '';
    this.files = [];
    this.scrollTop = this.scrollHeight = this.clientHeight = 0;
    this.className = '';
    const set = new Set();
    this.classList = {
      add: (c) => set.add(c), remove: (c) => set.delete(c), contains: (c) => set.has(c),
      toggle: (c, on = !set.has(c)) => (on ? set.add(c) : set.delete(c)),
    };
  }

  get innerHTML() { return this.html ?? ''; }

  set innerHTML(v) {
    this.html = v;
    this.children = [];
  }

  appendChild(c) {
    this.children.push(c);
    return c;
  }

  append(...c) { this.children.push(...c); }
  replaceChildren(...c) { this.children = c; }
  querySelectorAll() { return []; }
  get firstElementChild() { return (this.first ??= new Element()); }
  get lastElementChild() { return (this.end ??= new Element()); }
  get lastChild() { return (this.last ??= new Element()); }
  click() { this.onclick?.(); }
}

// What a browser keeps for a page between two loads of it
export class Storage {
  constructor(o = {}) {
    this.map = new Map(Object.entries(o));
    // IndexedDB's one place (src/store.js)
    this.db = new Map();
  }

  getItem(k) { return this.map.get(k) ?? null; }
  setItem(k, v) { this.map.set(k, String(v)); }
  removeItem(k) { this.map.delete(k); }
}

// indexedDB as store.js uses it, in the map db
function databaseOf(db) {
  const request = (result, fire = ['onsuccess']) => {
    const r = { result };
    queueMicrotask(() => { for (const k of fire) r[k]?.(); });
    return r;
  };
  const store = { get: (k) => request(db.get(k)), put: (v, k) => request(db.set(k, v) && k), delete: (k) => request(void db.delete(k)) };
  return { open: () => request({ createObjectStore() {}, transaction: () => ({ objectStore: () => store }), close() {} },
    ['onupgradeneeded', 'onsuccess']) };
}

// Web Crypto, whose work takes none of the clock's time, but is waited for
const cryptoOf = (clock) => ({
  getRandomValues: (b) => webcrypto.getRandomValues(b),
  subtle: new Proxy(webcrypto.subtle, { get: (t, k) => (...a) => clock.hold(t[k](...a)) }),
});

let loads = 0;

export class Page {
  /**
   * @param o  clock (a Clock), bluetooth, storage (a Storage), model (watches.js's key), src (another
   *           directory of the page's modules than this one's, as its URL)
   */
  static async load(o) {
    const page = new Page();
    Object.assign(page, o);
    page.realm = o.clock.realm();
    page.elements = {};
    page.listeners = {};
    const element = (id) => (page.elements[id] ??= new Element());
    // As index.html has them at first
    for (const id of ['ask', 'sure', 'pick', 'compare', 'task', 'installBanner']) element(id).hidden = true;
    const g = globalThis;
    Object.defineProperty(g, 'navigator', { configurable: true, value: { bluetooth: o.bluetooth } });
    g.setTimeout = page.realm.setTimeout;
    g.clearTimeout = page.realm.clearTimeout;
    Object.defineProperty(g, 'performance', { configurable: true, value: { now: page.realm.now } });
    Date.now = page.realm.now;
    Object.defineProperty(g, 'crypto', { configurable: true, value: cryptoOf(o.clock) });
    g.indexedDB = databaseOf(o.storage.db);
    g.localStorage = o.storage;
    g.location = { hash: `#${o.model}` };
    g.document = { getElementById: element, querySelector: element, querySelectorAll: () => [], createElement: () => new Element() };
    g.window = { isSecureContext: true, addEventListener: (type, fn) => { (page.listeners[type] ??= []).push(fn); } };
    try {
      await o.clock.hold(import(new URL(`app.js?load=${++loads}`, o.src ?? new URL('../src/', import.meta.url))));
    } catch (e) {
      Page.restore();
      throw e;
    }
    page.janusPage = g.window.janusPage;
    return page;
  }

  static restore() {
    globalThis.setTimeout = real.setTimeout;
    globalThis.clearTimeout = real.clearTimeout;
    Date.now = real.now;
    Object.defineProperty(globalThis, 'performance', { configurable: true, writable: true, value: real.performance });
    Object.defineProperty(globalThis, 'navigator', real.navigator);
    Object.defineProperty(globalThis, 'crypto', real.crypto);
    for (const k of ['indexedDB', 'localStorage', 'location', 'document', 'window']) delete globalThis[k];
  }

  $(id) { return this.elements[id] ?? (this.elements[id] = new Element()); }
  facts() { return this.janusPage.facts(); }
  // Its own log, each line without its time
  log() { return this.$('activity').children.map((x) => x.textContent.replace(/^\[.*?\] /, '').trim()); }

  // A button pressed; false if the page does not let it
  press(id) {
    if (this.$(id).disabled) return false;
    this.$(id).onclick();
    return true;
  }

  // ---- what a user does

  connect() { return this.press('connect'); }

  // The package for an action picked, a zip's bytes; settled once the page has read it
  async pick(action, zip) {
    const slot = { 'send-jbm': 'stock', install: 'janus', update: 'update', 'self-update': 'self', ram: 'ram' }[action];
    this.$(`${slot}File`).onchange({ target: { files: [{ name: `${slot}.zip`, arrayBuffer: async () => zip.buffer.slice(zip.byteOffset, zip.byteOffset + zip.length) }] } });
    await this.clock.until(() => this.facts().files[slot], 1000);
  }

  run(action) {
    switch (action) {
    case 'send-jbm': return this.press('stockSend');
    case 'install':
      if (!this.press('janusSend')) return false;
      // Through a JBM from before the session it asks whether that is meant: yes
      if (!this.$('sure').hidden) this.$('sureYes').onclick();
      // A first install asks about the backup: no
      if (!this.$('ask').hidden) this.$('askNo').onclick();
      return true;
    case 'update': return this.press('updateSend');
    case 'self-update': return this.press('selfSend');
    case 'ram': return this.press('ramSend');
    case 'backup': return this.press('backupWhole');
    case 'start': return this.press('start');
    case 'reboot': return this.press('reboot');
    case 'restart': return this.press('janusRestart');
    default: throw new Error(`no button for ${action}`);
    }
  }

  // Stop, and yes to its question; false where there is none now
  stop() {
    if (this.$('task').hidden || this.$('taskStop').hidden || this.$('taskStop').disabled) return false;
    this.$('taskStop').onclick();
    if (this.$('sure').hidden) return false;
    this.$('sureYes').onclick();
    return true;
  }

  // Disconnect, or Cancel as the number is compared
  disconnect() { return this.press('connect'); }

  // The page gone, as a reload has it
  leave() {
    for (const fn of this.listeners.pagehide ?? []) fn();
    this.realm.kill();
  }
}
