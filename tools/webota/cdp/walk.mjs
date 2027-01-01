#!/usr/bin/env node
// SPDX-License-Identifier: GPL-3.0-only
/*
 * Copyright (c) 2026 Troy Mitchell <me@troy-y.org>
 *
 * Drive this page in a real Chrome against the watch, over the DevTools protocol: pick the
 * JBM in the Bluetooth chooser, connect, then take the steps given, printing each screen
 * the page shows and the page's log as they change. Chrome runs headless with
 * --remote-debugging-port (chrome.sh), on a machine with a Bluetooth adapter in reach of the
 * watch, the page served on localhost (README.md).
 *
 *   walk.mjs STEP...
 *
 *   press:LABEL         the screen's button LABEL; its buttons must go off, then the next screen
 *   expect:REGEX        wait for a screen whose title matches
 *   wait:MS             watch the page for MS
 *   part:NAME           back up the original layout's partition NAME, to its end
 *   chip                back up the whole chip, every page, to its end, two hours at most
 *   partstop:NAME@MS    the same, stopped with the Stop button after MS
 *   droppart:NAME@MS    the same, the link dropped by BlueZ after MS: it fails, the page
 *                       connects again by itself, and the button is pressed again, the backup
 *                       begun again from its first page
 *   abort               the Stop button of the task under way, and Yes to its question
 *   page:KEY            the page KEY of the side bar, such as janus (src/rules.js PAGES)
 *   sure                Yes to the question the page asks, such as Restore's
 *   click:ID            any button of the page, by its id, such as janusSend
 *   file:ID=PATH        the file input ID given the file PATH, of the machine Chrome runs on
 *   log:REGEX           wait for the page to have logged a line that matches, since it opened
 *   newlog:REGEX@MS     wait MS for a line that matches, logged after this step began
 *   shell:LINE=REGEX    the shell's LINE run (a development build's), its output to match
 *   watchlog:REGEX      wait for the watch's log, as the page follows it, to have a matching line
 *   reconnect[:MS]      wait for the page to connect again after a restart (120 s by default),
 *                       using the chooser if it gave up
 *   followlog:MS        open the log page, follow the watch's log for MS printing its lines, and
 *                       click Save
 *   facts               print what the page says of the watch, its model button, its facts and
 *                       the partitions the backup page offers, or why none
 *
 * A watch with the gate (src/session.js) shows a number at the first connect, and has to be told there
 * to allow the page, within half a minute: by hand, or by whatever drives its screen. The walk says
 * the page's, "walk: number NNNNNN", and holds it against the last line of the file $NUMBERS, if that is
 * set: six digits, which a logger of the watch's console writes. Another number is cancelled on the page.
 * A number not allowed ends the walk's connects: it is not asked for again.
 *
 * $PICK is what the chooser picks by its name, a regular expression (Janus; for the watch's own
 * firmware its own name, as '^HK10 PRO MAX ' or '^HK10 ULTRA3', the first with its space at the end, as
 * another may be in reach), $PICK_ID its address too, as Chrome gives it, or several, by commas, as
 * those of a watch whose JBM and JanusOS are at two: the walk then picks again, by the name the page
 * asks for, wherever a step has the watch restart into the other. $PORT is Chrome's (9333), $PAGE the
 * page's address, the watch's model in it (http://127.0.0.1:8777/#hk10promax), $WATCH the watch's
 * Bluetooth address, for droppart, $DOWNLOADS where backups are saved (/tmp/cdp-dl). Exits 1 if a
 * step failed.
 */
import { execFileSync } from 'node:child_process';
import { readFileSync } from 'node:fs';

import { openPage, sleep } from './cdp.mjs';

const PAGE = process.env.PAGE ?? 'http://127.0.0.1:8777/#hk10promax';
const WATCH = process.env.WATCH;
if (!WATCH) {
    console.error('walk.mjs: set WATCH to the watch\'s Bluetooth address');
    process.exit(1);
}
const steps = process.argv.slice(2);
const p = await openPage(Number(process.env.PORT ?? 9333));
await p.send('Page.enable');
await p.send('DeviceAccess.enable');
await p.send('Browser.setDownloadBehavior', { behavior: 'allow', downloadPath: process.env.DOWNLOADS ?? '/tmp/cdp-dl' }).catch(() => {});
// No one answers a file picker here: the page, as it loads, has none, and keeps the whole chip in
// memory, as where there is none, and saves it at its end, a download to $DOWNLOADS
await p.send('Page.addScriptToEvaluateOnNewDocument',
  { source: 'delete window.showSaveFilePicker; window.showSaveFilePicker = undefined;' });
let lastSeen = null;
// The chooser's prompts picked from, by their id: a prompt is told again each time its list of
// devices changes, and is picked from once. Chrome refuses a second pick of the same prompt; its
// browser process dies (SIGTRAP) when the page has several choosers and connects open at once,
// which the Connect presses below must never leave it with
const picked = new Set();
// Those told and not picked from, which a press given up on cancels
const open = new Set();
// The addresses there may be, and the name the page asks to be picked, where it does
const ids = process.env.PICK_ID?.split(',').filter(Boolean) ?? [];
let name = null;
const t0 = Date.now();
p.on((m, a) => {
  if (m === 'DeviceAccess.deviceRequestPrompted') {
    const d = a.devices.find((x) => (name ? x.name.startsWith(name) : new RegExp(process.env.PICK ?? 'Janus').test(x.name)) &&
      (!ids.length || ids.includes(x.id)));
    const seen = `${a.id}: ${a.devices.map((x) => `${JSON.stringify(x.name)} ${x.id}`).join(', ')}`;
    if (seen !== lastSeen) {
      console.log(`chooser: at ${((Date.now() - t0) / 1000).toFixed(1)} s, prompt ${seen.replace(/: $/, ': nothing')}`);
    }
    lastSeen = seen;
    if (!picked.has(a.id)) open.add(a.id);
    if (d && !picked.has(a.id)) {
      open.delete(a.id);
      picked.add(a.id);
      p.send('DeviceAccess.selectPrompt', { id: a.id, deviceId: d.id }).then(() => console.log(`chooser: picked ${d.name}`), (e) => console.log(`chooser: not picked: ${e.message}`));
    }
  }
  if (m === 'Runtime.exceptionThrown') console.log('PAGE EXCEPTION', a.exceptionDetails?.exception?.description);
});
await p.send('Runtime.enable');
// The page as served now, not as Chrome kept it from before
await p.send('Network.enable');
await p.send('Network.setCacheDisabled', { cacheDisabled: true });
await p.send('Page.navigate', { url: 'about:blank' });
await sleep(300);
await p.send('Page.navigate', { url: PAGE });
await sleep(1500);
// The page's facts (window.janusPage), JBM's screen as it draws it, and its log
const view = () => p.evaluate(`(() => { const f = janusPage.facts(); return JSON.stringify({c: f.conn,
  program: f.program, task: f.task, pick: f.pick, hint: f.hint, screen: f.view?.screen, t: document.getElementById("screenTitle").textContent,
  bat: document.getElementById("screenBattery").textContent, body: document.getElementById("screenBody").textContent,
  b: [...document.getElementById("screenButtons").children].map(x => x.textContent + (x.disabled ? "(off)" : "")),
  pct: parseFloat(document.getElementById("taskBar").style.width) || 0,
  nums: document.getElementById("taskNums").textContent,
  log: document.getElementById("activity").textContent}); })()`).then(JSON.parse);
let lastLog = 0, last = '', lastBar = '';
// A number is on the page; one was, and the page was not allowed
let comparing = false, refused = false;
async function show(tag = '') {
  const v = await view();
  const s = v.program !== 'jbm' ? `[${v.c}] ${v.program ?? ''}${v.task ? ` (${v.task})` : ''}` :
    `[${v.c}] "${v.t}" ${v.bat} | ${v.body.replace(/\n/g, ' / ')} | buttons: ${v.b.join(', ')}${v.task ? ` (${v.task})` : ''}`;
  if (s !== last || tag) console.log(`${tag}${s}`);
  last = s;
  // The task's bar, each tenth of it and each word it says in place of its numbers, timed: where
  // it stops, and how long
  const bar = v.task ? `${Math.floor(v.pct / 10)} ${/^\d+%/.test(v.nums) ? '' : v.nums}` : '';
  if (bar !== lastBar && v.task) console.log(`   bar: at ${((Date.now() - t0) / 1000).toFixed(1)} s, ${v.pct}%: ${v.nums}`);
  lastBar = bar;
  const lines = v.log.split('\n');
  const more = lines.slice(lastLog);
  lastLog = lines.length - 1;
  name = v.pick ?? null;
  for (const l of more) {
    if (l) console.log(`   page log: ${l}`);
    const [, number] = / number (\d{6}): /.exec(l) ?? [];
    if (number) {
      comparing = true;
      console.log(`walk: number ${number}`);
      await compare(number);
    }
    if (/\] allowed on the watch$/.test(l)) comparing = false;
  }
  if (comparing && v.c === 'off') {
    comparing = false;
    refused = true;
  }
  return v;
}
// The page's number held against the watch's, whose logger may write it a moment later
async function compare(number) {
  const { NUMBERS } = process.env;
  if (!NUMBERS) return;
  let theirs = '';
  for (let i = 0; i < 20; i++) {
    try { theirs = readFileSync(NUMBERS, 'utf8').trimEnd().split('\n').at(-1).trim(); } catch { /* not there yet */ }
    if (theirs === number) return console.log('walk: the watch shows the same');
    await sleep(500);
  }
  console.log(`FAIL the watch shows ${theirs ? `"${theirs}"` : 'no number'}: cancelled`);
  fails++;
  await p.evaluate('document.getElementById("numberCancel").click()');
}
async function until(fn, ms, what) {
  let end = Date.now() + ms;
  for (;;) {
    const v = await show();
    if (await fn(v)) return v;
    end += await pickAgain(v);
    if (Date.now() > end) { console.log(`TIMEOUT waiting for ${what}`); return null; }
    await sleep(500);
  }
}
let fails = 0;
// A wait that timed out is a step failed
const need = async (fn, ms, what) => {
  const v = await until(fn, ms, what);
  if (!v) fails++;
  return v;
};
// The page's log since mark, a length of it
const since = (x, mark) => x.log.slice(mark);
const partButton = (name) => `(() => { const tr = [...document.querySelectorAll("#parts tr")].find(t => t.cells[0].textContent === ${JSON.stringify(name)}); if (!tr) return false; const b = tr.querySelector("button"); if (b.disabled) return false; b.click(); return true; })()`;
// A partition's name in a regular expression, as itself: "slot B (solution_code_Y)"
const literal = (s) => s.replace(/[.*+?^${}()|[\]\\]/g, '\\$&');
async function pressPart(name) {
  if (await p.evaluate(partButton(name))) return true;
  console.log(`FAIL no button for "${name}", or it is off`);
  fails++;
  return false;
}
// A button of the page by its id, pressed if it is on
async function clickId(id) {
  // A task under way, as the page's own asking after a connect, holds the buttons off a while
  for (let i = 0; i < 60 && !await p.evaluate(`(() => { const b = document.getElementById(${JSON.stringify(id)}); return !!b && !b.disabled; })()`); i++) await sleep(500);
  if (await p.evaluate(`(() => { const b = document.getElementById(${JSON.stringify(id)}); if (!b || b.disabled || !b.offsetParent) return false; b.click(); return true; })()`)) return true;
  console.log(`FAIL no button #${id}, or it is off or not shown: ${await p.evaluate(`document.getElementById(${JSON.stringify(id.replace(/Send$/, '') + 'Why')})?.textContent ?? ''`)}`);
  fails++;
  return false;
}
// The task's Stop, and the question it asks answered
async function stopTask() {
  await p.evaluate('document.getElementById("taskStop").click()');
  await sleep(200);
  await p.evaluate('document.getElementById("sureYes").click()');
}
async function watchFor(ms) {
  const end = Date.now() + ms;
  while (Date.now() < end) { await pickAgain(await show()); await sleep(500); }
}

// The watch's other program is another Bluetooth device, which only a press can have: picked as the
// page asks for it, whatever step is waited for. The ms it took
let connecting = false;
async function pickAgain(v) {
  if (connecting || refused || v.c !== 'off' || !v.pick) return 0;
  const t = Date.now();
  if (!await connect()) {
    console.log(`FAIL the page did not connect to "${v.pick}"`);
    fails++;
    refused = true;
  }
  return Date.now() - t;
}

// The chooser gives up after a while with nothing found: ask again until the watch is there.
// Each press is let settle first, connected or failed as the page logs it since the press, a
// chooser still open after 40 s cancelled to end it, so that never two are open at once, which
// Chrome's browser process dies of; and 5 s go by after a failure before the next press
const settled = (v, mark) => / connected to |connect failed/.test(since(v, mark));
// The watch's own firmware has no screen for the page: connected is all
const stock = process.env.PICK && !/Janus/.test(process.env.PICK);
const ready = (v) => v.c === 'on' && (stock || v.program === 'janus' || (v.program === 'jbm' && v.screen !== undefined));
async function connect() {
  connecting = true;
  try {
    return await presses();
  } finally {
    connecting = false;
  }
}
async function presses() {
  for (let i = 0; i < 6 && !refused; i++) {
    const mark = (await view()).log.length;
    console.log(`walk: at ${((Date.now() - t0) / 1000).toFixed(1)} s, Connect pressed`);
    await p.evaluate('document.getElementById("connect").click()');
    if (!await until((v) => settled(v, mark), 40000, 'the chooser')) {
      for (const id of open) await p.send('DeviceAccess.cancelPrompt', { id }).catch(() => {});
      await until((v) => settled(v, mark), 120000, 'the connect to end');
    }
    // With the gate the watch may be busy for a while, and the user has half a minute
    const v = await until((x) => x.c === 'off' || ready(x), 100000, 'the first screen');
    if (v && v.c === 'on') return true;
    if (/^The watch is busy/.test(v?.hint)) break;
    await sleep(5000);
  }
  return false;
}
if (!await connect()) {
  console.log('FAIL the page did not connect to the watch');
  process.exit(1);
}
for (const st of steps) {
  const [k, ...r] = st.split(':'); const arg = r.join(':');
  const mark = (await view()).log.length;
  console.log(`-- ${st}`);
  if (k === 'press') {
    const before = await view();
    const ok = await p.evaluate(`(() => { const b = [...document.getElementById("screenButtons").children].find(x => x.textContent === ${JSON.stringify(arg)}); if (!b || b.disabled) return false; b.click(); return true; })()`);
    if (!ok) { console.log(`FAIL no button "${arg}"`); fails++; continue; }
    const v = await view();
    if (!v.b.every((x) => x.endsWith('(off)'))) { console.log('FAIL buttons still on after a press'); fails++; }
    // The next screen, another title or text with its buttons on again, or the watch gone
    await need((x) => x.c !== 'on' ||
      ((x.t !== before.t || x.body !== before.body) && !x.b.some((b) => b.endsWith('(off)'))),
    15000, 'the next screen');
  } else if (k === 'expect') {
    await need((x) => new RegExp(arg).test(x.t), 20000, arg);
  } else if (k === 'part') {
    if (await pressPart(arg))
      await need((x) => new RegExp(`${literal(arg)}: \\d+ pages in`).test(since(x, mark)), 300000, 'the backup');
  } else if (k === 'chip') {
    if (await clickId('backupWhole'))
      await need((x) => /the whole chip: \d+ pages in/.test(since(x, mark)), 7200000, 'the backup');
  } else if (k === 'partstop') {
    // A partition's backup, stopped from the page after MS
    const [name, ms] = arg.split('@');
    if (!await pressPart(name)) continue;
    await watchFor(Number(ms));
    await stopTask();
    await need((x) => /stopped/.test(since(x, mark)), 20000, 'the stop');
  } else if (k === 'droppart') {
    // A partition's backup whose link BlueZ drops after MS: failed, the page connecting again
    // by itself; then the same button again, from the first page
    const [name, ms] = arg.split('@');
    if (!await pressPart(name)) continue;
    await watchFor(Number(ms));
    for (const id of [WATCH, ...ids]) {
      try { execFileSync('bluetoothctl', ['disconnect', id], { stdio: 'ignore' }); } catch { /* not this one's */ }
    }
    await need((x) => x.c !== 'on', 30000, 'the drop');
    await need((x) => new RegExp(`Backing up ${literal(name)}: `).test(since(x, mark)), 60000, 'the backup to fail');
    await need((x) => x.c === 'on' && x.screen === 11 && !x.task, 120000, 'connected again, the watch at its menu');
    const again = (await view()).log.length;
    if (await pressPart(name))
      await need((x) => new RegExp(`${literal(name)}: \\d+ pages in`).test(since(x, again)), 300000, 'the backup to end');
  } else if (k === 'facts') {
    const f = await p.evaluate(`(() => { const t = (id) => document.getElementById(id)?.innerText ?? '';
      return JSON.stringify({ model: t('model'), facts: t('facts'), parts: t('parts'),
        none: document.getElementById('partsNone')?.hidden ? '' : t('partsNone') }); })()`).then(JSON.parse);
    console.log(`   model: ${f.model}`);
    for (const l of f.facts.split('\n')) if (l) console.log(`   facts: ${l}`);
    for (const l of f.parts.split('\n')) if (l) console.log(`   parts: ${l}`);
    if (f.none) console.log(`   parts: none: ${f.none}`);
  } else if (k === 'click') {
    // Any button of the page, by its id
    await clickId(arg);
  } else if (k === 'sure') {
    await clickId('sureYes');
  } else if (k === 'page') {
    await p.evaluate(`janusPage.go(${JSON.stringify(arg)})`);
  } else if (k === 'file') {
    // A file input given a file, as if picked: Chrome fires its change event
    const at = arg.indexOf('=');
    const id = arg.slice(0, at), path = arg.slice(at + 1);
    await p.send('DOM.enable');
    const { root } = await p.send('DOM.getDocument', {});
    const { nodeId } = await p.send('DOM.querySelector', { nodeId: root.nodeId, selector: `#${id}` });
    if (!nodeId) { console.log(`FAIL no file input #${id}`); fails++; continue; }
    // Read and checked by the page: its line of what the package holds, cleared first
    const info = id.replace(/File$/, 'Info');
    await p.evaluate(`document.getElementById(${JSON.stringify(info)}).textContent = ''`);
    await p.send('DOM.setFileInputFiles', { nodeId, files: [path] });
    if (!await until(async () => (await p.evaluate(`document.getElementById(${JSON.stringify(info)}).textContent`)) !== '', 10000, `the page to read ${path}`)) fails++;
  } else if (k === 'newlog') {
    const at = arg.lastIndexOf('@');
    await need((x) => new RegExp(arg.slice(0, at)).test(since(x, mark)), Number(arg.slice(at + 1)), `the page to log ${arg.slice(0, at)}`);
  } else if (k === 'log') {
    await need((x) => new RegExp(arg).test(x.log), 30000, `the page to log ${arg}`);
  } else if (k === 'watchlog') {
    const want = new RegExp(arg);
    const text = () => p.evaluate('document.getElementById("watchLog").textContent');
    const end = Date.now() + 30000;
    let t = '';
    while (Date.now() < end && !want.test(t = await text())) await sleep(500);
    const hit = t.split('\n').find((l) => want.test(l));
    if (hit) console.log(`   watch log: ${hit}`);
    else { console.log(`FAIL the watch's log has no ${want}`); fails++; }
  } else if (k === 'reconnect') {
    const ms = arg ? Number(arg) : 120000;
    if (!await until((v) => v.c !== 'connecting', ms, 'the reconnect')) {
      fails++;
    } else if ((await view()).c === 'off') {
      if (!await connect()) { console.log('FAIL the page did not connect again'); fails++; }
    }
    if ((await view()).c === 'on') await need((v) => ready(v) && !v.task, 40000, 'the first screen');
  } else if (k === 'followlog') {
    const ms = Number(arg);
    await p.evaluate('janusPage.go("log")');
    const following = await p.evaluate('document.getElementById("logFollow")?.textContent === "Stop following"');
    if (!following) {
      if (!await clickId('logFollow')) continue;
      if (!await need((x) => /following the watch's log/.test(since(x, mark)), 15000, 'the watch log to follow')) continue;
    }
    let lastWatch = 0;
    const dumpWatch = async () => {
      const t = await p.evaluate('document.getElementById("watchLog").textContent');
      const lines = t.split('\n');
      for (const l of lines.slice(lastWatch)) if (l) console.log(`   watch log: ${l}`);
      lastWatch = lines.length - 1;
    };
    const end = Date.now() + ms;
    while (Date.now() < end) {
      await show();
      await dumpWatch();
      await sleep(500);
    }
    await show();
    await dumpWatch();
    await clickId('logSave');
    await sleep(1000);
  } else if (k === 'shell') {
    const at = arg.lastIndexOf('=');
    const line = arg.slice(0, at), want = new RegExp(arg.slice(at + 1));
    const out = () => p.evaluate('document.getElementById("shellOut").textContent');
    const before = (await out()).length;
    if (!await p.evaluate(`(() => { if (!janusPage.facts().shell) return false; document.getElementById("shellLine").value = ${JSON.stringify(line)}; document.getElementById("shellForm").requestSubmit(); return true; })()`)) {
      console.log('FAIL no shell on the page');
      fails++;
      continue;
    }
    const end = Date.now() + 30000;
    let text = '';
    while (Date.now() < end) {
      text = (await out()).slice(before);
      if (want.test(text) || /\$ [^\n]*\n[\s\S]*\$ /.test(text)) break;
      await sleep(300);
    }
    await sleep(500);
    text = (await out()).slice(before);
    for (const l of text.split('\n')) if (l) console.log(`   shell: ${l}`);
    if (!want.test(text)) { console.log(`FAIL the shell's ${line} did not give ${want}`); fails++; }
  } else if (k === 'abort') {
    await stopTask();
    await watchFor(1000);
  } else if (k === 'wait') {
    await watchFor(Number(arg));
  } else {
    console.log(`FAIL no step "${k}"`);
    fails++;
  }
}
await show('end: ');
console.log(`walk: ${fails} failure(s)`);

p.close();
process.exit(fails ? 1 : 0);
