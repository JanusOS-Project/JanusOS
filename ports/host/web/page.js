// SPDX-License-Identifier: GPL-3.0-only
/*
 * Copyright (c) 2026 Troy Mitchell <me@troy-y.org>
 *
 * The simulator's page. serve.c has the messages to and from it, bridge.c the status, index.html
 * what each control does and shows. The page keeps no state of the watch of its own: a control
 * shows what the firmware last told, and what was just chosen only until the firmware answers.
 *
 * Nothing here touches the document until start(), so that the tests can load it without a
 * browser (tests/scripts/sim_page.mjs).
 */
import { TEXT } from "./text.js";

/* ---------------------------------------------------------------- what a control says */

/*
 * A control's data-send: "LINE; LINE", and between them "wait MS", which with a text behind it is
 * over as soon as that is on the console, and "until MS TEXT", which ends the control's lines if it
 * does not come. {} and {NAME} are filled in from fill.
 */
export function steps(text, fill) {
	return text.split("; ").map(part => {
		const line = part.replace(/\{(\w*)\}/g, (all, name) => fill[name] ?? all);
		const timed = /^(wait|until) (\d+) ?(.*)$/.exec(line);

		return timed ? { [timed[1]]: +timed[2], text: timed[3] } : { send: line };
	});
}

/* "a=1 b=2" as the board tells its values */
export function fields(text) {
	return Object.fromEntries([...text.matchAll(/(\w+)=(\S*)/g)].map(m => [m[1], m[2]]));
}

/* The status as the page uses it: { TOPIC: { FIELD: VALUE } } */
export function values(status) {
	return Object.fromEntries(Object.entries(status.watch ?? {}).map(([k, v]) => [k, fields(v)]));
}

/* "TOPIC.FIELD ..." out of values(), or undefined if the watch has not told all of it */
export function read(watch, from) {
	const all = from.split(" ").map(f => {
		const dot = f.lastIndexOf(".");

		return watch[f.slice(0, dot)]?.[f.slice(dot + 1)];
	});

	return all.includes(undefined) ? undefined : all.join(" ");
}

/* Whether "TOPIC.FIELD=VALUE|VALUE ..." holds */
export function holds(watch, when) {
	return when.split(" ").every(c => {
		const at = c.indexOf("=");

		return c.slice(at + 1).split("|").includes(read(watch, c.slice(0, at)));
	});
}

/* A program has a part of the page if it is the program, and can do the rest: "janus phone" */
export function has(watch, part) {
	const { name, ...can } = watch.program;

	return part.split(" ").every(p => p === name || can[p] === "1");
}

const pad = (n, to = 2) => String(n).padStart(to, "0");

/* The local time of d for time/set_local */
export function localTime(d) {
	return { year: d.getFullYear(), month: d.getMonth() + 1, day: d.getDate(),
		hour: d.getHours(), minute: d.getMinutes(), second: d.getSeconds() };
}

/* data-fill: what a control sends besides its own value; null for nothing to send */
export const FILL = {
	now: () => localTime(new Date()),
	at() {
		const d = new Date($("at").value);

		return isNaN(d) ? null : localTime(d);
	},
};

/* ---------------------------------------------------------------- the connection */

const MSG_FRAME = 1, MSG_LOG = 2, MSG_STATUS = 3;
/* How long the page takes a bridge that said it starts over at its word */
const RESTART_MS = 20000;
/* How long what was chosen is shown without an answer */
const ANSWER_MS = 3000;

const $ = id => document.getElementById(id);
const all = q => [...document.querySelectorAll(q)];
const utf8 = new TextDecoder();

let ws = null, tried = false;
let status = {}, watch = {};
/* When the firmware, or the bridge with it, was last known to start over */
let since = 0, leaving = false;
/*
 * What the page shows: the watch's values, or while it is not connected those it had last, dimmed.
 * Before the first ones it has the form of JanusOS's
 */
let view = { program: { name: "janus", phone: "1" } };
/* What was chosen and not answered yet, by data-from: { value, was, timer } */
const chosen = new Map();

function connected() {
	return ws !== null && ws.readyState === WebSocket.OPEN;
}

/* on, or why not: wait, restart, stuck, off */
function state() {
	const waiting = performance.now() - since < RESTART_MS;

	if (!connected())
		return leaving && waiting ? "restart" : tried ? "off" : "wait";
	if (watch.program && !leaving)
		return "on";
	return waiting ? "restart" : "stuck";
}

function connect() {
	ws = new WebSocket(location.origin.replace(/^http/, "ws") + "/ws");
	ws.binaryType = "arraybuffer";
	ws.onopen = () => {
		tried = true;
		since = performance.now();
		/* The log comes from its start again; the one from before a restart stays above it */
		if (!leaving)
			DO.clear.now();
		leaving = false;
		show();
	};
	ws.onclose = () => {
		tried = true;
		ws = null;
		status = {};
		watch = {};
		letGo();
		const c = $("screen");
		c.getContext("2d").clearRect(0, 0, c.width, c.height);
		show();
		setTimeout(connect, 1000);
	};
	ws.onmessage = e => message(new Uint8Array(e.data));
}

/* The frames are drawn in the order they came, though they decode side by side */
let drawn = Promise.resolve();

function message(m) {
	const body = m.subarray(1);

	if (m[0] === MSG_FRAME) {
		const v = new DataView(m.buffer, m.byteOffset + 1, 8);
		const x = v.getUint16(0, true), y = v.getUint16(2, true);
		const decoded = createImageBitmap(new Blob([m.subarray(9)], { type: "image/png" }));

		/* Only once it is drawn does a frame make room for the next: a slow link slows them */
		drawn = drawn.then(() => decoded).then(img => {
			$("screen").getContext("2d").drawImage(img, x, y);
			img.close();
		}).catch(() => {}).then(() => { if (connected()) ws.send("a"); });
	} else if (m[0] === MSG_LOG) {
		logged(utf8.decode(body));
	} else if (m[0] === MSG_STATUS) {
		status = JSON.parse(utf8.decode(body));
		leaving = status.restarting === true;
		if (leaving || watch.program && !status.watch?.program)
			since = performance.now();
		watch = values(status);
		show();
	}
}

/* ---------------------------------------------------------------- lines to the simulator */

function line(text) {
	const [kind, ...args] = text.split(" ");

	if (!connected())
		return;
	ws.send(text);
	/* The keys on the page move with the watch's, whoever moves them */
	if (kind === "k")
		moved(args[0], args[1] === "down");
	else if (kind === "c")
		roll(+args[0]);
	else
		logLine("> " + (kind === "x" ? args.join(" ") : text), "sent");
}

const sleep = ms => new Promise(done => setTimeout(done, ms));
/* Who waits for a text on the console */
const waiting = new Set();

/* Whether it comes within ms */
function heard(text, ms) {
	return new Promise(done => {
		const w = { text, over(came) { waiting.delete(w); done(came); } };

		waiting.add(w);
		setTimeout(w.over, ms, false);
	});
}

async function play(text, fill) {
	for (const s of steps(text, fill)) {
		if (s.send)
			line(s.send);
		else if (!s.text)
			await sleep(s.wait);
		else if (!await heard(s.text, s.wait ?? s.until) && s.until)
			return;
	}
}

/* What a control shows now: what was chosen, until the watch has told something new */
function shown(from) {
	return chosen.get(from)?.value ?? read(view, from);
}

function choose(from, value, ms) {
	clearTimeout(chosen.get(from)?.timer);
	chosen.set(from, { value, was: read(watch, from),
		timer: ms && setTimeout(() => { chosen.delete(from); show(); }, ms) });
}

/* The control was used: its lines, with its value */
function use(el) {
	const { send, from, add, of, fill } = el.dataset;
	const given = fill ? FILL[fill]() : { "": el.value };

	if (!given)
		return;
	if (of !== undefined || el.type === "number") {
		const range = of ? $(of) : el;
		const to = of ? +shown(from) + +add : Math.round(+el.value);

		given[""] = String(Math.min(+range.max, Math.max(+range.min, to || 0)));
	}
	if (from)
		choose(from, given[""], ANSWER_MS);
	play(send, given);
	show();
}

/* ---------------------------------------------------------------- the page as the watch is */

let ui = "en";
const t = key => TEXT[key][ui];

function show() {
	const now = state(), on = now === "on";

	for (const [from, c] of chosen) {
		if (on && c.timer && read(watch, from) !== c.was) {
			clearTimeout(c.timer);
			chosen.delete(from);
		}
	}
	if (watch.program)
		view = watch;
	document.body.dataset.conn = now;
	set($("conn"), t("conn_" + now));
	set($("version"), "v" + (view.program.version ?? "").replace(/-.*/, ""));
	$("version").hidden = !view.program.version;
	$("version").title = view.program.version ?? "";

	for (const el of all("[data-in], [data-show]")) {
		const { in: part, show: when } = el.dataset;

		if (!when || view.program.version)
			hide(el, part && !has(view, part) || when && !holds(view, when));
	}
	for (const el of all("[data-send], [data-do=crown], [data-do=side], [data-do=command], [data-do=shot], #run, #erase, #keep, #pick, #at"))
		able(el, on || now === "stuck" && "stuck" in el.dataset);
	if (!on) {
		DO.erase.open(false);
		DO.pick.open(false);
	}
	for (const el of all("[data-from]:not([data-add])")) {
		const value = shown(el.dataset.from);

		if (el.type === "radio")
			el.checked = el.value === value;
		else if (!el.matches(":focus") || !el.dataset.typing)
			el.value = value ?? (el.type === "range" ? 0 : "");
	}
	level();
	for (const el of all(".asked b"))
		set(el, pad(read(view, "phone/pairing.number") ?? "", 6).replace(/(...)$/, " $1"));
	$("command").placeholder = t(on ? "command_hint" : "command_off");
	hide($("bad"), on || now === "wait");
	if (!$("bad").hidden) {
		set($("bad").querySelector(".i"), now === "restart" ? "\uF053" : "\uE16F");
		set($("bad").querySelector("b"), t("bad_" + now));
		set($("bad").querySelector(".note"), t("bad_" + now + "_note"));
	}
	over(now);
	size();
}

/* Only what is another, so that a screen reader does not say it again */
function set(el, text) {
	if (el.textContent !== text)
		el.textContent = text;
}

/* The focus of one that goes is passed on to data-next, which has come for it */
function hide(el, gone) {
	const had = el === document.activeElement;

	el.hidden = !!gone;
	if (gone && had && el.dataset.next)
		requestAnimationFrame(() => $(el.dataset.next).focus());
}

/* A control whose value the watch has not told cannot show the truth, and is off */
function able(el, on) {
	const { from, when } = el.dataset;

	el.disabled = !on || from !== undefined && read(watch, from) === undefined ||
		when !== undefined && !holds(watch, when);
}

/* The battery's slider: how far it is filled, and the number beside it */
function level() {
	const el = $("level"), n = +el.value;

	el.style.setProperty("--p", `calc(10px + (100% - 20px) * ${n / 100})`);
	el.classList.toggle("empty", n < 10);
	el.classList.toggle("low", n >= 10 && n < 20);
	set($("level-text"), read(view, el.dataset.from) === undefined ? "" : n + "%");
}

/* What the watch cannot say itself, over its screen */
function over(now) {
	const dark = now === "on" && watch.screen?.dark === "1";
	const [spin, head, note] = [...$("over").children];

	$("over").hidden = now === "on" ? !dark : now === "wait";
	$("over").classList.toggle("low", dark);
	spin.hidden = now !== "restart";
	set(head, dark ? t("dark") : now === "on" || now === "wait" ? "" : t("conn_" + now));
	set(note, dark ? t("dark_note") : now === "off" ? t("over_off") : "");
}

function size() {
	const c = $("screen");

	if (status.w && (c.width !== status.w || c.height !== status.h)) {
		c.width = status.w;
		c.height = status.h;
	}
	if (status.corner)
		c.style.borderRadius = status.corner * 100 / status.w + "% / " + status.corner * 100 / status.h + "%";
}

/* Every text, by the page's language */
function words() {
	document.documentElement.lang = ui === "zh" ? "zh-Hans" : "en";
	document.title = t("title");
	for (const el of all("[data-t]"))
		el.textContent = t(el.dataset.t);
	for (const el of all("[data-label]"))
		el.setAttribute("aria-label", t(el.dataset.label));
	for (const el of all("[data-title]"))
		el.title = t(el.dataset.title);
	show();
	place();
}

function kept(key) {
	try { return localStorage.getItem("janus-sim-" + key); } catch { return null; }
}
function keep(key, value) {
	try { localStorage.setItem("janus-sim-" + key, value); } catch { /* a browser that keeps nothing */ }
}

let saying = 0;
function say(text) {
	$("say").textContent = text;
	$("say").classList.add("shown");
	clearTimeout(saying);
	saying = setTimeout(() => $("say").classList.remove("shown"), 2600);
}

/* ---------------------------------------------------------------- the log */

const LOG_LINES = 2000;
/* A line whose end has not come yet */
let part = "";

function logLine(text, kind) {
	const log = $("log"), el = document.createElement("span");
	const m = /^(\[[\d:.,\s]+\]) (<(\w+)>.*)$/s.exec(text);

	el.className = kind ?? (m && ["wrn", "err"].includes(m[3]) ? m[3] : "");
	if (m) {
		const at = document.createElement("time");

		at.textContent = m[1] + " ";
		el.append(at, m[2] + "\n");
	} else {
		el.append(text + "\n");
	}
	log.append(el);
	while (log.childElementCount > LOG_LINES)
		log.firstChild.remove();
	set($("last"), text);
	if ($("follow").checked)
		log.scrollTop = log.scrollHeight;
}

function logged(text) {
	const lines = (part + text.replace(/\r/g, "")).split("\n");

	part = lines.pop();
	for (const l of lines) {
		for (const w of [...waiting]) {
			if (l.includes(w.text))
				w.over(true);
		}
		logLine(l);
	}
}

/* ---------------------------------------------------------------- the crown and the keys */

/* Pixels of a drag, or of a wheel, to a detent; and how far a finger moves before it drags */
const DRAG = 12, WHEEL = 40, SLACK = 4;
/* On the crown this long without a move, it is held down */
const HOLD_MS = 180;
/* Turns go out no faster than the board reads them, those between added up */
const TURN_MS = 40;

/* Who holds each key: a pointer's, or the keyboard's. It is down as long as anybody does */
const held = { crown: new Set(), side: new Set() };

function grip(key, by, on) {
	const who = held[key], was = who.size > 0;

	if (on)
		who.add(by);
	else
		who.delete(by);
	if (was !== who.size > 0)
		line(`k ${key} ${on ? "down" : "up"}`);
}

/* The page loses the finger or the keyboard: nothing stays down for it */
function letGo() {
	for (const key of ["crown", "side"]) {
		if (held[key].size > 0) {
			held[key].clear();
			line(`k ${key} up`);
		}
		moved(key, false);
	}
}

/* A key on the page as the watch's was moved */
function moved(key, down) {
	for (const el of all(key === "side" ? "[data-do=side]" : "#crown"))
		el.classList.toggle("pressed", down);
	if (key === "side")
		$("hold").classList.toggle("held", down);
}

const press = key => play(`k ${key} down; k ${key} up`, {});

let turning = 0, turned = 0;

function turn(n) {
	turning += n;
	if (!turned)
		turnOut();
}

function turnOut() {
	turned = 0;
	if (!turning)
		return;
	line("c " + turning);
	turning = 0;
	turned = setTimeout(turnOut, TURN_MS);
}

/* The crown seen from its side: a ribbed cylinder, drawn row by row at the angle it is there */
const RIBS = 46;
let angle = 0;

function roll(n) {
	const c = $("crown").firstElementChild, x = c.getContext("2d"), r = c.height / 2;
	const rim = c.width * 6 / 27, edge = x.createLinearGradient(0, 0, c.width, 0);

	angle += n * .13;
	for (let row = 0; row < c.height; row++) {
		const sin = (row + .5 - r) / r, at = Math.asin(sin);
		const light = Math.max(0, Math.cos(at) * .8 - sin * .55);
		const rib = Math.pow(.5 + .5 * Math.cos(RIBS * (at - angle)), .7);
		const grey = 14 + light * (46 + 110 * rib), polished = 20 + light * 165;

		x.fillStyle = `rgb(${grey} ${grey} ${grey * 1.03})`;
		x.fillRect(0, row, c.width - rim, 1);
		x.fillStyle = `rgb(${polished} ${polished} ${polished * 1.02})`;
		x.fillRect(c.width - rim, row, rim, 1);
	}
	for (const [at, alpha] of [[0, .65], [.22, 0], [.74, 0], [.775, .55], [.8, 0], [1, .5]])
		edge.addColorStop(at, `rgb(0 0 0 / ${alpha})`);
	x.fillStyle = edge;
	x.fillRect(0, 0, c.width, c.height);
}

/* ---------------------------------------------------------------- the finger on the screen */

/* Where the pointer is, in the watch's pixels */
function screenAt(e) {
	const c = $("screen"), r = c.getBoundingClientRect();

	return [(e.clientX - r.left) * c.width / r.width, (e.clientY - r.top) * c.height / r.height];
}

/* The moves the browser put into one event too, for a faithful swipe */
function moves(e) {
	const some = e.getCoalescedEvents?.() ?? [];

	return some.length ? some : [e];
}

/* Where the way from a, off the screen, to b, on it, first touches it */
function crossing(a, b, max) {
	let from = 0;

	for (let i = 0; i < 2; i++) {
		if (a[i] < 0)
			from = Math.max(from, -a[i] / (b[i] - a[i]));
		else if (a[i] > max[i])
			from = Math.max(from, (max[i] - a[i]) / (b[i] - a[i]));
	}
	return a.map((v, i) => Math.min(Math.max(v + from * (b[i] - v), 0), max[i]));
}

/* ---------------------------------------------------------------- what the page does itself */

/*
 * Each sets its control up, once. Those with another function beside it are used from elsewhere
 * here as well.
 */
export const DO = {
	lang(el) {
		el.checked = el.value === ui;
		el.onchange = () => { ui = el.value; keep("lang", ui); words(); };
	},
	theme(el) {
		const put = () => {
			if (el.value === "system")
				delete document.documentElement.dataset.theme;
			else
				document.documentElement.dataset.theme = el.value;
		};

		el.checked = el.value === (kept("theme") ?? "system");
		if (el.checked)
			put();
		el.onchange = () => { keep("theme", el.value); put(); };
	},

	/*
	 * A click presses it and a drag turns it. A finger that rests on it holds it down, by the same
	 * time as on the watch: a press is over when the finger is
	 */
	crown(el) {
		let by = null, y = 0, detents = 0, dragging = false, timer = 0;
		const over = e => {
			if (e.pointerId !== by)
				return;
			clearTimeout(timer);
			if (held.crown.has("pointer"))
				grip("crown", "pointer", false);
			else if (!dragging && e.type === "pointerup")
				press("crown");
			by = null;
		};

		el.onpointerdown = e => {
			if (e.button || by !== null)
				return;
			el.setPointerCapture(e.pointerId);
			[by, y, detents, dragging] = [e.pointerId, e.clientY, 0, false];
			timer = setTimeout(() => grip("crown", "pointer", true), HOLD_MS);
		};
		el.onpointermove = e => {
			const dy = e.clientY - y;

			if (e.pointerId !== by || held.crown.has("pointer") || !dragging && Math.abs(dy) < SLACK)
				return;
			dragging = true;
			clearTimeout(timer);
			if (Math.trunc(dy / DRAG) !== detents) {
				turn(Math.trunc(dy / DRAG) - detents);
				detents = Math.trunc(dy / DRAG);
			}
		};
		el.onpointerup = el.onpointercancel = over;
		/* Enter or space: a pointer's click has been one above */
		el.onclick = e => { if (!e.detail) press("crown"); };
	},
	side(el) {
		el.onpointerdown = e => {
			if (e.button)
				return;
			el.setPointerCapture(e.pointerId);
			grip("side", "pointer", true);
		};
		el.onpointerup = el.onpointercancel = () => grip("side", "pointer", false);
		el.onclick = e => { if (!e.detail) press("side"); };
	},

	/*
	 * Each point goes with when it was, so that the simulator plays them at that pace, however the
	 * network bunches them up on the way. A finger that comes down on the case or the glass is not
	 * felt until it comes onto the screen, and then where it crossed the edge, as on a touch panel
	 */
	screen(el) {
		let by = null, on = false, last = null;
		const max = () => [el.width - 1, el.height - 1];
		const inside = p => p.every((v, i) => v >= 0 && v <= max()[i]);
		const point = (kind, p, e) => sendPoint(`${kind} ${p.map(Math.round).join(" ")} ${Math.round(e.timeStamp)}`);
		/* Too many for the log and of no key: past line() */
		const sendPoint = text => { if (connected()) ws.send(text); };

		for (const id of ["case", "glass", "screen"]) {
			$(id).onpointerdown = e => {
				if (by !== null || e.button || state() !== "on")
					return;
				$(id).setPointerCapture(e.pointerId);
				[by, on, last] = [e.pointerId, id === "screen", screenAt(e)];
				if (on)
					point("p", last, e);
				e.preventDefault();
			};
			$(id).onpointermove = e => {
				if (e.pointerId !== by)
					return;
				for (const m of moves(e)) {
					const at = screenAt(m);

					if (!on && inside(at)) {
						on = true;
						point("p", crossing(last, at, max()), m);
					}
					if (on)
						point("m", at, m);
					last = at;
				}
			};
			$(id).onpointerup = $(id).onpointercancel = e => {
				if (e.pointerId !== by)
					return;
				if (on) {
					point("m", screenAt(e), e);
					sendPoint("r " + Math.round(e.timeStamp));
				}
				by = null;
			};
		}
	},
	shot(el) {
		el.onclick = () => $("screen").toBlob(png => {
			const a = document.createElement("a"), d = localTime(new Date());

			a.href = URL.createObjectURL(png);
			a.download = `janus-${d.year}-${[d.month, d.day, d.hour, d.minute, d.second].map(n => pad(n)).join("-")}.png`;
			a.click();
			setTimeout(() => URL.revokeObjectURL(a.href), 60000);
			say(t("saved") + a.download);
		});
	},

	/* The box with a time to choose, the watch's own minute to begin with */
	pick(el) {
		el.onclick = () => {
			DO.pick.open($("when").hidden);
			if (!$("when").hidden)
				$("at").focus();
		};
		$("at-set").addEventListener("click", () => { DO.pick.open(false); el.focus(); });
	},
	/* It asks first, and "keep" has the focus */
	erase(el) {
		el.onclick = () => {
			DO.erase.open($("erasing").hidden);
			if (!$("erasing").hidden)
				$("keep").focus();
		};
		$("erasing").onkeydown = e => { if (e.key === "Escape") $("keep").click(); };
		$("erase-yes").addEventListener("click", () => DO.erase.open(false));
	},
	keep(el) {
		el.onclick = () => { DO.erase.open(false); $("erase").focus(); };
	},

	fold(el) {
		el.onclick = () => {
			const open = $("tray").hidden;

			$("tray").hidden = !open;
			el.setAttribute("aria-expanded", open);
			$("log").scrollTop = $("log").scrollHeight;
			place();
		};
	},
	follow(el) {
		el.onchange = () => { if (el.checked) $("log").scrollTop = $("log").scrollHeight; };
	},
	clear(el) {
		el.onclick = DO.clear.now;
	},
	/* What was typed, as a command to the firmware */
	run(el) {
		el.onsubmit = e => {
			const text = $("command").value.trim();

			e.preventDefault();
			if (!text)
				return;
			line("x " + text);
			DO.command.typed(text);
			$("command").value = "";
		};
	},
	/* The ones typed before, with the arrows */
	command(el) {
		const past = [];
		let at = 0;

		DO.command.typed = text => {
			if (past.at(-1) !== text)
				past.push(text);
			at = past.length;
		};
		el.onkeydown = e => {
			if (e.key !== "ArrowUp" && e.key !== "ArrowDown")
				return;
			at = Math.min(past.length, Math.max(0, at + (e.key === "ArrowUp" ? -1 : 1)));
			el.value = past[at] ?? "";
			e.preventDefault();
		};
	},
};

function box(id, button, open) {
	$(id).hidden = !open;
	$(button).setAttribute("aria-expanded", open);
}
DO.erase.open = open => box("erasing", "erase", open);
DO.pick.open = open => {
	const now = watch["time/clock"];

	box("when", "pick", open);
	if (open && now)
		$("at").value = `${now.year}-${pad(now.month)}-${pad(now.day)}T${pad(now.hour)}:${pad(now.minute)}:00`;
};
DO.clear.now = () => {
	$("log").textContent = part = "";
	set($("last"), "");
};

/* ---------------------------------------------------------------- where everything goes */

/*
 * The watch as large as there is room for, and each key's name level with it, with a line to it.
 * Names that would run into each other move apart, and their lines bend.
 */
const NAME_W = 224, LEAD = 46, CASE_W = 496, CASE_H = 550;
/* Where the lines begin, on the watch: the crown, the side key and the screen */
const PARTS = [[496, 154], [473, 318], [466, 468]];

function place() {
	const { width, height } = $("stage").getBoundingClientRect();
	const narrow = matchMedia("(max-width: 1000px)").matches;
	const k = narrow ? Math.min(1, (width - 40) / 500) :
		Math.max(.42, Math.min(1, (height - 48) / CASE_H, (width - NAME_W - LEAD - 60) / 500));
	const x = (width - CASE_W * k - (narrow ? 0 : LEAD + NAME_W)) / 2;
	const y = narrow ? 40 : (height - CASE_H * k) / 2;
	const names = all(".call");

	$("watch").style.transform = `translate(${x}px, ${y}px) scale(${k})`;
	$("watch").style.setProperty("--k", k);
	$("calls").style.marginTop = narrow ? CASE_H * k + 80 + "px" : "";
	for (const el of names)
		el.style.left = el.style.top = "";
	$("leads").replaceChildren();
	if (narrow)
		return;

	const left = x + CASE_W * k + LEAD, high = names.map(el => el.offsetHeight);
	const top = PARTS.map(([, py]) => y + py * k - 10);
	for (let i = 1; i < top.length; i++)
		top[i] = Math.max(top[i], top[i - 1] + high[i - 1] + 12);
	for (let i = top.length - 1, end = height - 10; i >= 0; end = top[i--] - 12)
		top[i] = Math.min(top[i], end - high[i]);
	PARTS.forEach(([px, py], i) => {
		const ax = x + px * k + 5, ay = Math.round(y + py * k) + .5;
		const bend = x + CASE_W * k + 18, by = Math.round(top[i] + 10) + .5;
		const dot = document.createElementNS("http://www.w3.org/2000/svg", "circle");
		const path = document.createElementNS("http://www.w3.org/2000/svg", "path");

		names[i].style.left = left + "px";
		names[i].style.top = Math.round(top[i]) + "px";
		dot.setAttribute("cx", ax);
		dot.setAttribute("cy", ay);
		dot.setAttribute("r", 2.5);
		path.setAttribute("d", `M${ax} ${ay}H${bend}L${bend + (by === ay ? 0 : 12)} ${by}H${left - 2}`);
		$("leads").append(dot, path);
	});
}

/* ---------------------------------------------------------------- the keyboard */

/* Where a key is meant for the control that has the focus, and not for the watch */
function taken(e) {
	const el = e.target, arrow = e.key.startsWith("Arrow");

	if (el.matches("input[type=radio], input[type=range], input[type=checkbox]"))
		return arrow;
	return el.matches("input, summary") || el.id === "log" && arrow;
}

function keyboard() {
	addEventListener("keydown", e => {
		const key = e.key.toLowerCase();

		if (e.ctrlKey || e.metaKey || e.altKey || state() !== "on" || taken(e))
			return;
		if (key === "arrowup" || key === "arrowdown")
			turn(key === "arrowup" ? -1 : 1);
		else if (key !== "c" && key !== "s" && key !== "p")
			return;
		else if (key === "p" && !e.repeat && has(watch, "janus"))
			$("hold").click();
		else if (key !== "p")
			grip(key === "c" ? "crown" : "side", "keyboard", true);
		e.preventDefault();
	});
	addEventListener("keyup", e => {
		const key = e.key.toLowerCase();

		if (key === "c" || key === "s")
			grip(key === "c" ? "crown" : "side", "keyboard", false);
	});
	addEventListener("blur", letGo);

	let wheel = 0;
	$("watch").addEventListener("wheel", e => {
		e.preventDefault();
		if (state() !== "on")
			return;
		wheel += e.deltaY / (e.deltaMode ? 1 : WHEEL);
		if (Math.trunc(wheel))
			turn(Math.trunc(wheel));
		wheel %= 1;
	}, { passive: false });
	$("watch").oncontextmenu = e => e.preventDefault();
}

/* ---------------------------------------------------------------- the start */

function start() {
	const asked = kept("lang") ?? (navigator.languages ?? [navigator.language])[0];

	ui = asked?.startsWith("zh") ? "zh" : "en";
	for (const el of all("[data-do]"))
		DO[el.dataset.do](el);
	for (const el of all("[data-send]")) {
		if (el.tagName === "BUTTON")
			el.addEventListener("click", () => use(el));
		else
			el.addEventListener("change", () => { delete el.dataset.typing; use(el); });
	}
	$("steps").addEventListener("input", () => { $("steps").dataset.typing = "1"; });
	/* While it is dragged the slider is where the hand has it */
	$("level").addEventListener("input", () => { choose($("level").dataset.from, $("level").value, 0); level(); });
	/* Let go of where it was, it is no change */
	$("level").addEventListener("pointerup", () => setTimeout(() => {
		if (chosen.get($("level").dataset.from)?.timer === 0)
			chosen.delete($("level").dataset.from);
		show();
	}));
	keyboard();
	roll(0);
	words();
	new ResizeObserver(place).observe($("stage"));
	document.fonts?.ready.then(place);
	/* A restart that takes too long is found out without a message */
	setInterval(() => { if (document.body.dataset.conn !== state()) show(); }, 1000);
	connect();
}

if (globalThis.document)
	start();
