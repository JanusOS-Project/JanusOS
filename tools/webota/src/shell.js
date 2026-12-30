// SPDX-License-Identifier: GPL-3.0-only
/*
 * Copyright (c) 2026 Troy Mitchell <me@troy-y.org>
 *
 * The watch's command line, a development build's (dfu/shell.c, shell): a line
 * run as the program's shell runs it, and what it printed. A release build has none, and says
 * so: code 4.
 */
import { DfuError, Endpoint, ERR, MSG, u16, u32 } from './protocol.js';

// The longest line the watch takes
export const LINE_MAX = 255;

// SHELL_RESULT's body: { ret, cut, output }, or null from a program without a shell
export function parseResult(b) {
  if (b.length < 8 || u16(b, 0) !== ERR.NONE) return null;
  return { ret: u32(b, 2) | 0, cut: !!b[6], output: new TextDecoder().decode(b.subarray(8)) };
}

/*
 * Run line on the watch: { ret, cut, output }, ret the command's own return, 0 if it went well;
 * throws with the program's code if it has no shell, or will not take the line
 */
export async function runCommand(link, line, opts = {}) {
  const bytes = new TextEncoder().encode(line);
  if (!bytes.length || bytes.length > LINE_MAX) throw new DfuError(`a line is 1 to ${LINE_MAX} bytes`);
  const ep = new Endpoint(link, { timeoutMs: opts.timeoutMs ?? 10000, log: opts.log });
  const r = await ep.request(MSG.SHELL_RUN, bytes, MSG.SHELL_RESULT);
  const res = parseResult(r.body);
  if (!res) {
    const code = u16(r.body, 0);
    throw new DfuError(code === ERR.NOT_READY ? 'the watch has no command line (a development build has)' :
      'the watch did not take the line', code);
  }
  return res;
}
