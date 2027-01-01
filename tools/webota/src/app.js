// SPDX-License-Identifier: GPL-3.0-only
/*
 * Copyright (c) 2026 Troy Mitchell <me@troy-y.org>
 *
 * The page (index.html): the bar at the top with the link, the pages on the left, one at a
 * time, the task under way and the page's own log at the foot. What each page and button may do
 * is rules.js's, from the facts gathered here: what answers the link, what it says of itself
 * (DEVICE_INFO), JBM's screen, what a development build has. An action JBM
 * takes from its menu is driven here through its screens, as its own buttons would; a restart of
 * the watch is waited for, and connected to again, by the page itself. What the page asked of the
 * watch is stopped only here, by Stop, and is not gone on with: stopped or failed, the watch is
 * back at its menu, and it is begun again from its start.
 *
 * One link, one connect at a time: Chrome's browser process dies with several of its choosers
 * and connects open at once. The link is let go when the page goes, as a reload left BlueZ's
 * link up and the next connect failed ("GATT Error Unknown"); the watch picked last is connected
 * to again after the reload, without the chooser.
 *
 * A program with the gate (watches.js askDevice()) takes nothing until its user has allowed this page,
 * by a number compared once: take() then goes on over a sealed link of the same kind (session.js),
 * which is all that the rest of the page has to do with it.
 */
import { BackupReceiver, endStatus } from './backup.js';
import { BleLink, CONNECT_MS } from './ble.js';
import { REBOOT, reboot } from './control.js';
import { Resources } from './resources.js';
import { Keeper } from './keep.js';
import { KIND, packageKind } from './kind.js';
import { LogBook, LogFollower, crashText } from './log.js';
import { imageData, readPackage, unsparse } from './package.js';
import { DfuError, Endpoint, ERR, IMG, MSG } from './protocol.js';
import { ANSWER, Remote, SCREEN, batteryStatus, buttons, draw, title } from './remote.js';
import { FAILED, PAGES, PROGRAM, actionWhy, backToMenu, behind, next, pageListed, pageWhy } from './rules.js';
import { Session, SessionError } from './session.js';
import { runCommand } from './shell.js';
import { DfuSender } from './sender.js';
import { KeyStore } from './store.js';
import { showUsageReport } from './usage-view.js';
import { TABLES, askUsage, readUsage, toCsv } from './usage.js';
import { WATCHES, askDevice, checkWatch, packageWhy, partsOf, strangeTable, takenOver, watchByKey, watchByName } from './watches.js';

const $ = (id) => document.getElementById(id);
const esc = (s) => String(s).replace(/[&<>"]/g, (c) => ({ '&': '&amp;', '<': '&lt;', '>': '&gt;', '"': '&quot;' }[c]));
const sleep = (ms) => new Promise((r) => setTimeout(r, ms));
const stamp = () => new Date().toISOString().slice(0, 19).replace(/[:T-]/g, '');
const hex = (v) => '0x' + v.toString(16);
const kb = (n) => (n >= 1048576 ? `${(n / 1048576).toFixed(1)} MB` : `${Math.max(1, Math.round(n / 1024))} KB`);

// ---- the page's own log, at the foot

function log(level, msg) {
  const line = document.createElement('span');
  if (level >= 20) line.className = 'err';
  else if (level >= 15) line.className = 'warn';
  line.textContent = `[${new Date().toLocaleTimeString()}] ${msg}\n`;
  $('activity').appendChild(line);
  $('activity').scrollTop = $('activity').scrollHeight;
  $('actsLast').textContent = msg;
  $('actsLast').className = `last ${line.className}`;
}

// ---- what is known: the watch picked, the link, and the facts rules.js works from

let watch = watchByKey(location.hash.slice(1)) || watchByKey(localStorage.getItem('janus.watch'));
let link = null;
let remote = null;
// conn, program, bad, takenOver, view, shell, task, ended (rules.js); and for the overview
// name, version, model, nandId, ftab, warn; nand, the chip's geometry as the watch tells it
// (DEVICE_INFO, or a backup's BACKUP_INFO), for the backup's size; vendor and parts, what the
// JBM read of the watch's own firmware (askDevice()); usage, the summary of its power diary, and
// diary, the one read last, which stays when the link goes; sealed, whether the link is, and moves
// (askDevice()); while a link begins, number, the one to compare, and busy, the seconds until the
// watch can ask; pick, the Bluetooth name to pick next where only the user can
const f = { conn: 'off' };
// The page open
let page = 'overview';
// The packages picked, by the drop they were picked in: { name, size, pkg, kind, version }
const files = {};
// What the watch restarts into after what the page asked: { what, program, until }; null if
// the link going now is not looked for
let expect = null;
// The install of JanusOS asked whether to back up, on this link: its answer
let asked = false;
// The link let go by the user, not lost: not connected to again
let letGo = false;
// The key of a watch that allowed this page, and the session being made with one (trusted())
const keys = new Keeper(new KeyStore());
let beginning = null;
// The package being sent (send())
let sender = null;

function facts() {
  const check = watch ? checkWatch(watch, f) : { warn: [], bad: [] };
  f.bad = check.bad;
  f.warn = check.warn;
  f.takenOver = f.ftab?.length ? takenOver(f.ftab) : undefined;
  // Of a watch the page does not know, any table may be the one it came with
  f.strange = !!watchByKey(f.model) && !!f.ftab?.length && strangeTable(f.ftab);
  showParts();
}

// ---- the link

const NAMES = { stock: /^HK10/ };

// What the chooser shows each program as
const PICK = { get stock() { return stockName() ?? 'HK10'; }, jbm: 'Janus Boot Manager', janus: 'JanusOS' };

// The picked watch's own firmware's, without the space at its end, which a chooser does not show
function stockName() { return watch?.ble[0]?.trimEnd(); }

// The last connect open() began, settled when it ends either way
let opening = null;

// Connected to device within ms, or thrown at: no chooser, for one picked before
async function open(device, ms) {
  let t;
  const o = BleLink._open(device);
  const mine = BleLink.opening.get(device);
  opening = o.catch(() => {});
  try {
    return await Promise.race([o,
      new Promise((_, no) => { t = setTimeout(() => no(new Error('no answer')), ms); })]);
  } catch (e) {
    // Undone before the next connect begins: Chrome's browser process dies of two at once. Not
    // if another has begun to the same device meanwhile, which it would cut
    if (BleLink.opening.get(device) === mine) device.gatt.disconnect();
    await Promise.race([opening, sleep(3000)]);
    throw e;
  } finally {
    clearTimeout(t);
  }
}

/*
 * A connect the page makes by itself, after a reload or a restart it asked for: { device }, while
 * it tries. Connect pressed meanwhile gives it up for the chooser: the user may want another
 * watch, or the one tried may not be up at all.
 */
let auto = null;

async function stopAuto() {
  const a = auto;
  auto = null;
  expect = null;
  f.again = null;
  // Aborts a connect under way: it fails, and its loop sees it is given up. Its end is waited
  // for: Chrome's browser process dies of a connect begun while another is still being undone.
  // One that came up meanwhile is left: the chooser may pick the same device, and take it over
  if (!a.device.gatt.connected) a.device.gatt.disconnect();
  await Promise.race([opening, sleep(3000)]);
}

// The press of Connect: the chooser, once; Disconnect once connected
async function connectPressed() {
  if (f.conn === 'on') return disconnectPressed();
  // Within the press's few seconds of user activation, which the chooser needs
  if (auto) await stopAuto();
  else if (f.conn !== 'off') return;
  if (!watch) {
    $('pick').hidden = false;
    return;
  }
  const { hint } = f;
  f.conn = 'connecting';
  f.hint = null;
  render();
  try {
    const d = await BleLink.pick();
    // BlueZ may still be letting go of a link the page had a moment ago, as after a reload, and
    // fails the first connects to it ("GATT Error Unknown")
    let l;
    for (let i = 0; !l; i++) {
      try {
        l = await open(d, 10000);
      } catch (e) {
        if (i === 2) throw e;
        await sleep(1500);
      }
    }
    await take(l);
  } catch (e) {
    f.conn = 'off';
    // Still the one to pick
    if (f.pick) f.hint = hint;
    log(e.name === 'NotFoundError' ? 15 : 20, `connect failed: ${e.message}`);
    render();
  }
}

// Disconnect, or Cancel as a link begins: not connected to again, nor known by the watch any more
function off() {
  expect = null;
  letGo = true;
  localStorage.removeItem('janus.device');
  if (beginning) beginning.cancel();
  else link?.disconnect();
  keys.drop();
}

function disconnectPressed() {
  if (f.task) return sure('Disconnect now?', `"${f.task}" is under way: it fails, the watch back at its menu.`, 'Disconnect', off);
  off();
}

/*
 * A link up: what answers it, asked (the watch's firmware by its name, which asks nothing back);
 * JBM's screen followed; what a development build has, asked once. want is the connect the page made by
 * itself, as for trusted()
 */
async function take(l, want = null) {
  link = l;
  link.onDisconnect = () => gone(l);
  for (const k of ['program', 'version', 'model', 'nandId', 'ftab', 'nand', 'view', 'shell', 'usage', 'info', 'ramLoad', 'resources', 'vendor', 'parts', 'sealed', 'moves', 'pick']) delete f[k];
  f.name = link.device.name ?? '';
  f.conn = 'on';
  // What the name alone tells, until the watch is asked
  facts();
  asked = false;
  letGo = false;
  answeredSeq = -1;
  localStorage.setItem('janus.device', link.device.id);
  localStorage.setItem(`janus.device.${NAMES.stock.test(f.name) ? 'stock' : 'janus'}`, link.device.id);
  log(5, `connected to ${f.name || link.device.id}`);
  const stock = watchByName(f.name) || /^HK10/.test(f.name);
  if (stock) {
    f.program = 'stock';
    facts();
    for (const t of f.bad) log(20, t);
    render();
    return;
  }
  render();
  const ask = () => askDevice(link, watch.peer ?? watch.key, { log }).catch((e) => { log(20, `asking the watch: ${e.message}`); return null; });
  let d = await ask();
  if (!link?.live || link !== l) return;
  if (d?.gate) {
    l = await trusted(l, want);
    if (!l) return;
    // Asked again: what came plain may have been anybody's
    d = await ask();
    if (!link?.live || link !== l) return;
  }
  f.sealed = !!l.sealed;
  if (!d) {
    log(15, 'the watch does not say what it is: a JBM older than the page?');
    f.program = /JanusOS/.test(f.name) ? 'janus' : 'jbm';
  } else {
    Object.assign(f, { model: d.model, version: d.version, nandId: d.nandId, info: d.info, program: d.janus ? 'janus' : 'jbm', ramLoad: d.ramLoad, resources: d.resources, vendor: d.vendor, parts: d.parts, moves: d.moves });
    if (d.ftab.length) f.ftab = d.ftab;
    if (d.nand) f.nand = d.nand;
    log(5, `${d.version}: takes the watch for "${d.model}"`);
    if (d.vendor) log(5, `the stock firmware: "${d.vendor.name}" (${d.vendor.typeId}), version ${d.vendor.version}`);
    if (d.parts.length) log(5, `its partition table: ${d.parts.map((p) => `${p.name} ${hex(p.base)}+${hex(p.size)}`).join(', ')}`);
    if (d.nand) log(5, `NAND ${d.nand.blocks} blocks of ${d.nand.pagesPerBlock} pages, ${d.nand.pageSize}+${d.nand.spareSize} bytes`);
  }
  if (away && away.program === f.program && away.id !== l.device.id) {
    localStorage.setItem(`janus.other.${away.id}`, l.device.id);
    localStorage.setItem(`janus.other.${l.device.id}`, away.id);
  }
  away = null;
  facts();
  for (const t of f.bad) log(20, t);
  if (f.program === 'jbm') {
    remote = new Remote(link, onView);
    await remote.start().catch((e) => log(20, `the watch's screen: ${e.message}`));
  }
  // Its requests and an action's must not share the link (protocol.js Endpoint): the actions
  // wait, as for a task
  while (f.task && link === l) await sleep(200);
  if (link !== l) return;
  f.task = 'Asking the watch what it has';
  progress = { done: 0, total: 0, t0: performance.now(), text: '', pct: 0, watch: false };
  render();
  try {
    await probe(l);
  } finally {
    f.task = null;
  }
  if (link !== l) return;
  if (following || book.next !== null) follow().catch((e) => log(15, `the watch's log: ${e.message}`));
  render();
}

/*
 * The link of a program with the gate made one to go on with, sealed; null if it is not to be, the
 * connection ended and why said. want is what again() waited for, or afterReload()'s, whose ask is false:
 * nobody may be there to look at a number. Connected again for it only if the link alone failed; once a
 * number was shown the watch does not ask again until Connect is pressed
 */
async function trusted(l, want) {
  f.conn = 'connecting';
  const s = beginning = new Session(l, {
    crypto: globalThis.crypto, keys, log,
    onNumber: (number) => {
      f.busy = 0;
      f.number = number;
      log(5, `number ${number}: to be allowed on the watch, if it shows the same`);
      render();
    },
    onBusy: (seconds) => {
      f.busy = seconds;
      log(15, `the watch is busy, ${seconds} s`);
      render();
    },
  });
  render();
  try {
    link = await s.open({ ask: want?.ask ?? true });
    const sealed = link;
    sealed.onDisconnect = () => gone(sealed);
    f.conn = 'on';
    return sealed;
  } catch (e) {
    const passing = !s.shown && !letGo && (e.passing || !(e instanceof SessionError));
    expect = passing ? want : null;
    f.hint = letGo || expect ? null : e.message;
    beginning = null;
    f.busy = 0;
    gone(l);
    log(e.reason === 'stopped' ? 15 : 20, e.message);
    return null;
  } finally {
    beginning = null;
    f.number = null;
    f.busy = 0;
    render();
  }
}

/*
 * What a development build has, asked of the program: a command line (an empty line, which a
 * build with one refuses as such and one without says it has none), and JanusOS's power diary
 */
async function probe(l) {
  const ep = new Endpoint(l, { timeoutMs: 2500 });
  try {
    const r = await ep.request(MSG.SHELL_RUN, new Uint8Array(0), MSG.SHELL_RESULT);
    f.shell = r.body.length >= 2 && r.body[0] === ERR.PARAMETER_INVALID;
  } catch {
    f.shell = false;
  }
  if (!f.shell || f.program !== 'janus') return;
  // Not in every build with a command line: any answer but a summary is a no
  f.usage = await askUsage((line) => runCommand(l, line, { timeoutMs: 2500 })).catch(() => null);
}

function gone(l) {
  if (link !== l) return;
  link = null;
  /*
   * What the page asked of JBM fails with the link, on the watch too, which goes back
   * to its menu, saying why: connected to again, for the page to show its word on it. Not after
   * Disconnect
   */
  const mine = letGo;
  letGo = false;
  if (!expect && !mine && f.program === 'jbm' && ((f.task && progress.watch) || f.ended?.lost)) {
    expect = { program: 'jbm', what: f.task ? `The link was lost under "${f.task}"` : 'The link was lost', until: Date.now() + 60000 };
  }
  // In the middle of a package it does not restart into it: what ran is what comes up
  if (expect && (f.moves || expect.ram) && sender && !sender.whole) Object.assign(expect, { program: f.program, ram: false });
  remote?.gone();
  remote = null;
  follower?.gone();
  // The request under way fails now, not at its timeout
  l.endpoint?.lost(new DfuError('the watch went'));
  for (const w of screenWaits.splice(0)) w.no(new DfuError('the watch went'));
  f.conn = 'off';
  delete f.view;
  if (expect && Date.now() < expect.until) {
    log(5, `${expect.what}: connecting again when it is up`);
    again(l.device);
  } else {
    log(15, 'the watch disconnected');
    expect = null;
  }
  render();
}

// The device a watch was, where its other program is another one, until the user has picked that
// one, program: they are tried by themselves from then on (again())
let away = null;

// The JanusOS on the link, or last on it, runs from RAM (docs/development/ram-image.md): its version says so
const fromRam = () => f.program === 'janus' && /\+ram/.test(f.version ?? '');

/*
 * After a restart the page asked for: connected again to what comes up, until it answers or the
 * time is up. JBM and JanusOS are one Bluetooth device, or two (askDevice()'s moves), the watch's own
 * firmware another: the one to try is the same device, or the one of that program the page connected to
 * last, if the browser still lets the page have it. One the page never had needs the chooser, as a
 * JanusOS loaded into RAM always does, at an address nobody has seen, and whatever comes after it: the
 * user is asked to press Connect.
 */
async function again(device) {
  const want = expect;
  f.conn = 'connecting';
  f.again = want.what;
  render();
  const moved = want.program !== 'stock' && (want.ram || fromRam() || (f.moves && want.program !== f.program));
  const same = !moved && (want.program === 'stock') === NAMES.stock.test(device.name ?? '');
  let d = same ? device : null;
  if (!d && !want.ram && navigator.bluetooth.getDevices) {
    const id = localStorage.getItem(moved ? `janus.other.${device.id}` : `janus.device.${want.program === 'stock' ? 'stock' : 'janus'}`);
    d = (await navigator.bluetooth.getDevices().catch(() => [])).find((x) => x.id === id) ?? null;
  }
  if (!d) {
    expect = null;
    f.again = null;
    f.conn = 'off';
    f.hint = `The watch restarted into ${PROGRAM[want.program]}, another Bluetooth device: press Connect and pick "${PICK[want.program]}".`;
    if (moved) {
      f.pick = PICK[want.program];
      // A JanusOS in RAM is another device at each start: the one JBM has besides stays the installed one's
      if (!want.ram && !fromRam()) away = { id: device.id, program: want.program };
    }
    log(15, f.hint);
    render();
    return;
  }
  const me = auto = { device: d };
  let why = '';
  while (expect === want && auto === me && Date.now() < want.until) {
    try {
      const l = await open(d, CONNECT_MS);
      // Given up for the chooser, which may be connecting to this very device: left to it
      if (auto !== me) return;
      if (expect !== want) {
        l.disconnect();
        break;
      }
      auto = null;
      expect = null;
      f.again = null;
      await take(l, want);
      return;
    } catch (e) {
      if (e.message !== why) log(5, `not up yet: ${(why = e.message)}`);
      await advertised(d, 5000);
    }
  }
  if (auto !== me) return;
  auto = null;
  f.again = null;
  f.conn = 'off';
  if (expect === want) {
    expect = null;
    log(15, `${want.what}: it did not come up in time; press Connect`);
  }
  render();
}

/*
 * Up to ms for device to be heard advertising. Chrome connects only to a device it takes to be
 * in range ("no longer in range"), and one that went quiet for a while (a JanusOS that failed
 * its trials, restarted three times) it takes to be gone until it is heard again: without a
 * scan of the page's own, as watchAdvertisements() makes, it is never heard. Where the browser
 * has none, just ms gone by.
 */
async function advertised(device, ms) {
  if (!device.watchAdvertisements) return sleep(ms);
  const ac = new AbortController();
  let heard;
  const got = new Promise((y) => { heard = y; });
  device.addEventListener('advertisementreceived', heard);
  try {
    await device.watchAdvertisements({ signal: ac.signal });
    await Promise.race([got, sleep(ms)]);
  } catch {
    await sleep(ms);
  } finally {
    ac.abort();
    device.removeEventListener('advertisementreceived', heard);
  }
}

// The watch picked last connected to again after a reload, if the browser lets the page have it
async function afterReload() {
  const id = localStorage.getItem('janus.device');
  if (!id || !navigator.bluetooth?.getDevices || !watch) return;
  // Connect pressed while the browser is asked gives it up: no device to abort yet
  const me = auto = { device: { gatt: { disconnect() {} } } };
  const d = (await navigator.bluetooth.getDevices().catch(() => [])).find((x) => x.id === id);
  if (auto !== me) return;
  if (!d) {
    auto = null;
    return;
  }
  me.device = d;
  f.conn = 'connecting';
  f.again = `Connecting again to ${d.name ?? 'the watch'}`;
  render();
  // BlueZ may still hold the link the page before had: given a moment to drop it
  for (let i = 0; i < 3 && auto === me; i++) {
    try {
      const l = await open(d, CONNECT_MS);
      if (auto !== me) return;
      auto = null;
      f.again = null;
      await take(l, { program: null, what: 'The link was lost', until: Date.now() + 60000, ask: false });
      return;
    } catch {
      await sleep(1500);
    }
  }
  if (auto !== me) return;
  auto = null;
  f.again = null;
  f.conn = 'off';
  render();
}

// ---- JBM's screen

let screenWaits = [];
/*
 * The view's change count when the page last answered on the watch. The watch answers at once
 * and sends its next screen later: until then the view is the one answered on, which a wait
 * after the answer must not take for the screen it waits for.
 */
let answeredSeq = -1;

function onView(v) {
  f.view = v;
  // A task that failed with the link: the watch's own word on it, at its menu once connected again
  if (v && f.ended?.lost && (v.screen === SCREEN.MENU || FAILED.includes(v.screen))) {
    f.ended.lost = false;
    if (v.why) f.ended.why = v.why;
  }
  for (const w of screenWaits.slice()) {
    if (v && w.want(v)) {
      screenWaits.splice(screenWaits.indexOf(w), 1);
      w.yes(v);
    }
  }
  render();
}

/*
 * The view once want(view) holds, at most ms from now, over the link l alone, the one answer() gave: one that has gone
 * meanwhile fails it as it fails a wait under way. The next link's views say nothing of it
 */
function screen(want, ms, what, l = link) {
  const since = answeredSeq;
  if (!l || link !== l) return Promise.reject(new DfuError('the watch went'));
  const ok = (v) => v.seq > since && want(v);
  if (f.view && ok(f.view)) return Promise.resolve(f.view);
  return new Promise((yes, no) => {
    const w = { want: ok, yes: (v) => { clearTimeout(t); yes(v); }, no: (e) => { clearTimeout(t); no(e); } };
    const t = setTimeout(() => {
      screenWaits.splice(screenWaits.indexOf(w), 1);
      no(new DfuError(`the watch did not get to ${what}; it shows "${f.view ? title(f.view) : 'nothing'}"`));
    }, ms);
    screenWaits.push(w);
  });
}

const at = (...s) => (v) => s.includes(v.screen);

/*
 * After an answer that takes the watch off its menu: the first view want(view) holds of, or the
 * menu again, saying why it did not go, as off its charger. The menu sent again only as its
 * battery changed is not that one
 */
function offMenu(want, ms, what, l) {
  let last = f.view;
  return screen((x) => {
    const prev = last;
    last = x;
    if (x.screen !== SCREEN.MENU) return want(x);
    return prev.screen !== SCREEN.MENU || x.why !== prev.why ||
      (x.battery === prev.battery && x.charging === prev.charging);
  }, ms, what, l);
}

/*
 * A button of the watch's screen, as a tap on the watch. Gives the link it went over, for screen(): the watch's answer can
 * be here before the write it is to is over, and the link go in between
 */
async function answer(a) {
  const l = link;
  answeredSeq = f.view.seq;
  await remote.answer(a, f.view.screen);
  return l;
}

function showScreen() {
  const v = f.view;
  const d = v ? draw(v) : { title: 'JBM is starting…', body: '', warn: '', bar: null };
  $('screenTitle').textContent = d.title;
  $('screenBody').textContent = d.body;
  $('screenWarn').textContent = d.warn;
  $('screenBusy').hidden = !d.busy;
  $('screenProgress').hidden = d.bar === null;
  $('screenValue').textContent = d.value ?? '';
  $('screenBar').firstElementChild.style.width = `${d.bar ?? 0}%`;
  $('screenToMenu').hidden = !!actionWhy('toMenu', f);
  $('watchScreen').classList.toggle('menu', v?.screen === SCREEN.MENU);
  const battery = batteryStatus(v);
  $('screenBattery').textContent = battery.text;
  $('screenBattery').dataset.power = battery.power;
  const box = $('screenButtons');
  const key = v ? `${v.seq}:${v.screen}` : '';
  if (box.dataset.key !== key) {
    box.dataset.key = key;
    delete box.dataset.pressed;
    box.innerHTML = '';
    for (const [label, a] of v ? buttons(v) : []) {
      const b = document.createElement('button');
      b.textContent = label;
      b.className = a === ANSWER.INSTALL || a === ANSWER.BOOT ? 'main' : '';
      if (a === null) b.dataset.notYet = '';
      if (a === ANSWER.REBOOT || a === ANSWER.SHUT_DOWN) b.classList.add('power');
      // One press: the buttons wait for the watch's next screen, which brings its own; a press
      // not taken lets them be pressed again
      b.onclick = () => {
        box.dataset.pressed = key;
        showScreen();
        answeredSeq = v.seq;
        // A button that restarts the watch: connected again to what comes up, as for the actions
        const into = RESTARTS[a];
        if (into) restarts(...into);
        remote.answer(a, v.screen).then(() => log(5, `pressed "${label}" on the watch`), (e) => {
          // Refused, it does not restart; but a link gone meanwhile is connected to again
          if (into && link) expect = null;
          log(e.code === undefined ? 15 : 20, `"${label}": ${e.message}`);
          if (box.dataset.pressed === key) delete box.dataset.pressed;
          showScreen();
        });
      };
      box.appendChild(b);
    }
  }
  for (const b of box.children) b.disabled = !!f.task || box.dataset.pressed === key || 'notYet' in b.dataset;
}

// ---- a task: one at a time, its progress at the foot, Stop to end it

// What Stop does to the task under way, null where it cannot be stopped now; Stop pressed
let stopper = null;
let stopping = false;
/*
 * The task's progress: the page's bytes sent, and the bar last drawn; watch, for a task the
 * JBM carries out on its screens, whose bar is the watch's own (its view's percent, or
 * the blocks it has erased)
 */
let progress = { done: 0, total: 0, t0: 0, text: '', pct: 0, watch: false };

/*
 * A task, the only one: one that does not get to its end is left at the foot, red with why if it
 * failed, the watch's word on it where the watch has one, amber if Stop stopped it, until the
 * next one or its ×. Neither is gone on with
 */
async function task(name, fn) {
  if (f.task) return;
  f.task = name;
  f.ended = null;
  stopper = null;
  stopping = false;
  const seq0 = f.view?.seq ?? -1;
  progress = { done: 0, total: 0, t0: performance.now(), text: '', pct: 0, watch: false };
  log(5, `${name}…`);
  render();
  try {
    await fn();
  } catch (e) {
    const lost = !link?.connected;
    // A restart it asked for does not come; but a link gone meanwhile is connected to again
    if (!lost) expect = null;
    stopper = null;
    if (stopping) {
      step('stopping: the watch goes back to its menu');
      await backToItsMenu();
      f.ended = { name, failed: false, why: '', percent: progress.pct };
      log(15, `${name}: stopped`);
    } else {
      let why = e.message;
      if (!lost && remote) {
        const v = await settled(seq0);
        if (v?.why) why = v.why;
        else if (!v) await backToItsMenu();
      }
      f.ended = { name, failed: true, why, lost, percent: progress.pct };
      log(20, `${name}: ${e.message}${why !== e.message ? ` (the watch: ${why})` : ''}`);
    }
  } finally {
    f.task = null;
    stopper = null;
    stopping = false;
    render();
  }
}

/*
 * After a task that failed with the link up: the watch back at its menu, or on its error screen,
 * for why; null if it is still where the task left it, or did not move at all (seq0, its view
 * as the task began)
 */
async function settled(seq0) {
  const v = f.view;
  if (!v || (v.screen === SCREEN.MENU && v.seq <= seq0)) return null;
  return screen((x) => x.screen === SCREEN.MENU || FAILED.includes(x.screen), 5000, 'its menu').catch(() => null);
}

/*
 * The watch sent back to its menu from what it does for the page, which it stops at its first
 * safe point (after Stop, if it is not there already, and after a failure the watch does not end
 * itself)
 */
async function backToItsMenu() {
  if (!remote || !link?.connected || !f.view) return;
  // What went last may still take the watch off its menu: a moment for it
  if (f.view.screen === SCREEN.MENU) await screen((x) => x.screen !== SCREEN.MENU, 1500, 'another screen').catch(() => {});
  if (backToMenu(f.view) === null) return;
  try {
    const l = await answer(ANSWER.TO_MENU);
    await screen(at(SCREEN.MENU, ...FAILED), 10000, 'its menu', l);
  } catch (e) {
    log(15, `back to the menu: ${e.message}`);
  }
}

// Stop pressed, and confirmed: what the page does for the task stops, then the watch (task())
function stopTask() {
  const s = stopper;
  if (!f.task || !s) return;
  stopper = null;
  stopping = true;
  showTask();
  s();
}

function step(text) {
  progress.text = text;
  showTask();
}

function onProgress(done, total) {
  progress.done = done;
  progress.total = total;
  progress.text = '';
  showTask();
}

// The screens the watch counts a task's progress on
const COUNTED = [SCREEN.BACKING_UP, SCREEN.RECEIVING, SCREEN.RECEIVING_SELF, SCREEN.ERASING];

function showTask() {
  const ended = !f.task && f.ended;
  $('task').hidden = !f.task && !ended;
  $('task').classList.toggle('stopped', !!ended && !ended.failed);
  $('task').classList.toggle('failed', !!ended?.failed);
  $('taskStop').hidden = !!ended;
  $('taskDrop').hidden = !ended;
  if (ended) {
    $('taskName').textContent = `${ended.name}: ${ended.failed ? 'failed' : 'stopped'}`;
    $('taskBar').style.width = `${ended.percent}%`;
    $('taskNums').textContent = ended.failed ? ended.why : `at ${ended.percent}%: the watch went back to its menu`;
    return;
  }
  if (!f.task) return;
  const { done, total, t0, text } = progress;
  const v = f.view;
  const s = (performance.now() - t0) / 1000;
  const rate = s > 2 && done ? done / s : 0;
  let pct, nums;
  if (progress.watch && v && COUNTED.includes(v.screen)) {
    // As the watch counts it
    pct = v.screen === SCREEN.ERASING ? (v.total ? Math.floor((v.done * 100) / v.total) : 0) : v.percent;
    nums = v.screen === SCREEN.ERASING ? `erasing, ${v.done} of ${v.total} blocks` :
      `${pct}%${rate ? ` · ${Math.round(rate / 1024)} KB/s` : ''}`;
  } else {
    pct = total ? Math.floor((done * 100) / total) : 0;
    nums = total ? `${pct}% · ${kb(done)} of ${kb(total)}` +
      (rate ? ` · ${Math.round(rate / 1024)} KB/s · about ${Math.ceil((total - done) / rate)} s left` : '') : '';
  }
  progress.pct = pct;
  $('taskName').textContent = f.task;
  $('taskBar').style.width = `${pct}%`;
  $('taskNums').textContent = stopping ? 'stopping: the watch goes back to its menu' : text || nums;
  $('taskStop').disabled = !stopper || stopping;
}

// ---- packages

async function pick(slot, file) {
  try {
    const pkg = await readPackage(await file.arrayBuffer());
    const k = packageKind(pkg);
    const size = pkg.images.reduce((n, i) => n + i.body.length, 0);
    const sys = pkg.images.find((i) => i.id === IMG.SYS_SPARSE);
    const pages = sys ? `, /sys in ${unsparse(imageData(sys.body)).pages} pages` : '';
    files[slot] = { name: file.name, size, pkg, kind: k.kind, version: k.version, program: k.program, model: k.model };
    files[slot].info = k.kind ? `${KIND[k.kind]}${k.version ? ` ${k.version}` : ''} · ${kb(size)}${pages}` : 'not a package of Janus\'s';
    log(5, `${file.name}: ${files[slot].info}`);
  } catch (e) {
    files[slot] = { name: file.name, kind: null, info: e.message };
    log(20, `${file.name}: ${e.message}`);
  }
  render();
}

// The packets the page sends ahead of the watch's answer (DfuSender's rspFreq)
const RSP_FREQ = 4;

/*
 * A package sent, its progress at the foot. Stop: the packets stop, then JBM is sent
 * back to its menu, its answer waited for, and then told to give up (ABORT), which it takes as
 * the Stop it already has; the watch's own firmware is told to give up, as it is after a failure,
 * left half done else and refusing the next one ("file init refused")
 */
async function send(pkg) {
  // A JBM from before /sys in pages would refuse it: said before anything goes
  if (pkg.images.some((i) => i.id === IMG.SYS_SPARSE) && f.program === 'jbm' && (f.info ?? 1) < 2) {
    throw new DfuError('this JBM takes /sys only whole: update JBM first, or make the package with mkpkg.mjs --res-whole');
  }
  // An answer every few packets, from the watch's firmware too: the browser takes the writes far
  // faster than they go over the air, and without them the page would be the whole image ahead
  // of the watch, its bar at 99% while the radio sends the rest, a JBM's Stop queued
  // behind it all
  const s = sender = new DfuSender(link, { log, onProgress, onWait: step, rspFreq: RSP_FREQ });
  // The menu before the abort, never after: JBM would take the abort's end for a
  // package that failed. Sent once no more packets go, so that none is queued ahead of it;
  // making room, the watch has the menu alone to stop it
  stopper = () => (f.program === 'jbm' ?
    s.abort(() => answer(ANSWER.TO_MENU).catch((e) => log(15, `back to the menu: ${e.message}`))) : s.abort());
  showTask();
  const t0 = performance.now();
  try {
    await s.install(pkg);
  } catch (e) {
    if (link?.connected && !s.aborted) await s.send(MSG.ABORT, Uint8Array.of(0, 0)).catch(() => {});
    throw e;
  } finally {
    sender = null;
  }
  stopper = null;
  log(5, `sent in ${((performance.now() - t0) / 1000).toFixed(1)} s`);
}

// Why the watch does not begin a write, as its menu says it: the charger and 50% (power.h)
function powerWhy(v) {
  if (!v?.charging) return 'Put the watch on its charger first.';
  if (v.battery === null) return 'The battery does not read: nothing begun.';
  return `The battery is at ${v.battery}%: let it charge to 50% first.`;
}

// The watch's buttons that restart it, into what (restarts())
const RESTARTS = {
  [ANSWER.BOOT]: ['janus', 'JanusOS starts'],
  [ANSWER.REBOOT]: ['jbm', 'JBM restarts'],
  [ANSWER.RESTORE]: ['stock', 'The watch restarts into the stock firmware'],
};

// The watch restarts, into program, after what is done next: its link going is looked for
function restarts(program, what, ms = 120000) {
  expect = { program, what, until: Date.now() + ms };
}

// ---- the actions

const ACTIONS = {
  sendStock: () => task('Sending JBM', async () => {
    restarts('jbm', 'The watch restarts into JBM');
    await send(files.stock.pkg);
    step('the stock firmware checks it and restarts');
  }),

  start: () => task('Starting JanusOS', async () => {
    restarts('janus', 'JanusOS starts');
    await answer(ANSWER.BOOT);
  }),

  installJanus: () => {
    if (!behind(f)) return askBackup();
    sure('Install JanusOS through this JBM?', 'It is from before the encrypted link. Update it first, on the JBM page: the new one then takes JanusOS.', 'Install anyway', askBackup);
  },

  selfUpdate: () => selfUpdate(files.self.pkg),

  ram: () => task('Running from RAM', async () => {
    restarts(files.ram.program === 'jbm' ? 'jbm' : 'janus', 'The program starts from RAM');
    expect.ram = expect.program === 'janus';
    await send(files.ram.pkg);
  }),

  backupWhole: () => takeBackup(null),

  restore: () => sure('Restore the stock firmware?', 'The watch starts the stock firmware again, as it was before JBM came. To come back, send JBM to it again.', 'Restore', () => task('Restoring the stock firmware', async () => {
    const l = await answer(ANSWER.RESTORE_ITEM);
    await screen(at(SCREEN.RESTORE_ASK, SCREEN.RESTORE_REFUSED), 10000, 'its question', l);
    if (f.view.screen === SCREEN.RESTORE_REFUSED) {
      const why = f.view.why;
      await answer(ANSWER.CANCEL);
      throw new DfuError(`JBM refused: ${why}`);
    }
    restarts('stock', 'The watch restarts into the stock firmware');
    await answer(ANSWER.RESTORE);
  })),

  // From its menu, or from its screens that say what went wrong, as their Restart button
  reboot: () => task('Restarting JBM', async () => {
    restarts('jbm', 'JBM restarts');
    await answer(ANSWER.REBOOT);
  }),

  powerOff: () => sure('Power the watch off?', 'It stays off until its button is held. The page disconnects.', 'Power off', () => task('Powering off', async () => {
    await answer(ANSWER.SHUT_DOWN);
  })),

  // From JanusOS, with /sys or its program alone: JBM installs it, JanusOS restarting
  // into its menu first
  janusUpdate: () => {
    const { pkg, kind, model } = files.update;
    return task(kind === 'code' ? 'Updating JanusOS' : 'Updating JanusOS and /sys', async () => {
      restarts('jbm', 'The watch restarts into JBM', 60000);
      await reboot(link, REBOOT.JBM, { log });
      step('the watch restarts into JBM');
      // Where the user has to pick JBM, as long as the watch still knows the page
      const was = link, { moves } = f;
      await until((x) => {
        if (moves && link !== was && x.conn === 'on' && x.program === 'janus') throw new DfuError('the watch came back as JanusOS');
        return x.conn === 'on' && x.program === 'jbm' && x.view?.screen === SCREEN.MENU;
      }, moves ? 600000 : 90000, "JBM's menu");
      step('');
      // What JanusOS could not say of the watch, JBM does
      const why = behind(f) ? 'JBM is to be updated first' : actionWhy('installJanus', { ...f, task: null }, kind, packageWhy(watch, model, f));
      if (why) throw new DfuError(why);
      await installSteps(pkg);
    });
  },

  toMenu: () => task('Back to the menu', async () => {
    const a = backToMenu(f.view);
    if (a === null) throw new DfuError('the watch is at its menu');
    await answer(a);
  }),

  janusRestart: () => task('Restarting JanusOS', async () => {
    restarts('janus', 'JanusOS restarts');
    await reboot(link, REBOOT.AGAIN, { log });
  }),

  toJbm: () => task('Restarting into JBM', async () => {
    restarts('jbm', 'The watch restarts into JBM');
    await reboot(link, REBOOT.JBM, { log });
  }),
};

/*
 * JBM's own update, from its menu: once it is up, the new JBM starts JanusOS by
 * itself if one is installed. Refused as it opens on a watch off its charger or below 50%
 */
function selfUpdate(pkg) {
  return task('Updating JBM', async () => {
    progress.watch = true;
    restarts('jbm', 'The new JBM starts on trial');
    try {
      await send(pkg);
    } catch (e) {
      if (e.code === ERR.USER_REJECT && !stopping) throw new DfuError(powerWhy(f.view));
      throw e;
    }
  });
}

// The backup asked about, once, of a watch not known to be taken over: the watch's own question is answered so
function askBackup() {
  if (f.takenOver === true || asked) return installJanus();
  $('askChip').textContent = chipText();
  $('ask').hidden = false;
}

/*
 * JanusOS installed, or updated with /sys or without, from JBM's menu, the backup
 * asked about on this page before (askBackup())
 */
function installJanus() {
  // The package as it was when pressed: another may be picked while the watch is waited for
  const { pkg, kind } = files.janus;
  return task(installName(kind), () => installSteps(pkg));
}

const installName = (kind) => (kind === 'code' ? 'Updating JanusOS' : f.view?.installed || f.view?.canBoot ? 'Updating JanusOS and /sys' : 'Installing JanusOS');

/*
 * The install's steps, in a task: asked for from JBM's menu, which begins it only on
 * its charger with 50%, takes the watch over the first time, and waits for JanusOS; then the
 * package, which the watch reads back, and starts. From its waiting for JanusOS, as after a
 * takeover cut short, the package alone
 */
async function installSteps(pkg) {
  $('installBanner').hidden = true;
  progress.watch = true;
  const v0 = f.view;
  if (!v0) throw new DfuError('JBM has not shown its screen yet');
  if (v0.screen !== SCREEN.WAITING) {
    // Stop gives up the wait for the watch's next screen
    stopper = () => { for (const w of screenWaits.splice(0)) w.no(new DfuError('stopped')); };
    const l = await answer(ANSWER.INSTALL);
    showTask();
    const v = await offMenu(at(SCREEN.WAITING, ...FAILED), 120000, 'waiting for JanusOS', l);
    if (v.screen !== SCREEN.WAITING) throw new DfuError(v.why || `the watch went to "${title(v)}"`);
    log(5, 'the watch is taken over and waits for JanusOS');
    f.takenOver = true;
  }
  restarts('janus', 'JanusOS starts on trial', 300000);
  await send(pkg);
  // From now, not from before the send, which may take minutes: JBM reads it back first
  restarts('janus', 'JanusOS starts on trial', 300000);
  step('JBM checks it and starts it');
}

// Until fn(f) holds, the page connected again meanwhile as it does; at most ms
async function until(fn, ms, what) {
  const end = Date.now() + ms;
  while (!fn(f)) {
    if (Date.now() > end) throw new DfuError(`${what} did not come`);
    await sleep(250);
  }
}

// ---- backing up: a partition of the original layout, or the whole chip, from JBM's menu

// A backup's bytes a second, as the link goes at 251-byte packets on the 2M PHY (README.md)
const RATE = 128 * 1024;

function save(parts, name) {
  const a = document.createElement('a');
  a.href = URL.createObjectURL(new Blob(parts, { type: 'application/octet-stream' }));
  a.download = name;
  a.click();
}

// The file the whole chip is written to as it comes, where the browser has the picker (Chrome)
async function chipFile(name) {
  if (!window.showSaveFilePicker) return null;
  const h = await window.showSaveFilePicker({
    suggestedName: name, types: [{ description: 'NAND backup', accept: { 'application/octet-stream': ['.jnsbk'] } }],
  });
  return h.createWritable();
}

/*
 * A backup, from its first page: asked for from the menu, which begins it only on its charger
 * with 50%. Stop, or the link lost, ends it on the watch too
 */
async function takeBackup(range) {
  const what = range ? range.name : 'the whole chip';
  // The picker needs the press: asked for before anything is awaited
  const sink = range ? null : await chipFile(`${watch.key}-nand-${stamp()}.jnsbk`).catch(() => null);
  await task(`Backing up ${what}`, async () => {
    progress.watch = true;
    try {
      const l = await answer(ANSWER.BACKUP);
      const v = await offMenu(at(SCREEN.BACKING_UP, ...FAILED), 10000, 'its backup', l);
      if (v.screen !== SCREEN.BACKING_UP) throw new DfuError(v.why || `the watch went to "${title(v)}"`);
    } catch (e) {
      await sink?.abort().catch(() => {});
      throw e;
    }
    // The receiver counts pages, the bar bytes: its rate in KB/s
    const bytes = (n) => n * (b.geometry?.pageSize ?? 0);
    const b = new BackupReceiver(link, { log, watch: watch.key, range, sink,
      onProgress: (pages, total) => onProgress(bytes(pages), bytes(total)) });
    if (!sink && !range) log(15, 'the whole chip is held in memory until its end: this browser cannot write it as it comes');
    stopper = () => b.abort();
    showTask();
    const t0 = performance.now();
    try {
      const g = await b.info();
      log(5, `NAND ${g.blocks} blocks of ${g.pagesPerBlock} pages, ${g.pageSize}+${g.spareSize} bytes`);
      f.nand = { pageSize: g.pageSize, spareSize: g.spareSize, pagesPerBlock: g.pagesPerBlock, blocks: g.blocks };
      if (!f.ftab) {
        f.nandId = g.id;
        f.ftab = await b.peek(0, 1);
      }
      facts();
      await b.run();
      await b.end(true);
    } catch (e) {
      await b.sink?.abort().catch(() => {});
      // The watch told why it is not whole, back to its menu; not after Stop, which sends it
      // there itself, nor over a link gone, which ends it there
      if (link?.connected && !stopping) await b.end(endStatus(e)).catch(() => {});
      throw new DfuError(`${e.message}, at page ${b.geometry ? b.first + b.taken : 0}`);
    }
    stopper = null;
    const file = `${b.watch}-${range ? range.name.replace(/[^a-z0-9]+/gi, '_') : 'nand'}-${stamp()}`;
    if (b.sink) {
      await b.sink.close();
    } else {
      save(b.fileParts(), `${file}.jnsbk`);
      if (range) save(b.dataParts(), `${file}.bin`);
    }
    log(5, `${what}: ${b.taken} pages in ${((performance.now() - t0) / 1000).toFixed(1)} s, saved`);
  });
}

// The time a backup of bytes of data takes: each page sent with its spare bytes and a header of
// 16 (BACKUP_PAGE), where the chip's geometry is known
const minutes = (bytes) => {
  const n = f.nand;
  const s = (n ? (bytes * (n.pageSize + n.spareSize + 16)) / n.pageSize : bytes) / RATE;
  return s < 60 ? `${Math.max(1, Math.round(s))} s` : `${Math.round(s / 60)} min`;
};

// The whole chip's size and time, as the watch tells its geometry; a JBM older than
// DEVICE_INFO's version 4 tells it only as the backup starts
function chipText() {
  const n = f.nand;
  if (!n) return 'its size told once the backup starts';
  const bytes = n.pageSize * n.pagesPerBlock * n.blocks;
  return `${kb(bytes)}, about ${minutes(bytes)}`;
}

function showParts() {
  if (!watch) return;
  const parts = partsOf(f.parts, f.ftab);
  $('parts').innerHTML = '';
  for (const p of parts) {
    const tr = document.createElement('tr');
    tr.innerHTML = `<td>${esc(p.name)}</td><td class="mono">${hex(p.base)}</td><td>${kb(p.size)}</td><td>${minutes(p.size)}</td><td class="r"></td>`;
    const b = document.createElement('button');
    b.textContent = 'Back up';
    b.className = 'ghost small part';
    b.onclick = () => takeBackup({ name: p.name, base: p.base, size: p.size });
    tr.lastChild.appendChild(b);
    $('parts').appendChild(tr);
  }
  // Where none, why: the whole chip is all there is to back up
  $('partsNone').hidden = !!parts.length;
  $('partsNone').textContent = f.takenOver ? 'The watch is taken over: its partitions are JBM\'s and JanusOS\'s now. Back up the whole chip.'
    : f.conn === 'on' && f.program === 'jbm' && f.parts ? 'The stock firmware\'s partition table does not read: only the whole chip can be backed up.'
    : 'The partitions are read from the watch once JBM is connected.';
  const c = chipText();
  $('wholeText').textContent = `${c[0].toUpperCase()}${c.slice(1)}. If the link drops, the backup ends: press it again, and it starts from the first page.`;
}

// ---- the watch's log, and its crashes

let follower = null;
const book = new LogBook();
let following = false;
let paused = false;
let session = null;
let crash = null;

function showLog() {
  if (paused) return;
  const el = $('watchLog');
  const atEnd = el.scrollTop + el.clientHeight >= el.scrollHeight - 4;
  el.innerHTML = '';
  for (const l of book.find($('logFind').value).slice(-5000)) {
    const s = document.createElement('span');
    if (l.note) s.className = 'note';
    s.textContent = l.text + '\n';
    el.appendChild(s);
  }
  if (atEnd) el.scrollTop = el.scrollHeight;
}

let redraw = 0;
function logData(seq, bytes) {
  book.push(seq, bytes);
  if (!redraw) redraw = setTimeout(() => { redraw = 0; showLog(); }, 200);
}

// From where the page has the log up to, so nothing comes twice after the link was lost
async function follow() {
  follower = new LogFollower(link, logData);
  const from = book.next ?? 0;
  const s = await follower.start(from);
  book.expect(from > s.end ? s.oldest : from);
  session = s.session;
  following = true;
  log(5, `following the watch's log, session ${s.session}, bytes ${s.oldest} to ${s.end} held`);
  render();
}

async function unfollow() {
  following = false;
  render();
  await follower?.stop();
}

function readCrash() {
  return task('Reading the last crash', async () => {
    crash = await (follower ?? new LogFollower(link, logData)).crash();
    $('crashText').hidden = false;
    $('crashText').textContent = crash ? crashText(crash) : 'No crash recorded.';
    $('crashSave').hidden = !crash;
  });
}

// ---- the command line

const history = [];
let historyAt = 0;

// The editor is offered only by JanusOS development images. Keep device names out of HTML.
async function browseResources(api, dir) {
  const entries = await api.list(dir);
  const rows = $('resourceRows');
  rows.replaceChildren();
  $('resourceDir').textContent = '/user/' + dir;
  $('resourceText').hidden = true;
  const button = (parent, name, handler) => {
    const b = document.createElement('button');
    b.className = 'ghost';
    b.textContent = name;
    b.onclick = handler;
    parent.append(b);
  };
  if (dir) button(rows, '↑ Parent', () => resourceTask(a => browseResources(a, dir.split('/').slice(0, -1).join('/'))));
  for (const e of entries) {
    const path = dir ? dir + '/' + e.name : e.name;
    const row = document.createElement('div');
    row.className = 'row';
    rows.append(row);
    if (e.dir) {
      button(row, e.name + '/', () => resourceTask(a => browseResources(a, path)));
      continue;
    }
    button(row, e.name + ' · ' + e.size + ' B', () => { $('resourcePath').value = path; });
    if (/\.(txt|xml|json)$/i.test(e.name) && e.size <= 65536)
      button(row, 'View', () => resourceTask(async a => {
        $('resourceText').textContent = new TextDecoder().decode(await a.read(path));
        $('resourceText').hidden = false;
      }));
    button(row, 'Download', () => resourceTask(async a => save([await a.read(path)], e.name)));
    button(row, 'Delete', () => {
      if (confirm('Delete /user/' + path + '?')) resourceTask(async a => {
        await a.remove(path);
        await browseResources(a, dir);
      });
    });
  }
}

function resourceTask(fn) {
  if (!f.resources || f.program !== 'janus' || f.conn !== 'on' || f.task) return;
  return task('Resource overrides', () => fn(new Resources(link)));
}

$('resourceList').onclick = () => resourceTask(a => browseResources(a, ''));
$('resourcePut').onclick = () => {
  const path = $('resourcePath').value.trim(), file = $('resourceFile').files[0];
  if (!file || !path.includes('/')) return alert('Choose a file and enter its relative destination');
  if (!confirm('Write /user/' + path + '? This replaces any existing override.')) return;
  resourceTask(async a => {
    await a.upload(path, new Uint8Array(await file.arrayBuffer()),
      (sent, total) => step(sent + ' / ' + total + ' bytes'));
    await browseResources(a, path.slice(0, path.lastIndexOf('/')));
  });
};

function shellOut(cls, text) {
  const s = document.createElement('span');
  if (cls) s.className = cls;
  s.textContent = text;
  $('shellOut').appendChild(s);
  $('shellOut').scrollTop = $('shellOut').scrollHeight;
}

async function shellRun() {
  const line = $('shellLine').value.trim();
  if (!line || f.conn !== 'on' || f.task) return;
  history.push(line);
  historyAt = history.length;
  $('shellLine').value = '';
  shellOut('cmd', `$ ${line}\n`);
  // A task, as any request: alone on the link (protocol.js Endpoint)
  await task(`Running "${line}"`, async () => {
    try {
      const r = await runCommand(link, line, { log });
      shellOut('', r.output + (r.cut ? '… (cut)\n' : ''));
      if (r.ret) shellOut('err', `returned ${r.ret}\n`);
    } catch (e) {
      shellOut('err', `${e.message}\n`);
    }
  });
}

// Lines run one after the other as one task, for a tool that drives this page (replay.mjs): their
// results, or an error at the first that did not come through
async function runLines(name, lines) {
  if (f.task || f.conn !== 'on') throw new Error(f.task ? `busy: ${f.task}` : 'no watch is connected');
  const results = [];
  let failed = null;
  await task(name, async () => {
    try {
      for (const line of lines) {
        results.push(await runCommand(link, line, { log }));
        progress.done = results.length;
        progress.total = lines.length;
        step(`${results.length} of ${lines.length}`);
      }
    } catch (e) {
      failed = e;
      throw e;
    }
  });
  if (failed) throw failed;
  return results;
}

// ---- the power diary

/*
 * Read whole, some hundred requests one after the other. A link lost midway ends it, but what had
 * come is shown all the same; one that brought nothing leaves the diary read before
 */
function readDiary() {
  // The page stays open if the link goes: what had come is put on it a moment later
  f.reading = true;
  return task('Reading the power diary', async () => {
    const l = link;
    const d = await readUsage((line) => runCommand(l, line, { log }), {
      onProgress: (done, total, what) => {
        progress.done = done;
        progress.total = total;
        step(`${what}, ${total ? Math.floor((done * 100) / total) : 100}%`);
      },
    });
    if (!d.stopped || d.hours.length || d.events.length) {
      f.diary = d;
      showDiary();
    }
    log(5, `the power diary: ${d.hours.length} hours, ${d.events.length} events`);
    if (d.stopped) throw new DfuError(`${d.stopped}. ${f.diary === d ? 'What had come by then is shown' : 'Nothing had come by then'}`);
  }).finally(() => {
    f.reading = false;
    render();
  });
}

function showDiary() {
  const d = f.diary;
  $('usageState').textContent = `Read ${new Date(d.read).toLocaleString()}: ${d.hours.length} records of an hour or a part of one, ${d.events.length} events.`;
  showUsageReport($('usageReport'), d);
}

// ---- confirming

function sure(title, text, yes, then) {
  $('sureTitle').textContent = title;
  $('sureText').textContent = text;
  $('sureYes').textContent = yes;
  $('sure').hidden = false;
  $('sureYes').onclick = () => { $('sure').hidden = true; then(); };
}

// ---- drawing it all from the facts

function showHeader() {
  $('model').textContent = watch ? `${f.conn === 'on' && f.name ? f.name : watch.name}${f.conn === 'off' ? ' ▾' : ''}` : 'Pick a watch';
  $('model').disabled = f.conn !== 'off';
  $('model').title = f.conn === 'off' ? 'Change the watch model' : 'Disconnect to change the model';
  $('dot').className = `dot${f.conn === 'on' ? ' on' : f.conn === 'connecting' ? ' busy' : ''}`;
  $('what').textContent = f.conn === 'on' ? (f.program === 'stock' ? f.name : f.version ? f.version.replace(/ [^ ]*$/, '') : f.name) :
    f.conn === 'connecting' ? (f.again ? `${f.again}…` : 'Connecting…') : 'Not connected';
  $('ver').textContent = f.conn === 'on' ? (f.program === 'stock' ? '' : (f.version ?? '').split(' ').pop()) : '';
  const dev = f.conn === 'on' && f.shell;
  $('build').hidden = !dev;
  $('build').title = dev ? 'Development build: command line. Never give it out: anyone in Bluetooth range can use it.' : '';
  $('battery').textContent = f.conn !== 'on' || !f.view ? '' : f.view.battery !== null ?
    `battery ${f.view.battery}%${f.view.charging ? ' ⚡' : ''}` : 'Battery unknown';
  const c = $('connect');
  // The page's own connect again can be given up for the chooser; the chooser's own cannot, until
  // the watch is asked to allow the page
  c.disabled = f.conn === 'connecting' && !auto && !beginning;
  c.textContent = f.conn === 'on' ? 'Disconnect' : beginning ? 'Cancel' : f.conn === 'connecting' && !auto ? 'Connecting…' : 'Connect';
  c.title = auto ? 'Pick the watch yourself instead' : '';
  c.className = f.conn === 'on' || beginning ? 'ghost' : '';
}

function showNav() {
  let html = '', group = '';
  for (const p of PAGES.filter((x) => pageListed(x.key, f))) {
    if (p.group !== group) { group = p.group; html += `<div class="group">${group}</div>`; }
    const why = pageWhy(p.key, f);
    html += `<a data-page="${p.key}" class="${page === p.key ? 'here' : ''} ${why ? 'off' : ''}">${p.name}${why ? `<small>${esc(why)}</small>` : ''}</a>`;
  }
  $('nav').innerHTML = html;
  for (const a of $('nav').querySelectorAll('a:not(.off)')) a.onclick = () => go(a.dataset.page);
}

function go(p) {
  if (!pageListed(p, f) || pageWhy(p, f)) return;
  page = p;
  render();
}

// The button of an action, on or off with its reason next to it
function gate(id, action, whyId, x) {
  const why = actionWhy(action, f, x?.kind, x ? packageWhy(watch, x.model, f) : '');
  $(id).disabled = !!why;
  if (whyId) $(whyId).textContent = why;
  return why;
}

function showDrop(slot, action) {
  const x = files[slot];
  $(`${slot}Name`).textContent = x ? x.name : 'No package picked';
  $(`${slot}Info`).textContent = x ? x.info : '';
  gate(`${slot}Send`, action, `${slot}Why`, x);
}

function showOverview() {
  const n = next({ ...f, stockName: stockName() });
  $('nextTitle').textContent = f.hint && f.conn === 'off' ? 'Connect again' : n.title;
  $('nextText').textContent = f.hint && f.conn === 'off' ? f.hint : n.text;
  $('nextActs').innerHTML = '';
  n.acts.forEach(([a, label], i) => {
    const b = document.createElement('button');
    b.textContent = label;
    b.className = i ? 'ghost' : '';
    if (a === 'connect') b.onclick = connectPressed;
    else if (a.startsWith('go:')) b.onclick = () => go(a.slice(3));
    else {
      b.disabled = !!actionWhy(a, f);
      b.onclick = () => ACTIONS[a]();
    }
    $('nextActs').appendChild(b);
  });
  const rows = [];
  if (f.conn === 'on') {
    const v = f.view;
    rows.push(['Program', f.program === 'stock' ? `the stock firmware ("${esc(f.name)}")` : esc(f.version ?? PROGRAM[f.program] ?? '…')]);
    rows.push(['Model', f.bad.length ? `<span class="err">${esc(f.bad[0])}</span>`
      : f.program === 'stock' ? `<span class="ok">${esc(f.name)}, the stock firmware's own name</span>`
      : f.model && f.program === 'janus' ? `<span class="ok">${esc(f.model)}, which this JanusOS is made for</span>`
      : f.model ? `<span class="${watchByKey(f.model) ? 'ok' : 'warn'}">${esc(f.model)}, as JBM takes it</span>`
      : f.warn.length ? `<span class="warn">${esc(f.warn[0])}</span>` : '…']);
    if (f.vendor) rows.push(['Stock firmware', `${esc(f.vendor.name.trimEnd())} (${f.vendor.typeId}), version ${esc(f.vendor.version)}`]);
    if (f.nandId?.length) rows.push(['NAND', [...f.nandId].map((x) => x.toString(16).padStart(2, '0')).join(' ')]);
    if (f.takenOver !== undefined) rows.push(['Taken over', f.takenOver ? '<span class="ok">yes: the watch starts JBM</span>'
      : f.strange ? '<span class="err">the partition table is neither the stock firmware\'s nor JBM\'s</span>' : 'no: the stock firmware still starts the watch']);
    if (v) rows.push(['JanusOS', v.canBoot ? '<span class="ok">installed</span>' : v.checking ? 'installed, being checked' : v.installed ? '<span class="err">installed, failed its trials</span>' : 'not installed']);
    if (v) rows.push(['Battery', v.battery !== null ? `${v.battery}%${v.charging ? ', charging' : ''}` : 'Battery unknown']);
    // Of a program with a gate to come, or the one it has
    if (f.sealed !== undefined) rows.push(['Connection', f.sealed ? '<span class="ok">encrypted, this page allowed on the watch</span>' : '<span class="warn">not protected yet: an older program, open to anyone in Bluetooth range</span>']);
    if (f.shell !== undefined) rows.push(['Build', f.shell ? '<span class="warn">development: command line</span>' : 'release']);
  }
  $('factsCard').hidden = !rows.length;
  $('facts').innerHTML = rows.map(([a, b]) => `<dt>${a}</dt><dd>${b}</dd>`).join('');
  $('checks').innerHTML = f.conn === 'on' ? [...f.bad.map((t) => `<div class="err">${esc(t)}</div>`), ...f.warn.map((t) => `<div class="warn">${esc(t)}</div>`)].join('') : '';
}

function showPages() {
  for (const s of document.querySelectorAll('main > section')) s.hidden = s.dataset.page !== page;
  const v = f.view;
  showDrop('stock', 'sendStock');
  // JanusOS
  const jbm = f.program === 'jbm';
  $('janusFromJbm').hidden = !jbm;
  // Only a JBM that says it takes a program into RAM (DEVICE_INFO's flags)
  $('ramCard').hidden = !(jbm && f.ramLoad);
  $('resourceCard').hidden = !(f.conn === 'on' && f.program === 'janus' && f.resources);
  $('janusRunning').hidden = jbm;
  $('startText').textContent = v?.canBoot ? 'JanusOS is installed: start it.' : v?.checking ? 'JanusOS is installed: JBM checks it before it can be started.' : v?.installed ? `It failed its trials${v.why ? `: ${v.why}` : ''}.` : 'None is installed yet.';
  gate('start', 'start', 'startWhy');
  $('installTitle').textContent = v?.installed || v?.canBoot ? 'Update JanusOS' : 'Install JanusOS';
  $('janusSend').textContent = installName(files.janus?.kind).replace(/^Installing/, 'Install').replace(/^Updating/, 'Update');
  $('firstNote').hidden = f.takenOver !== false || f.strange;
  showDrop('janus', 'installJanus');
  showDrop('ram', 'ram');
  $('janusLead').textContent = f.program === 'janus' ? `${f.version ?? 'JanusOS'} runs.` : '';
  showDrop('update', 'janusUpdate');
  $('updateSend').textContent = files.update?.kind === 'code' ? 'Update JanusOS' : 'Update JanusOS and /sys';
  gate('janusRestart', 'janusRestart', 'restartWhy');
  gate('toJbm', 'toJbm');
  // JBM
  $('jbmHere').hidden = !jbm;
  $('jbmAway').hidden = jbm;
  $('jbmLead').textContent = jbm ? `${f.version ?? 'JBM'}${f.takenOver ? ', taken over' : f.takenOver === false && !f.strange ? ', the watch not taken over yet' : ''}.` : '';
  showDrop('self', 'selfUpdate');
  gate('reboot', 'reboot', 'menuWhy');
  gate('powerOff', 'powerOff');
  gate('toJbm2', 'toJbm');
  // The screen
  showScreen();
  // Backup and restore
  const bw = gate('backupWhole', 'backup', 'backupWhy');
  for (const b of document.querySelectorAll('button.part')) b.disabled = !!bw;
  gate('restore', 'restore', 'restoreWhy');
  // The log
  $('logFollow').textContent = following ? 'Stop following' : 'Follow the log';
  $('logFollow').className = following ? 'ghost' : '';
  $('logPause').disabled = !following;
  $('logPause').textContent = paused ? 'Go on' : 'Pause';
  $('logState').textContent = following ? `following, session ${session}${paused ? ', paused' : ''}` : 'not following';
  // Following goes alongside anything (log.js); the crash record is asked for as a task
  $('logFollow').disabled = f.conn !== 'on';
  $('crashRead').disabled = f.conn !== 'on' || !!f.task;
  // The command line
  $('shellRun').disabled = f.conn !== 'on' || !!f.task;
  // The power diary
  gate('usageRead', 'readUsage', 'usageWhy');
  $('usageRead').textContent = f.diary ? 'Read the diary again' : 'Read the diary';
  $('usageJson').hidden = $('usageCsv').hidden = !f.diary;
  if (!f.diary) $('usageState').textContent = 'Reading takes a while, and uses the radio: it shows in the hour it happens in.';
}

// The number to compare, in two halves as on the watch
function showNumber() {
  $('compare').hidden = !f.number;
  if (!f.number) return;
  $('number').firstElementChild.textContent = f.number.slice(0, 3);
  $('number').lastElementChild.textContent = f.number.slice(3);
}

function render() {
  // A page open when it stops being usable, as the watch restarts into another program
  if (!pageListed(page, f) || pageWhy(page, f)) page = 'overview';
  showHeader();
  showNav();
  showOverview();
  showPages();
  showTask();
  showNumber();
}

// ---- the watch picked

function showModels() {
  $('models').innerHTML = '';
  for (const w of WATCHES) {
    const b = document.createElement('button');
    b.innerHTML = `<b>${esc(w.name)}</b><span>${esc(w.ble[0]?.trimEnd() ?? 'any other watch')}</span>`;
    b.onclick = () => {
      location.hash = w.key;
      $('pick').hidden = true;
    };
    $('models').appendChild(b);
  }
}

function route() {
  const w = watchByKey(location.hash.slice(1));
  if (!w) {
    if (!watch) $('pick').hidden = false;
    return;
  }
  // The model stays the one connected with
  if (f.conn !== 'off' && watch && w !== watch) {
    location.hash = watch.key;
    return;
  }
  watch = w;
  localStorage.setItem('janus.watch', w.key);
  $('pick').hidden = true;
  showParts();
  render();
}

// ---- wiring

window.onhashchange = route;
$('connect').onclick = () => (beginning ? off() : connectPressed());
$('numberCancel').onclick = off;
$('model').onclick = () => { if (f.conn === 'off') $('pick').hidden = false; };
$('taskStop').onclick = () => stopper && sure('Stop it?', `"${f.task}" stops, and the watch goes back to its menu. Nothing of it is gone on with: it begins again from its start.`, 'Stop', stopTask);
$('taskDrop').onclick = () => {
  f.ended = null;
  render();
};
$('screenToMenu').onclick = () => ACTIONS.toMenu();
$('actsHead').onclick = () => {
  $('activity').hidden = !$('activity').hidden;
  $('actsArrow').textContent = $('activity').hidden ? '▴' : '▾';
};
$('sureNo').onclick = () => { $('sure').hidden = true; };
$('askCancel').onclick = () => { $('ask').hidden = true; };
$('askYes').onclick = () => {
  $('ask').hidden = true;
  asked = true;
  $('installBanner').hidden = false;
  log(5, 'backup first: the install of JanusOS waits');
  go('backup');
};
$('askNo').onclick = () => {
  $('ask').hidden = true;
  asked = true;
  installJanus();
};
$('goInstall').onclick = () => {
  if (actionWhy('installJanus', f, files.janus?.kind, files.janus ? packageWhy(watch, files.janus.model, f) : '')) {
    go('janus');
    return;
  }
  installJanus();
  go('janus');
};
$('dropInstall').onclick = () => { $('installBanner').hidden = true; };
for (const slot of ['stock', 'janus', 'ram', 'update', 'self']) {
  $(`${slot}File`).onchange = (e) => e.target.files[0] && pick(slot, e.target.files[0]);
  const box = document.querySelector(`[data-drop="${slot}"]`);
  box.ondragover = (e) => { e.preventDefault(); box.classList.add('over'); };
  box.ondragleave = () => box.classList.remove('over');
  box.ondrop = (e) => {
    e.preventDefault();
    box.classList.remove('over');
    if (e.dataTransfer.files[0]) pick(slot, e.dataTransfer.files[0]);
  };
}
const SENDS = { stock: 'sendStock', janus: 'installJanus', ram: 'ram', update: 'janusUpdate', self: 'selfUpdate' };
for (const [slot, a] of Object.entries(SENDS)) $(`${slot}Send`).onclick = () => ACTIONS[a]();
for (const id of ['start', 'restore', 'reboot', 'powerOff', 'janusRestart', 'toJbm', 'backupWhole']) $(id).onclick = () => ACTIONS[id]();
$('toJbm2').onclick = () => ACTIONS.toJbm();
$('logFollow').onclick = () => (following ? unfollow() : follow()).catch((e) => log(20, `the watch's log: ${e.message}`));
$('logPause').onclick = () => { paused = !paused; render(); showLog(); };
$('logFind').oninput = () => { const p = paused; paused = false; showLog(); paused = p; };
$('logSave').onclick = () => save([book.text()], `${watch.key}-log-${stamp()}.txt`);
$('crashRead').onclick = () => readCrash();
$('crashSave').onclick = () => {
  if (!crash) return;
  save([crashText(crash)], `${watch.key}-crash-s${crash.session}-${stamp()}.txt`);
  save([crash.raw], `${watch.key}-crash-s${crash.session}-${stamp()}.bin`);
};
$('usageRead').onclick = () => readDiary();
$('usageJson').onclick = () => save([JSON.stringify(f.diary)], `${watch.key}-usage-${stamp()}.json`);
// A file a table: their columns have nothing in common. One this version does not record has none
$('usageCsv').onclick = () => {
  const at = stamp();
  for (const t of TABLES.filter((x) => f.diary[x])) save([toCsv(f.diary, t)], `${watch.key}-usage-${t}-${at}.csv`);
};
$('shellForm').onsubmit = (e) => { e.preventDefault(); shellRun(); };
$('shellLine').onkeydown = (e) => {
  if (e.key !== 'ArrowUp' && e.key !== 'ArrowDown') return;
  historyAt = Math.max(0, Math.min(history.length, historyAt + (e.key === 'ArrowUp' ? -1 : 1)));
  $('shellLine').value = history[historyAt] ?? '';
  e.preventDefault();
};
// The link let go with the page: a reload leaves no link up for the next one to fail on
window.addEventListener('pagehide', () => {
  if (auto) stopAuto();
  expect = null;
  letGo = true;
  link?.disconnect();
  keys.ended();
});

// The walk (cdp/walk.mjs), replay.mjs and the page's test read the page through this
window.janusPage = { facts: () => ({ ...f, page, files: Object.fromEntries(Object.entries(files).map(([k, v]) => [k, { name: v.name, kind: v.kind, version: v.version }])) }), go, runLines };

showModels();
route();
render();
log(5, window.isSecureContext && navigator.bluetooth ? 'ready' :
  'no Web Bluetooth here: it needs Chrome or Edge, over https or http://localhost (or the origin in chrome://flags/#unsafely-treat-insecure-origin-as-secure)');
afterReload();
