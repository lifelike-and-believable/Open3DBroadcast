// Copyright 2026 Lifelike & Believable. All Rights Reserved.

// Subscribes to an Open3DBroadcast MoQ session the way the plugin's MoQ
// receiver does (namespace "mocap/<session>", track "primary", one mocap
// frame per object) using @moq/net over WebTransport, and decodes every
// object with the plugin's core compiled to wasm.

import * as Moq from "@moq/net";
import createModule from "../public/wasm/o3ds_decoder.mjs";
import { Decoder } from "./decoder.js";

const { Effect } = Moq.Signals;
const $ = (id) => document.getElementById(id);
const logEl = $("log");
function log(msg) {
	const line = `${new Date().toISOString().slice(11, 23)} ${msg}`;
	console.log(line);
	logEl.textContent = (line + "\n" + logEl.textContent).slice(0, 8000);
}

// Stats the page shows, also read by the headless test (window.spike).
const stats = {
	state: "idle",
	alpn: "",
	objects: 0,
	groups: 0,
	bytes: 0,
	accepted: 0,
	rejected: 0,
	fullSubjects: 0,
	gaps: 0,
	lastError: "",
	subject: "",
	joints: 0,
	fps: 0,
	kbps: 0,
	parseUs: 0,
	latencyMs: null,
	firstObjectMs: null,
};
window.spike = { stats };

const params = new URLSearchParams(location.search);
const form = $("cfg");
for (const k of ["relay", "session", "track", "certhash"]) {
	if (params.has(k)) form.elements[k].value = params.get(k);
}

const modulePromise = createModule({ locateFile: (f) => `wasm/${f}` });
let current = null;

form.addEventListener("submit", (e) => {
	e.preventDefault();
	start({
		relay: form.elements.relay.value.trim(),
		token: form.elements.token.value.trim(),
		session: form.elements.session.value.trim() || "default",
		track: form.elements.track.value.trim() || "primary",
		certhash: form.elements.certhash.value.trim(),
	});
});
if (params.get("autostart") === "1") form.requestSubmit();

async function start(cfg) {
	if (current) current.close();
	const effect = new Effect();
	current = effect;
	Object.assign(stats, { state: "connecting", objects: 0, groups: 0, bytes: 0, accepted: 0, rejected: 0, lastError: "", firstObjectMs: null });

	const module = await modulePromise;
	const decoder = new Decoder(module);
	const url = new URL(cfg.relay.replace(/\/+$/, "") + (cfg.token ? "/" + cfg.token : ""));
	const display = `${url.protocol}//${url.host}`; // never show the token path
	const t0 = performance.now();

	const webtransport = {};
	if (cfg.certhash) webtransport.serverCertificateHashes = [{ value: cfg.certhash.replace(/:/g, "") }];

	// The relay's announcements land in this origin; we request our path from it.
	const origin = new Moq.Origin.Producer();
	effect.cleanup(() => origin.close());
	let connection;
	try {
		// WebSocket fallback off: the relays we target speak WebTransport only,
		// and the spike is about proving WebTransport.
		connection = await Moq.Connection.connect({ url, webtransport, websocket: { enabled: false }, consume: origin });
	} catch (err) {
		stats.state = "failed";
		stats.lastError = String(err?.message ?? err).replaceAll(cfg.token || "\u0000", "<token>");
		log(`connect to ${display} failed: ${stats.lastError}`);
		return;
	}
	stats.alpn = connection.version;
	stats.state = "connected";
	log(`connected to ${display}, version ${connection.version}, ${Math.round(performance.now() - t0)} ms`);
	effect.cleanup(() => connection.close());

	connection.closed.then((err) => {
		if (current !== effect) return;
		stats.state = "closed";
		if (err) stats.lastError = String(err?.message ?? err);
		log(`session closed${err ? ": " + stats.lastError : ""}`);
	});

	const path = Moq.Path.from("mocap", cfg.session);
	// announced:false subscribes blind, as the plugin's receiver does: it does
	// not wait for the publisher's namespace announcement.
	const req = origin.request(path, { announced: false });
	effect.cleanup(() => req.close());
	log(`subscribing to ${path} / ${cfg.track}`);

	effect.run((e) => {
		const active = e.get(req.active);
		if (!active) return;
		const track = active.track(cfg.track).subscribe();
		e.cleanup(() => track.close());
		stats.state = "subscribed";
		e.spawn(async () => {
			for (;;) {
				const group = await e.race(track.recvGroup());
				if (!group) break;
				stats.groups++;
				for (;;) {
					let frame;
					try {
						frame = await e.race(group.readFrame());
					} catch (err) {
						log(`group ${stats.groups} ended: ${err?.message ?? err}`);
						break;
					}
					if (!frame) break;
					onObject(frame.payload, decoder, t0);
				}
			}
			log("subscription closed (replaced when the announcement arrives, or the track ended)");
		});
	});

}

let lastRateT = performance.now();
let rateObjects = 0;
let rateBytes = 0;
let parseUsSum = 0;

function onObject(payload, decoder, t0) {
	if (stats.firstObjectMs === null) {
		stats.firstObjectMs = Math.round(performance.now() - t0);
		log(`first object after ${stats.firstObjectMs} ms from connect start`);
	}
	stats.objects++;
	stats.bytes += payload.length;
	rateObjects++;
	rateBytes += payload.length;
	const p0 = performance.now();
	const ok = decoder.parse(payload);
	parseUsSum += (performance.now() - p0) * 1000;
	const st = decoder.status();
	stats.accepted = st.accepted;
	stats.rejected = st.rejected;
	stats.fullSubjects = st.fullSubjects;
	stats.gaps = st.gaps;
	if (!ok) {
		stats.lastError = st.error;
		if (st.rejected < 5) log(`frame rejected: ${st.error}`);
		return;
	}
	const subject = st.subjects[0];
	if (subject) {
		stats.subject = subject.name;
		stats.joints = subject.joints.length;
		stats.curveNames = subject.curves;
	}
	if (st.txWallclockUs > 0) {
		// Meaningful only when sender and viewer clocks agree (same machine, or NTP).
		// A replayed capture carries its recording-time stamps; hide those.
		const ms = Math.round(Date.now() - st.txWallclockUs / 1000);
		stats.latencyMs = Math.abs(ms) < 60000 ? ms : null;
	}
	latest = { positions: decoder.positions(0), parents: decoder.parents(0), curves: decoder.curves(0) };

	const now = performance.now();
	if (now - lastRateT >= 1000) {
		stats.fps = Math.round((rateObjects * 1000) / (now - lastRateT));
		stats.kbps = Math.round((rateBytes * 8) / (now - lastRateT));
		stats.parseUs = Math.round(parseUsSum / Math.max(1, rateObjects));
		rateObjects = 0;
		rateBytes = 0;
		parseUsSum = 0;
		lastRateT = now;
	}
}

let latest = null;
const canvas = $("view");
const ctx = canvas.getContext("2d");

// Front (Y right, Z up) and side (X right, Z up) views of the skeleton, UE units.
function draw() {
	requestAnimationFrame(draw);
	const w = canvas.width, h = canvas.height;
	ctx.clearRect(0, 0, w, h);
	const fg = getComputedStyle(document.body).color;
	ctx.fillStyle = ctx.strokeStyle = fg;
	ctx.font = "12px system-ui";
	ctx.fillText("front", 8, 16);
	ctx.fillText("side", w / 2 + 8, 16);
	if (!latest) return;
	const { positions: p, parents, curves } = latest;
	const scale = (h - 60) / 200;
	const views = [
		{ ox: w / 4, a: 1 },
		{ ox: (3 * w) / 4, a: 0 },
	];
	ctx.lineWidth = 3;
	for (const v of views) {
		const X = (i) => v.ox + p[i * 3 + v.a] * scale;
		const Y = (i) => h - 40 - p[i * 3 + 2] * scale;
		ctx.beginPath();
		for (let i = 0; i < parents.length; i++) {
			if (parents[i] < 0) continue;
			ctx.moveTo(X(parents[i]), Y(parents[i]));
			ctx.lineTo(X(i), Y(i));
		}
		ctx.stroke();
	}
	for (let c = 0; c < curves.length; c++) {
		ctx.fillRect(8 + c * 22, h - 8 - curves[c] * 24, 16, curves[c] * 24 + 1);
	}
}
requestAnimationFrame(draw);

setInterval(() => {
	const rows = Object.entries(stats)
		.filter(([k]) => k !== "curveNames")
		.map(([k, v]) => `<tr><td>${k}</td><td>${v === null ? "-" : String(v).replace(/[<&]/g, "")}</td></tr>`);
	$("stats").innerHTML = rows.join("");
}, 250);
