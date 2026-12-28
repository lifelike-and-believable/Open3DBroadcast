// Copyright 2026 Lifelike & Believable. All Rights Reserved.

// Static server for public/ on http://localhost (a secure context, so
// WebTransport is allowed). Usage: node serve.mjs [port=8080]
import { createServer } from "node:http";
import { readFile } from "node:fs/promises";
import { extname, join, normalize } from "node:path";

const root = join(import.meta.dirname, "public");
const types = { ".html": "text/html", ".js": "text/javascript", ".mjs": "text/javascript", ".wasm": "application/wasm", ".map": "application/json" };
const port = Number(process.argv[2] ?? 8080);

createServer(async (req, res) => {
	const rel = normalize(decodeURIComponent(new URL(req.url, "http://x").pathname)).replace(/^([/\\])+/, "") || "index.html";
	if (rel.startsWith("..")) {
		res.writeHead(403).end();
		return;
	}
	try {
		const body = await readFile(join(root, rel));
		res.writeHead(200, { "content-type": types[extname(rel)] ?? "application/octet-stream" }).end(body);
	} catch {
		res.writeHead(404).end();
	}
}).listen(port, "127.0.0.1", () => console.log(`http://localhost:${port}/`));
