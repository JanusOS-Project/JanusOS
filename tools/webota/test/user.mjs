// SPDX-License-Identifier: GPL-3.0-only
/*
 * Copyright (c) 2026 Troy Mitchell <me@troy-y.org>
 *
 * Somebody at the page who wants the watch done and does not give up: whatever happens, they do
 * what the page lets them do next, until the watch has what they came for: in the tests' own time, so
 * that what the page sends comes out the same each time.
 */
import { generateKeyPairSync } from 'node:crypto';

import { IMG, put32 } from '../src/protocol.js';
import { Clock } from './clock.mjs';
import { Watch, radio } from './fakewatch.mjs';
import { makePackage, sparse, writeZip } from '../src/package.js';
import { Page, Storage } from './page.mjs';

// ---- packages, whose control packet is any bytes, the same each time: nothing here reads it

const { privateKey } = generateKeyPairSync('rsa', { modulusLength: 2048 });
const keys = { root: new Uint8Array(32).fill(7), sigHash: new Uint8Array(32).fill(9),
  privateKey: privateKey.export({ type: 'pkcs1', format: 'pem' }) };

export function program(len, name) {
  const d = new Uint8Array(len);
  for (let i = 0; i < len; i++) d[i] = (i * 31 + 7) & 0xff;
  put32(d, 0, 0x20010000);
  put32(d, 4, 0x10020001);
  d.set(new TextEncoder().encode(`${name}\0`), 1024);
  return d;
}

export async function zip(images, model = 'hk10promaxplus') {
  const files = await makePackage(images, keys, undefined, {}, model);
  files['ota/ctrl_packet.bin'].fill(0x5a);
  return writeZip(files);
}

const sys = new Uint8Array(6 * 2048).fill(0xff);
for (let i = 0; i < 5000; i++) sys[i] = (i * 13) & 0xff;

// Small ones for a watch, of a few packets an image, so that each message of an install can be gone through
export async function packagesFor(model) {
  const install = await zip([{ id: IMG.HCPU, data: program(5 * 2048 + 700, 'JanusOS 0.9.1') }, { id: IMG.SYS_SPARSE, data: sparse(sys) }], model);
  return {
    'send-jbm': await zip([{ id: IMG.HCPU, data: program(5 * 2048 + 100, 'Janus Boot Manager 0.9.2') }], model),
    install, update: install,
    'self-update': await zip([{ id: IMG.JBM, data: program(5 * 2048 + 100, 'Janus Boot Manager 0.9.2') }], model),
    ram: await zip([{ id: IMG.RAM, data: program(5 * 2048 + 100, 'JanusOS 0.9.1') }], model),
  };
}
export const PACKAGES = await packagesFor('hk10promaxplus');

const WAITING = 6, MENU = 11, ERROR = 14;

// What they do now, from what the page says: an action, 'connect', 'done', or null to wait
function next(goal, f, w, done) {
  if (f.conn === 'off') return 'connect';
  // Told that the watch restarts, they wait for it
  if (f.conn !== 'on' || f.task || !f.program || w.restarting) return null;
  if (goal.ram) return w.log.includes('RAM in') && f.program === 'janus' ? 'done' : f.view ? 'ram' : null;
  // A JBM from before the session first, as the overview says; else JanusOS goes through whichever there is
  if (goal.first && f.program === 'jbm' && !f.sealed) return f.view ? 'self-update' : null;
  if (goal.self) return w.log.includes('JBM in') ? 'done' : f.view ? 'self-update' : null;
  if (w.log.includes('JanusOS in') && f.program === 'janus') return 'done';
  if (f.program === 'stock') return 'send-jbm';
  if (f.program === 'janus') return 'update';
  if (!f.view) return null;
  if (f.view.screen === ERROR) return 'reboot';
  if (f.view.screen !== MENU && f.view.screen !== WAITING) return null;
  return goal.backup && !done.has('backup') ? 'backup' : 'install';
}

/**
 * Go through it.
 *
 * @param o     watch (fakewatch.mjs's options), goal ({ self, first, backup, ram }), model (the one picked),
 *              packages (those they have, PACKAGES if not said), src (Page's), stored (what the browser keeps for the page from before),
 *              stopAt, reloadAt (the number of the message at which Stop is pressed or the page
 *              reloaded), at ([[ms, fn(watch)]], what happens to the watch by itself), minutes
 *              (given up after), tries (how often an action that fails is tried), pause (ms from an
 *              action's end to the next one)
 * @return { ok, wire, met, log, begun, came, went, t, facts, presses }: whether they got what they came
 *         for, what the watch was sent and did (fakewatch.mjs), and how it ended
 */
export async function go(o = {}) {
  const clock = new Clock();
  const faults = { ...o.watch?.faults };
  if (faults.refuse) faults.refuse = { ...faults.refuse };
  const w = new Watch({ ...o.watch, faults, clock: clock.realm() });
  const storage = new Storage(o.stored), model = o.model ?? 'hk10promaxplus', goal = o.goal ?? {};
  let r = radio(w);
  const open = async () => {
    const p = await Page.load({ clock, bluetooth: r.bluetooth, storage, model, src: o.src });
    for (const [a, x] of Object.entries(o.packages ?? PACKAGES)) await p.pick(a, x);
    return p;
  };
  let page = await open(), reload = false;
  const presses = [], done = new Set(), user = clock.realm();
  faults.onWrite = (n) => {
    if (n === o.stopAt) user.setTimeout(() => presses.push([clock.t, 'stop', page.stop()]), 0);
    if (n === o.reloadAt) reload = true;
  };
  for (const [ms, fn] of o.at ?? []) user.setTimeout(() => fn(w), ms);
  const end = clock.t + (o.minutes ?? 20) * 60000;
  let last = null, tries = 0, ok = false;
  while (clock.t < end) {
    let act = null;
    const again = async () => {
      reload = false;
      page.leave();
      r.dispose(faults.staleMs ?? 0);
      r = radio(w);
      page = await open();
    };
    await clock.until(() => reload || (act = next(goal, page.facts(), w, done)), end - clock.t);
    if (reload) {
      await again();
      continue;
    }
    if (!act) break;
    if (act === 'done') {
      ok = true;
      break;
    }
    if (act !== 'connect') {
      tries = act === last ? tries + 1 : 1;
      last = act;
      if (tries > (o.tries ?? 8)) break;
    }
    const pressed = page.run && act !== 'connect' ? page.run(act) : page.connect();
    presses.push([clock.t, act, pressed]);
    // To its end, or not taken: a moment before anything else is tried. On the way they pick the watch
    // again where the page has lost it
    const picks = () => page.facts().conn === 'off';
    while (await clock.until(() => !page.facts().task || reload || picks(), end - clock.t) && !reload && page.facts().task) {
      presses.push([clock.t, 'pick again', page.connect()]);
      await clock.until(() => reload, 700);
    }
    if (act === 'backup' && !reload && !page.facts().ended) done.add('backup');
    await clock.until(() => reload, pressed && act !== 'connect' ? o.pause ?? 700 : 700);
  }
  const f = page.facts();
  page.leave();
  const facts = { conn: f.conn, program: f.program, takenOver: f.takenOver, version: f.version, bad: !!f.bad?.length,
    ended: f.ended ? { failed: f.ended.failed, percent: f.ended.percent, lost: !!f.ended.lost } : null };
  return { ok, presses, facts, log: w.log, begun: w.begun, said: w.said, numbers: w.trust?.numbers, came: w.came, went: w.went, t: clock.t, met: w.met,
    wire: w.wire.map((x) => [x.t, x.link, Buffer.from(x.bytes).toString('hex')]) };
}
