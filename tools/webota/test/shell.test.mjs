// SPDX-License-Identifier: GPL-3.0-only
/*
 * Copyright (c) 2026 Troy Mitchell <me@troy-y.org>
 *
 * The watch's command line against the stand-in watch: a line run, a command that is not, a
 * line too long, and a build without a shell.
 */
import assert from 'node:assert/strict';

import { LINE_MAX, runCommand } from '../src/shell.js';
import { atBoth } from './both.mjs';
import { ModelLink } from './model.mjs';

atBoth('a line run, its output and return', async (link) => {
  const l = await link(new ModelLink(244));
  assert.deepEqual(await runCommand(l, 'i2c scan i2c1'), { ret: 0, cut: false, output: 'ran: i2c scan i2c1\n' });
  assert.deepEqual(await runCommand(l, 'nosuch'), { ret: -8, cut: false, output: 'nosuch: command not found\n' });
});

atBoth('a long line, in fragments; one too long, or empty, not sent', async (link) => {
  const l = await link(new ModelLink(20));
  const line = 'x'.repeat(LINE_MAX);
  assert.equal((await runCommand(l, line)).output, `ran: ${line}\n`);
  await assert.rejects(runCommand(l, 'x'.repeat(LINE_MAX + 1)), /1 to 255 bytes/);
  await assert.rejects(runCommand(l, ''), /1 to 255 bytes/);
});

atBoth('a build without a command line says so', async (link) => {
  await assert.rejects(runCommand(await link(new ModelLink(244, { shell: 'none' })), 'help'),
    /no command line .*: code 4/);
});
