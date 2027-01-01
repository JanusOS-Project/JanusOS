// SPDX-License-Identifier: GPL-3.0-only
/*
 * Copyright (c) 2026 Troy Mitchell <me@troy-y.org>
 *
 * A watch for the page: navigator.bluetooth with the watch's devices, whose link is ModelLink's
 * (model.mjs). It has the watch's own firmware, which takes JBM as an update of itself and restarts
 * into it as another Bluetooth device; JBM with its screens, as jbm/session/ goes between
 * them: the menu; the install asked for, begun only on the charger with 50%, the watch taken over the
 * first time, then waited for; the place made for each image, block by block; JanusOS coming in, read
 * back and started; JBM's own update coming in and started; the backup asked for, read and ended; and
 * JanusOS, which restarts into JBM, and answers the command line only where the test gives it a power
 * diary. Both take nothing without the link's session where the test says so (watch-session.mjs). The page's Back to the menu stops what is under way: a package at
 * its next packet, refused, at the page's abort after it, or once nothing has come for 2 s; a lost link
 * or a package given up ends it, back at the menu saying why; the packets still on their way are then
 * answered one by one, as not expected any more. Each answer and change is slowed down as the watch's
 * link is.
 *
 * What it was sent is in wire, each write with its time and the link it came over; what it did in
 * log; what it was as something was begun on it, in begun. faults has it go wrong at a message, counted
 * over all links: the link lost, an answer late, twice, never or a refusal. All its waits are the
 * clock's it is given.
 */
import { MSG, ERR, IMG, crc32, fragments, message, parseMessage, put16, put32, u16, u32 } from '../src/protocol.js';
import { TAKEN_OVER } from '../src/watches.js';
import { realClock } from './clock.mjs';
import { Frames } from '../src/session.js';
import { WatchSession, WatchTrust, untrusted } from './watch-session.mjs';
import { ModelLink, PRO_MAX_LAYOUT, ULTRA3_LAYOUT, UsageModel, deviceInfoMessage, shellResult, usageDays, viewMessage } from './model.mjs';

const S = { BACKING_UP: 3, PREPARING: 5, WAITING: 6, RECEIVING: 7, VERIFYING: 9, TRYING: 10, MENU: 11,
  ERROR: 14, RESTORING: 16, TRYING_SELF: 19, RECEIVING_SELF: 21, ERASING: 22 };
const A = { BOOT: 6, INSTALL: 7, BACKUP: 8, REBOOT: 9, TO_MENU: 11 };
const F = { CHARGING: 1, CAN_BOOT: 2, CAN_INSTALL: 4, INSTALLED: 8, TAKEN_OVER: 0x40 };
// What JBM's menu says after a backup, by the page's word on its end (backup.js END)
const ENDED = ['', 'the web page stopped it', 'a page did not come whole', 'the flash did not read', 'the phone could not keep it', "another watch's was under way"]
  .map((x) => x && `The backup failed: ${x}.`);
// The blocks each image's place takes to erase, and how long a block takes
const ERASE_BLOCKS = 10;
const ERASE_MS = 60;
// What the watch waits, sent back to its menu while a package comes, for the next packet
const STOP_MS = 2000;
const SERVICE = '00000000-0000-0000-6473-5f696c666973';
const NAND = { pageSize: 2048, spareSize: 64, pagesPerBlock: 64, blocks: 32, id: [0x3c, 0xd1, 0xd1] };
// What JBM reads of a watch's own firmware, by the watch: its name, number and version, and the slots of its
// table; any other model's is a watch nobody knows
const OWN = {
  hk10promax: { name: 'HK10 PRO MAX ', typeId: 6248, version: '3.03', layout: PRO_MAX_LAYOUT },
  hk10promaxplus: { name: 'HK10 PRO MAX+', typeId: 6529, version: '3.02', layout: PRO_MAX_LAYOUT },
  hk10ultra3: { name: 'HK10 ULTRA3', typeId: 5657, version: '2.03', layout: ULTRA3_LAYOUT },
};
const NOBODY = { ...OWN.hk10promax, name: 'HK10 PRO MAX+ Call', typeId: 1 };
// Its partition table, which JBM reads only before the takeover (jbm/watch/model.c)
const partsOf = (layout) => [{ name: 'secure_data', base: 0x80000, size: 0x20000 }, { name: 'upay_safety', base: 0xa0000, size: 0x20000 },
  { name: 'sys', base: 0xc0000, size: 0x200000 }, { ...layout.find((p) => p.ftab === 8), name: 'solution_code_Y' }];

// The ftab in effect: the watch's own firmware's, or once taken over JBM's, its slots at places
function ftab(layout, takenOver, places) {
  const b = new Uint8Array(4 + 16 * 16);
  put32(b, 0, 0x53454346);
  for (const p of layout.filter((x) => x.ftab)) {
    const t = takenOver && places.find((x) => x.ftab === p.ftab);
    put32(b, 4 + 16 * p.ftab, 0x62000000 + (t ? t.base : p.base));
    put32(b, 8 + 16 * p.ftab, t ? t.size : p.size);
  }
  return b;
}

class Watch {
  /**
   * @param o  program ('stock', 'jbm', 'janus'), model (which watch it is), knows (false for a JBM from
   *           before that watch was known), another (its JBM is one for another watch), takenOver,
   *           installed, broken (installed, but
   *           failed its trials), battery (null: does not read), charging, delayMs (each answer's),
   *           selfVersion (the new JBM's), failTakeover (the takeover fails, its error
   *           screen shown), ramLoad (JBM says it loads a program into RAM), usage (JanusOS keeps a
   *           power diary: usageDays()'s options), or shell (it has a command line without one),
   *           selfBattery (what the battery reads once JBM is up, if another), nand (its chip, if
   *           another than NAND), clock, faults: {
   *           crashAt (reset at the n-th message), dropAtWrite (one or a list), dropAtAnswer (the link lost as the n-th message comes in, or
   *           its n-th goes out; awayMs, how long it is then not heard), slow ({ at, ms }, how long the
   *           n-th connect takes), batteryAt (one percent more a moment after the n-th message), late ({ at, ms }), twice, again (a sealed one's
   *           bytes twice, as somebody else could send them), mute (the n-th message it sends), refuse ({ id, code, nth }), staleMs (how long connects fail
   *           after the page's reload), onWrite (called with each whole message's number) }, adverts
   *           (the browser can hear advertisements), noDevices (it has no getDevices()), granted (the
   *           devices the user picked some other day, 'fake-stock' and 'fake-janus'), session (JBM
   *           and JanusOS take nothing without the link's session; as WatchTrust's options), moves
   *           (JBM is another Bluetooth device than JanusOS), forgets (no K is left over a restart),
   *           places (where JBM's slots are once the watch is taken over, watches.js TAKEN_OVER if not
   *           said), before (which of 'jbm' and 'janus' are from before the session, until updated).
   *           With session a JanusOS loaded into RAM is another device at each start, and JBM after it
   *           the one that is its own, as docs/architecture/link-session.md has it
   */
  constructor(o) {
    this.program = o.program ?? 'jbm';
    this.model = o.model ?? 'hk10promaxplus';
    this.own = OWN[this.model] ?? NOBODY;
    this.another = o.another ?? false;
    this.knows = o.knows ?? (!!OWN[this.model] && !this.another);
    this.takenOver = o.takenOver ?? false;
    this.broken = o.broken ?? false;
    this.installed = o.installed ?? false;
    this.battery = o.battery === undefined ? 80 : o.battery;
    this.charging = o.charging ?? true;
    this.delayMs = o.delayMs ?? 4;
    this.failTakeover = o.failTakeover ?? false;
    this.ramLoad = o.ramLoad ?? true;
    this.usage = o.usage ? new UsageModel(usageDays(o.usage)) : null;
    this.shell = o.shell ?? false;
    this.version = '0.9.0';
    this.janusVersion = o.janusVersion ?? '0.9.0';
    this.janusFor = o.janusFor ?? this.model;
    this.newVersion = o.newVersion ?? null;
    this.nand = { ...NAND, ...o.nand };
    this.clock = o.clock ?? realClock;
    this.faults = o.faults ?? {};
    this.adverts = o.adverts ?? false;
    this.noDevices = o.noDevices ?? false;
    // Writes and messages: how many came in, how many went out, and each write
    this.came = 0;
    this.went = 0;
    // As each package and each install was begun: what the watch was then
    this.begun = [];
    // What an action sent, link by link, whether it came sealed or plain
    this.said = [];
    this.trust = o.session ? new WatchTrust({ clock: this.clock, ...o.session }) : null;
    this.before = [...o.before ?? []];
    this.places = o.places ?? TAKEN_OVER;
    this.moves = o.moves ?? false;
    this.forgets = o.forgets ?? false;
    // Which start from RAM it runs since, 0 if it does not run from there
    this.fromRam = 0;
    this.ramStarts = 0;
    this.links = 0;
    this.wire = [];
    // Where in wire a package's beginning, not yet answered, met an answer to a packet of the one before
    this.met = [];
    // Whether it is heard at all, and until when a connect fails all the same
    this.reachable = true;
    this.staleUntil = 0;
    // The devices the user picked in the chooser, which a page then has again
    this.granted = new Set(o.granted);
    // Those picked in it, one after the other
    this.picked = [];
    this.connects = 0;
    // The watch's own firmware, a package of it left half done; and one taken whole, about to restart
    this.half = false;
    this.restarting = false;
    this.selfVersion = o.selfVersion ?? '0.9.2';
    this.log = [];
    this.v = { seq: 1, screen: S.MENU, percent: 0, done: 0, total: 0, why: this.menuWhy() };
    this.radio = null;
    this.link = null;
  }

  // The session's side of the program there is; null of one from before it, as of the watch's own firmware
  get gate() { return this.program === 'stock' || this.before.includes(this.program) ? null : this.trust; }

  // A new build of a program is in, which has the session
  renewed(program) { this.before = this.before.filter((x) => x !== program); }

  menuWhy() {
    if (this.another) return `${this.own.name.trimEnd()} needs a boot manager of its own.`;
    if (!this.knows) return `${this.own.name.trimEnd()} (${this.own.typeId}) is not a watch JBM knows.`;
    return this.installed && this.broken ? 'JanusOS did not start, several times in a row.' : '';
  }

  // The Bluetooth device it is now, of the page open
  get dev() {
    if (this.fromRam) return this.radio?.ram(this.fromRam) ?? null;
    return this.radio?.devices[this.program === 'stock' ? 'stock' : this.moves && this.program === 'jbm' ? 'jbm' : 'janus'] ?? null;
  }

  flags() {
    return (this.charging ? F.CHARGING : 0) | (this.installed ? F.INSTALLED | (this.broken ? 0 : F.CAN_BOOT) : 0) | (this.knows ? F.CAN_INSTALL : 0) |
      (this.takenOver ? F.TAKEN_OVER : 0);
  }

  view() {
    const v = this.v;
    return { seq: v.seq, screen: v.screen, battery: this.battery, flags: this.flags(), percent: v.percent,
      done: v.done, total: v.total, why: v.why };
  }

  show(screen, o = {}) {
    Object.assign(this.v, { screen, percent: 0, done: 0, total: 0, why: '' }, o, { seq: this.v.seq + 1 });
    this.log.push(`screen ${screen}${this.v.why ? ` ${this.v.why}` : ''}`);
    this.push();
  }

  push() {
    if (this.link?.up && this.program === 'jbm') this.link.out([{ exact: true, msg: viewMessage(this.view()) }]);
  }

  // Why a write may not begin now, as the menu says it; '' if it may
  powerWhy() {
    if (!this.charging) return 'Put the watch on its charger first.';
    if (this.battery === null) return 'The battery does not read: nothing begun.';
    if (this.battery < 50) return `The battery is at ${this.battery}%: let it charge to 50% first.`;
    return '';
  }

  // Back at the menu, why if it did not go to its end; a package under way given up
  toMenu(why = '') {
    this.stop = false;
    this.clock.clearTimeout(this.stopTimer);
    this.taking = false;
    this.show(S.MENU, { why });
  }

  // The install asked for: the charger first, the takeover the first time, then the wait
  install() {
    this.show(S.PREPARING);
    const why = this.powerWhy();
    if (why) return this.clock.setTimeout(() => this.toMenu(why), 30);
    if (this.started) {
      this.log.push('going on with slot A');
      return this.clock.setTimeout(() => this.waitPackage(), 50);
    }
    this.started = true;
    this.clock.setTimeout(() => {
      if (this.failTakeover) return this.show(S.ERROR, { why: 'Taking the watch over failed (-5)' });
      this.takenOver = true;
      this.waitPackage();
    }, 300);
  }

  waitPackage() {
    this.taking = true;
    this.waits(S.WAITING);
  }

  // A screen on which JBM waits for the page: one that has gone before it was so far has gone from it at once
  waits(screen) {
    this.show(screen);
    if (this.link && !this.link.up) this.lost();
  }

  answer(a, screen) {
    // Back to the menu and the restart, on any screen but the restore's under way
    const control = a === A.TO_MENU || a === A.REBOOT;
    const ok = control ? this.v.screen !== S.RESTORING : screen === this.v.screen;
    this.log.push(`answer ${a} on ${screen}${ok ? '' : ': not shown'}`);
    if (!ok) return ERR.UNEXPECT_STATE;
    const at = this.v.screen;
    if (a === A.REBOOT) this.clock.setTimeout(() => this.restart('jbm'), 50);
    else if (a === A.TO_MENU && [S.RECEIVING, S.RECEIVING_SELF, S.ERASING].includes(at)) this.stopping();
    else if (a === A.TO_MENU && at === S.ERROR) this.clock.setTimeout(() => this.restart('jbm'), 50);
    else if (a === A.TO_MENU && at !== S.MENU) this.clock.setTimeout(() => this.toMenu(), 50);
    else if (a === A.INSTALL && at === S.MENU) this.clock.setTimeout(() => this.install(), 50);
    else if (a === A.BACKUP && at === S.MENU) {
      const why = this.powerWhy();
      this.clock.setTimeout(() => (why ? this.toMenu(why) : this.waits(S.BACKING_UP)), 50);
    } else if (a === A.BOOT && this.installed) this.clock.setTimeout(() => this.restart('janus'), 50);
    else return ERR.UNEXPECT_STATE;
    return ERR.NONE;
  }

  // Sent back to the menu while a package comes: at its next packet, or once nothing comes
  stopping() {
    this.stop = true;
    this.log.push('stopping the package');
    this.clock.clearTimeout(this.stopTimer);
    this.stopTimer = this.clock.setTimeout(() => {
      if (!this.stop) return;
      this.log.push('nothing more came: stopped');
      this.toMenu();
    }, STOP_MS);
  }

  setBattery(pct, charging) {
    this.battery = pct;
    this.charging = charging;
    this.v.seq++;
    this.push();
  }

  // The link gone, as Bluetooth lost: what was under way for the page ends, back at the menu
  lost() {
    const at = this.v.screen;
    this.half = false;
    if (this.program !== 'jbm') return;
    if ([S.RECEIVING, S.ERASING].includes(at) && !this.self) this.toMenu('The web page went: JanusOS did not all come in.');
    else if ([S.RECEIVING_SELF, S.ERASING].includes(at)) this.toMenu('The web page went: JBM did not all come in.');
    else if (at === S.WAITING) this.toMenu('The web page went before JanusOS came.');
    else if (at === S.BACKING_UP) this.toMenu('The backup failed: the web page went.');
  }

  // The link gone without a restart, and not heard for a while
  lose(awayMs = this.faults.awayMs ?? 1500) {
    this.reachable = false;
    this.dev?.drop();
    this.clock.setTimeout(() => { this.reachable = true; }, awayMs);
  }

  /*
   * A crash, the watchdog or the power gone for a moment: no K is left for what comes up. JBM is then at the
   * address that is its own, as a watch that JanusOS has run on may have a phone's bond; JanusOS where it was
   */
  crash() {
    this.log.push('crashed');
    this.restart(this.program, false, this.moves || this.program === 'jbm');
  }

  restart(program, kept = !this.forgets, moves = this.moves, ram = false) {
    this.dev?.drop();
    // A program from before the session hands no K over
    kept &&= !!this.gate;
    // One in RAM leaves word that JBM moves, whatever the watch's other JanusOS does
    this.moves = moves || !!this.fromRam;
    this.fromRam = ram && this.trust ? ++this.ramStarts : 0;
    this.restarting = false;
    this.reachable = false;
    this.program = program;
    this.trust?.restarted(kept);
    this.log.push(`restarted into ${program}`);
    this.v = { seq: this.v.seq + 1, screen: S.MENU, percent: 0, done: 0, total: 0, why: this.menuWhy() };
    this.started = false;
    this.taking = false;
    this.stop = false;
    this.clock.setTimeout(() => { this.reachable = true; }, 500);
  }
}

// ModelLink with JBM's screens around its answers
class Link extends ModelLink {
  constructor(w) {
    super(244, { clock: w.clock, backup: 'ready', nand: { ...w.nand, id: Uint8Array.from(NAND.id), badBlock: -1, correctedPage: -1, eccFailPage: -1, readErrPage: -1 } });
    this.w = w;
    this.up = true;
    this.q = Promise.resolve();
    this.n = ++w.links;
    this.frames = new Frames();
    // Whether JBM takes an image's packets now (dfu/rx.c ST_IMAGE); a FILE_INIT not yet answered
    this.image = false;
    this.begins = false;
    // The watch's own firmware has none
    this.session = w.gate ? new WatchSession(w.gate, {
      send: (msg, sealed) => this.out([{ msg, sealed }]), end: () => { if (this.up) w.dev?.drop(); } }) : null;
  }

  // Answers in order, each after the link's delay
  out(list) {
    const w = this.w, { late, twice, again, mute, dropAtAnswer } = w.faults;
    for (const a of list) {
      const n = ++w.went;
      const ms = w.delayMs + (late?.at === n ? late.ms : 0);
      this.q = this.q.then(() => new Promise((r) => w.clock.setTimeout(r, ms))).then(() => {
        if (!this.up || mute === n) return;
        const { id, body } = a.msg ? parseMessage(a.msg) : a;
        if (id === MSG.FILE_INIT_RSP) this.begins = false;
        if (this.begins && id === MSG.IMAGE_PACKET_RSP && u16(body, 0) === ERR.UNEXPECT_STATE) w.met.push(w.wire.length);
        const frames = this.framesOf(a);
        for (const f of frames) this.onNotify(f);
        if (again === n && frames[0][0] === 2) for (const f of frames) this.onNotify(f);
        if (twice === n) for (const f of this.framesOf(a)) this.onNotify(f);
        if (dropAtAnswer === n) w.lose();
      });
    }
  }

  // As they go over the air: all sealed once the connection is trusted
  framesOf(a) {
    const msg = a.msg || message(a.id, a.body);
    if (!(a.sealed ?? this.session?.trusted)) return fragments(msg, this.mtu);
    return fragments(this.session.seal(msg), this.mtu, 2);
  }

  async write(bytes) {
    const w = this.w;
    if (!this.up) throw new Error('GATT Server is disconnected');
    w.wire.push({ t: w.clock.now(), link: this.n, bytes: bytes.slice() });
    const m = this.frames.push(bytes);
    if (!m) return;
    const n = ++w.came;
    w.faults.onWrite?.(n);
    if (w.faults.batteryAt === n) w.clock.setTimeout(() => w.setBattery(w.battery + 1, w.charging), 20);
    if (w.faults.crashAt === n) {
      // Before its answer, as the page waits for it
      w.clock.setTimeout(() => w.crash(), 1);
      return;
    }
    if ([w.faults.dropAtWrite].flat().includes(n)) {
      w.lose();
      return;
    }
    this.out(this.taken(m));
  }

  // The answers to what came, through the session's gate where there is one
  taken({ category, bytes }) {
    const s = this.session;
    if (!s) return category === 1 ? this.did(bytes) : [];
    if (category === 2) {
      const open = s.open(bytes);
      return open ? this.did(open) : [];
    }
    const { id, body } = parseMessage(bytes);
    const own = s.plain(id, body);
    if (own) return own.map((msg) => ({ msg, sealed: false }));
    if (id === MSG.DEVICE_INFO) return this.answerOf(bytes);
    this.w.log.push(`message ${id} without trust`);
    return untrusted(id).map((msg) => ({ msg, sealed: false }));
  }

  did(msg) {
    this.w.said.push([this.n, [...msg].map((b) => b.toString(16).padStart(2, '0')).join('')]);
    return this.answerOf(msg);
  }

  code(id, len, c) {
    const r = new Uint8Array(len);
    put16(r, 0, c);
    return [{ exact: true, msg: message(id, r) }];
  }

  answerOf(raw) {
    const w = this.w;
    const { id, body } = parseMessage(raw);
    if (id === MSG.FILE_INIT || (id === MSG.ANSWER && body[0] === A.INSTALL)) {
      w.begun.push({ id, program: w.program, name: w.dev?.name, model: w.model, battery: w.battery, charging: w.charging });
    }
    if (id === MSG.FILE_INIT) this.begins = true;
    if (w.program === 'jbm') {
      if (id === MSG.IMAGE_PACKET && !this.image) return this.code(MSG.IMAGE_PACKET_RSP, 2, ERR.UNEXPECT_STATE);
      if ([MSG.FILE_INIT, MSG.INIT_EXT, MSG.IMAGE_END, MSG.ABORT].includes(id)) this.image = false;
    }
    const no = w.faults.refuse;
    if (no?.id === id && (no.seen = (no.seen ?? 0) + 1) === (no.nth ?? 1)) return this.refuse(id, no.code);
    if (w.program === 'stock') return this.stock(id, body);
    switch (id) {
    case MSG.DEVICE_INFO: return [{ exact: true, msg: this.info() }];
    case MSG.VIEW_GET:
      if (w.program !== 'jbm') return [];
      return [{ exact: true, msg: viewMessage(w.view()) }];
    case MSG.ANSWER: return this.code(MSG.ANSWER_RSP, 2, w.answer(body[0], body[1]));
    case MSG.INIT_EXT:
      // From the menu, JBM's own update: only on the charger with 50%
      if (w.program === 'jbm' && !w.taking && w.v.screen === S.MENU && w.powerWhy()) {
        w.log.push('the new JBM refused: power');
        return this.code(MSG.INIT_EXT_RSP, 12, ERR.USER_REJECT);
      }
      break;
    case MSG.ABORT:
      w.log.push('abort');
      // Sent back to the menu first, the Stop: stopped, no failure
      if (w.stop && [S.RECEIVING, S.RECEIVING_SELF].includes(w.v.screen)) w.toMenu();
      else if (w.v.screen === S.RECEIVING) w.toMenu('JanusOS did not all come in.');
      else if (w.v.screen === S.RECEIVING_SELF) w.toMenu('The new JBM did not all come in.');
      return [];
    case MSG.BACKUP_INFO: {
      // The pages the page reads, as dfu/backup.c takes them: the whole chip without
      const chip = w.nand.pagesPerBlock * w.nand.blocks;
      const size = body.length >= 8 ? u32(body, 4) : 0;
      const from = size ? Math.min(Math.floor(u32(body, 0) / NAND.pageSize), chip) : 0;
      const end = size ? Math.min(Math.ceil((u32(body, 0) + size) / NAND.pageSize), chip) : chip;
      w.range = { from, count: end - from };
      if (size) w.log.push(`backup range ${from} +${end - from}`);
      break;
    }
    case MSG.BACKUP_READ:
      if (w.v.screen !== S.BACKING_UP) return this.notReady(u32(body, 0));
      w.log.push(`backup read from ${u32(body, 0)}`);
      w.v.percent = w.range?.count ? Math.min(100, Math.floor((Math.max(0, u32(body, 0) - w.range.from) * 100) / w.range.count)) : 0;
      w.v.seq++;
      w.push();
      return this.read(u32(body, 0), u32(body, 4));
    case MSG.BACKUP_END:
      w.log.push(`backup end ${body[0]}`);
      if (w.v.screen === S.BACKING_UP) this.w.clock.setTimeout(() => w.toMenu(ENDED[body[0]]), 50);
      return [{ exact: true, msg: message(MSG.BACKUP_END_RSP, new Uint8Array(2)) }];
    case MSG.IMAGE_START: {
      w.self = body[9] === IMG.JBM;
      w.ram = body[9] === IMG.RAM;
      const r = super._answer({ id, body });
      // Its place erased first, a block at a time, then the answer
      w.show(S.ERASING, { total: ERASE_BLOCKS });
      const step = (n) => {
        if (!this.up) return;
        if (w.stop) {
          this.out(this.code(MSG.IMAGE_START_RSP, 4, ERR.USER_REJECT));
          return w.toMenu();
        }
        if (n < ERASE_BLOCKS) {
          w.v.done = n + 1;
          w.v.seq++;
          w.push();
          return this.w.clock.setTimeout(() => step(n + 1), ERASE_MS);
        }
        w.show(w.self ? S.RECEIVING_SELF : S.RECEIVING);
        this.image = true;
        this.out(r);
      };
      this.w.clock.setTimeout(() => step(0), ERASE_MS);
      return [];
    }
    case MSG.IMAGE_PACKET: {
      // At a safe point: the package stopped, as the page sent the watch back to its menu
      if (w.stop) {
        w.log.push('stopped at a packet');
        this.image = false;
        w.toMenu();
        return this.code(MSG.IMAGE_PACKET_RSP, 2, ERR.USER_REJECT);
      }
      const r = super._answer({ id, body });
      const c = this.cur;
      // The page's packets as SiFli's first version numbers them (src/sender.js)
      const pct = Math.floor((u16(body, 2) * 100) / c.packets);
      if (pct !== w.v.percent) {
        w.v.percent = pct;
        w.v.seq++;
        w.push();
      }
      return r;
    }
    case MSG.TRANSMISSION_END: {
      const r = super._answer({ id, body });
      w.taking = false;
      if (w.self) {
        w.log.push('JBM in');
        w.show(S.TRYING_SELF);
        this.w.clock.setTimeout(() => {
          w.version = w.selfVersion;
          w.restart('jbm');
          w.renewed('jbm');
        }, 300);
        return r;
      }
      if (w.ram) {
        w.log.push('RAM in');
        this.w.clock.setTimeout(() => w.restart('janus', undefined, undefined, true), 300);
        return r;
      }
      w.log.push('JanusOS in');
      if (w.newVersion) w.janusVersion = w.newVersion;
      w.show(S.VERIFYING);
      this.w.clock.setTimeout(() => w.show(S.TRYING), 200);
      this.w.clock.setTimeout(() => {
        w.installed = true;
        w.broken = false;
        w.restart('janus');
        w.renewed('janus');
      }, 400);
      return r;
    }
    case MSG.REBOOT:
      // JanusOS's: into JBM's menu, or itself again
      if (w.program === 'janus' && body[0] <= 1) {
        w.log.push(`reboot ${body[0]}`);
        this.w.clock.setTimeout(() => w.restart(body[0] === 1 ? 'jbm' : 'janus'), 50);
        return this.code(MSG.REBOOT_RSP, 2, ERR.NONE);
      }
      return this.code(MSG.REBOOT_RSP, 2, ERR.NOT_READY);
    case MSG.SHELL_RUN:
      if (w.program !== 'janus' || !(w.usage || w.shell)) return [];
      return [{ exact: true, msg: w.usage ? w.usage.result(body) : shellResult('', body) }];
    default: break;
    }
    return super._answer({ id, body });
  }

  /*
   * The watch's own firmware: SiFli's messages alone. A package left half done, its link still up
   * and no ABORT, has it refuse the next one
   */
  stock(id, body) {
    const w = this.w;
    if (id === MSG.ABORT) {
      w.log.push('abort');
      w.half = false;
      return [];
    }
    if (id === MSG.FILE_INIT && w.half) return this.refuse(id, ERR.UNEXPECT_STATE);
    if (id === MSG.FILE_INIT) w.half = true;
    if (id < MSG.IMAGE_START || id > MSG.ABORT) return [];
    if (id === MSG.TRANSMISSION_END) {
      w.half = false;
      w.log.push('JBM in');
      w.restarting = true;
      w.clock.setTimeout(() => w.restart('jbm'), 1000);
    }
    return super._answer({ id, body });
  }

  // SiFli's refusal of message id, and what JBM then does
  refuse(id, code) {
    const w = this.w;
    w.log.push(`refused message ${id} with ${code}`);
    if (id === MSG.IMAGE_PACKET) this.image = false;
    const [rsp, len, one] = { [MSG.FILE_INIT]: [MSG.FILE_INIT_RSP, 12], [MSG.INIT_EXT]: [MSG.INIT_EXT_RSP, 12],
      [MSG.IMAGE_START]: [MSG.IMAGE_START_RSP, 4], [MSG.IMAGE_PACKET]: [MSG.IMAGE_PACKET_RSP, 2],
      [MSG.IMAGE_END]: [MSG.IMAGE_END_RSP, 2], [MSG.TRANSMISSION_END]: [MSG.END_IND, 1, true],
      [MSG.ANSWER]: [MSG.ANSWER_RSP, 2], [MSG.REBOOT]: [MSG.REBOOT_RSP, 2],
      [MSG.BACKUP_INFO]: [MSG.BACKUP_INFO_RSP, 32], [MSG.BACKUP_END]: [MSG.BACKUP_END_RSP, 2],
      [MSG.DEVICE_INFO]: [MSG.DEVICE_INFO_RSP, 4], [MSG.BACKUP_READ]: [MSG.BACKUP_READ_DONE, 8] }[id];
    if (w.program === 'jbm') {
      if (id === MSG.INIT_EXT && w.taking) w.show(S.WAITING, { why: 'The package is not JanusOS.' });
      else if ([MSG.IMAGE_PACKET, MSG.IMAGE_END, MSG.TRANSMISSION_END, MSG.IMAGE_START].includes(id)) {
        w.toMenu(w.self ? 'The new JBM did not all come in.' : id === MSG.IMAGE_END ? 'JanusOS did not check out.' : 'JanusOS did not all come in.');
      }
    }
    if (one) return [{ exact: true, msg: message(rsp, Uint8Array.of(code)) }];
    return this.code(rsp, len, code);
  }

  notReady(first) {
    const d = new Uint8Array(8);
    put16(d, 0, ERR.NOT_READY);
    put32(d, 4, first);
    return [{ exact: true, msg: message(MSG.BACKUP_READ_DONE, d) }];
  }

  // Pages as model.mjs makes them, page 0 the ftab
  read(first, count) {
    const nand = this.opts.nand;
    count = Math.min(count, nand.pagesPerBlock, nand.pagesPerBlock * nand.blocks - first);
    const out = [];
    for (let i = first; i < first + count; i++) {
      const data = new Uint8Array(nand.pageSize).fill(0xff);
      if (i === 0) data.set(ftab(this.w.own.layout, this.w.takenOver, this.w.places));
      else for (let k = 0; k < data.length; k += 64) data[k] = i & 0xff;
      const spare = new Uint8Array(nand.spareSize).fill(0xff);
      const b = new Uint8Array(16 + data.length + spare.length);
      put32(b, 0, i);
      put16(b, 6, data.length); put16(b, 8, spare.length);
      b.set(data, 16); b.set(spare, 16 + data.length);
      put32(b, 12, crc32(b.subarray(16)));
      out.push({ exact: true, msg: message(MSG.BACKUP_PAGE, b) });
    }
    const d = new Uint8Array(8);
    put32(d, 4, first + count);
    out.push({ exact: true, msg: message(MSG.BACKUP_READ_DONE, d) });
    return out;
  }

  info() {
    const w = this.w;
    const b = deviceInfoMessage(true, w.program === 'janus', w.program === 'janus' ? null :
      { ...w.own, parts: w.takenOver ? [] : partsOf(w.own.layout) }, w.program === 'janus' ? w.version : '').slice(4);
    const str = (o, n, t) => { b.fill(0, o, o + n); for (let i = 0; i < t.length; i++) b[o + i] = t.charCodeAt(i); };
    const version = w.program === 'janus' ? `JanusOS ${w.janusVersion}${w.fromRam ? '+ram' : ''}` : `Janus Boot Manager ${w.version}`;
    // JanusOS says the watch it was built for, JBM the one it finds
    str(4, 24, w.program === 'janus' ? w.janusFor : w.knows ? w.model : 'unknown');
    str(28, 32, version.slice(0, 31));
    str(349, 48, version);
    b[60] = 3; b.set(NAND.id, 61);
    // A JanusOS from before the session does not say which table is in effect
    const t = w.program === 'janus' && w.before.includes('janus') ? new Uint8Array(0) : ftab(w.own.layout, w.takenOver, w.places);
    b.fill(0, 72, 332);
    put16(b, 70, t.length); b.set(t, 72);
    b.fill(0, 332, 349);
    if (w.program !== 'janus') {
      [w.nand.pageSize, w.nand.spareSize, w.nand.pagesPerBlock, w.nand.blocks].forEach((v, i) => put32(b, 332 + 4 * i, v));
      b[348] = w.ramLoad ? 1 : 0;
    }
    if (w.gate) b[348] |= 4 | (w.moves || w.fromRam ? 8 : 0);
    return message(MSG.DEVICE_INFO_RSP, b);
  }

}

// A Web Bluetooth device and its one characteristic: the watch's own firmware is one, JBM and
// JanusOS another
class Device extends EventTarget {
  constructor(w, which) {
    super();
    this.w = w;
    this.which = which;
    this.id = `fake-${which}`;
    const dev = this;
    this.ch = new (class extends EventTarget {
      async startNotifications() {}
      async stopNotifications() {}
      async writeValueWithoutResponse(b) { await dev.link.write(new Uint8Array(b.buffer ?? b, b.byteOffset ?? 0, b.byteLength)); }
    })();
    this.gatt = {
      connected: false,
      connect: async () => {
        const { slow } = w.faults;
        // Undone while it is under way it fails, as Chrome's does
        await new Promise((r, no) => {
          this.undo = () => no(new Error('Connection attempt aborted'));
          w.clock.setTimeout(r, ++w.connects === slow?.at ? slow.ms : 100);
        });
        this.undo = null;
        if (w.clock.now() < w.staleUntil) throw new Error('GATT Error Unknown.');
        if (!w.reachable || w.dev !== this) throw new Error('Bluetooth Device is no longer in range.');
        this.open();
        return { getPrimaryService: async () => ({ getCharacteristic: async () => this.ch }) };
      },
      disconnect: () => {
        this.undo?.();
        this.undo = null;
        this.drop();
      },
    };
    if (w.adverts) {
      this.watchAdvertisements = async ({ signal }) => {
        const look = () => {
          if (signal.aborted) return;
          if (w.reachable && w.dev === this) this.dispatchEvent(new Event('advertisementreceived'));
          w.clock.setTimeout(look, 200);
        };
        w.clock.setTimeout(look, 200);
      };
    }
  }

  // The chooser has the name the watch goes by now; a stock name as BlueZ has it, no space at its end
  get name() {
    if (this.which === 'stock') return this.w.own.name.trimEnd();
    if (this.which.startsWith('ram')) return 'JanusOS';
    if (this.which === 'jbm' || (this.w.moves && this.which === 'janus')) return this.which === 'jbm' ? 'Janus Boot Manager' : 'JanusOS';
    return this.w.program === 'janus' ? 'JanusOS' : 'Janus Boot Manager';
  }

  open() {
    this.link = new Link(this.w);
    this.w.link = this.link;
    this.link.onNotify = (f) => {
      const ev = new Event('characteristicvaluechanged');
      this.ch.value = new DataView(f.buffer, f.byteOffset, f.byteLength);
      Object.defineProperty(ev, 'target', { value: this.ch });
      this.ch.dispatchEvent(ev);
    };
    this.gatt.connected = true;
    this.w.log.push('connected');
  }

  drop() {
    if (!this.gatt.connected) return;
    this.gatt.connected = false;
    this.link.up = false;
    this.link.session?.lost();
    this.w.log.push('link lost');
    this.w.lost();
    if (!this.dead) this.dispatchEvent(new Event('gattserverdisconnected'));
  }
}

// What a page's navigator.bluetooth is over the watch w. A page loaded again has its own
export function radio(w) {
  const devices = { stock: new Device(w, 'stock'), jbm: new Device(w, 'jbm'), janus: new Device(w, 'janus') };
  const r = {
    devices,
    // The JanusOS of the n-th start from RAM
    ram: (n) => devices[`ram${n}`] ??= new Device(w, `ram${n}`),
    // The page gone: its link with it, and nothing more heard by it
    dispose(staleMs = 0) {
      for (const d of Object.values(devices)) {
        d.dead = true;
        d.drop();
      }
      w.staleUntil = w.clock.now() + staleMs;
    },
    bluetooth: {
      requestDevice: async () => {
        w.log.push('chooser');
        if (!w.reachable) throw Object.assign(new Error('User cancelled the requestDevice() chooser.'), { name: 'NotFoundError' });
        w.granted.add(w.dev.id);
        w.picked.push(w.dev.id);
        return w.dev;
      },
      getDevices: async () => Object.values(devices).filter((d) => w.granted.has(d.id)),
    },
  };
  if (w.noDevices) delete r.bluetooth.getDevices;
  w.radio = r;
  return r;
}

export { Watch };

export { SERVICE };
