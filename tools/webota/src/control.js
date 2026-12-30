// SPDX-License-Identifier: GPL-3.0-only
/*
 * Copyright (c) 2026 Troy Mitchell <me@troy-y.org>
 *
 * The program on the watch told what to do (dfu/control.c): restarted, into itself
 * again or into JBM's menu.
 */
import { DfuError, ERR, Endpoint, MSG, u16 } from './protocol.js';

export const REBOOT = { AGAIN: 0, JBM: 1 };

/*
 * Ask the watch to restart into REBOOT.*: resolves once it took it, the link then going a
 * moment later; throws with the program's code if it did not
 */
export async function reboot(link, into, opts = {}) {
  const ep = new Endpoint(link, { timeoutMs: opts.timeoutMs ?? 5000, log: opts.log });
  const r = await ep.request(MSG.REBOOT, Uint8Array.of(into), MSG.REBOOT_RSP);
  const code = u16(r.body, 0);
  if (code !== ERR.NONE) throw new DfuError('the watch did not restart', code);
}
