// SPDX-License-Identifier: GPL-3.0-only
/*
 * Copyright (c) 2026 Troy Mitchell <me@troy-y.org>
 *
 * The simulator's page (ports/host/web/) without a browser: no control on it is dead.
 *
 *   node sim_page.mjs
 *       The page alone. Every control has lines to send or a function of the page's, and what it
 *       names is there; it offers every watch face and language there is; its texts are in both
 *       languages and all of them used; nothing comes from outside. And a line of the console that
 *       another tore is read right, for the tests with a program.
 *   node sim_page.mjs janus|jbm BRIDGE FLASH FIRMWARE [OPTION...]
 *       The page's lines with that program: the bridge serves on a free port of 127.0.0.1, and
 *       each control the program has is used as a hand would use it, by the page's own code
 *       (steps(), values(), holds()). The firmware or the bridge has to know every line, and the
 *       value the control shows has to become the one chosen. Whoever asks to connect is let in, or
 *       not, by a tap and by the keys.
 *
 * Prints "sim_page: ok ..." at the end, or what is wrong, and then exits with 1.
 */
import assert from "node:assert/strict";
import { spawn } from "node:child_process";
import { readFileSync, readdirSync } from "node:fs";
import { createServer, connect as tcp } from "node:net";
import { basename, join } from "node:path";

const root = join(import.meta.dirname, "../..");
const web = join(root, "ports/host/web");
const { DO, FILL, steps, values, read, holds, has, localTime } = await import(join(web, "page.js"));
const { TEXT } = await import(join(web, "text.js"));
const html = readFileSync(join(web, "index.html"), "utf8");
const css = readFileSync(join(web, "page.css"), "utf8");
const js = readFileSync(join(web, "page.js"), "utf8");

/* ---------------------------------------------------------------- the page as text */

const VOID = ["meta", "link", "input", "br", "img", "path", "circle"];

/* Every element, with its attributes and those it is in: the page is written with every end tag */
function elements(text) {
	const list = [], open = [];

	for (const m of text.replace(/<!--.*?-->/gs, "").matchAll(/<(\/?)([a-z][a-z0-9]*)((?:\s+[\w-]+(?:="[^"]*")?)*)\s*(\/?)>/g)) {
		if (m[1]) {
			assert.equal(open.pop()?.tag, m[2], `</${m[2]}> closes another element`);
			continue;
		}
		const attr = Object.fromEntries([...m[3].matchAll(/([\w-]+)(?:="([^"]*)")?/g)].map(a => [a[1], a[2] ?? ""]));
		const el = { tag: m[2], attr, in: [...open], has: [] };

		for (const o of open)
			o.has.push(el);
		list.push(el);
		if (!m[4] && !VOID.includes(m[2]))
			open.push(el);
	}
	assert.equal(open.length, 0, "an element is not closed");
	return list;
}

const page = elements(html);
const data = (el, name) => el.attr["data-" + name];
/* An attribute of the element's, or of the closest one it is in */
const around = (el, name) => [el, ...el.in.toReversed()].map(e => data(e, name)).find(v => v !== undefined);
const say = el => `<${el.tag} ${Object.entries(el.attr).map(([k, v]) => `${k}="${v}"`).join(" ")}>`;
const controls = page.filter(el => ["button", "input", "select", "textarea", "a", "form", "canvas"].includes(el.tag) &&
	!(el.tag === "canvas" && el.in.at(-1).tag === "button"));

function checkControls() {
	const ids = page.map(el => el.attr.id).filter(Boolean);
	const fills = page.map(el => data(el, "fill")).filter(Boolean);

	assert.equal(new Set(ids).size, ids.length, "an id is there twice");
	for (const el of controls) {
		const form = el.in.find(e => e.tag === "form");

		if (data(el, "send") !== undefined)
			assert.ok(steps(data(el, "send"), {}).some(s => s.send), `sends nothing: ${say(el)}`);
		else if (data(el, "do") !== undefined)
			assert.equal(typeof DO[data(el, "do")], "function", `page.js has no function for it: ${say(el)}`);
		else
			assert.ok(form && el.tag === "button" && data(form, "do") || el.tag === "input" && fills.includes(el.attr.id),
				`does nothing: ${say(el)}`);
		if (el.tag !== "form")
			assert.ok([el, ...el.has].some(e => data(e, "label") ?? data(e, "t")) ||
				el.in.at(-1).tag === "label" || page.some(e => e.attr.for === el.attr.id && data(e, "t")),
				`has no name for a screen reader: ${say(el)}`);
	}
	for (const name of Object.keys(DO))
		assert.ok(page.some(el => data(el, "do") === name), `no control is for DO.${name}`);
	for (const el of page) {
		for (const name of ["for", "aria-controls", "data-of", "data-next"])
			assert.ok(!(name in el.attr) || ids.includes(el.attr[name]), `${name} is no id: ${say(el)}`);
		assert.ok(data(el, "fill") === undefined || FILL[data(el, "fill")], `page.js cannot fill it in: ${say(el)}`);
	}
	return controls.length;
}

/* The values a group of controls offers */
const offered = name => page.filter(el => el.attr.name === name).map(el => el.attr.value).sort();

function checkOffers() {
	const faces = readdirSync(join(root, "assets/faces"), { withFileTypes: true }).filter(d => d.isDirectory()).map(d => d.name);
	const langs = readdirSync(join(root, "assets/lang")).filter(f => f.endsWith(".txt")).map(f => basename(f, ".txt"));

	assert.deepEqual(offered("face"), faces.sort(), "the watch faces of assets/faces");
	assert.deepEqual(offered("lang"), langs.sort(), "the languages of assets/lang");
	for (const lang of langs) {
		const m = /^phone\.allow = (.*)$/m.exec(readFileSync(join(root, "assets/lang", lang + ".txt"), "utf8"));

		assert.ok(TEXT.ask_note[lang].includes(m[1]), `ask_note (${lang}) names the watch's button "${m[1]}"`);
		assert.ok(TEXT.ask_site_note[lang].includes("Allow"), `ask_site_note (${lang}) names JBM's button`);
	}
	assert.match(readFileSync(join(root, "jbm/front/ui.c"), "utf8"), /"Allow", JBM_/, "JBM's button is called Allow");
}

function checkTexts() {
	const used = new Set(page.flatMap(el => [data(el, "t"), data(el, "label"), data(el, "title")]).filter(Boolean));

	/* t("KEY"), one of two, and "conn_" and "bad_" with a state behind them */
	for (const m of js.matchAll(/\bt\(([^()]*)\)/g)) {
		for (const k of m[1].matchAll(/"(\w+)"(?! \+)/g))
			used.add(k[1].startsWith("_") ? "" : k[1]);
	}
	used.delete("");
	for (const state of ["wait", "on", "restart", "stuck", "off"])
		used.add("conn_" + state);
	for (const state of ["restart", "stuck", "off"])
		used.add("bad_" + state).add("bad_" + state + "_note");
	assert.deepEqual(Object.keys(TEXT).sort(), [...used].sort(), "the texts there are, and those used");
	for (const [key, text] of Object.entries(TEXT)) {
		assert.deepEqual(Object.keys(text).sort(), offered("ui"), `the languages of the text ${key}`);
		for (const [lang, words] of Object.entries(text))
			assert.ok(words.trim() && /[\u4e00-\u9fff]/.test(words) === (lang === "zh"), `${key} in ${lang}: "${words}"`);
	}
	return used.size;
}

function checkOutside() {
	for (const [name, text] of Object.entries({ html, css, js }))
		assert.deepEqual(text.replaceAll("http://www.w3.org/2000/svg", "").match(/(?:https?:)?\/\/\w[\w-]*\.\w+/g), null, `${name} names another site`);
}

/* ---------------------------------------------------------------- the page with a firmware */

const sleep = ms => new Promise(done => setTimeout(done, ms));

async function until(what, ms, holds) {
	const by = Date.now() + ms;

	while (!holds()) {
		assert.ok(Date.now() < by, `within ${ms} ms: ${what()}`);
		await sleep(10);
	}
}

/*
 * The firmware's threads share the console without a lock, and each writes its own lines, those of
 * the log too (CONFIG_LOG_MODE_IMMEDIATE). A thread of a higher priority therefore writes into the
 * middle of another's line: "mar[    4.097000] <inf> port: down key released", and then "k 13" in
 * the next line. A log line and a mark can be told from the text around them, and are put before the
 * line that they tore, the innermost first
 */
const TORN = /^([^\n]+?)((?:\[ *\d+\.\d{6}\] <\w+>(?:(?!\[ *\d+\.\d{6}\] <)[^\n])*|mark \d+)\n)/m;

function untorn(text) {
	while (TORN.test(text))
		text = text.replace(TORN, "$2$1");
	return text;
}

/*
 * What the firmware or the bridge says of a line it does not take. A warning is still one if what
 * tore it is no line that untorn() knows: a part of its "<wrn>" is left on either side
 */
const REFUSED = /unknown|expected|cannot|no such|status=(?!0\b)|<[ew]|^(?:err|wrn)>|ZEPHYR FATAL ERROR/im;

function checkTorn() {
	const inf = "[    4.097000] <inf> port: down key released\n", answer = "settings/locale_set: status=0\n";

	for (const line of ["mark 13\n", answer, "[    4.100000] <wrn> gui: slow\n"]) {
		for (let at = 1; at < line.length; at++)
			assert.equal(untorn(line.slice(0, at) + inf + line.slice(at)), inf + line);
	}
	for (let at = 1; at < answer.length; at++)
		assert.equal(untorn(answer.slice(0, at) + "mark 11\n" + answer.slice(at)), "mark 11\n" + answer);
	assert.equal(untorn("mar[    4.09[    4.098000] <inf> a: b\n7000] <inf> c[    4.099000] <inf> d: e\n: f\nk 13\n"),
		"[    4.098000] <inf> a: b\n[    4.099000] <inf> d: e\n[    4.097000] <inf> c: f\nmark 13\n");
	assert.doesNotMatch(inf + answer, REFUSED);
	for (const line of ["[    4.100000] <wrn> gui: slow\n", "[    4.100000] <err> gui: slow\n"]) {
		for (let at = 0; at <= line.length; at++)
			assert.match(untorn(line.slice(0, at) + "layers: root\n" + line.slice(at)), REFUSED);
	}
}

class Sim {
	log = "";
	/* Where the log of the program that runs now begins */
	start = 0;
	watch = {};
	gone = 0;

	constructor(port) {
		this.port = port;
	}

	/* As the page connects: again each time the bridge goes */
	connect() {
		const ws = this.ws = new WebSocket(`ws://127.0.0.1:${this.port}/ws`);

		ws.binaryType = "arraybuffer";
		ws.onopen = () => { this.start = this.log.length; };
		ws.onmessage = e => {
			const m = new Uint8Array(e.data), body = new TextDecoder().decode(m.subarray(1));

			if (m[0] === 1)
				ws.send("a");
			else if (m[0] === 2)
				this.log += body.replaceAll("\r", "");
			else if (m[0] === 3)
				this.watch = values(JSON.parse(body));
		};
		/*
		 * Node.js 20 tells of a connection that is refused, as while the bridge starts over, by an
		 * "error" alone. Later ones have a "close" after it, as browsers do: once is enough
		 */
		ws.onerror = ws.onclose = () => {
			ws.onerror = ws.onclose = null;
			this.watch = {};
			this.gone++;
			if (!this.over)
				setTimeout(() => this.connect(), 200);
		};
	}

	/* The console from there on, the lines that have come to their end */
	said(from) {
		const text = untorn(this.log.slice(from));

		return text.slice(0, text.lastIndexOf("\n") + 1);
	}

	/*
	 * The values come one after another, and which control is next must not hang on how fast they do:
	 * the states that controls need are waited for. The others can be missing, as the watch face is
	 * with a broken /sys. JBM tells its state before it has the link that a client asks over, and has
	 * its menu after both
	 */
	async up() {
		const untold = () => states(this.watch).filter(from => read(this.watch, from) === undefined);

		await until(() => "the program is up", 20000, () => this.watch.program);
		await until(() => `the watch tells ${untold().join(" ")}`, 5000, () => untold().length === 0);
		if (this.watch.program.name === "jbm")
			await until(() => "JBM has its menu", 5000, () => this.said(this.start).includes("menu published\n"));
	}

	/* A control's lines */
	async play(text, fill) {
		for (const s of steps(text, fill)) {
			const from = this.log.length;

			if (s.send)
				this.ws.send(s.send);
			else if (!s.text)
				await sleep(s.wait);
			else
				await until(() => `"${s.text}" on the console`, s.wait ?? s.until, () => this.said(from).includes(s.text));
		}
	}
}

/* So that a control's value is another than the one before */
function valueOf(el, watch) {
	const { value, type, min, max } = el.attr;

	if (data(el, "add") !== undefined)
		return String(Math.max(0, +read(watch, data(el, "from")) + +data(el, "add")));
	if (type === "number" || type === "range")
		return String(Math.round(+min + (+max - +min) * .57));
	return value ?? "";
}

let marks = 0;

/*
 * A control's lines, and then a word of the firmware's own that they are behind it. Whatever the
 * control is to bring about has come before the next one is used
 */
async function useControl(sim, el) {
	await until(() => `${say(el)} can be used`, 5000, () => usable(el, sim.watch));

	const from = sim.log.length, gone = sim.gone;
	const filler = data(el, "fill");
	const time = new Date(2027, 1, 3, 4, 5, 6);
	const value = valueOf(el, sim.watch);
	const fill = filler ? localTime(time) : { "": value };
	const send = data(el, "send");
	const restarts = steps(send, fill).some(s => /^(R|sys_\w+)$/.test(s.send));
	/* A refusal ends the wait: it is told at the end. A start with a broken /sys has warnings */
	const come = (what, comes) => until(what, 5000, () => comes() || !restarts && REFUSED.test(sim.said(from)));

	if (filler)
		assert.deepEqual(Object.keys(filler === "at" ? fill : FILL[filler]()), Object.keys(fill));
	await sim.play(send, fill);
	if (restarts) {
		await until(() => "the bridge starts over", 5000, () => sim.gone > gone);
		await sim.up();
	} else {
		const mark = `mark ${++marks}`;

		/* The answers first: they are another thread's than the mark */
		for (const s of steps(send, fill)) {
			const call = /^x dc call (\S+)/.exec(s.send ?? "")?.[1];

			if (call)
				await come(() => `${call} is answered`, () => sim.said(from).includes(call + ": status="));
		}
		sim.ws.send("x echo " + mark);
		await come(() => `an answer after ${send}`, () => sim.said(from).includes(mark + "\n"));
	}
	if (data(el, "from"))
		await come(() => `${data(el, "from")} is ${read(sim.watch, data(el, "from"))}, not ${value}, after ${send}`,
			() => read(sim.watch, data(el, "from")) === value);
	if (filler)
		await come(() => `the clock is set by ${send}`,
			() => ["year", "month", "day", "hour", "minute"].every(k => sim.watch["time/clock"]?.[k] === String(fill[k])));
	/* Each control that needs a state ends it. One used before that is told could end the new state */
	if (needsState(el))
		await come(() => `${say(el)} ends the state it needs`, () => !usable(el, sim.watch));
	if (!restarts)
		assert.doesNotMatch(sim.said(from), REFUSED, `${send} is refused`);
}

/* As the page has it: only with its value told, and in the state it needs */
const usable = (el, watch) => (!data(el, "from") || read(watch, data(el, "from")) !== undefined) &&
	[data(el, "when"), around(el, "show")].every(when => !when || holds(watch, when));

const needsState = el => data(el, "when") || around(el, "show");

/* The program has it */
const ours = (el, watch) => around(el, "in") === undefined || has(watch, around(el, "in"));

/* The states that its controls need, each a "TOPIC.FIELD" */
const states = watch => controls.filter(el => ours(el, watch))
	.flatMap(el => [data(el, "when"), around(el, "show")])
	.flatMap(when => when ? when.split(" ").map(c => c.split("=")[0]) : []);

/* What needs a state of the watch comes as soon as it is there, and restarts last, /sys mended */
const last = ["R", "sys_break", "sys_fix"];
const rank = el => 1 + last.indexOf(data(el, "send").split("; ").at(-1)) || (needsState(el) ? -1 : 0);

async function useAll(sim, program) {
	const left = page.filter(el => data(el, "send") !== undefined && ours(el, sim.watch));
	const count = left.length;

	assert.equal(sim.watch.program.name, program);
	left.sort((a, b) => rank(a) - rank(b));
	while (left.length > 0) {
		/* A restart would take away the state that those before it still wait for */
		const next = () => left.findIndex(el => usable(el, sim.watch) && (rank(el) < 1 || rank(left[0]) > -1));

		await until(() => `never to be used: ${left.map(say).join(" ")}`, 5000, () => next() !== -1);
		await useControl(sim, left.splice(next(), 1)[0]);
	}
	return count;
}

function get(port, path, headers = "") {
	return new Promise((done, failed) => {
		const s = tcp(port, "127.0.0.1", () => s.write(`GET ${path} HTTP/1.1\r\nHost: 127.0.0.1:${port}\r\n${headers}\r\n`));
		let text = "";

		s.setEncoding("latin1").on("data", d => { text += d; }).on("end", () => done(text)).on("error", failed);
	});
}

async function checkServer(port) {
	const parts = [...html.matchAll(/(?:href|src)="([^":]+)"/g), ...css.matchAll(/url\(([^)]+)\)/g), ...js.matchAll(/from "\.\/([^"]+)"/g)].map(m => m[1]);

	for (const part of ["", ...parts])
		assert.match(await get(port, "/" + part), /^HTTP\/1\.1 200 .*\r\nContent-Security-Policy: default-src 'self'/s, `/${part} is served`);
	assert.match(await get(port, "/../bridge.c"), /^HTTP\/1\.1 404 /);
	/* The page of another site is kept out */
	assert.match(await get(port, "/ws", `Origin: http://elsewhere.example\r\nUpgrade: websocket\r\nSec-WebSocket-Key: ${btoa("0123456789abcdef")}\r\n`), /^HTTP\/1\.1 403 /);
}

/*
 * Whether somebody may connect, asked with the page's button and answered in each way the page has for
 * it: a tap on the watch's screen, as the pointer has it, and the keys. What was allowed is told by
 * the phone's link in JanusOS, which begins with none, and by JBM's own words
 */
async function checkAsked(sim, program) {
	const janus = program === "janus";
	const tap = (x, y) => () => {
		sim.ws.send(`p ${x} ${y} ${Date.now() % 1e6}`);
		sim.ws.send(`r ${Date.now() % 1e6 + 80}`);
	};
	const key = send => () => useControl(sim, page.find(el => data(el, "send") === send));
	const ask = page.find(el => data(el, "send") === (janus ? "x phone ask" : "x client ask"));
	const [allow, refuse] = janus ? [tap(205, 296), tap(205, 378)] : [tap(298, 251), tap(112, 251)];
	const ways = [[refuse, false], [allow, true], janus ? [key("k crown down; k crown up"), false] :
		[key("k crown down; k side down; wait 1300; k side up; k crown up"), true]];

	for (const [answer, yes] of ways) {
		if (janus)
			await useControl(sim, page.find(el => data(el, "send") === "x phone none"));
		const from = sim.log.length;

		await useControl(sim, ask);
		await until(() => "it is asked", 5000, () => holds(sim.watch, "phone/pairing.state=1"));
		assert.match(read(sim.watch, "phone/pairing.number"), /^\d{1,6}$/);
		/*
		 * On the screen, too. JanusOS builds its panel only now, and says when it is there. One that
		 * still says "done" to the question before takes the new one, and no other is opened
		 */
		if (janus)
			await until(() => "the panel is open", 5000,
				() => /phone panel pairing\n(?![^]*phone panel pairing closed\n)/.test(sim.said(sim.start)));
		await sleep(700);
		await answer();
		await until(() => "it is answered", 5000, () => !holds(sim.watch, "phone/pairing.state=1|2"));
		if (janus)
			await until(() => `the phone is ${yes ? "" : "not "}let in`, 5000, () => holds(sim.watch, `phone/link.state=${yes ? 3 : 1}`));
		else
			await until(() => `the page is ${yes ? "" : "not "}let in`, 5000,
				() => sim.said(from).includes(yes ? "the client is allowed\n" : "the client is not allowed\n"));
	}
}

/* The watch left alone goes dark. A watch face chosen then is put on, for which it lights up */
async function checkDark(sim) {
	const now = () => read(sim.watch, "face/watchface.name");

	await until(() => "the watch tells its watch face", 5000, now);
	const face = page.find(el => data(el, "from") === "face/watchface.name" && el.attr.value !== now());

	await until(() => "the screen goes dark", 20000, () => sim.watch.screen?.dark === "1");
	await useControl(sim, face);
	await until(() => "the screen is lit", 5000, () => sim.watch.screen?.dark === "0");
}

/* After a restart the watch has what it kept, and after erasing nothing */
async function checkKept(sim) {
	const button = send => page.find(el => data(el, "send")?.endsWith(send) && data(el, "in") !== "jbm");
	const restart = page.find(el => data(el, "in") === "janus" && /\bR$/.test(data(el, "send") ?? ""));
	const erase = page.find(el => el.attr.id === "erase-yes");

	for (const send of ["x phone away", "x dc call settings/locale_set language={}"])
		await useControl(sim, page.findLast(el => data(el, "send") === send));
	await useControl(sim, button("face/watchface_set name={}"));
	await useControl(sim, page.find(el => el.attr.id === "steps"));
	await useControl(sim, restart);
	await until(() => "the phone, the language are kept", 5000, () => read(sim.watch, "phone/link.state phone/features.ring settings/locale.language") === "2 2 zh");
	await useControl(sim, erase);
	await until(() => `all is as on a new watch: ${JSON.stringify(sim.watch)}`, 5000,
		() => read(sim.watch, "phone/link.state phone/features.ring settings/locale.language health/steps.steps") === "1 1 en 0");
}

const freePort = () => new Promise(done => {
	const s = createServer().listen(0, "127.0.0.1", () => { const { port } = s.address(); s.close(() => done(port)); });
});

async function live(program, bridge, flash, firmware, ...options) {
	const port = await freePort();
	const child = spawn(bridge, ["--serve", `127.0.0.1:${port}`, "--flash", flash, ...options, firmware], { stdio: ["ignore", "pipe", "inherit"] });
	const sim = new Sim(port);
	let out = "";

	child.stdout.on("data", d => { out += d; });
	try {
		await until(() => "the page is served", 20000, () => out.includes("serve: open http://"));
		sim.connect();
		await sim.up();
		await checkServer(port);
		const n = await useAll(sim, program);

		await checkAsked(sim, program);
		if (program === "janus") {
			await checkKept(sim);
			await checkDark(sim);
		}
		console.log(`sim_page: ok, ${n} controls of ${program}`);
	} catch (e) {
		console.log(sim.log.slice(-4000));
		throw e;
	} finally {
		sim.over = true;
		child.kill();
		await new Promise(done => child.exitCode ?? child.signalCode ?? child.on("exit", done));
	}
}

try {
	if (process.argv.length > 2) {
		await live(...process.argv.slice(2));
	} else {
		checkOutside();
		checkOffers();
		checkTorn();
		console.log(`sim_page: ok, ${checkControls()} controls, ${checkTexts()} texts`);
	}
	process.exit(0);
} catch (e) {
	console.log("sim_page: " + (e instanceof assert.AssertionError ? e.message : e.stack));
	process.exit(1);
}
