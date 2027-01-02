// SPDX-License-Identifier: GPL-3.0-only
/*
 * Copyright (c) 2026 Troy Mitchell <me@troy-y.org>
 *
 * The movement of a second of light, services/health/align.c: the watch's file and its test,
 * tests/heart_align/main.c, built and run on this machine.
 */
import assert from 'node:assert/strict';
import { spawnSync } from 'node:child_process';
import { join } from 'node:path';
import test from 'node:test';

import { ROOT, withDir } from '../src/replay-host.js';

test('the movement goes to the light it was made at, whatever the batches are', () => withDir((dir) => {
  const tool = join(dir, 'align');
  const built = spawnSync(process.env.CC ?? 'cc', ['-std=gnu11', '-O2', '-Wall', '-Wextra', '-Werror', '-I', join(ROOT, 'services'),
    join(ROOT, 'tests/heart_align/main.c'), join(ROOT, 'services/health/align.c'), '-o', tool], { encoding: 'utf8' });
  assert.equal(built.status, 0, built.stderr);
  const run = spawnSync(tool, [], { encoding: 'utf8' });
  assert.equal(run.stdout, '0 failure(s)\n');
  assert.equal(run.status, 0);
}));
