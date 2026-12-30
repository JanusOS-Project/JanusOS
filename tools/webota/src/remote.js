// SPDX-License-Identifier: GPL-3.0-only
/*
 * Copyright (c) 2026 Troy Mitchell <me@troy-y.org>
 *
 * JBM's screen and buttons on the page (dfu/remote.c): asked for once, the
 * view comes again each time it changes, whatever else is going on over the link; answers go
 * back as the watch's own buttons give them, and as the page's own install, backup and Stop
 * do. Screens and answers are numbered as jbm/session/view.h has them: screens 1, 2, 4, 8,
 * 12, 20, 23 and 24, and answers 0 to 3 and 12, are those of screens and buttons the watch no
 * longer has.
 */
import { DfuError, Endpoint, ERR, MSG, sendMessage, u16, u32 } from './protocol.js';

export const SCREEN = {
  CHECKING: 0, BACKING_UP: 3, PREPARING: 5, WAITING: 6, RECEIVING: 7,
  VERIFYING: 9, TRYING: 10, MENU: 11,
  POWER_OFF: 13, ERROR: 14, RESTORE_ASK: 15, RESTORING: 16,
  RESTORE_REFUSED: 17, RESTORE_FAILED: 18, TRYING_SELF: 19,
  RECEIVING_SELF: 21, ERASING: 22,
};

export const ANSWER = {
  // On the restore's screens; and Restart on the error screens
  CANCEL: 4, RESTORE: 5, BOOT: 6, INSTALL: 7, BACKUP: 8, REBOOT: 9, SHUT_DOWN: 10,
  // Not a button of the watch's: the page's, which sends it back to its menu from any screen
  // but the restore's under way, stopping what is under way there: the page's Stop
  TO_MENU: 11,
  // The menu's "Restore vendor firmware", which asks to confirm first (jbm/front/remote.h)
  RESTORE_ITEM: 0x80,
};

// BACKUP_ONLY: the flash cannot be used, a menu of the backup, the restart and powering off;
// NO_BACKUP: nor read, its chip's size not known, no backup either;
// TAKEN_OVER: the watch's own firmware gone, no restore of it on the menu
const FLAG = { CHARGING: 1, CAN_BOOT: 2, CAN_INSTALL: 4, INSTALLED: 8, BACKUP_ONLY: 0x10,
  NO_BACKUP: 0x20, TAKEN_OVER: 0x40, BACKUP_WAIT: 0x80 };

/*
 * A VIEW's body: the view, or null if JBM has none yet. Version 2 has the blocks
 * erased and all to erase, done of total, while the watch erases, and on the menu a total while
 * the JanusOS installed is still read back (checking), canBoot not known yet; version 1 had the
 * seconds of a wait there, taken as none
 */
export function parseView(b) {
  const version = b.length >= 4 ? u16(b, 2) : 0;
  if (b.length < 80 || u16(b, 0) !== ERR.NONE || (version !== 1 && version !== 2)) return null;
  let end = 16;
  while (end < 80 && b[end] !== 0) end++;
  return {
    seq: u32(b, 4),
    screen: b[8],
    battery: b[9] === 0xff ? null : b[9],
    charging: !!(b[10] & FLAG.CHARGING),
    canBoot: !!(b[10] & FLAG.CAN_BOOT),
    canInstall: !!(b[10] & FLAG.CAN_INSTALL),
    installed: !!(b[10] & FLAG.INSTALLED),
    checking: version >= 2 && b[8] === SCREEN.MENU && u16(b, 14) !== 0,
    backupWait: !!(b[10] & FLAG.BACKUP_WAIT),
    backupOnly: !!(b[10] & FLAG.BACKUP_ONLY),
    noBackup: !!(b[10] & FLAG.NO_BACKUP),
    takenOver: !!(b[10] & FLAG.TAKEN_OVER),
    percent: b[11],
    done: version >= 2 ? u16(b, 12) : 0,
    total: version >= 2 ? u16(b, 14) : 0,
    why: String.fromCharCode(...b.subarray(16, end)),
  };
}

/*
 * The buttons a screen has, as jbm/front/ui.c draws them: [label, answer] each, the answer null
 * for one not to be pressed yet. Installing, updating and backing up come from the page and have
 * none: only the page leaves them
 */
export function buttons(v) {
  const two = {
    [SCREEN.ERROR]: [['Restart', ANSWER.REBOOT]],
    [SCREEN.RESTORE_ASK]: [['Cancel', ANSWER.CANCEL], ['Restore', ANSWER.RESTORE]],
    [SCREEN.RESTORE_REFUSED]: [['OK', ANSWER.CANCEL]],
    [SCREEN.RESTORE_FAILED]: [['Restart', ANSWER.REBOOT]],
  };
  if (v.screen === SCREEN.MENU) {
    const out = [];
    if (v.canBoot) out.push(['Start JanusOS', ANSWER.BOOT]);
    else if (v.checking) out.push(['Checking JanusOS...', null]);
    // As the watch's own menu: not on a flash only backed up, nor once taken over
    if (!v.backupOnly && !v.takenOver) out.push(['Restore vendor firmware', ANSWER.RESTORE_ITEM]);
    out.push(['Restart', ANSWER.REBOOT], ['Power off', ANSWER.SHUT_DOWN]);
    return out;
  }
  return [...(two[v.screen] || [])];
}

export const TITLES = {
  [SCREEN.CHECKING]: 'Janus Boot Manager',
  [SCREEN.BACKING_UP]: 'Backing up', [SCREEN.PREPARING]: 'Preparing',
  [SCREEN.WAITING]: 'Waiting for JanusOS', [SCREEN.RECEIVING]: 'Installing JanusOS',
  [SCREEN.VERIFYING]: 'Checking JanusOS',
  [SCREEN.TRYING]: 'Starting JanusOS', [SCREEN.MENU]: 'Janus Boot Manager',
  [SCREEN.POWER_OFF]: 'Turning off',
  [SCREEN.ERROR]: 'Something went wrong', [SCREEN.RESTORE_ASK]: 'Restore vendor firmware?',
  [SCREEN.RESTORE_REFUSED]: 'Not restored', [SCREEN.RESTORING]: 'Restoring',
  [SCREEN.RESTORE_FAILED]: 'Restoring failed', [SCREEN.TRYING_SELF]: 'Starting the new JBM',
  [SCREEN.RECEIVING_SELF]: 'Updating JBM', [SCREEN.ERASING]: 'Erasing',
};

// The title of the screen v, as the watch has it
export function title(v) {
  if (!v) return '';
  if (v.screen === SCREEN.BACKING_UP && v.backupWait) return 'Back up the flash';
  if (v.screen === SCREEN.RECEIVING && v.installed) return 'Updating JanusOS';
  return TITLES[v.screen] ?? `screen ${v.screen}`;
}

// Match JBM's battery label. Unknown charge has no inferred power state.
export function batteryStatus(v) {
  if (!v || v.battery == null) return { text: v ? 'Battery unknown' : '', power: '' };
  return v.charging ? { text: `${v.battery}% Charging`, power: 'charging' }
    : { text: `${v.battery}%`, power: 'battery' };
}

const KEEP_OPEN = 'Keep the web page open on your phone.';

// What a screen says under its title, as jbm/front/ui.c has it
const BODY = {
  [SCREEN.CHECKING]: 'Checking the watch...',
  [SCREEN.PREPARING]: 'Getting ready to install JanusOS.',
  [SCREEN.VERIFYING]: 'Verifying the update...',
  [SCREEN.BACKING_UP]: KEEP_OPEN, [SCREEN.RECEIVING]: KEEP_OPEN, [SCREEN.RECEIVING_SELF]: KEEP_OPEN,
  [SCREEN.TRYING]: 'The watch will restart into JanusOS.',
  [SCREEN.TRYING_SELF]: 'JBM will check itself before continuing.',
  [SCREEN.POWER_OFF]: 'Turn the watch on to continue.',
  [SCREEN.ERASING]: 'Making room for the update.',
  [SCREEN.RESTORE_ASK]: 'The watch will restart with its original firmware.',
  [SCREEN.RESTORING]: 'The watch will restart with its original firmware.',
  [SCREEN.RESTORE_REFUSED]: 'Nothing was changed.',
};

// The screens the watch must not be turned off on
const KEEP_ON = [SCREEN.PREPARING, SCREEN.RECEIVING, SCREEN.RECEIVING_SELF, SCREEN.VERIFYING,
  SCREEN.TRYING, SCREEN.TRYING_SELF, SCREEN.RESTORING, SCREEN.ERASING];

const BUSY = [SCREEN.CHECKING, SCREEN.PREPARING, SCREEN.VERIFYING, SCREEN.TRYING,
  SCREEN.TRYING_SELF, SCREEN.RESTORING, SCREEN.POWER_OFF];

// Keep the count separate from the explanation so a line wrap never moves the bar alone.
export function draw(v) {
  const waiting = v.screen === SCREEN.BACKING_UP && v.backupWait;
  const erasing = v.screen === SCREEN.ERASING;
  const transferring = [SCREEN.BACKING_UP, SCREEN.RECEIVING, SCREEN.RECEIVING_SELF].includes(v.screen);
  const bar = erasing ? (v.total ? Math.floor((v.done * 100) / v.total) : 0) :
    transferring && !waiting ? v.percent : null;
  const value = erasing ? `${v.done} of ${v.total} blocks` : bar === null ? '' : `${bar}%`;
  let body = BODY[v.screen] ?? '';
  if (waiting) body = 'Start the backup on your phone. Keep the web page open.';
  if (v.screen === SCREEN.WAITING) body = 'Send JanusOS from the web page on your phone.';
  if (v.why && v.screen !== SCREEN.BACKING_UP) body = [v.why, body].filter(Boolean).join(' ');
  const warn = v.screen === SCREEN.RESTORE_ASK ? 'JanusOS will be removed.' :
    KEEP_ON.includes(v.screen) ? 'Do not turn the watch off.' : '';
  return { title: title(v), body, warn, bar, value, busy: BUSY.includes(v.screen) };
}

export class Remote {
  /**
   * @param link    as Endpoint has it
   * @param onView  called with each view, parsed, and null while JBM has none
   */
  constructor(link, onView, opts = {}) {
    this.link = link;
    this.onView = onView;
    this.timeoutMs = opts.timeoutMs ?? 10000;
    // The answers sent and not answered yet, in order: { take, fail }
    this.pending = [];
    // The view last seen, whose screen an answer is given on
    this.view = null;
  }

  // Ask for the view; it comes to onView, now and at each change
  async start() {
    this.link.listeners = { ...this.link.listeners,
      [MSG.VIEW]: (m) => { this.view = parseView(m.body); this.onView(this.view); },
      [MSG.ANSWER_RSP]: (m) => this.pending.shift()?.take(u16(m.body, 0)) };
    // Something must take the link's notifications even before a backup or a send starts
    if (!this.link.onNotify) new Endpoint(this.link);
    await sendMessage(this.link, MSG.VIEW_GET);
  }

  /*
   * A button of the screen the view last seen shows: resolves once JBM took it,
   * else throws with its code, DFU_ERR_UNEXPECT_STATE if the watch has moved on meanwhile
   */
  async answer(a, screen = this.view?.screen) {
    if (screen === undefined) throw new DfuError('no screen seen yet');
    let entry;
    const code = new Promise((resolve, reject) => {
      const t = setTimeout(() => this._drop(entry, new DfuError('no answer')), this.timeoutMs);
      entry = {
        take: (c) => { clearTimeout(t); resolve(c); },
        fail: (e) => { clearTimeout(t); reject(e); },
      };
      this.pending.push(entry);
    });
    try {
      await sendMessage(this.link, MSG.ANSWER, Uint8Array.of(a, screen));
    } catch (e) {
      this._drop(entry, e);
    }
    const c = await code;
    if (c !== ERR.NONE) throw new DfuError('answer not taken', c);
  }

  _drop(entry, e) {
    const i = this.pending.indexOf(entry);
    if (i >= 0) this.pending.splice(i, 1);
    entry.fail(e);
  }

  // The link went: the answers sent get none
  gone() {
    for (const e of this.pending.splice(0)) e.fail(new DfuError('the watch went'));
  }

  stop() {
    if (!this.link.listeners) return;
    delete this.link.listeners[MSG.VIEW];
    delete this.link.listeners[MSG.ANSWER_RSP];
  }
}
