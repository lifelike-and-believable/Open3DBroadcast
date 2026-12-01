# livekit_ffi Vendored Artifacts

This directory contains the prebuilt **livekit_ffi** package used by the
`Open3DTransportWebRTC` module. It is a thin C ABI shim (`lk_*` functions, see
`include/livekit_ffi.h`) over the [LiveKit Rust SDK](https://github.com/livekit/rust-sdks),
which in turn statically links Google's libwebrtc. It lets Unreal C++ join a
LiveKit room and publish/subscribe mocap frames (data channel) and audio (Opus)
without pulling a WebRTC stack into the Unreal build.

> ⚠️ **This is not LiveKit's own `livekit-ffi` crate.** Upstream LiveKit ships a
> protobuf-request-based FFI used by their Node/Python/Unity bindings. The
> library here is a separate, purpose-built C ABI wrapper maintained for this
> plugin. Do not substitute one for the other — the ABIs are unrelated.

## Upstream Provenance

| Item | Value |
| --- | --- |
| Repository | https://github.com/lifelike-and-believable/livekit-ffi (crate directory `livekit_ffi/`; formerly `livekit-ffi-ue`) |
| Release tag | `v0.4.0` (published 2026-10-06) |
| Commit | `e2f21ef83f4b370ae140d0fd3fdf02428594f975` (2026-10-05) |
| Release asset | `livekit-ffi-plugin-windows-x64.zip`, SHA256 `1277303D8C6508CF847897818AC857C35094C9512C5288DBA4E33773139B71F5` |
| Build host | GitHub Actions `windows-latest`, via `.github/workflows/build-ffi.yml` |
| Build profile | `cargo build --release --features with_livekit`, target `x86_64-pc-windows-msvc`, `lto = true`, `RUSTFLAGS: -C target-feature=+crt-static` |
| Toolchain | rustc 1.87.0 (pinned by the workflow) |
| LiveKit SDK | `livekit` 0.7.24 / `livekit-api` 0.4.9 / `livekit-protocol` 0.5.1 (all `=`-pinned upstream; `Cargo.lock` unchanged from v0.2.7 apart from the crate's own version) |
| WebRTC | `libwebrtc` 0.3.19 via `webrtc-sys` 0.3.16, statically linked against the H.264-free libwebrtc pinned in the fork's `libwebrtc.lock.json`: release `libwebrtc-m137-noh264-1` (`libwebrtc-win-x64-release-noh264.zip`, SHA256 `25d0d7aeea722fc9688e39e3f391f5bb88740ec4d740dd7d3993a4436317163d`), `m137_release`, built from fork commit `9a7481070fddd1e8baacd07d5c228cec468c56a6` with `rtc_use_h264 = false` |
| Wrapper license | MIT, `LICENSE` in this folder (copied from the fork's root) |

The DLL, import library and `.pdb` in this tree are byte-identical to those in the release
asset. `include/livekit_ffi.h` is not: it is newer than the DLL (see "Header ahead of the DLL"
below). The crate versions are read from the fork's `Cargo.toml` and
`Cargo.lock` at the tag and match the registry paths embedded in the DLL. The workflow run URL is
not recorded.

`build-ffi.yml` runs `tools/check-no-video-codecs.ps1` on the release DLL as a hard gate, and
`Build/Scripts/check-no-video-codecs.sh` passes on this DLL (no ffmpeg or OpenH264; see
`docs/webrtc-codec-removal-plan.md`).

### Header ahead of the DLL (WR-5, WR-6)

`include/livekit_ffi.h` is the header of livekit_ffi ABI 1.1 (livekit_ffi 0.6.0), taken unchanged
from branch `claude/wr4-host-encoder` of lifelike-and-believable/livekit-ffi (PR #21, stacked on
#19), commit `ada6a65080a85d2869b371e93d3bd775b3c8b55f` (2026-12-01), file
`livekit_ffi/include/livekit_ffi.h`. No release carries it yet, so the DLL and import library stay
v0.4.0.

- Against the v0.4.0 header it only adds declarations (`lk_get_abi_version`, the video tracks of
  Path A, the host codecs of Path B) and one comment line; every v0.4.0 function and struct is
  unchanged, so the v0.4.0 import library still links.
- The module never calls the new functions through the import library. `LiveKitFfiApi.cpp`
  (`ResolveLkVideoExports`) looks them up in the loaded DLL with `FPlatformProcess::GetDllExport`
  and uses them only when `lk_get_abi_version` reports ABI 1.x with x >= 1 and every video
  export is present. With the v0.4.0 DLL, which has none of them, the transport reports
  `bVideoSend` and `bVideoReceive` false and mocap and audio work as before.
- When a livekit_ffi release with ABI 1.1 is taken, refresh the DLL, import library and header
  together as usual; the header then matches the release asset again.

### What changed from v0.2.7

Read from `include/livekit_ffi.h` and `livekit_ffi/src/backend_livekit.rs` at the tag:

- One event loop for `lk_connect*` and `lk_connect*_async`. The extended data callback gets
  every packet when it is set (FFI request section 13).
- `lk_set_participant_callback`: remote participants joining and leaving, those already in the
  room right after the connect, and Left then Joined for each across a full reconnect.
- Sends no longer hold the client lock, are bounded by `lk_set_send_timeout_ms` (default
  1000 ms), and return 204 (reconnecting, not sent), 205 (timeout, outcome unknown), 203
  (failed, outcome unknown) or 206 (called from an FFI callback thread). `ordered` is ignored.
- `lk_set_lossy_unreliable`: LkLossy data is sent on the reliable channel unless it is on.
- `lk_disconnect` reports LkConnDisconnected "ClientInitiated" on the calling thread and returns
  403 from a callback.
- Not changed: `lk_refresh_token` and `lk_set_role` still return 501, and
  `lk_set_reconnect_backoff` still does nothing.

Still open:

1. Add `livekit-ffi` as a git submodule (as `ProjectSandbox/External/moq-ffi` already is for the MoQ transport), so the source is pinned alongside the binary rather than only referenced by name.
2. Take the notices from the livekit-ffi release zip once a release carries them (livekit-ffi PR #20). Until then:
   - `LICENSE-libwebrtc.md` is the `LICENSE.md` from the pinned `libwebrtc-win-x64-release-noh264.zip`, copied unchanged. Its sha256 matches `libwebrtc.lock.json`. It lists no ffmpeg or OpenH264.
   - `THIRD_PARTY_LICENSES_RUST.md` was generated with `cargo about generate --features with_livekit` (cargo-about 0.9.3, target `x86_64-pc-windows-msvc`) from the v0.4.0 source (e2f21ef) that this DLL was built from, using the `about.toml` and `about.hbs` from livekit-ffi PR #20. The `webrtc-sys` NOTICE is appended at the end.
   - This tree still contains `webpki-roots` 0.25.4 (MPL-2.0, unmodified, source on crates.io). The next livekit-ffi release drops it by using the OS certificate store.

## Artifact Inventory (Win64)

| Relative Path | Description | SHA256 |
| --- | --- | --- |
| `bin/Win64/livekit_ffi.dll` | Runtime DLL loaded by the WebRTC transport (20,588,544 bytes) | `CEC0E51F71B41422AA37303ECEC5D3F3D44933E6189575F33F6988A669BDDAA8` |
| `livekit_ffi.pdb` (not in the tree; in the v0.4.0 release asset, see `Build/README.md`, "Debug symbols") | Debug symbols for crash triage | `23252D140069E06EC66BD5DF96E4288192F1C71063FE98B60AA52356B849B390` |
| `lib/Win64/livekit_ffi.dll.lib` | Import library linked at build time (132,746 bytes) | `5DBD09C5EA44CF307BF721FE94D7C1E2BF5B372BC02EF51508E41E07F20F46AC` |
| `include/livekit_ffi.h` | C API header, ABI 1.1 (ahead of the DLL, see above) | (text file, not hashed) |
| `LICENSE` | The wrapper's MIT license | (text file, not hashed) |

Only Win64 artifacts are shipped. `Open3DTransportWebRTC.Build.cs` throws if the
`.lib`, header, or DLL is missing, so other platforms currently cannot build this
module.

## Licensing

`livekit_ffi.dll` is a statically linked Rust binary: it carries the license
obligations of roughly 60 crates plus Google's libwebrtc, none of which are
visible from the DLL itself. The recovered dependency list, with per-crate
license identifiers, is in `THIRD_PARTY_NOTICES.md` next to this file, and is
summarised in the plugin-level `THIRD_PARTY_LICENSES.md`.

Two things to be aware of:

- **The wrapper's MIT license** is `LICENSE` in this folder, copied from the fork's root
  (added upstream in `3e30fa4`, before v0.4.0).
- **The DLL is a combined work.** Because `livekit`, `livekit-api`, and
  `livekit-protocol` are Apache-2.0 and are statically linked (with LTO) into
  the shipped DLL, Apache-2.0 §4 attribution and NOTICE obligations attach to
  redistributing it regardless of the wrapper's MIT declaration.

**The authoritative notice file should be generated at build time**, not
maintained by hand. Add a `cargo about generate` (or `cargo deny`) step to the
`livekit-ffi` CI workflow and ship its output alongside the DLL; the
hand-recovered list here is a stopgap derived from binary inspection and can
drift silently when the crate graph changes.

## Refresh Workflow

1. Check out the desired `livekit-ffi` commit.
2. Build for Win64:
   `cargo build --release --features with_livekit --target x86_64-pc-windows-msvc`.
   The `with_livekit` feature is required — it is what the shipped artifacts were
   built with (see the provenance table above), and omitting it produces a
   different DLL. Build against the H.264-free libwebrtc the fork pins
   (`libwebrtc.lock.json`, `LK_CUSTOM_WEBRTC`); `build-ffi.yml` does this. Simpler:
   take the release asset `livekit-ffi-plugin-windows-x64.zip`.
3. Copy `livekit_ffi.dll`, `livekit_ffi.dll.lib`, and the generated header into
   the `bin/Win64/`, `lib/Win64/`, and `include/` layout used here. Do not commit
   `livekit_ffi.pdb`: record its SHA256 below and attach it to the next release
   (`Build/README.md`, "Debug symbols"). CI fails if a `.pdb` is tracked.
4. Update the provenance table (commit, toolchain, SDK versions) **and** the
   SHA256 column above.
5. Regenerate `THIRD_PARTY_NOTICES.md` from the new build's crate graph.
6. Run `Build/Scripts/check-no-video-codecs.sh` (CI gates it) and an Unreal
   build to confirm `Open3DTransportWebRTC.Build.cs` resolves the new files and that
   the DLL loads at runtime.
7. Commit the DLL and import library, this README, and the notices file together.

## Troubleshooting

- **Build failure:** `Open3DTransportWebRTC.Build.cs` throws if the `.lib`, DLL,
  or include directory is missing. Re-run step 3.
- **Runtime failure:** check `LogOpen3DTransportWebRTC`. A load failure with
  exports missing usually means the DLL and `livekit_ffi.h` are from different
  builds — refresh both together, never one alone. (The ABI 1.1 header is ahead of the v0.4.0
  DLL on purpose; its new functions are looked up at runtime, see "Header ahead of the DLL".)
- **Platform support:** Win64 only today.
