// Copyright 2026 Lifelike & Believable. All Rights Reserved.

// Decodes the fixture capture with the wasm core and checks the world joint
// positions against what the native sender computed.
//   node test/decode-fixture.mjs test/out/spike.o3dscap test/out/spike-expected.json

import { readFileSync } from "node:fs";
import { performance } from "node:perf_hooks";
import createModule from "../web/public/wasm/o3ds_decoder.mjs";
import { Decoder } from "../web/src/decoder.js";

function readCapture(bytes) {
	const dv = new DataView(bytes.buffer, bytes.byteOffset, bytes.byteLength);
	const magic = new TextDecoder().decode(bytes.subarray(0, 8));
	if (dv.getUint16(8, true) !== 1) throw new Error(`not a v1 .o3dscap (${magic})`);
	let off = dv.getUint16(10, true);
	const records = [];
	while (off + 12 <= bytes.length) {
		const t = Number(dv.getBigUint64(off, true));
		const len = dv.getUint32(off + 8, true);
		off += 12;
		if (off + len > bytes.length) break;
		records.push({ t, bytes: bytes.subarray(off, off + len) });
		off += len;
	}
	return records;
}

const [capPath, expectedPath] = process.argv.slice(2);
const records = readCapture(new Uint8Array(readFileSync(capPath)));
const expected = JSON.parse(readFileSync(expectedPath, "utf8"));
const module = await createModule();
const dec = new Decoder(module);

let failures = 0, checked = 0, maxErr = 0;
const t0 = performance.now();
let parseMs = 0;
records.forEach((r, i) => {
	const p0 = performance.now();
	const ok = dec.parse(r.bytes);
	parseMs += performance.now() - p0;
	if (!ok) {
		failures++;
		console.log(`frame ${i} rejected: ${dec.status().error}`);
		return;
	}
	const want = expected.frames[String(i)];
	if (!want) return;
	const got = dec.positions(0);
	let e = 0;
	for (let k = 0; k < want.length; k++) e = Math.max(e, Math.abs(got[k] - want[k]));
	if (process.env.VERBOSE) console.log(`frame ${i}: max error ${e.toExponential(2)}`);
	maxErr = Math.max(maxErr, e);
	checked++;
});
const st = dec.status();
console.log(`decoded ${st.accepted}/${records.length} frames (${st.fullSubjects} full), rejected ${st.rejected}, gaps ${st.gaps}, unsynced drops ${st.updatesDroppedUnsynced}`);
console.log(`subject ${st.subjects[0]?.name}: ${st.subjects[0]?.joints.length} joints, curves ${JSON.stringify(st.subjects[0]?.curves)}`);
console.log(`checked ${checked} frames against the sender's world positions, max error ${maxErr.toExponential(2)} cm`);
console.log(`parse time ${(parseMs / records.length * 1000).toFixed(1)} us/frame (total run ${(performance.now() - t0).toFixed(0)} ms)`);
// Updates skip a channel that moved less than the sender's delta threshold
// (1e-4, O3DSenderComponent's default), so a receiver can lag the sender by
// that much per rotation; across a 1 m chain that is about 0.02 cm. Full
// frames match to float32 precision.
if (maxErr > 0.05) failures++;

// A corrupted frame is rejected with the core's reason, and state survives it.
const bad = records[5].bytes.slice();
bad[bad.length - 3] ^= 0xff;
const badOk = dec.parse(bad);
console.log(`corrupted frame: ${badOk ? "ACCEPTED (bad)" : "rejected: " + dec.status().error}`);
if (badOk) failures++;
const tooNew = records[5].bytes.slice();
tooNew[0] = 9;
console.log(`frame from protocol 9: ${dec.parse(tooNew) ? "ACCEPTED (bad)" : "rejected: " + dec.status().error}`);

console.log(failures ? `FAIL (${failures})` : "PASS");
process.exit(failures ? 1 : 0);
