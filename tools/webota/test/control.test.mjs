// SPDX-License-Identifier: GPL-3.0-only
/*
 * Copyright (c) 2026 Troy Mitchell <me@troy-y.org>
 *
 * Restarting the program against the stand-in watch: as JanusOS takes it, and as the
 * JBM, which takes none, refuses it.
 */
import assert from 'node:assert/strict';

import { REBOOT, reboot } from '../src/control.js';
import { atBoth } from './both.mjs';
import { ModelLink } from './model.mjs';

atBoth('restarted, into itself or JBM', async (link) => {
  const l = new ModelLink(244, { device: 'janus' });
  const on = await link(l);
  await reboot(on, REBOOT.AGAIN);
  await reboot(on, REBOOT.JBM);
  assert.deepEqual(l.reboots, [REBOOT.AGAIN, REBOOT.JBM]);
});

atBoth('refused by a program that takes none, or for a place it does not go', async (link) => {
  await assert.rejects(reboot(await link(new ModelLink(244)), REBOOT.AGAIN), /code 4/);
  await assert.rejects(reboot(await link(new ModelLink(244, { device: 'janus' })), 7), /code 2/);
});
