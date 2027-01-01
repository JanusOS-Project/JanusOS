#!/usr/bin/env node
// SPDX-License-Identifier: GPL-3.0-only
/*
 * Copyright (c) 2026 Troy Mitchell <me@troy-y.org>
 *
 * The page's tasks, in a headless Chrome against the made-up watch of test/fakewatch.mjs, once without the
 * gate and once with it, the user allowing the page there (src/session.js): an
 * install, an update of JanusOS from JanusOS through JBM, JBM's own update
 * and a backup, each to its end; each stopped by the page's Stop, the watch back at its menu and
 * the page saying it stopped; each with its link lost midway, the page saying it failed with the
 * watch's word on it once connected again; each refused by the watch, off its charger or below
 * 50%, the page saying the watch's why; the error screen, restarted from the page; the RAM
 * card, shown only where JBM says it takes a program into RAM; and the power diary, read, shown on
 * a desk's and a phone's width, and cut short by a lost link. And what the gate alone has: the number,
 * the watch's refusals, the page loaded again, a watch of two addresses, one with both programs from before it and
 * JBM's slots elsewhere, one with a partition table there cannot be, and walk.mjs through it. Each case checks
 * what the watch was sent and what the page shows, and leaves screenshots of the page in OUT.
 *
 *   pagetest.mjs [OUT] [CASE...]
 *
 * Chrome is google-chrome-stable ($CHROME), on DevTools port $PORT (9341); the model picked is
 * $MODEL (hk10promax, hk10promaxplus or hk10ultra3, and the watch and the packages are its; unsupported for
 * the page's model it does not know). Exits 1 if a case failed.
 */
import { spawn } from 'node:child_process';
import { generateKeyPairSync, randomBytes } from 'node:crypto';
import { createReadStream, existsSync, mkdirSync, mkdtempSync, rmSync, statSync, writeFileSync } from 'node:fs';
import { createServer } from 'node:http';
import { tmpdir } from 'node:os';
import { extname, join } from 'node:path';

import { IMG, put32 } from '../src/protocol.js';
import { makePackage, sparse, writeZip } from '../src/package.js';
import { OLD_PLACES, TAKEN_OVER } from '../src/watches.js';

import { Watch } from '../test/fakewatch.mjs';
import { bridge } from './bridge.mjs';
import { openPage, sleep } from './cdp.mjs';

const ROOT = new URL('..', import.meta.url).pathname;
const OUT = process.argv[2] ?? join(tmpdir(), 'pagetest');
const ONLY = process.argv.slice(3);
const PORT = Number(process.env.PORT ?? 9341);
mkdirSync(OUT, { recursive: true });
const tmp = mkdtempSync(join(tmpdir(), 'pagetest-'));

const MODEL = process.env.MODEL ?? 'hk10promax';
// The watch there is, whatever is picked
const WATCH = MODEL === 'unsupported' ? 'hk10promax' : MODEL;

// ---- packages, signed with a key of their own: the page reads them, it checks no signature

const { privateKey } = generateKeyPairSync('rsa', { modulusLength: 2048 });
const keys = { root: randomBytes(32), sigHash: randomBytes(32), privateKey: privateKey.export({ type: 'pkcs1', format: 'pem' }) };

function program(len, name = 'JanusOS 0.9.1') {
  const d = new Uint8Array(len);
  for (let i = 0; i < len; i++) d[i] = (i * 31 + 7) & 0xff;
  put32(d, 0, 0x20010000);
  put32(d, 4, 0x10020001);
  d.set(new TextEncoder().encode(`${name}\0`), 4096);
  return d;
}

async function pkg(name, images) {
  const p = join(tmp, name);
  writeFileSync(p, writeZip(await makePackage(images, keys, undefined, {}, WATCH)));
  return p;
}

const sys = new Uint8Array(512 * 1024).fill(0xff);
for (let i = 0; i < 200 * 1024; i++) sys[i] = (i * 13) & 0xff;
const FILES = {
  janus: await pkg('janus.zip', [{ id: IMG.HCPU, data: program(320 * 1024) }, { id: IMG.SYS_SPARSE, data: sparse(sys) }]),
  code: await pkg('janus-code.zip', [{ id: IMG.HCPU, data: program(320 * 1024) }]),
  self: await pkg('jbm.zip', [{ id: IMG.JBM, data: program(320 * 1024, 'Janus Boot Manager 0.9.2') }]),
};

// ---- the page, served

const TYPES = { '.html': 'text/html', '.js': 'text/javascript', '.mjs': 'text/javascript', '.css': 'text/css' };
const server = createServer((q, r) => {
  const path = join(ROOT, decodeURIComponent(new URL(q.url, 'http://x').pathname));
  if (!path.startsWith(ROOT) || !existsSync(path) || statSync(path).isDirectory()) {
    r.writeHead(404).end();
    return;
  }
  r.writeHead(200, { 'content-type': TYPES[extname(path)] ?? 'application/octet-stream' });
  createReadStream(path).pipe(r);
});
await new Promise((r) => server.listen(0, '127.0.0.1', r));
const ORIGIN = `http://127.0.0.1:${server.address().port}`;
const URL_ = `${ORIGIN}/index.html#${MODEL}`;

const prof = join(tmp, 'prof');
const chrome = spawn(process.env.CHROME ?? 'google-chrome-stable', ['--headless=new', `--user-data-dir=${prof}`,
  `--remote-debugging-port=${PORT}`, '--no-first-run', '--window-size=1400,1000', 'about:blank'], { stdio: 'ignore' });
for (let i = 0; i < 50; i++) {
  if (await fetch(`http://127.0.0.1:${PORT}/json/version`).then(() => true, () => false)) break;
  await sleep(200);
}
const p = await openPage(PORT);
await p.send('Page.enable');
await p.send('Runtime.enable');
// The page's own errors and console, shown with a failed case
const consoleLog = [];
p.on((m, a) => {
  if (m === 'Runtime.exceptionThrown') consoleLog.push(`exception: ${a.exceptionDetails.exception?.description ?? a.exceptionDetails.text}`);
  else if (m === 'Runtime.consoleAPICalled' && a.type !== 'debug') consoleLog.push(`${a.type}: ${a.args.map((x) => x.value ?? x.description).join(' ')}`);
});
await p.send('Browser.setDownloadBehavior', { behavior: 'allow', downloadPath: join(tmp, 'dl') }).catch(() => {});

// ---- steps

const js = (expr) => p.evaluate(expr);
const click = (id) => js(`document.getElementById(${JSON.stringify(id)}).click()`);
const text = (id) => js(`document.getElementById(${JSON.stringify(id)}).textContent`);
// cond an expression of the page's, or a function, of the watch
async function until(cond, ms, what) {
  const end = Date.now() + ms;
  for (;;) {
    const v = await (typeof cond === 'function' ? cond() : js(cond).catch(() => null));
    if (v) return v;
    if (Date.now() > end) throw new Error(`${what} did not come in ${ms} ms`);
    await sleep(50);
  }
}
const watchLog = () => w.log.join('\n');
const links = () => w.log.filter((l) => l === 'connected').length;
const pct = () => js("parseFloat(document.getElementById('taskBar').style.width) || 0");
// The window's size, to have a page that scrolls in one picture; none gives it back
const size = (width, height) => (width ? p.send('Emulation.setDeviceMetricsOverride', { width, height, deviceScaleFactor: 1, mobile: false }) :
  p.send('Emulation.clearDeviceMetricsOverride'));
async function shot(name) {
  const r = await p.send('Page.captureScreenshot', { format: 'png' });
  writeFileSync(join(OUT, `${name}.png`), Buffer.from(r.data, 'base64'));
}
async function file(id, path) {
  const { root } = await p.send('DOM.getDocument');
  const { nodeId } = await p.send('DOM.querySelector', { nodeId: root.nodeId, selector: `#${id}` });
  await p.send('DOM.setFileInputFiles', { nodeId, files: [path] });
}
const go = (page) => js(`document.querySelector('nav a[data-page="${page}"]').click()`);

// The page's own file picker is not there: nobody answers it
await p.send('Page.addScriptToEvaluateOnNewDocument',
  { source: 'delete window.showSaveFilePicker; window.showSaveFilePicker = undefined;' });

// The watch there is, whether it has the gate, and the page's Bluetooth
let w = null, gate = false;
const air = await bridge(p, () => w);

async function load() {
  air.reload();
  consoleLog.length = 0;
  await p.send('Page.navigate', { url: 'about:blank' });
  await sleep(200);
  await p.send('Page.navigate', { url: URL_ });
  await until(`location.href === ${JSON.stringify(URL_)} && document.readyState === 'complete' && !!window.janusPage`, 5000, 'the page');
}

const UP = "/JBM|Install|Start|JanusOS runs/.test(document.getElementById('nextTitle').textContent) && !document.getElementById('nextTitle').textContent.includes('starting')";

// Connected, the page done with its own asking
async function up() {
  await until(async () => links() > 0 && await js(UP), 8000, 'the program');
  await until("document.getElementById('task').hidden", 8000, 'the page done asking the watch');
}

// A fresh watch, and a browser that knows nothing
async function fresh(opts) {
  w = new Watch({ model: WATCH, session: gate ? { userMs: 300 } : null, ...opts });
  // Not under the page before, which writes down what it knows as it goes
  await p.send('Page.navigate', { url: 'about:blank' });
  await sleep(200);
  await p.send('Storage.clearDataForOrigin', { origin: ORIGIN, storageTypes: 'all' });
}

// A fresh page with it, Connect pressed
async function press(opts) {
  await fresh(opts);
  await load();
  await click('connect');
}

async function open(opts) {
  await press(opts);
  await up();
}

// Stop pressed, and its question answered; the question shot the first time
let stopShot = false;
async function stop() {
  await click('taskStop');
  await until("!document.getElementById('sure').hidden", 2000, 'the question');
  if (!stopShot) {
    stopShot = true;
    await shot('stop-ask');
  }
  await click('sureYes');
}

const STOPPED = "!document.getElementById('task').hidden && document.getElementById('task').classList.contains('stopped')";
const FAILED = "!document.getElementById('task').hidden && document.getElementById('task').classList.contains('failed')";
const IDLE = "document.getElementById('task').hidden";
const atMenu = () => w.v.screen === 11;
const bar = (n) => `parseFloat(document.getElementById('taskBar').style.width) >= ${n}`;
// The watch on screen, and the page's bar at n percent
const at = (screen, n) => async () => w.v.screen === screen && js(bar(n));
function check(ok, what) {
  if (!ok) throw new Error(what);
}

// The install picked and pressed, the page's questions answered: Install anyway, through a JBM without the gate on a
// watch taken over, and No to a backup
async function startInstall(kind) {
  await go('janus');
  await file('janusFile', FILES[kind]);
  await until("!document.getElementById('janusSend').disabled", 3000, 'the install button');
  await click('janusSend');
  await sleep(200);
  if (!await js("document.getElementById('sure').hidden")) {
    check(!gate, 'asked about a JBM that has the gate');
    await shot(`${caseName}-sure`);
    await click('sureYes');
    await sleep(200);
  }
  if (await js("!document.getElementById('ask').hidden")) {
    await shot(`${caseName}-ask`);
    await click('askNo');
  }
}

async function startSelf() {
  await go('jbm');
  await file('selfFile', FILES.self);
  await until("!document.getElementById('selfSend').disabled", 3000, 'the update button');
  await click('selfSend');
}

async function startBackup() {
  await go('backup');
  await click('backupWhole');
}

// Stopped from the page: the watch back at its menu, told so (answer 11) on screen, a regular
// expression, the page saying so
async function stopped(screen) {
  await stop();
  // At once: the watch is not left to find that nothing more comes
  await until(atMenu, 1000, "the watch at its menu");
  await until(STOPPED, 10000, 'the amber bar');
  const log = watchLog();
  check(new RegExp(`answer 11 on ${screen}`).test(log), 'the watch not sent back to its menu');
  check(!/nothing more came/.test(log), 'the watch waited for nothing more to come');
  // The abort, if one went, only after the menu
  const abort = log.split('\n').indexOf('abort');
  check(abort < 0 || abort > log.split('\n').findIndex((l) => /^answer 11 on/.test(l)), 'the abort before the menu');
  check(/: stopped$/.test(await text('taskName')), `the bar says "${await text('taskName')}"`);
  check(await js("!document.getElementById('taskGo')"), 'a Continue button');
  check(!/failed/.test(await text('nextTitle')), `the overview says "${await text('nextTitle')}"`);
}

// The link lost midway: failed, and once connected again, the watch's why
async function lost(why) {
  w.lose(2500);
  await until(FAILED, 5000, 'the red bar');
  await shot(`${caseName}-lost`);
  check(atMenu(), 'the watch did not end it');
  await until(async () => links() === 2 && await text('taskNums') === why,
    30000, "the watch's why, connected again");
  check(/: failed$/.test(await text('nextTitle')), `the overview says "${await text('nextTitle')}"`);
  await shot(`${caseName}-why`);
}

// Refused by the watch as it began: failed, the watch's why said, the watch at its menu (screen)
async function refused(why, screen = 11) {
  await until(FAILED, 10000, 'the red bar');
  check((await text('taskNums')) === why, `the bar says "${await text('taskNums')}"`);
  check(w.v.screen === screen, `the watch is not on screen ${screen}`);
  check((await text('nextTitle')).endsWith(': failed'), `the overview says "${await text('nextTitle')}"`);
  check((await text('nextText')).startsWith(why), `the overview says "${await text('nextText')}"`);
  await shot(`${caseName}-refused`);
}

// The power diary asked for, on its page
async function startUsage() {
  await go('usage');
  await until("!document.getElementById('usageRead').disabled", 3000, 'the read button');
  await click('usageRead');
}

const janusUp = "document.getElementById('nextTitle').textContent === 'JanusOS runs'";
let caseName = '';

const CASES = {
  async screen_flow() {
    await open({ battery: 80 });
    await go('screen');
    for (const [screen, title, value, busy] of [
      [0, 'Janus Boot Manager', '', true], [3, 'Backing up', '64%', false],
      [22, 'Erasing', '128 of 200 blocks', false], [9, 'Checking JanusOS', '', true],
      [15, 'Restore vendor firmware?', '', false],
    ]) {
      w.show(screen, { percent: 64, done: 128, total: 200 });
      await until(`document.getElementById('screenTitle').textContent === '${title}' &&
        document.getElementById('screenBusy').hidden === ${!busy}`, 3000, title);
      check(await text('screenValue') === value, title + ' count');
      check(await js(`document.getElementById('screenProgress').hidden === ${!value}`), title + ' bar');
      check(await js(`document.getElementById('watchScreen').scrollHeight <=
        document.getElementById('watchScreen').clientHeight`), title + ' fits');
      await shot('flow-' + screen);
    }
  },

  async screen_menu() {
    for (const count of [2, 3, 4]) {
      await open({ takenOver: count === 2, installed: count === 4, battery: 77 });
      await go('screen');
      w.show(11, { why: 'JanusOS is not installed yet.' });
      await until("document.getElementById('screenBody').textContent.includes('not installed')", 3000, 'the menu');
      const rows = await js(`[...document.querySelectorAll('#screenButtons button')].map(b => {
        const {x, y, width, height} = b.getBoundingClientRect();
        return {x, y, width, height, text: b.textContent};
      })`);
      const [restart, off] = rows.slice(-2);
      check(rows.length === count && restart.text === 'Restart' && off.text === 'Power off', 'power actions');
      check(restart.y === off.y && restart.x < off.x && Math.abs(restart.width - off.width) < 1, 'paired power row');
      check(rows.slice(0, -2).every(b => b.width > 2 * off.width && b.y < off.y), 'full rows above power');
      check(await js("document.getElementById('screenBattery').dataset.power === 'charging'"), 'charging');
      await shot(`menu-${count}`);
      w.setBattery(77, false);
      await until("document.getElementById('screenBattery').dataset.power === 'battery'", 3000, 'unplugged');
      check(await text('screenBattery') === '77%', 'charge level');
    }
  },

  async install_done() {
    await open({ takenOver: false });
    await shot('menu-first');
    await startInstall('janus');
    // The watch's own count: its blocks erased, then its percent
    await until("/^erasing, \\d+ of 10 blocks$/.test(document.getElementById('taskNums').textContent)", 10000, 'the blocks erased');
    await shot('install-erasing');
    // The bar is the percent of the last view the watch sent, not the page's own bytes sent
    await until("janusPage.facts().view?.screen === 7 && janusPage.facts().view.percent >= 20", 30000, '20%');
    const [page, watch] = await js("[parseFloat(document.getElementById('taskBar').style.width), janusPage.facts().view.percent]");
    check(page === watch, `the bar at ${page}%, the watch at ${watch}%`);
    await shot('install-running');
    await until(janusUp, 60000, 'JanusOS');
    check(watchLog().includes('JanusOS in'), 'JanusOS did not come in');
    await until(IDLE, 10000, 'the bar gone');
    await shot('install-done');
  },

  async install_stop() {
    await open({ takenOver: true });
    await startInstall('janus');
    await until(at(7, 30), 30000, '30%');
    // Coming in, or making room for /sys after it, as the page has seen it last
    await stopped('(7|22)');
    check(/stopping the package/.test(watchLog()), 'the package not stopped on the watch');
    await shot('install-stopped');
    // Sent again from its start: the watch goes on with the same slot
    await startInstall('janus');
    await until(janusUp, 60000, 'JanusOS');
    check(/going on with slot A/.test(watchLog()), 'not the same slot');
  },

  // Stopped while the watch makes room: the image refused at its end, back at the menu
  async install_stop_erasing() {
    await open({ takenOver: true });
    await startInstall('janus');
    await until("/^erasing, [1-9] of 10 blocks$/.test(document.getElementById('taskNums').textContent)", 10000, 'the blocks erased');
    await stopped(22);
  },

  async install_lost() {
    await open({ takenOver: true });
    await startInstall('janus');
    await until(at(7, 40), 30000, '40%');
    await lost('The web page went: JanusOS did not all come in.');
    check(!/link lost[\s\S]*answer 7/.test(watchLog()), 'the install asked for again by itself');
  },

  async install_power() {
    await open({ takenOver: true, battery: 30, charging: false });
    await startInstall('janus');
    await refused('Put the watch on its charger first.');
  },

  async install_error() {
    await open({ takenOver: false, failTakeover: true });
    await startInstall('janus');
    // Its error screen stays, until restarted
    await refused('Taking the watch over failed (-5)', 14);
    await go('screen');
    await until("document.getElementById('screenTitle').textContent === 'Something went wrong' && [...document.querySelectorAll('#screenButtons button')].map((b) => b.textContent).join() === 'Restart'", 5000, 'the error screen');
    await shot('error-screen');
    await go('overview');
    check((await js("document.querySelector('#nextActs button').textContent")) === 'Restart', 'no Restart on the overview');
    await js("document.querySelector('#nextActs button').click()");
    await until(async () => links() === 2 && await text('nextTitle') === 'Install JanusOS', 20000, 'JBM again');
    check(/answer 9 on 14/.test(watchLog()), 'not restarted from the error screen');
  },

  // The card that loads a program into RAM, only where JBM says it takes one
  async ram_card() {
    await open({ takenOver: true, installed: true, ramLoad: true });
    await go('janus');
    check(await js("!document.getElementById('ramCard').hidden"), 'no RAM card from a JBM that takes one');
    await shot('ram-card-on');
    await open({ takenOver: true, installed: true, ramLoad: false });
    await go('janus');
    check(await js("document.getElementById('ramCard').hidden"), 'a RAM card from a JBM that takes none');
    await shot('ram-card-off');
  },

  async update_janus() {
    await open({ program: 'janus', takenOver: true, installed: true });
    await go('janus');
    await file('updateFile', FILES.code);
    await until("!document.getElementById('updateSend').disabled", 3000, 'the update button');
    check((await text('updateSend')) === 'Update JanusOS', `the button says "${await text('updateSend')}"`);
    await shot('update-janus-page');
    await click('updateSend');
    // One without the gate is to be updated first: the update stops at its menu, and the user goes on all the same
    if (!gate) {
      await refused('JBM is to be updated first');
      check((await js("document.querySelector('#nextActs button').textContent")) === 'Update JBM', 'not the update of JBM first');
      await startInstall('code');
    }
    await until(() => w.log.includes('JanusOS in'), 60000, 'JanusOS through JBM');
    await until(janusUp, 30000, 'JanusOS again');
    check(/reboot 1[\s\S]*answer 7 on 11/.test(watchLog()), 'not installed through JBM');
  },

  async self_done() {
    await open({ takenOver: true, installed: true });
    await startSelf();
    await until(() => w.log.includes('JBM in') && links() === 2, 60000, 'the new JBM');
    await until(IDLE, 10000, 'the bar gone');
    check(await js("/0\\.9\\.2/.test(document.getElementById('activity').textContent)"), 'the new version not seen');
  },

  async self_stop() {
    await open({ takenOver: true, installed: true });
    await startSelf();
    await until(at(21, 30), 30000, '30%');
    await stopped('(21|22)');
    check(!watchLog().includes('JBM in'), 'JBM went in all the same');
  },

  async self_lost() {
    await open({ takenOver: true, installed: true });
    await startSelf();
    await until(at(21, 30), 30000, '30%');
    await lost('The web page went: JBM did not all come in.');
  },

  async self_power() {
    await open({ takenOver: true, installed: true, battery: 40 });
    await startSelf();
    await refused('The battery is at 40%: let it charge to 50% first.');
    check(watchLog().includes('the new JBM refused: power'), 'not refused by the watch');
  },

  async backup_done() {
    await open({ takenOver: false });
    await startBackup();
    await until(bar(30), 60000, '30%');
    await shot('backup-running');
    await until(`${IDLE} && /saved/.test(document.getElementById('activity').textContent)`, 120000, 'the backup to its end');
    check(/backup end 0/.test(watchLog()), 'not ended whole on the watch');
  },

  async backup_stop() {
    await open({ takenOver: false });
    await startBackup();
    await until(bar(30), 60000, '30%');
    await stopped(3);
    await shot('backup-stopped');
    // Asked again: from the first page
    const before = watchLog().split('\n').length;
    await startBackup();
    await until(`${IDLE} && /saved/.test(document.getElementById('activity').textContent)`, 120000, 'the backup to its end');
    const first = watchLog().split('\n').slice(before).find((l) => l.startsWith('backup read from'));
    check(first === 'backup read from 0', `asked again, it read first: ${first}`);
  },

  async backup_lost() {
    await open({ takenOver: false });
    await startBackup();
    await until(bar(30), 60000, '30%');
    await lost('The backup failed: the web page went.');
  },

  // A partition, from the watch's own table: the watch counts its percent over it alone
  async backup_part() {
    await open({ takenOver: false });
    await go('backup');
    const names = await js("[...document.querySelectorAll('#parts tr td:first-child')].map((t) => t.textContent)");
    check(names.includes('slot B (solution_code_Y)') && names.includes('bootloader') && names.includes('sys'),
      `the partitions are ${names.join(', ')}`);
    check(await js("document.getElementById('partsNone').hidden"), 'the partitions said to be none');
    await shot('backup-parts');
    await js("[...document.querySelectorAll('#parts tr')].find((r) => r.firstChild.textContent === 'sys').querySelector('button').click()");
    await until(at(3, 30), 60000, '30%');
    // Its rate, from 2 s on, in bytes: not 0 KB/s, the pages taken for bytes
    await until("/ · [1-9]\\d* KB\\/s$/.test(document.getElementById('taskNums').textContent)", 60000, 'a rate');
    await until(`${IDLE} && /saved/.test(document.getElementById('activity').textContent)`, 120000, 'the backup to its end');
    check(/backup range 384 \+1024/.test(watchLog()), 'the watch not told the range');
  },

  // Taken over: no partitions, the whole chip only
  async backup_taken() {
    await open({ takenOver: true });
    await go('backup');
    check(await js("document.querySelectorAll('#parts tr').length === 0"), 'partitions offered');
    check(/taken over/.test(await text('partsNone')), `the page says "${await text('partsNone')}"`);
    await shot('backup-taken');
  },

  // A battery that does not read: said so, in English
  async battery_unknown() {
    await open({ takenOver: false, battery: null });
    check((await text('battery')) === 'Battery unknown', `the top bar says "${await text('battery')}"`);
    check(/Battery unknown/.test(await text('facts')), 'not in the overview');
    await shot('battery-unknown');
  },

  // Listed only where JanusOS keeps one
  async usage_none() {
    await open({ program: 'janus', takenOver: true, installed: true, shell: true });
    check(await js(`!document.querySelector('nav a[data-page="usage"]')`), 'a power diary from a build without one');
    await open({ takenOver: true, installed: true, usage: {} });
    check(await js(`!document.querySelector('nav a[data-page="usage"]')`), 'a power diary from JBM');
  },

  async usage_report() {
    await open({ program: 'janus', takenOver: true, installed: true, usage: { days: 2 } });
    await startUsage();
    await until(`${IDLE} && document.querySelector('#usageReport .plot')`, 60000, 'the report');
    check((await js("[...document.querySelectorAll('#usageReport h2')].map((h) => h.textContent).join()")) ===
      'Days,Monday 21 December 2026,CPU by app,Screen by app,What woke the CPU in the dark,Raises of the wrist,Deep sleep in the dark,Versions,How long each was at work,In detail', 'the cards');
    // The day of the restart into another version, with an hour of little deep sleep
    await js("[...document.querySelectorAll('#usageReport button')].find((b) => b.textContent === 'Sunday 20 December').click()");
    check((await text('usageReport')).includes('Sunday 20 December 2026'), 'the day picked');
    try {
      for (const [name, width, height] of [['desk', 1280, 5400], ['phone', 390, 7600]]) {
        await size(width, height);
        await sleep(200);
        await shot(`usage-${name}`);
        check(await js("document.querySelector('main').scrollWidth <= document.querySelector('main').clientWidth"), `wider than a ${name}`);
        // Every column stands on the axis and ends below the top; one hour is low, and marked
        const bars = await js(`(() => { const box = document.querySelector('.plot .cols').getBoundingClientRect();
          return [...document.querySelectorAll('.plot .col i')].map((i) => { const r = i.getBoundingClientRect();
            return { h: r.height / box.height, off: Math.abs(r.bottom - box.bottom), color: getComputedStyle(i).backgroundColor }; }); })()`);
        check(bars.length === 24 && bars.every((b) => b.h <= 1.001 && b.off < 1) && bars.some((b) => b.h > 0.4), `the columns on a ${name}`);
        check(new Set(bars.map((b) => b.color)).size === 2, 'the low hour looks like the others');
        check(await js("[...document.querySelectorAll('.plot .mark')].length === 1 && document.querySelector('.plot .col.low .mark').getBoundingClientRect().height > 0"), 'the low hour has no mark');
      }
    } finally {
      await size();
    }
  },

  // The link lost while it is read: failed, and what had come is on the page
  async usage_lost() {
    await open({ program: 'janus', takenOver: true, installed: true, usage: { days: 6 }, delayMs: 20 });
    await startUsage();
    await until(bar(40), 60000, '40%');
    w.lose(60000);
    await until(`${FAILED} && document.querySelector('#usageReport .plot')`, 5000, 'the report of what had come');
    check(await js(`!document.querySelector('section[data-page="usage"]').hidden`), 'the page turned away from it');
    check(/stopped before its end/.test(await text('usageReport')), 'not said to be short');
    await shot('usage-lost');
  },

  async backup_power() {
    await open({ takenOver: false, charging: false });
    await startBackup();
    await refused('Put the watch on its charger first.');
  },
};

// ---- what only a watch with the gate has

const asking = (more) => ({ takenOver: true, installed: true, session: { user: () => 'by hand', ...more } });
const NUMBER = "!document.getElementById('compare').hidden";
const HINT = "document.getElementById('nextTitle').textContent === 'Connect again'";

// Connected to by the user, up to the number, which is the watch's
async function numberShown(opts) {
  await press(opts);
  await until(NUMBER, 5000, 'the number');
  check((await text('number')).replace(/\s/g, '') === w.trust.numbers.at(-1), `the page shows ${await text('number')}, the watch ${w.trust.numbers.at(-1)}`);
}

// Ended without a connection: what the page says of it
async function ended(says) {
  await until(HINT, 5000, 'the page to say why');
  check(says.test(await text('nextText')), `the page says "${await text('nextText')}"`);
  check(!await js(NUMBER), 'the number still there');
  await shot(caseName);
}

const GATE = {
  async number() {
    await numberShown(asking());
    check(await text('connect') === 'Cancel', 'no Cancel at the top');
    await shot('number');
    try {
      await size(390, 700);
      await sleep(200);
      await shot('number-phone');
      check(await js("document.querySelector('#compare .box').scrollWidth <= innerWidth"), 'wider than a phone');
    } finally {
      await size();
    }
    w.link.session.answered('allows');
    await up();
    check(!await js(NUMBER), 'the number still there');
    check(/encrypted/.test(await text('facts')), 'not said to be encrypted');
    await shot('number-allowed');
  },

  async number_refused() {
    await numberShown(asking());
    w.link.session.answered('refuses');
    await ended(/^Not allowed on the watch\./);
  },

  async number_nobody() {
    await numberShown(asking());
    w.link.session.answered('nothing');
    await ended(/^Nobody answered on the watch\./);
  },

  async number_cancel() {
    await numberShown(asking());
    await click('numberCancel');
    await until("document.getElementById('connect').textContent === 'Connect'", 3000, 'the page to let go');
    check(!await js(NUMBER), 'the number still there');
    await sleep(3000);
    check(links() === 1 && w.trust.numbers.length === 1, 'connected again by itself');
  },

  // For a moment, waited for; for minutes, said
  async busy() {
    const soon = press(asking({ user: 'allows', userMs: 300 }));
    w.trust.askFrom = Date.now() + 4000;
    await soon;
    await until("document.getElementById('nextTitle').textContent === 'The watch is busy'", 5000, 'the page to say so');
    await shot('busy-waited');
    await up();
    const long = press(asking());
    w.trust.askFrom = Date.now() + 600000;
    await long;
    await ended(/^The watch is busy\. Press Connect again in \d+ s\.$/);
  },

  // The browser's own place for the key: known after a reload, and not without it
  async page_again() {
    await open(asking({ user: 'allows', userMs: 300 }));
    await load();
    await until(async () => links() === 2 && await js(UP), 10000, 'connected again by itself');
    check(w.trust.numbers.length === 1, 'another number');
    w.trust.key = null;
    await load();
    await ended(/^The watch does not know this page any more\./);
    check(w.trust.numbers.length === 1, 'asked by itself');
  },

  // Taken over by a JBM from before 0.0.1, both programs from before the gate: JBM first, then JanusOS through it
  async old_places() {
    await open({ program: 'janus', takenOver: true, installed: true, places: OLD_PLACES, before: ['jbm', 'janus'], janusVersion: '0.0.1-1a2b3c4' });
    await go('janus');
    await file('updateFile', FILES.code);
    await until("!document.getElementById('updateSend').disabled", 3000, 'the update button');
    await click('updateSend');
    await refused('JBM is to be updated first');
    await startSelf();
    await until(() => w.log.includes('JBM in'), 60000, 'the new JBM in');
    await until("document.getElementById('nextTitle').textContent === 'Start JanusOS'", 30000, 'the new JBM');
    check(await js("/yes: the watch starts JBM/.test(document.getElementById('facts').innerHTML)"), 'not taken over');
    await shot('old-places-new-jbm');
    await startInstall('code');
    await until(() => w.log.includes('JanusOS in'), 60000, 'JanusOS through it');
    await until(janusUp, 30000, 'JanusOS again');
    check(w.trust.numbers.length === 1 && !w.before.length, 'not one number, or an old program left');
  },

  // A slot at each of the places, which no JBM writes: a backup, and nothing else
  async strange_table() {
    await press({ takenOver: true, installed: true, places: [TAKEN_OVER[0], OLD_PLACES[1]] });
    await until("document.getElementById('nextTitle').textContent === 'A partition table nobody knows'", 8000, 'what is wrong with it');
    await until(IDLE, 8000, 'the page done asking the watch');
    await shot('strange-table');
    for (const [page, slot, send] of [['janus', 'janus', 'janus'], ['jbm', 'self', 'self']]) {
      await go(page);
      await file(`${slot}File`, FILES[send]);
      await sleep(500);
      check(await js(`document.getElementById('${slot}Send').disabled`) && /nothing is written to it$/.test(await text(`${slot}Why`)), `${slot} can be sent`);
      await shot(`strange-table-${page}`);
    }
    await go('backup');
    check(!await js("document.getElementById('backupWhole').disabled"), 'no backup');
    check(!w.begun.length, 'something begun');
  },

  async two_addresses() {
    await open({ ...asking({ user: 'allows', userMs: 300 }), program: 'janus', moves: true });
    await go('janus');
    await file('updateFile', FILES.code);
    await until("!document.getElementById('updateSend').disabled", 3000, 'the update button');
    await click('updateSend');
    await ended(/pick "Janus Boot Manager"\.$/);
    // The chooser closed without it: which one to pick is still said
    w.reachable = false;
    await click('connect');
    await until(() => w.log.filter((l) => l === 'chooser').length === 2, 3000, 'the chooser');
    await ended(/pick "Janus Boot Manager"\.$/);
    w.reachable = true;
    await click('connect');
    await until(() => w.log.includes('JanusOS in'), 60000, 'JanusOS through JBM');
    await until(janusUp, 30000, 'JanusOS again');
    check(w.trust.numbers.length === 1, 'another number');
    check(w.log.filter((l) => l === 'chooser').length === 3, 'picked more than once');
  },

  // walk.mjs with this Chrome: through an update by itself, the number held against the one the watch's
  // console has, and the other address picked; and ended by another number, which nobody is to allow
  async walk() {
    for (const same of [true, false]) {
      const numbers = join(tmp, 'numbers');
      const console_ = (n) => {
        writeFileSync(numbers, `123456\n${same ? n : String((Number(n) + 1) % 1000000).padStart(6, '0')}\n`);
        return same ? 'allows' : 'by hand';
      };
      await fresh({ ...asking({ user: console_, userMs: 1500 }), program: 'janus', moves: true });
      air.reload();
      const walk = spawn(process.execPath, [join(ROOT, 'cdp/walk.mjs'), 'page:janus', `file:updateFile=${FILES.code}`, 'click:updateSend',
        'newlog:JanusOS starts on trial@30000', 'reconnect:30000', 'facts'],
      { env: { ...process.env, WATCH: 'none', PORT, PAGE: URL_, NUMBERS: numbers, DOWNLOADS: join(tmp, 'dl') }, stdio: ['ignore', 'pipe', 'inherit'] });
      let said = '';
      walk.stdout.on('data', (d) => { said += d; });
      const code = await new Promise((r) => walk.once('exit', r));
      writeFileSync(join(OUT, `walk-${same ? 'same' : 'other'}.log`), said);
      check(said.includes(`walk: number ${w.trust.numbers[0]}\n`) && w.trust.numbers.length === 1, 'the number not said, or asked for again');
      if (same) check(code === 0 && w.log.includes('JanusOS in') && /facts: .*encrypted/s.test(said), `the walk ended with ${code}`);
      else check(code === 1 && said.includes('FAIL the watch shows') && !w.trust.key && links() === 1, `the walk went on, ${code}`);
    }
  },
};

let failed = 0;
const runs = [...Object.entries(CASES).flatMap(([name, fn]) => [[name, fn, false], [name, fn, true]]),
  ...Object.entries(GATE).map(([name, fn]) => [name, fn, true])];
for (const [name, fn, gated] of runs) {
  if (ONLY.length && !ONLY.includes(name)) continue;
  gate = gated;
  caseName = name;
  try {
    await fn();
    check(!w.log.some((l) => /without trust/.test(l)), 'something sent without trust');
    console.log(`ok   ${name}${gated ? ', with the gate' : ''}`);
  } catch (e) {
    failed++;
    console.log(`FAIL ${name}${gated ? ', with the gate' : ''}: ${e.message}`);
    await shot(`${name}-failed`).catch(() => {});
    console.log(watchLog().split('\n').slice(-15).map((l) => `     watch| ${l}`).join('\n'));
    console.log(`     title| ${await text('nextTitle').catch(() => '')}`);
    console.log(consoleLog.slice(-10).map((l) => `   console| ${l}`).join('\n'));
    console.log((await js("document.getElementById('activity').textContent").catch(() => '')).split('\n').slice(-15).map((l) => `     page| ${l}`).join('\n'));
  }
}
p.close();
// Chrome writes its profile until it has gone: the directory removed only then
const gone = chrome.exitCode === null && chrome.signalCode === null ? new Promise((r) => chrome.once('exit', r)) : null;
chrome.kill();
await gone;
server.close();
rmSync(tmp, { recursive: true, force: true, maxRetries: 5 });
process.exit(failed ? 1 : 0);
