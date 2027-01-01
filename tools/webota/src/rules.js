// SPDX-License-Identifier: GPL-3.0-only
/*
 * Copyright (c) 2026 Troy Mitchell <me@troy-y.org>
 *
 * What the page lets the user do, from what the watch has said: each page of the side bar and
 * each action, open, or closed with the reason shown next to it. Nothing here talks to the
 * watch; app.js gathers the facts and draws what this gives.
 *
 * The facts, any of them missing while not known:
 *   conn       'off', 'connecting', 'on'
 *   program    what answers the link: 'stock', 'jbm', 'janus'
 *   model      JBM's take on the model, "unknown" for a watch it does not know (watches.js askDevice)
 *   bad        what of the watch is not the model picked, for sure (watches.js checkWatch)
 *   takenOver  the table in effect runs JBM's slots (watches.js takenOver)
 *   strange    it is none that a watch the page knows can have (watches.js strangeTable)
 *   sealed     the link has a session: the program is not from before there was one
 *   ramLoad    JBM takes a program to load into RAM (watches.js askDevice)
 *   stockName  what the stock firmware of the watch picked shows as, if the page knows it
 *   view       JBM's screen (remote.js parseView)
 *   shell      the program has a command line
 *   usage      the program keeps a power diary (usage.js)
 *   reading    the page is reading it
 *   diary      a power diary has been read, from this watch or one before it
 *   task       what the page is doing, its name
 *   ended      what the page's last task came to, if it did not get to its end: { name,
 *              failed (false if the page stopped it), why } (app.js)
 *
 * A program does only its own: the watch's own firmware takes JBM, and nothing else; the
 * JBM backs the flash up, restores the watch's own firmware, installs and starts JanusOS, with
 * /sys or its program alone, and updates itself, from its menu; JanusOS restarts itself, or
 * into JBM, which installs its updates. JBM's menu on the watch has only
 * starting JanusOS, the restore, the restart and powering off: installing, updating and backing
 * up are asked for from here, and only here are they stopped. Nothing is gone on with: what
 * stops or fails is begun again from its start.
 */
import { ANSWER, SCREEN, title } from './remote.js';

export { title };

export const PROGRAM = { stock: 'the stock firmware', jbm: 'JBM', janus: 'JanusOS' };

// The screens that say what went wrong, and have the watch restarted from them
export const FAILED = [SCREEN.ERROR, SCREEN.RESTORE_FAILED];

export const PAGES = [
  { key: 'overview', name: 'Overview', group: 'Watch' },
  { key: 'install', name: 'Install', group: 'Watch' },
  { key: 'janus', name: 'JanusOS', group: 'Watch' },
  { key: 'jbm', name: 'JBM', group: 'Watch' },
  { key: 'screen', name: 'Watch screen', group: 'Watch' },
  { key: 'backup', name: 'Backup & restore', group: 'Flash' },
  { key: 'log', name: 'Log & crashes', group: 'Flash' },
  { key: 'shell', name: 'Command line', group: 'Development' },
  { key: 'usage', name: 'Power diary', group: 'Development' },
];

/*
 * Whether the page is listed at all. Only a development JanusOS built for it keeps a power diary,
 * and one that was read stays to be looked at after the watch has gone, as does one being read
 * when it goes.
 */
export function pageListed(key, f) {
  return key !== 'usage' || !!f.diary || !!f.reading || (f.conn === 'on' && f.program === 'janus' && !!f.usage);
}

const FIRST = 'Install JBM first';

// Why the page cannot be opened now, or null if it can
export function pageWhy(key, f) {
  if (key === 'overview' || (key === 'usage' && (f.diary || f.reading))) return null;
  if (f.conn !== 'on') return 'Connect first';
  const p = f.program;
  if (!p) return 'Finding out what the watch runs';
  switch (key) {
  case 'install':
    return p === 'stock' ? null : 'Done: JBM is on the watch';
  case 'janus':
  case 'jbm':
  case 'log':
    return p === 'stock' ? FIRST : null;
  case 'screen':
    if (p === 'stock') return FIRST;
    return p === 'janus' ? 'JanusOS does not send its screen' : null;
  case 'backup':
    if (p === 'stock') return FIRST;
    return p === 'janus' ? "JBM's: restart into it" : null;
  case 'shell':
    if (p === 'stock') return FIRST;
    return f.shell === undefined ? 'Asking the watch' : f.shell ? null : 'Not in a release build';
  case 'usage':
    if (p === 'stock') return FIRST;
    return f.usage ? null : 'This program keeps no power diary';
  }
  return null;
}

// JBM at its menu, where it takes what the page asks; or why not
function menu(f) {
  if (f.program !== 'jbm') return 'Only JBM does this';
  const v = f.view;
  if (!v) return 'JBM is starting';
  if (v.screen !== SCREEN.MENU) return `The watch shows "${title(v)}": back to its menu first (Watch screen)`;
  return '';
}

/*
 * The answer that sends the watch back to its menu from the screen it shows, stopping what is
 * under way there: null on the menu itself, and while the restore writes, which nothing stops
 */
export function backToMenu(v) {
  if (!v || v.screen === SCREEN.MENU || v.screen === SCREEN.RESTORING) return null;
  return ANSWER.TO_MENU;
}

// What stops every action: the link, a task under way, the wrong watch
function any(f) {
  if (f.conn !== 'on') return 'Connect first';
  if (f.task) return `Wait for "${f.task}"`;
  return '';
}

function writes(f) {
  if (f.bad?.length) return `Not the watch picked: ${f.bad[0]}`;
  return f.strange ? STRANGE : '';
}

const STRANGER = 'This JBM does not know the watch: it installs nothing on it';
const STRANGE = 'The watch\'s partition table is neither the stock firmware\'s nor JBM\'s: nothing is written to it';

/*
 * Whether the JBM that answers is from before the link's session, on a watch it has taken over. JanusOS is not to go
 * through it before it is updated: the new one takes JanusOS then. On a watch not taken over yet it takes no
 * update of its own
 */
export function behind(f) { return f.program === 'jbm' && f.sealed === false && !!(f.takenOver || f.view?.takenOver); }

/*
 * Why an action cannot be done now, or '' if it can. kind is the package picked for it
 * (kind.js), undefined for an action without one, null for a package the page does not know, and
 * whose why it is not for this watch, '' if it is (watches.js packageWhy()).
 */
export function actionWhy(action, f, kind, whose = '') {
  const pkg = (want, text) => {
    if (kind === undefined) return 'Pick a package (.zip), or drop it here';
    if (kind === null) return 'Not a package of Janus\'s';
    if (![want].flat().includes(kind)) return `This is ${text[kind] ?? kind}: it does not go here`;
    return whose;
  };
  const text = {
    stock: 'JBM for the stock firmware', jbm: "JBM's own update",
    janus: 'JanusOS and /sys', code: "JanusOS's program alone", ram: 'a program for RAM',
  };
  const v = f.view;
  let why = any(f);
  if (why) return why;
  switch (action) {
  case 'sendStock':
    return f.program !== 'stock' ? 'Only the stock firmware takes it' : writes(f) || pkg('stock', text);
  case 'start':
    return menu(f) || (v.canBoot ? '' : v.checking ? 'JBM is checking JanusOS: a few seconds' : v.installed ? 'It failed its trials: install it again' : 'None installed yet');
  case 'installJanus':
    if (f.program !== 'jbm') return 'Only JBM installs it';
    if (!v) return 'JBM is starting';
    if (v.noBackup || v.backupOnly) return 'JBM does not know this flash: it writes nothing to it';
    // Waiting for it already, as after a takeover cut short: sent at once
    if (v.screen !== SCREEN.WAITING && (why = menu(f))) return why;
    if (f.model === 'unknown') return STRANGER;
    if (v.screen === SCREEN.MENU && !v.canInstall) return 'JBM takes no install now';
    // Its program alone goes with the /sys there: not before one is
    if (kind === 'code' && !v.installed && !v.canBoot) return "JanusOS's program alone needs a /sys installed: install it with its /sys first";
    return writes(f) || pkg(['janus', 'code'], text);
  case 'janusUpdate':
    // JanusOS takes no package of its own: JBM installs it, restarted into first
    return f.program !== 'janus' ? 'From JanusOS: from JBM, Install JanusOS above' : writes(f) || pkg(['janus', 'code'], text);
  case 'selfUpdate':
    if ((why = menu(f))) return why;
    if (v.noBackup || v.backupOnly) return 'JBM does not know this flash: it writes nothing to it';
    if ((why = writes(f))) return why;
    if (f.model === 'unknown') return STRANGER;
    if (!f.takenOver) return 'Once the watch is taken over, at the first install of JanusOS: until then the stock firmware starts the watch, not JBM';
    return pkg('jbm', text);
  case 'ram':
    if (f.program === 'jbm' && !f.ramLoad) return 'Not in this build';
    return menu(f) || pkg('ram', text);
  case 'backup':
    if (f.program !== 'jbm') return 'Only JBM does this';
    if (!v) return 'JBM is starting';
    if (v.noBackup) return 'This flash cannot be read';
    return menu(f);
  case 'toMenu':
    if (f.program !== 'jbm') return 'Only JBM does this';
    if (!v) return 'JBM is starting';
    if (v.screen === SCREEN.RESTORING) return 'Nothing stops the restore while it writes';
    return backToMenu(v) !== null ? '' : 'The watch is at its menu';
  case 'restore':
    if ((why = menu(f))) return why;
    if (v.backupOnly) return 'JBM does not know this flash: it writes nothing to it';
    if ((why = writes(f))) return why;
    // By the ftab it sent, or as JBM's view says it
    if (f.takenOver || v.takenOver) return 'The watch is taken over: the stock firmware is gone, only a whole-chip backup put back over the serial line brings it back';
    return '';
  case 'reboot':
    // From the menu, and from the screens that say what went wrong, as the watch's own button
    if (f.program === 'jbm' && v && FAILED.includes(v.screen)) return '';
    return menu(f);
  case 'powerOff':
    return menu(f);
  case 'janusRestart':
  case 'toJbm':
    return f.program === 'janus' ? '' : 'Only JanusOS does this';
  case 'readUsage':
    return f.usage ? '' : 'This program keeps no power diary';
  }
  return '';
}

/*
 * What to do next, for the overview: { title, text, acts: [[action or 'go:page', label]] }, the
 * first act the main one. A task that failed says so first, with why
 */
export function next(f) {
  // Its question put off, as after three times no (session.js): it waits, and asks by itself
  if (f.busy) return { title: 'The watch is busy', text: `It can show a number in ${f.busy} s.`, acts: [] };
  if (f.conn !== 'on') {
    const r = { title: 'Connect', text: `Have the watch near, its Bluetooth on. The stock firmware shows as ${f.stockName ? `"${f.stockName}"` : 'the watch\'s own name'}, JBM as "Janus Boot Manager", JanusOS as "JanusOS".`, acts: [['connect', 'Connect']] };
    return failed(f, r);
  }
  if (f.bad?.length) {
    return { title: 'Not the watch picked', text: `${f.bad.join('; ')}. Nothing is written to it: disconnect, and pick its model.`, acts: [] };
  }
  if (f.strange) return { title: 'A partition table nobody knows', text: `${STRANGE}. It can be backed up.`, acts: [f.program === 'jbm' ? ['go:backup', 'Go to Backup & restore'] : ['toJbm', 'Restart into JBM']] };
  return failed(f, nextOf(f, f.view));
}

function failed(f, r) {
  const e = f.ended;
  if (!e?.failed) return r;
  return { title: `${e.name}: failed`, text: `${e.why ? `${e.why.replace(/\.?$/, '.')} ` : ''}${r.text}`, acts: r.acts };
}

function nextOf(f, v) {
  switch (f.program) {
  case 'stock':
    return { title: 'Install JBM', text: 'The stock firmware takes it as one of its own updates, and restarts into it. Nothing else on the watch changes: from JBM the stock firmware can be put back.', acts: [['go:install', 'Go to Install']] };
  case 'janus':
    return { title: 'JanusOS runs', text: 'Update it: the watch restarts into JBM, which installs it. Or restart it, or restart into JBM for the rest: backups, JBM\'s own update.', acts: [['go:janus', 'Update JanusOS'], ['toJbm', 'Restart into JBM']] };
  case 'jbm':
    if (!v) return { title: 'JBM is starting', text: 'Its screen comes in a moment.', acts: [] };
    if (v.noBackup) return { title: 'The flash cannot be read', text: 'JBM reads nothing of this flash: it can restart or power off.', acts: [['go:jbm', 'Restart or power off']] };
    if (v.backupOnly) return { title: 'Back it up', text: 'JBM does not know this watch\'s flash: it writes nothing to it, but backs it up.', acts: [['go:backup', 'Go to Backup & restore']] };
    // A watch it does not know, its flash read: nothing installed, nothing started
    if (v.screen === SCREEN.MENU && !v.canInstall && !v.canBoot) {
      return { title: 'Back up, or put the stock firmware back', text: `${v.why ? `${v.why} ` : ''}JBM installs nothing on this watch.`, acts: [['go:backup', 'Go to Backup & restore']] };
    }
    if (FAILED.includes(v.screen)) {
      return { title: title(v), text: `${v.why ? `${v.why.replace(/\.?$/, '.')} ` : ''}Restart the watch, here or on its screen.`, acts: [['reboot', 'Restart'], ['go:screen', 'Go to Watch screen']] };
    }
    if (v.screen === SCREEN.WAITING) return { title: 'Send JanusOS', text: `${v.why ? `${v.why} ` : ''}JBM waits for JanusOS.`, acts: [['go:janus', 'Go to JanusOS'], ['toMenu', 'Back to the menu']] };
    if (v.screen !== SCREEN.MENU) {
      return { title: `The watch shows "${title(v)}"`, text: v.why || 'Finish it, or go back to the menu, on the Watch screen page.', acts: [['go:screen', 'Go to Watch screen']] };
    }
    if (behind(f)) return { title: 'Update JBM first', text: 'This JBM is from before the encrypted link. Update it: the new one then takes JanusOS.', acts: [['go:jbm', 'Update JBM'], ['go:janus', 'Go to JanusOS']] };
    if (v.canBoot) return { title: 'Start JanusOS', text: 'JanusOS is installed.', acts: [['start', 'Start JanusOS'], ['go:janus', 'Install another JanusOS']] };
    if (v.checking) return { title: 'JBM is checking JanusOS', text: 'JanusOS is installed. It can be started once JBM has read it back, in a few seconds.', acts: [['start', 'Start JanusOS'], ['go:janus', 'Install another JanusOS']] };
    if (v.installed) return { title: 'JanusOS does not start', text: `${v.why || 'It failed its trials'}. Install it again, or read its log and crash.`, acts: [['go:janus', 'Install JanusOS again'], ['go:log', 'Read the log']] };
    if (f.takenOver || v.takenOver) return { title: 'Install JanusOS', text: 'The watch is taken over, but JanusOS is not on it yet: JBM starts the watch until it is. Install it again.', acts: [['go:janus', 'Go to JanusOS'], ['go:backup', 'Backup & restore']] };
    return { title: 'Install JanusOS', text: 'Nothing has been written yet: the stock firmware still starts the watch. The first install takes the watch over; this page asks whether to back up first. Or put the stock firmware back.', acts: [['go:janus', 'Go to JanusOS'], ['go:backup', 'Backup & restore']] };
  }
  return { title: 'Finding out what the watch runs', text: '', acts: [] };
}
