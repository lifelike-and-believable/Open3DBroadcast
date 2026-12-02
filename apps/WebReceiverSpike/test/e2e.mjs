// Copyright 2026 Lifelike & Believable. All Rights Reserved.

// Opens the spike page in headless Chromium, connects to a relay and reports
// what the page received.
//   node test/e2e.mjs --relay URL [--session NAME] [--certhash HEX] [--seconds 15] [--page http://localhost:8080/]
// The relay token, if any, is read from O3DB_MOQ_RELAY_TOKEN and typed into
// the page; it is never printed.
// require, not import: Playwright is the machine-wide install (NODE_PATH), not a dependency.
import { createRequire } from "node:module";
const { chromium } = createRequire(import.meta.url)("playwright");

const args = Object.fromEntries(process.argv.slice(2).reduce((acc, a, i, all) => (a.startsWith("--") ? [...acc, [a.slice(2), all[i + 1]]] : acc), []));
const page_url = args.page ?? "http://localhost:8080/";
const seconds = Number(args.seconds ?? 15);
const qs = new URLSearchParams({ relay: args.relay, session: args.session ?? "default", track: args.track ?? "primary" });
if (args.certhash) qs.set("certhash", args.certhash);

const browser = await chromium.launch({ args: ["--enable-quic"] });
const page = await browser.newPage();
const consoleLines = [];
page.on("console", (m) => consoleLines.push(`[${m.type()}] ${m.text()}`));
await page.goto(`${page_url}?${qs}`);
if (process.env.O3DB_MOQ_RELAY_TOKEN) await page.fill("input[name=token]", process.env.O3DB_MOQ_RELAY_TOKEN);
await page.click("button[type=submit]");

const samples = [];
for (let s = 0; s < seconds; s++) {
	await page.waitForTimeout(1000);
	const st = await page.evaluate(() => ({ ...window.spike.stats }));
	samples.push(st);
	console.log(`${s + 1}s ${st.state} objects=${st.objects} groups=${st.groups} accepted=${st.accepted} rejected=${st.rejected} full=${st.fullSubjects} gaps=${st.gaps} fps=${st.fps} kbps=${st.kbps} parseUs=${st.parseUs} latencyMs=${st.latencyMs}${st.lastError ? " err=" + st.lastError : ""}`);
}
if (args.screenshot) await page.screenshot({ path: args.screenshot });
const token = process.env.O3DB_MOQ_RELAY_TOKEN;
const scrub = (t) => (token ? t.replaceAll(token, "<token>") : t);
console.log("--- page console (last 25) ---");
for (const l of consoleLines.slice(-25)) console.log(scrub(l).slice(0, 400));
console.log(JSON.stringify(samples.at(-1)));
await browser.close();
