// SPDX-License-Identifier: GPL-3.0-only
/*
 * Copyright (c) 2026 Troy Mitchell <me@troy-y.org>
 *
 * The least of a DevTools protocol client, over Node 22's own WebSocket: a page's target, its
 * commands and events, and expressions evaluated in it as a user's gesture, which the page's
 * Bluetooth chooser needs.
 */
// The first page of the Chrome on port, a new one if it has none
export async function openPage(port = 9333) {
  const list = await (await fetch(`http://127.0.0.1:${port}/json/list`)).json();
  let t = list.find((x) => x.type === 'page');
  if (!t) t = await (await fetch(`http://127.0.0.1:${port}/json/new?about:blank`, { method: 'PUT' })).json();
  const ws = new WebSocket(t.webSocketDebuggerUrl);
  await new Promise((r, j) => { ws.onopen = r; ws.onerror = j; });
  let id = 0;
  const wait = new Map();
  const handlers = [];
  ws.onmessage = (m) => {
    const d = JSON.parse(m.data);
    if (d.id && wait.has(d.id)) {
      const { res, rej } = wait.get(d.id); wait.delete(d.id);
      d.error ? rej(new Error(`${d.error.message} ${d.error.data ?? ''}`)) : res(d.result);
    } else if (d.method) for (const h of handlers) h(d.method, d.params);
  };
  const send = (method, params = {}) => new Promise((res, rej) => {
    const i = ++id; wait.set(i, { res, rej }); ws.send(JSON.stringify({ id: i, method, params }));
  });
  const on = (h) => handlers.push(h);
  // Evaluate an expression in the page, awaiting a promise, as a user's gesture
  const evaluate = async (expr) => {
    const r = await send('Runtime.evaluate', { expression: expr, awaitPromise: true, returnByValue: true, userGesture: true });
    if (r.exceptionDetails) throw new Error(r.exceptionDetails.exception?.description ?? r.exceptionDetails.text);
    return r.result.value;
  };
  return { send, on, evaluate, close: () => ws.close() };
}
export const sleep = (ms) => new Promise((r) => setTimeout(r, ms));
