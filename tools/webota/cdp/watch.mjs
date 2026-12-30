// SPDX-License-Identifier: GPL-3.0-only
/*
 * Copyright (c) 2026 Troy Mitchell <me@troy-y.org>
 *
 * A watch reached through the web page that is open and connected in a Chrome with DevTools, as
 * walk.mjs leaves it: for the tools that give its shell many lines (../replay.mjs,
 * ../motion-record.mjs).
 */
import { openPage, sleep } from './cdp.mjs';

/*
 * Do fn(run) with run(lines), which gives what each line did, as shell.js's runCommand(); a page busy
 * with a task of its own is waited for. name is what the page calls the task.
 */
export async function withWatch(port, name, fn) {
  const page = await openPage(port).catch((e) => { throw new Error(`no page in a Chrome with DevTools on port ${port}: ${e.message ?? 'refused'}`); });
  const run = async (lines) => {
    for (;;) {
      try {
        return await page.evaluate(`janusPage.runLines(${JSON.stringify(name)}, ${JSON.stringify(lines)})`);
      } catch (e) {
        if (!/busy: /.test(e.message)) throw e;
        await sleep(500);
      }
    }
  };
  try {
    return await fn(run);
  } finally {
    page.close();
  }
}

// A line that is written over by the next one, on a terminal
export function counter(what) {
  if (!process.stderr.isTTY) return () => {};
  return (n, of) => process.stderr.write(`\r${what} ${n} of ${of}${n === of ? '\n' : ''}`);
}
