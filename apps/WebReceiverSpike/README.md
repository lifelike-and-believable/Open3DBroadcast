# Web receiver spike: Open3DBroadcast mocap in a browser over MoQ

A throwaway spike, not a product feature: a plain web page (no engine) that subscribes to an
Open3DBroadcast MoQ session through a draft-18 relay with the moq-dev JavaScript library
`@moq/net` over WebTransport, and decodes every mocap frame with the plugin's own core
library compiled to WebAssembly. It answers the riskiest question in the web-builds note
(`web/o3db-web-builds-options.md` in the project files): does the browser stack interoperate
with what our sender publishes? Web support is post-1.0 and depends on UE 5.9; nothing here
touches the plugin or the root CMake build.

## Results (2026-12-01, Linux container, headless Chromium)

| Check | Result |
|---|---|
| Core compiles to wasm | **Yes, unchanged.** All 24 files of the plugin's mirror (`Source/ThirdParty/Open3DStreamCore`) build with emcc 7.0.1, `-fno-exceptions -fno-rtti`, as the plugin builds them. Two clang `-Wswitch` warnings in `model.cpp` (lines 189 and 203), the same code on every platform. |
| Decoder correctness | 600 of 600 frames of a 10 s, 60 fps, 21-joint rig (full Subject every 1 s, updates between, as `O3DSenderSerializer` sends with default settings) decode. World positions match the sender's to 1e-5 cm on full frames and 0.013 cm worst case on updates, which is the sender's 1e-4 delta threshold. CRC damage and a too-new protocol are rejected with the core's reasons. |
| Size and speed | `o3ds_decoder.wasm` 135 KB (57 KB gzip). Page bundle with `@moq/net` 348 KB minified (97 KB gzip). Parse 11-40 µs per frame. |
| Interop, local draft-18 relay | **Works.** `moq-relay-ietf` 0.8.1 (cloudflare/moq-rs, `moq-transport` 0.17.1, the version moq-ffi pins). Sender: moq-ffi v0.2.1 draft-18 build, same FFI calls, namespace `mocap/<session>`, track `primary`, stream delivery. The browser negotiates `moq-transport-18`, connects in 15-21 ms, gets its first object 27-39 ms after starting, then holds 60 fps, 236 kbit/s, 0 rejected, over 12-30 s runs. |
| Sender restart | Recovers by itself: when the relay withdraws the namespace and the new sender announces it again, `@moq/net` subscribes again and frames resume. (The local relay took about 12 s to notice the first sender had gone and refused the second one's namespace as "duplicate" until then; that is relay and moq-ffi behaviour, not the browser's. Not checked on Cloudflare.) |
| Datagram delivery | **Does not reach the browser.** With the sender in datagram mode a native moq-ffi subscriber gets the objects and the browser gets none: `@moq/net`'s moq-transport code has no datagram receive path. Web viewers need the default stream mode. (Full frames over 1,127 bytes are refused in datagram mode anyway.) |
| Cloudflare draft-18 relay | **Not tested.** This container has no DNS and its proxy refuses the host, so neither moq-ffi nor Chromium can reach `draft-18.cloudflare.mediaoverquic.com`. Needs a run at the desk (below). |

Not covered: audio and control tracks, latency over the internet (the replayed capture carries
its recording-time stamps, so the page hides latency for it; a live plugin sender's stamps are
real), Safari and Firefox, many viewers.

## What it implies for a UE 5.9 web transport

- The core is not a porting risk: the plugin's mirror compiles for wasm as it is.
- The moq-dev JS library speaks our relay's draft and our namespace and track conventions with
  no adaptation: namespace tuple `["mocap", session]`, track `primary`, one frame per object.
  A web `IOpen3DReceiver` can hand each object straight to the existing receive path.
- Datagram mode is invisible to browsers. A UE web receiver should require stream mode, or the
  sender's datagram option should say it excludes web viewers.
- Blind subscribe plus announcement following covers sender restarts without our own retry loop.
- Still open: Cloudflare interop and its token handling; how a UE 5.9 web build links a JS
  library and calls back into wasm (the "unknown" list in the options note).

## Layout

- `core/`: CMake project over the plugin's core mirror. Natively it builds `o3ds_spike_fixture`
  (writes `test/out/spike.o3dscap` and the expected positions); with `emcmake` it builds
  `o3ds_decoder.mjs` and `.wasm` (`decoder_wasm.cpp`: PeekPacketMeta, MakeParseContext,
  SubjectList::Parse, NoteFrameApplied, as the plugin's receiver does).
- `web/`: the page (`public/index.html`, `src/main.js`, `src/decoder.js`), the committed wasm
  build in `public/wasm/`, and `serve.mjs`, a static server for `http://localhost:8080`.
- `relay/`: a local draft-18 relay with a self-signed certificate the browser pins
  (`serverCertificateHashes`); see `relay/README.md`.
- `sender/`: a Rust test sender and subscriber over moq-ffi's C API, replaying a `.o3dscap`.
- `test/decode-fixture.mjs` (Node, wasm decoder against the fixture) and `test/e2e.mjs`
  (headless Chromium against a relay).

## Run it

```bash
# decoder (emsdk installed and activated; the committed web/public/wasm build is from this)
cmake -S apps/WebReceiverSpike/core -B apps/WebReceiverSpike/build/native && cmake --build apps/WebReceiverSpike/build/native
apps/WebReceiverSpike/build/native/o3ds_spike_fixture apps/WebReceiverSpike/test/out/spike.o3dscap apps/WebReceiverSpike/test/out/spike-expected.json
emcmake cmake -S apps/WebReceiverSpike/core -B apps/WebReceiverSpike/build/wasm && cmake --build apps/WebReceiverSpike/build/wasm
cp apps/WebReceiverSpike/build/wasm/o3ds_decoder.mjs apps/WebReceiverSpike/build/wasm/o3ds_decoder.wasm apps/WebReceiverSpike/web/public/wasm/
node apps/WebReceiverSpike/test/decode-fixture.mjs apps/WebReceiverSpike/test/out/spike.o3dscap apps/WebReceiverSpike/test/out/spike-expected.json

# page
cd apps/WebReceiverSpike/web && npm install && npm run build && npm run serve
```

Open `http://localhost:8080/`, fill in relay, session and track, and press Connect. Query
parameters `relay`, `session`, `track`, `certhash` and `autostart=1` prefill the form; the
token field is never taken from the URL.

### At the desk: Cloudflare with a live plugin sender

1. In the editor, start an Open3DBroadcast MoQ sender on `https://draft-18.cloudflare.mediaoverquic.com`
   with a relay token (`O3DB_MOQ_RELAY_TOKEN`, publish and subscribe), stream delivery, and a
   session name you will recognise.
2. Serve the page as above and open it in Chrome or Edge on the same machine.
3. Relay `https://draft-18.cloudflare.mediaoverquic.com`, the same token (or the subscribe-only
   one), the session name, track `primary`. Leave the certificate field empty.
4. Expect `state subscribed`, `alpn moq-transport-18`, fps at the sender's rate, `rejected 0`,
   and a latency figure (sender and browser share a clock). If it fails, the log line under the
   canvas has the reason with the token removed.
