// SPDX-License-Identifier: GPL-3.0-only
/*
 * Copyright (c) 2026 Troy Mitchell <me@troy-y.org>
 *
 * The ways from any watch to what a user came for, and what can go wrong on each, one case each: what
 * user.mjs's go() is given. The cases of a way are counted off a run of it with nothing wrong, so
 * that every message of it is hit, in both directions.
 */
import { ERR, MSG } from '../src/protocol.js';

// Of few pages, so that each message of a backup can be gone through too
const nand = { pagesPerBlock: 4, blocks: 3 };

export const WAYS = {
  'stock': { watch: { program: 'stock' } },
  // Not the first time: the browser has both of the watch's devices from some other day
  'stock-again': { watch: { program: 'stock', granted: ['fake-stock', 'fake-janus'] },
    stored: { 'janus.device.stock': 'fake-stock', 'janus.device.janus': 'fake-janus' } },
  'takeover': { watch: {} },
  'backup': { watch: { nand }, goal: { backup: true } },
  'update': { watch: { program: 'janus', takenOver: true, installed: true } },
  'repair': { watch: { takenOver: true, installed: true, broken: true } },
  'self-update': { watch: { takenOver: true, installed: true }, goal: { self: true } },
  'ram': { watch: { takenOver: true, installed: true }, goal: { ram: true } },
};

const range = (n) => Array.from({ length: n }, (_, i) => i + 1);

const ANSWERED = ['DEVICE_INFO', 'FILE_INIT', 'INIT_EXT', 'IMAGE_START', 'IMAGE_PACKET', 'IMAGE_END', 'TRANSMISSION_END',
  'ANSWER', 'REBOOT', 'BACKUP_INFO', 'BACKUP_READ', 'BACKUP_END'];

// The cases of a way with something wrong at each message: run is the one with nothing wrong, o another way's than WAYS'
export function* faults(way, run, o = WAYS[way]) {
  const w = (name, faults, more) => [`${way}: ${name}`, { ...o, ...more, watch: { ...o.watch, faults } }];
  yield w('nothing wrong', {});
  for (const n of range(run.came)) {
    yield w(`link lost at message ${n}`, { dropAtWrite: n });
    yield w(`stop at message ${n}`, {}, { stopAt: n });
    yield w(`reload at message ${n}`, {}, { reloadAt: n });
  }
  for (const n of range(run.went)) {
    yield w(`link lost at answer ${n}`, { dropAtAnswer: n });
    yield w(`answer ${n} twice`, { twice: n });
  }
  for (const m of ANSWERED) {
    for (const code of [ERR.NOT_READY, ERR.USER_REJECT]) yield w(`${m} refused, ${code}`, { refuse: { id: MSG[m], code, nth: 1 } });
  }
}
