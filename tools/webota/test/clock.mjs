// SPDX-License-Identifier: GPL-3.0-only
/*
 * Copyright (c) 2026 Troy Mitchell <me@troy-y.org>
 *
 * Time of the tests' own: timers go off in order, at once, and only when nothing is left to do
 * before them. An install of minutes takes milliseconds, and two runs of the same thing come out
 * the same to the millisecond, which is what plain.mjs rests on.
 *
 * Timers belong to a realm: a page's all go with it when it is reloaded, the watch's stay.
 */
const turn = () => new Promise((r) => setImmediate(r));

export class Clock {
  constructor() {
    this.t = 0;
    this.timers = [];
    this.count = 0;
    this.holding = 0;
  }

  // Set timers of its own, all dropped by kill()
  realm() {
    const realm = {
      dead: false,
      now: () => this.t,
      setTimeout: (fn, ms = 0, ...args) => {
        const timer = { at: this.t + Math.max(0, Math.round(Number(ms) || 0)), n: ++this.count, fn, args, realm };
        timer.unref = () => timer;
        if (!realm.dead) this.timers.push(timer);
        return timer;
      },
      clearTimeout: (timer) => {
        const i = this.timers.indexOf(timer);
        if (i >= 0) this.timers.splice(i, 1);
      },
      kill: () => {
        realm.dead = true;
        this.timers = this.timers.filter((x) => x.realm !== realm);
      },
    };
    return realm;
  }

  // Real work, as an import or a cipher: no timer goes off before p has settled
  async hold(p) {
    this.holding++;
    try {
      return await p;
    } finally {
      this.holding--;
    }
  }

  // All that can be done now, done
  async settle() {
    do await turn(); while (this.holding);
  }

  // Goes on until cond() holds, or ms of the clock's time have gone by; whether it held
  async until(cond, ms) {
    const end = this.t + ms;
    for (;;) {
      await this.settle();
      if (cond()) return true;
      let next = null;
      for (const x of this.timers) if (!next || x.at < next.at || (x.at === next.at && x.n < next.n)) next = x;
      if (!next || next.at > end) {
        this.t = end;
        return false;
      }
      this.timers.splice(this.timers.indexOf(next), 1);
      this.t = next.at;
      next.fn(...next.args);
    }
  }

  async pass(ms) { await this.until(() => false, ms); }
}

// The clock of the machine, in the place of a realm's
export const realClock = {
  now: () => Date.now(),
  setTimeout: (fn, ms) => setTimeout(fn, ms),
  clearTimeout: (t) => clearTimeout(t),
};
