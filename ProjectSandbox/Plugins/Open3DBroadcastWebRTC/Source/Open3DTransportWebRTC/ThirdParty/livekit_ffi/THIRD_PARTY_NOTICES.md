# Third-Party Notices — livekit_ffi.dll

`livekit_ffi.dll` is a statically linked Rust `cdylib` built with LTO. Everything
listed here is compiled **into** the DLL that ships with this plugin; none of it
is a runtime dependency that a user could substitute.

## How this list was produced

The crate versions below were recovered by reading the Cargo registry paths that
`rustc` embeds in the binary (`C:\Users\runneradmin\.cargo\registry\src\index.crates.io-*\<crate>-<version>\...`),
then each version's `license` field was read from the crates.io API. The
components in §2 were confirmed by locating their symbols and strings directly in
the shipped DLL.

⚠️ **This is a stopgap, not a build product.** It was reconstructed from binary
inspection after the fact, and it will drift silently the next time the DLL is
rebuilt. See "Maintaining this file" at the end.

---

## 1. Rust crates

| Crate | Version | License (SPDX) |
| --- | --- | --- |
| anyhow | 1.0.100 | MIT OR Apache-2.0 |
| atomic-waker | 1.1.2 | Apache-2.0 OR MIT |
| base64 | 0.21.7 | MIT OR Apache-2.0 |
| base64 | 0.22.1 | MIT OR Apache-2.0 |
| bmrng | 0.5.2 | MIT OR Apache-2.0 |
| bytes | 1.10.1 | MIT |
| chrono | 0.4.42 | MIT OR Apache-2.0 |
| cxx | 1.0.187 | MIT OR Apache-2.0 |
| data-encoding | 2.9.0 | MIT |
| form_urlencoded | 1.2.2 | MIT OR Apache-2.0 |
| futures-channel | 0.3.31 | MIT OR Apache-2.0 |
| futures-core | 0.3.31 | MIT OR Apache-2.0 |
| futures-util | 0.3.31 | MIT OR Apache-2.0 |
| http | 0.2.12 | MIT OR Apache-2.0 |
| http | 1.3.1 | MIT OR Apache-2.0 |
| http-body-util | 0.1.3 | MIT |
| httparse | 1.10.1 | MIT OR Apache-2.0 |
| hyper | 1.7.0 | MIT |
| hyper-rustls | 0.27.7 | Apache-2.0 OR ISC OR MIT |
| hyper-util | 0.1.17 | MIT |
| icu_normalizer | 2.1.1 | **Unicode-3.0** |
| idna | 1.1.0 | MIT OR Apache-2.0 |
| ipnet | 2.11.0 | MIT OR Apache-2.0 |
| iri-string | 0.7.9 | MIT OR Apache-2.0 |
| lazy_static | 1.5.0 | MIT OR Apache-2.0 |
| libwebrtc | 0.3.19 | Apache-2.0 |
| livekit | 0.7.24 | Apache-2.0 |
| livekit-api | 0.4.9 | Apache-2.0 |
| livekit-protocol | 0.5.1 | Apache-2.0 |
| livekit-runtime | 0.4.0 | Apache-2.0 |
| mio | 1.1.0 | MIT |
| once_cell | 1.21.3 | MIT OR Apache-2.0 |
| parking_lot | 0.12.5 | MIT OR Apache-2.0 |
| parking_lot_core | 0.9.12 | MIT OR Apache-2.0 |
| percent-encoding | 2.3.2 | MIT OR Apache-2.0 |
| prost | 0.12.6 | Apache-2.0 |
| rand | 0.8.5 | MIT OR Apache-2.0 |
| reqwest | 0.12.24 | MIT OR Apache-2.0 |
| ring | 0.17.14 | **Apache-2.0 AND ISC** (see note) |
| rustls | 0.21.12 | Apache-2.0 OR ISC OR MIT |
| rustls | 0.23.35 | Apache-2.0 OR ISC OR MIT |
| rustls-pki-types | 1.13.0 | MIT OR Apache-2.0 |
| rustls-webpki | 0.101.7 | ISC |
| rustls-webpki | 0.103.8 | ISC |
| sct | 0.7.1 | Apache-2.0 OR ISC OR MIT |
| serde_core | 1.0.228 | MIT OR Apache-2.0 |
| serde_json | 1.0.145 | MIT OR Apache-2.0 |
| smallvec | 1.15.1 | MIT OR Apache-2.0 |
| socket2 | 0.6.1 | MIT OR Apache-2.0 |
| tokio | 1.48.0 | MIT |
| tokio-rustls | 0.24.1 | MIT OR Apache-2.0 |
| tokio-rustls | 0.26.4 | MIT OR Apache-2.0 |
| tokio-tungstenite | 0.20.1 | MIT |
| tower | 0.5.2 | MIT |
| tungstenite | 0.20.1 | MIT OR Apache-2.0 |
| untrusted | 0.9.0 | ISC |
| url | 2.5.7 | MIT OR Apache-2.0 |
| utf-8 | 0.7.6 | MIT OR Apache-2.0 |
| want | 0.3.1 | MIT |
| webrtc-sys | 0.3.16 | Apache-2.0 |

### Note on `ring`

`ring` declares `Apache-2.0 AND ISC` — a **conjunctive** AND, not the usual
`OR`. Both sets of terms apply at once, and the crate's top-level `LICENSE` is a
pointer file rather than a grant: new code is ISC (`LICENSE-other-bits`), code
sourced from BoringSSL is Apache-2.0 (`LICENSE-BoringSSL`), the `once_cell`
polyfill is dual Apache-2.0/MIT, and `third_party/fiat` is Apache-2.0. Per-file
licensing is declared in file headers. All five files should be reproduced.

### Note on `icu_normalizer`

Unicode-3.0 is a distinct license (not MIT/Apache) and requires reproducing the
Unicode license and trademark notice.

---

## 2. Native components inside libwebrtc

Since livekit_ffi v0.3.0, `webrtc-sys` does not download LiveKit's prebuilt libwebrtc: the
fork's `build-ffi.yml` points `LK_CUSTOM_WEBRTC` at a libwebrtc it builds itself with
`rtc_use_h264 = false`, pinned in its `libwebrtc.lock.json`:

| Item | Value |
| --- | --- |
| Release | `libwebrtc-m137-noh264-1` of `lifelike-and-believable/livekit-ffi` |
| Artifact | `libwebrtc-win-x64-release-noh264.zip`, SHA256 `25d0d7aeea722fc9688e39e3f391f5bb88740ec4d740dd7d3993a4436317163d` |
| Source | `webrtc-sdk/webrtc @ m137_release`, the tree `webrtc-sys` 0.3.16 targets; built from fork commit `9a7481070fddd1e8baacd07d5c228cec468c56a6` |

The artifact ships a generated `LICENSE.md` listing **27 native components**: webrtc,
abseil-cpp, boringssl, compiler-rt, crc32c, dav1d, fft, fiat, g711, g722, libaom, libc++,
libjpeg_turbo, libsrtp, libvpx, libyuv, nasm, ooura, opus, perfetto, pffft, protobuf,
protobuf-javascript, rnnoise, sigslot, spl_sqrt_floor, zlib. The mix is predominantly
BSD-2-Clause, BSD-3-Clause, Apache-2.0, Apache-2.0-with-LLVM-exception (libc++, compiler-rt)
and Zlib. **ffmpeg and OpenH264 are not among them**, and neither appears in the DLL
(`Build/Scripts/check-no-video-codecs.sh --addon`, gated in CI; the fork gates its release DLL
with `tools/check-no-video-codecs.ps1`).

libwebrtc itself is **BSD-3-Clause** and ships a separate `PATENTS` file — an
Additional IP Rights Grant from Google with a patent-litigation termination
clause. That grant is *not* part of BSD-3-Clause and must be reproduced
alongside it.

> **That `LICENSE.md` is the authoritative per-build notice and is not yet vendored into this
> repository.** It should be taken from the artifact above and committed next to this file
> before distribution. It is platform-specific; each shipped platform needs its own copy.

### ffmpeg and OpenH264: removed

Up to livekit_ffi v0.2.7, the version this add-on shipped before, the DLL statically linked ffmpeg (`libavcodec`, `libavutil`) and
OpenH264 (`WelsEnc`), through LiveKit's prebuilt libwebrtc, which was built with
`rtc_use_h264=true`. Neither was reachable (the C ABI has no video path), but LGPL attaches to
distributing the bytes. Building libwebrtc with `rtc_use_h264=false` drops both
(`docs/webrtc-codec-removal-plan.md`; the fork's `docs/WEBRTC_CODEC_REMOVAL.md`), which
livekit_ffi does since v0.3.0; this add-on took it with v0.4.0. The counsel question in ADR 0002 (L1) was about the old DLL; whether it
still needs an answer is the maintainer's call.

## Maintaining this file

The crate list in §1 was recovered from the v0.2.7 binary. It still holds for v0.4.0, whose
`Cargo.lock` differs from v0.2.7's only in the crate's own version, but it is not a build
product. Add a `cargo about generate`
(or `cargo deny`) step to the `livekit-ffi` CI workflow, publish its output as
a release asset alongside the DLL, and copy it in as part of the refresh
workflow in `README.md`. Vendor the upstream libwebrtc `LICENSE.md` at the same
time.
