// SPDX-License-Identifier: GPL-3.0-only
/*
 * Copyright (c) 2026 Troy Mitchell <me@troy-y.org>
 *
 * The power diary of a development JanusOS (docs/architecture/power-usage.md), read whole over
 * the watch's command line, as plain data: what the page shows, saves and usage.mjs reads again.
 * It keeps the watch's own times and counts; what they say is usage-report.js's.
 *
 * The watch goes on while it is read. Its oldest rows may go before they are asked for, an hour
 * may end, the link may go: what did not come is said in gaps, problems and stopped, and what
 * came is kept. Columns are found by the names in each table's first line, so a watch may add
 * some, or have them in another order.
 *
 * The diary:
 *   format, read   this format's name, and when it was read (ISO 8601)
 *   summary        parseSummary()'s
 *   names          { app, thread, rate, wait, irq, wake, build }: each { id: name }, a rate's
 *                  name in Hz; wait, irq and wake are the sources of a wake, by one id
 *   hours, apps, threads, wakes, events   the rows, an object each, by the watch's column names;
 *                  wakes is null if the build keeps none. A column it has not is in no row
 *   gaps           [{ table, from, to, why }]: sequence numbers, or hours, that did not come
 *   problems       what else is wrong with it, a sentence each
 *   stopped        why the reading ended before its end, null if it did not
 */
import { DfuError } from './protocol.js';

export const FORMAT = 'janus-usage';
// The version of the watch's report this was written for
export const REPORT_VERSION = 1;
// The bits of an hour's flags
export const FLAG = { LATE: 1, EARLY: 2, NO_CLOCK: 4, UNDER_WAY: 8 };
export const TABLES = ['hours', 'apps', 'threads', 'wakes', 'events'];

// The column each table is asked by
const KEY = { hours: 'seq', apps: 'hour', threads: 'hour', wakes: 'hour', events: 'seq' };
// The tables with rows for each hour
const BY_HOUR = TABLES.filter((t) => KEY[t] === 'hour');
const noNames = () => ({ app: {}, thread: {}, rate: {}, wait: {}, irq: {}, wake: {}, build: {} });
// The columns that are text, whatever they look like
const TEXT = new Set(['kind', 'name']);
// No such command, and not even one line fits an answer (trace/usage.h)
const EINVAL = -22, ENOSPC = -28;

// Whether a time was told by a clock that had been set: before 2020 none had
const clocked = (utc) => utc >= 1577836800 && utc < 2 ** 32;

// How long the panel showed nothing in a record, in ms
export const darkMs = (h) => Math.max((h.span_ms ?? 0) - (h.lit_ms ?? 0), 0);

/*
 * Whether a record must have rows in a table by hour, so that none means they are gone: a thread
 * always runs, a lit screen shows some app, and the clock's minute wakes a dark watch
 */
export function owes(table, h) {
  return table === 'threads' || (table === 'apps' ? h.lit_ms > 0 : darkMs(h) >= 120000);
}

// ---- the answers

// "12-345", or with anything else between: the first sequence number, and the one past the last
function range(s) {
  const m = /^(\d+)\D+(\d+)$/.exec(s ?? '');
  return m && { first: Number(m[1]), end: Number(m[2]) };
}

// The answer to "usage", or null if it is not one
export function parseSummary(text) {
  const kv = new Map();
  for (const word of text.trim().split(/\s+/)) {
    const at = word.indexOf('=');
    if (at > 0) kv.set(word.slice(0, at), word.slice(at + 1));
  }
  const hours = range(kv.get('hours')), events = range(kv.get('events'));
  if (!hours || !events) return null;
  const num = (k) => (/^-?\d+$/.test(kv.get(k) ?? '') ? Number(kv.get(k)) : null);
  return {
    version: num('version'), session: num('session'), utc: num('utc'), offset: num('offset'),
    hours, events, pending: num('pending'), errors: num('errors'),
    sources: (kv.get('sources') ?? '').split('+').filter(Boolean), text: text.trim(),
  };
}

/*
 * A table: { columns, rows, bad }, bad the lines that are no row of it; null without a first line
 * that names the column need. cut: the watch had more to say than an answer holds, and its last
 * line may be half a line. A comma past the last column is the last column's own, as in a name.
 */
export function parseTable(text, need, cut = false) {
  const lines = text.split('\n').map((l) => l.replace(/\r$/, ''));
  const tail = lines.pop();
  if (tail && !cut) lines.push(tail);
  const columns = (lines.shift() ?? '').split(',');
  if (!columns.includes(need)) return null;
  const rows = [];
  let bad = 0;
  for (const line of lines) {
    if (!line) continue;
    const cells = line.split(',');
    if (cells.length > columns.length) cells.push(cells.splice(columns.length - 1).join(','));
    const row = Object.fromEntries(cells.map((c, i) =>
      [columns[i], !TEXT.has(columns[i]) && /^-?\d+$/.test(c) ? Number(c) : c]));
    if (cells.length < columns.length || !Number.isFinite(row[need])) bad++;
    else rows.push(row);
  }
  return { columns, rows, bad };
}

// ---- the reading

// The link gone, or no answer: apart from a mistake in here, which is not to pass for one
class Stopped extends Error {}

/*
 * Ask whether there is a diary: its summary, or null. run is a function that runs a line on the
 * watch, as runCommand() does: { ret, output, cut }
 */
export async function askUsage(run) {
  const r = await run('usage');
  return r.ret ? null : parseSummary(r.output);
}

/**
 * Read the whole diary. Throws only if there is none, or the first question gets no answer;
 * after that what came is returned, whatever happens.
 *
 * @param run   as askUsage()'s
 * @param opts  onProgress(done, total, what): rows of what there is to ask for; now: a Date
 */
export async function readUsage(run, opts = {}) {
  const summary = await askUsage(run);
  if (!summary) throw new DfuError('the watch keeps no power diary');
  const d = {
    format: FORMAT, read: (opts.now ?? new Date()).toISOString(), summary,
    names: noNames(),
    hours: [], apps: [], threads: [], wakes: [], events: [], gaps: [], problems: [], stopped: null,
  };
  if (summary.version !== REPORT_VERSION) {
    d.problems.push(`The report is version ${summary.version ?? 'unknown'}, and this page knows version ${REPORT_VERSION}: some of it may be read wrong.`);
  }
  if (summary.errors) d.problems.push(`The watch failed ${summary.errors} times to store its diary: a restart may have lost some of it.`);

  // The reading's length in rows, all of an hour's in one table counted as one
  const hours = summary.hours.end - summary.hours.first;
  const total = (1 + BY_HOUR.length) * hours + summary.events.end - summary.events.first;
  let before = 0;
  const progress = (n, what) => opts.onProgress?.(Math.min(before + n, total), total, what);

  const ask = async (line) => {
    try {
      return await run(line);
    } catch (e) {
      throw new Stopped(e.message);
    }
  };
  const gap = (table, from, to, why) => d.gaps.push({ table, from, to, why });

  /*
   * The first number after n that is still there, n itself gone; null if none is. The summary
   * tells it for hours and events. The rows of an hour in the other tables can go before the hour
   * does, which nothing tells: those left are the newest, so it is looked for by halves.
   */
  async function firstLeft(table, n, end) {
    if (KEY[table] === 'seq') {
      const s = await ask('usage');
      const first = s.ret ? null : parseSummary(s.output)?.[table].first;
      return first > n ? first : null;
    }
    let gone = n, left = end;
    while (left - gone > 1) {
      const mid = Math.floor((gone + left) / 2);
      if ((await ask(`usage ${table} ${mid}`)).ret) gone = mid;
      else left = mid;
    }
    return left < end ? left : null;
  }

  // Where each table's reading is, for what is missing if it stops: the next number, and the end
  const at = { hours: [summary.hours.first, summary.hours.end], events: [summary.events.first, summary.events.end] };

  // Page through a table from the number from on; end is past the last one known to be there
  async function read(table) {
    const key = KEY[table];
    const byHour = key === 'hour';
    const [from, end] = at[table];
    let n = from;
    let bad = 0;
    for (;;) {
      at[table][0] = n;
      progress(n - from, table);
      const r = await ask(`usage ${table} ${n}`);
      if (r.ret) {
        // A build that keeps no such table does not know the command
        if (table === 'wakes' && r.ret === EINVAL && !d.wakes.length) {
          d.wakes = null;
          break;
        }
        // Past the last row, which an answer without a row says as well
        if (n >= end) break;
        if (r.ret === ENOSPC) {
          gap(table, n, n, 'too long for an answer');
          n++;
          continue;
        }
        const next = await firstLeft(table, n, end);
        if (next === null) {
          gap(table, n, end - 1, `"usage ${table} ${n}" returned ${r.ret}`);
          break;
        }
        gap(table, n, next - 1, 'overwritten');
        n = next;
        continue;
      }
      const t = parseTable(r.output, key, r.cut);
      if (!t) {
        // Nothing at all is no row; anything else is not a table
        if (r.output.trim()) gap(table, n, Math.max(n, end - 1), `the answer to "usage ${table} ${n}" names no column "${key}"`);
        break;
      }
      bad += t.bad;
      let rows = t.rows.filter((x) => x[key] >= n);
      if (byHour && r.cut && rows.length) {
        // The last hour in it may lack rows: asked for again, unless it is all there is
        const last = rows.at(-1)[key];
        if (rows[0][key] !== last) rows = rows.filter((x) => x[key] !== last);
        else gap(table, last, last, 'too long for an answer: only some of it came');
      }
      if (!rows.length) {
        if (!r.cut || n >= end) break;
        gap(table, n, n, 'too long for an answer');
        n++;
        continue;
      }
      for (const row of rows) {
        if (byHour) {
          // An hour may well have no row: no gap
          n = Math.max(n, row.hour);
        } else {
          if (row.seq < n) continue;
          if (row.seq > n) gap(table, n, row.seq - 1, 'not in the answer');
          n = row.seq + 1;
        }
        d[table].push(row);
      }
      if (byHour) n++;
      // The hour under way is the last there is
      if (table === 'hours' && rows.at(-1).flags & FLAG.UNDER_WAY) break;
    }
    if (bad) d.problems.push(`${bad} ${bad === 1 ? 'line' : 'lines'} of the ${table} could not be read.`);
    if (byHour && d[table] && !d.gaps.some((g) => g.table === table)) silentlyGone(table);
    delete at[table];
    before += hours;
  }

  /*
   * The names, and those past the ones told so far as long as new ones come: a full table takes
   * more than an answer, and a watch need not say that it left some out
   */
  async function readNames() {
    let told = 0, more, cut;
    do {
      const r = await ask(told ? `usage names ${told}` : 'usage names');
      const t = r.ret ? null : parseTable(r.output, 'id', r.cut);
      if (!t && !told) {
        d.problems.push(`"usage names" ${r.ret ? `returned ${r.ret}` : 'has no table'}: apps, threads and the rest are shown by number.`);
        return;
      }
      if (!t) break;
      cut = r.cut;
      more = false;
      for (const { kind, id, name } of t.rows) {
        if (!Object.hasOwn(d.names, kind)) continue;
        more ||= !Object.hasOwn(d.names[kind], id);
        d.names[kind][id] = name;
      }
      told += t.rows.length + t.bad;
    } while (more);
    if (cut) d.problems.push('The names did not all fit the watch\'s answer: some apps, threads or others are shown by number.');
  }

  /*
   * The oldest hours without a row of a table that every one of them must have had. A watch may
   * pass over those it has overwritten without an error.
   */
  function silentlyGone(table) {
    const first = d[table][0]?.hour ?? Infinity;
    const lost = d.hours.filter((h) => h.seq < first && !(h.flags & FLAG.UNDER_WAY) && owes(table, h));
    if (lost.length) gap(table, lost[0].seq, lost.at(-1).seq, 'the watch gave none');
  }

  // Of the hours that came: rows without their hour cannot be placed
  const ofHours = () => [d.hours[0]?.seq ?? summary.hours.first, (d.hours.at(-1)?.seq ?? summary.hours.end - 1) + 1];

  try {
    await readNames();
    await read('hours');
    for (const t of BY_HOUR) at[t] = ofHours();
    for (const t of BY_HOUR) await read(t);
    await read('events');
    opts.onProgress?.(total, total, 'done');
  } catch (e) {
    if (!(e instanceof Stopped)) throw e;
    d.stopped = e.message;
    for (const t of BY_HOUR) if (at.hours) at[t] = ofHours();
    for (const t of TABLES) if (at[t] && at[t][0] < at[t][1]) gap(t, at[t][0], at[t][1] - 1, 'the reading stopped');
  }
  return d;
}

/*
 * A diary saved as JSON, read again; throws if the text is something else. What a version of the
 * page to come may add is kept; one saved before the watch told its wakes has none recorded.
 */
export function loadUsage(text) {
  let d;
  try {
    d = JSON.parse(text);
  } catch (e) {
    throw new Error(`not JSON: ${e.message}`);
  }
  if (d?.format !== FORMAT) throw new Error('not a power diary saved by the web page');
  for (const t of TABLES) if (t !== 'wakes' && !Array.isArray(d[t])) throw new Error(`the diary has no ${t}`);
  return { ...d, wakes: Array.isArray(d.wakes) ? d.wakes : null, summary: d.summary ?? {}, names: { ...noNames(), ...d.names },
    gaps: d.gaps ?? [], problems: d.problems ?? [], stopped: d.stopped ?? null };
}

// The name of an app, a thread or a build; its number if the watch did not tell the name
export function nameOf(d, kind, id) {
  return Object.hasOwn(d.names[kind], id) ? String(d.names[kind][id]) : `${kind} ${id}`;
}

// What the watch calls all whose names came after its table of names was full
export const OTHER = 'other';

/*
 * What a source of wakes is: { kind, name }, or null if the watch did not tell its name, or had no
 * room for it. Those without room share one id, whatever their kind.
 */
export function wakeSource(d, id) {
  const kinds = ['wait', 'irq', 'wake'].filter((k) => Object.hasOwn(d.names[k], id));
  if (kinds.length !== 1 || d.names[kinds[0]][id] === OTHER) return null;
  return { kind: kinds[0], name: String(d.names[kinds[0]][id]) };
}

// What did not come, a sentence each, for whoever reads the report
export function shortfalls(d) {
  const out = [];
  if (d.stopped) out.push(`The reading stopped before its end: ${d.stopped}. What had come by then is kept.`);
  const one = { hours: 'hour', events: 'event', apps: 'the apps of hour', threads: 'the threads of hour', wakes: 'the wakes of hour' };
  const many = { hours: 'hours', events: 'events', apps: 'the apps of hours', threads: 'the threads of hours', wakes: 'the wakes of hours' };
  for (const g of d.gaps) {
    out.push(`Missing: ${g.from === g.to ? `${one[g.table]} ${g.from}` : `${many[g.table]} ${g.from} to ${g.to}`} (${g.why}).`);
  }
  return [...out, ...d.problems];
}

// ---- days and hours, by the watch's own clock

// Local time as a Date read by its UTC fields: the zone is the row's, not the browser's
const local = (utc, offset) => new Date((utc + offset * 60) * 1000);

export const localDay = (utc, offset) => local(utc, offset).toISOString().slice(0, 10);
export const localHour = (utc, offset) => local(utc, offset).getUTCHours();
export const localTime = (utc, offset) => local(utc, offset).toISOString().slice(11, 16);

// Whether an hour's time can be placed on a day
export const placed = (h) => !(h.flags & FLAG.NO_CLOCK) && clocked(h.utc);

// The columns of an hour that are not summed when its parts are put together
const KEPT = new Set(['seq', 'utc', 'offset_min', 'flags', 'mv0', 'mv1', 'pct0', 'pct1', 'build']);

/*
 * The parts of an hour, as after a restart, put together: every time and count summed, the
 * battery from the first part to the last, the build the first one's. Each gets day, hour and
 * parts, its rows. An hour that comes twice, as the clock goes back in autumn, stays two: its
 * offset differs. Without a clock a part cannot be told to belong to another.
 */
export function mergeHours(rows) {
  const out = new Map();
  // In the order they were made, which a clock set back does not change
  for (const row of [...rows].sort((a, b) => a.seq - b.seq)) {
    const ok = placed(row);
    const offset = row.offset_min ?? 0;
    const key = ok ? `${Math.floor((row.utc + offset * 60) / 3600)}/${offset}` : `#${row.seq}`;
    const h = out.get(key);
    if (!h) {
      out.set(key, { ...row, day: ok ? localDay(row.utc, offset) : null,
        hour: ok ? localHour(row.utc, offset) : null, parts: [row] });
      continue;
    }
    for (const [k, v] of Object.entries(row)) if (!KEPT.has(k) && typeof v === 'number') h[k] = (h[k] ?? 0) + v;
    // It begins as its first part does, and ends as its last
    h.flags = (h.flags & FLAG.LATE) | (row.flags & ~FLAG.LATE);
    h.mv1 = row.mv1;
    h.pct1 = row.pct1;
    h.parts.push(row);
  }
  return [...out.values()];
}

/*
 * The diary by local days, the oldest first: [{ day, offset, hours, events }], hours as
 * mergeHours() gives them. day is null for what happened before the clock was set. An event has
 * no offset of its own: it is the one of the hour it began in.
 */
export function groupDays(d) {
  const days = new Map();
  const at = (day, offset) => {
    if (!days.has(day)) days.set(day, { day, offset, hours: [], events: [] });
    return days.get(day);
  };
  for (const h of mergeHours(d.hours)) at(h.day, h.offset_min ?? 0).hours.push(h);
  const known = d.hours.filter(placed).sort((a, b) => a.utc - b.utc);
  const offsetAt = (utc) => {
    let o = known[0]?.offset_min ?? d.summary.offset ?? 0;
    for (const h of known) {
      if (h.utc > utc) break;
      o = h.offset_min ?? 0;
    }
    return o;
  };
  for (const e of [...d.events].sort((a, b) => a.utc - b.utc || a.seq - b.seq)) {
    const ok = clocked(e.utc);
    const offset = ok ? offsetAt(e.utc) : 0;
    at(ok ? localDay(e.utc, offset) : null, offset).events.push({ ...e, offset, time: ok ? localTime(e.utc, offset) : null });
  }
  for (const x of days.values()) x.hours.sort((a, b) => a.utc - b.utc || a.seq - b.seq);
  return [...days.values()].sort((a, b) => (a.day === null ? -1 : b.day === null ? 1 : a.day < b.day ? -1 : 1));
}

// ---- as text

// A time in words that keep its size readable: 0 s, 42 s, 3 min 5 s, 48 min, 7 h 5 min
export function duration(ms) {
  const s = Math.round(ms / 1000);
  if (ms > 0 && s === 0) return '<1 s';
  if (s < 60) return `${s} s`;
  if (s < 600) return s % 60 ? `${Math.floor(s / 60)} min ${s % 60} s` : `${s / 60} min`;
  const min = Math.round(s / 60);
  if (min < 60) return `${min} min`;
  return min % 60 ? `${Math.floor(min / 60)} h ${min % 60} min` : `${min / 60} h`;
}

// What turns the screen on: the recorder's numbers (docs/architecture/power-management.md)
const SOURCES = ['something else', 'the crown', 'the lower key', 'a touch', 'a raise of the wrist'];
// What ends it: the timeout after the last input, or the lowered wrist
export const END = { TIMEOUT: 1, WRIST: 2 };

export const litBy = (source) => SOURCES[source] ?? `source ${source}`;
export const inputs = (n) => (n ? `${n} ${n === 1 ? 'input' : 'inputs'}` : 'no input');

// An event in words
export function eventText(d, e) {
  const { kind, detail, extra } = e;
  switch (kind) {
  case 'lit': {
    const end = { [END.TIMEOUT]: 'the timeout', [END.WRIST]: 'the lowered wrist' }[e.end];
    return `Screen on, by ${litBy(detail)}; ${inputs(extra)}${end ? `; ended by ${end}` : ''}`;
  }
  case 'front': return `In front: ${nameOf(d, 'app', detail)}`;
  case 'supply': return `External power ${detail ? 'connected' : 'removed'}, battery at ${extra} mV`;
  case 'start': return `Started, session ${extra}, reset cause ${detail}`;
  case 'clock': return `Clock set ${extra < 0 ? 'back' : 'forward'} by ${duration(Math.abs(extra) * 1000)}`;
  default: return `${kind} ${detail} ${extra}`;
  }
}

// A cell of a CSV file (RFC 4180)
const cell = (v) => (/[",\r\n]/.test(String(v)) ? `"${String(v).replace(/"/g, '""')}"` : String(v));

/*
 * A table as CSV: the watch's columns and values, with the name of what a row is about at the end:
 * its app, thread or build, or the kind and name of a source of wakes. The columns are those of
 * every row, as a watch updated meanwhile may have more
 */
export function toCsv(d, table) {
  const columns = [];
  for (const row of d[table]) for (const k of Object.keys(row)) if (!columns.includes(k)) columns.push(k);
  if (!columns.length) columns.push(KEY[table]);
  const name = {
    hours: columns.includes('build') ? (r) => nameOf(d, 'build', r.build) : null,
    apps: (r) => nameOf(d, 'app', r.app), threads: (r) => nameOf(d, 'thread', r.thread),
    wakes: (r) => Object.values(wakeSource(d, r.source) ?? { name: `source ${r.source}` }).join(' '),
    events: (r) => (r.kind === 'front' ? nameOf(d, 'app', r.detail) : ''),
  }[table];
  const lines = [name ? [...columns, 'name'] : columns];
  for (const r of d[table]) lines.push([...columns.map((k) => r[k] ?? ''), ...(name ? [name(r)] : [])]);
  return lines.map((l) => l.map(cell).join(',')).join('\n') + '\n';
}
