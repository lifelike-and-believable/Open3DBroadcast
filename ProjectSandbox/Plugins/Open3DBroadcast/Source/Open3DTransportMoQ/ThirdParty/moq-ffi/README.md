# moq-ffi Vendored Artifacts

This directory contains the prebuilt **moq-ffi** package used by the `Open3DTransportMoQ` module. The binaries bridge Unreal Engine C++ code to Cloudflare's Media over QUIC transport implementation, `moq-transport` from [cloudflare/moq-rs](https://github.com/cloudflare/moq-rs), built for IETF draft-ietf-moq-transport-18.

> ℹ️ For full production-readiness details, build notes, and diagnostic procedures see the README of the moq-ffi repository, https://github.com/lifelike-and-believable/moq-ffi (in the Open3DBroadcast source repository it is also the `ProjectSandbox/External/moq-ffi` submodule, which the Fab package does not contain).

## Upstream Provenance

| Item | Value |
| --- | --- |
| Repository | https://github.com/lifelike-and-believable/moq-ffi |
| Release tag | `v0.2.1` (published 2026-12-01T03:25:13Z) |
| Commit | `2922b8184e7937bc11e3f081246bff4b6e1de1af` (the squash merge of moq-ffi PR #29 on `main`, which the tag points at; the same commit `ProjectSandbox/External/moq-ffi` pins) |
| MoQ transport | crates.io `moq-transport =0.17.1` (Cloudflare moq-rs `main`), IETF draft-18; no longer the moq-rs `draft-ietf-moq-transport-07` branch |
| Build Profile | `cargo build --release --locked --features with_moq_draft18`, `x86_64-pc-windows-msvc`, static CRT (`RUSTFLAGS=-C target-feature=+crt-static`), Rust 1.87.0 |
| Build | moq-ffi's `.github/workflows/build-ffi.yml`, job "Windows (MSVC) Release" of run `46568384735` (release event for `v0.2.1`), runner image `windows-2025-vs2026` 20261123.321.1 (Visual Studio Enterprise 2026 18.12; the DLL's PE header records linker 14.52) |
| Drop Date | 2026-12-01 |

Only Win64 artifacts are shipped, and the module is Win64-only (`PlatformAllowList` in `Open3DBroadcast.uplugin`, ADR 0001). If the module is ever configured for another platform, `O3D_WITH_TRANSPORT_MOQ` is forced to 0 and it builds as a stub. `Open3DTransportMoQ.Build.cs` has no Linux or macOS paths (BUILD-2); add them together with the binaries.

## Artifact Inventory (Win64)

| Relative Path | Description | SHA256 |
| --- | --- | --- |
| `bin/Win64/Release/moq_ffi.dll` | Runtime DLL loaded by the module through `FO3DFfiLibrary` (Open3DShared) | `79BFC33B3E1D8F50822673AE07B55AE6174773DD0519224209374B9803332FA8` |
| `moq_ffi.pdb` (not in the tree; release asset, see `Build/README.md`, "Debug symbols") | Debug symbols for crash triage | `A8C02C65B878FBB3961514179478AE1ADA7E8C141755C3A5D5A00A4FA6CE1A91` |
| `lib/Win64/Release/moq_ffi.dll.lib` | Import library linked at build time | `084494C2DA6E5D457FF0315FB4A7653CD2AA8AF974214E59E843FECEF6AADBED` |
| `include/moq_ffi.h` | C API header | (text file, not hashed—see upstream repo) |

Release assets they came from: `moq-ffi-plugin-windows-x64.zip` (SHA256 `24E50197BD8B4E21DFCEB96630628044EF1E1C580BA6E028E71B5316BEAB0DA5`) and, for the `.pdb` hash cross-check, `moq-ffi-sdk-windows-x64.zip` (SHA256 `4980BEFA08A097712A85A147B556A82FF0F212541A50C28C4FC399B9CD509665`). Both hashes match the digests GitHub records for the assets.

> **Provenance verified 2026-12-01.** The tracked `moq_ffi.dll` and `moq_ffi.dll.lib` are byte-identical to those in `moq-ffi-plugin-windows-x64.zip` of release `v0.2.1`, and the DLL, import library and `.pdb` in `moq-ffi-sdk-windows-x64.zip` are byte-identical to the plugin zip's. The import library is byte-identical to `v0.2.0`'s. `include/moq_ffi.h` is byte-identical to the release's header modulo line endings (the release ships it with CRLF; `.gitattributes` stores text with LF), and to `moq_ffi/include/moq_ffi.h` at commit `2922b81`. The DLL reports `moq_ffi 0.1.0 (IETF Draft 18)` (read with `strings`, not by running it), and `llvm-objdump -p` lists the 14 exports `FMoQFfiApi` binds among its 20 `moq_*` exports, the same 20 as `v0.2.0`; the import library names the same 20. The DLL imports no MSVC runtime DLL (static CRT); its PE header records linker 14.52. As for `v0.2.0`, the release job compiled only the `moq_ffi` crate itself: every dependency, including the C code of `aws-lc-sys`, was restored from the workflow's Rust cache (`Swatinem/rust-cache`, the same key `v0-rust-windows-msvc-Windows_NT-x64-3b7079ed-8048abef`, built by an earlier run), so the toolset that compiled those objects is not recorded in this run's log. `Cargo.toml` and `Cargo.lock` are unchanged from `v0.2.0`, so is the set of linked crates. The embedded source paths name only the CI runner's `C:\Users\runneradmin\.cargo\registry` (panic locations); no personal paths. Earlier drops: `v0.2.0` (commit `2b25bd1`, DLL SHA256 `0E6F9588...843C`), and before it `v0.1.7` (commit `f0f2501`, draft-07, DLL SHA256 `BB722F44...46FF`).

### What `v0.2.1` changed for a caller

From the `v0.2.1` header and moq-ffi PR #29 ("v0.2.1: stream bursts arrive whole (20 ms groups); no truncated payloads; ordering documented"). The C API is unchanged; datagram mode is unchanged.

- **Stream mode groups payloads.** Successive payloads are the objects of one MoQ group, which takes the payloads published in the next 20 ms and then ends; each group travels on one QUIC stream. Payloads of one group arrive in publish order; across groups order is not guaranteed, so two payloads published either side of a group's end can still arrive swapped. `v0.2.0`'s header promised publish order, which stream mode never guaranteed; `v0.2.1`'s says what a subscriber can rely on.
- **A burst at the start of a subscription arrives whole.** With one group per payload (`v0.2.0`), a relay that had not yet picked a track up kept only its newest 8 groups (moq-transport 0.17.1, `MAX_UNCLAIMED_HISTORY`), so a burst published back to back as a track's first data was cut to its newest 8 payloads without any error at the publisher (seen on Cloudflare's relay). A back-to-back burst is now one group. A publisher's first subscriber catches up on its newest 8 groups: about 180 to 240 ms of history at 50 to 120 Hz.
- **Loss and lag are counted in groups.** A stream reset loses the rest of its group, not one payload; a lost packet holds up the rest of its group, and the groups after it, by about one round trip. Falling 1,024 behind now means 1,024 groups (about 20 s of a continuous track), after which moq-transport ends the reader and the library subscribes again.
- **No truncated payloads.** A payload whose stream was cut off is dropped, not delivered truncated (all builds). `v0.2.0` could deliver one; the receiver already rejected it on every track (CRC and FlatBuffers verifier for mocap, declared sizes for audio and control envelopes).
- **16 MiB per payload.** A subscriber drops a payload over 16 MiB (16,777,216 bytes) with a warning in the log and the subscription goes on; the publisher is not told, and `moq_publish_data` does not check the size. A subscriber reserves at most 64 KiB before a payload's bytes arrive, so an announced size can no longer exhaust memory.
- `moq_publisher_destroy` ends the open group at once; its payloads are still delivered.

## Refresh Workflow

1. Clone or update the upstream repository under `ProjectSandbox/External/moq-ffi`, and point the submodule at the release's commit.
2. Prefer the release assets: download `moq-ffi-plugin-windows-x64.zip` from the release, check its SHA256 against the digest GitHub shows, and inspect its file list before extracting it.
3. To build instead (or to check a build), on Win64 with the Rust version `build-ffi.yml` pins (1.87.0 for `v0.2.1`):
   ```powershell
   cd ProjectSandbox/External/moq-ffi/moq_ffi
   $env:RUSTFLAGS = "-C target-feature=+crt-static"
   cargo build --release --locked --features with_moq_draft18
   pwsh ../tools/package-plugin.ps1 -CrateDir . -OutDir ../../artifacts/plugin-windows-x64 -ThirdPartyName moq_ffi
   ```
   `--locked` matters: `Cargo.lock` pins dependency versions that still build with that Rust version, and a newer resolution changes the licence set below. The feature selects the MoQ draft: it must match the relay (`with_moq_draft18` for Cloudflare's hosted relay). A local build is not byte-identical to the release's; record which one was used.
4. Copy the packaged contents into this directory, preserving the `include/`, `lib/<Platform>/Release/`, and `bin/<Platform>/Release/` layout. Do not commit `moq_ffi.pdb`: record its SHA256 below and attach it to the next release (`Build/README.md`, "Debug symbols"). CI fails if a `.pdb` is tracked.
5. Update the tables above with the new tag, commit, build flags, and **SHA256 hashes** for each binary.
6. Regenerate the licence notices (next section) from the same commit, and re-run the symbol scan in `THIRD_PARTY_NOTICES.md` §2.
7. Check that the DLL's `moq_version()` string still names the draft `FMoQFfiSupport::IsSupportedVersion` accepts, and that the exports and declarations `FMoQFfiApi` binds are unchanged; the fake moq-ffi in `Open3DBroadcastTests` cites this header, so re-check its citations.
8. Run the Unreal build once to ensure `Open3DTransportMoQ.Build.cs` can locate the new files and that the module loads and validates them at runtime (`FMoQFfiSupport::ValidateLibrary`).
9. Commit the updated binaries and this README together.

## Licence notices

`THIRD_PARTY_NOTICES.md` lists every crate linked into the DLL and the native components, and `CRATE_LICENSES.md` holds the licence texts. `CRATE_LICENSES.md` is generated by `cargo about` (0.9.3) from the crate sources in the Cargo registry, offline, with the configuration and template in `Build/moq-ffi-about/`:

```bash
# in a checkout of moq-ffi at the vendored commit
cd moq_ffi
cargo fetch --locked
cargo about generate --frozen --features with_moq_draft18 \
  -c <repo>/Build/moq-ffi-about/about.toml \
  -o <repo>/ProjectSandbox/Plugins/Open3DBroadcast/Source/Open3DTransportMoQ/ThirdParty/moq-ffi/CRATE_LICENSES.md \
  <repo>/Build/moq-ffi-about/crate-licenses.md.hbs
```

The crate table in `THIRD_PARTY_NOTICES.md` comes from `cargo tree --locked --features with_moq_draft18 --target x86_64-pc-windows-msvc -e normal,no-proc-macro`, which is what is linked (see that file).

## Troubleshooting Checklist

- **Build Failure:** `Open3DTransportMoQ.Build.cs` throws if the `.lib` or DLL is missing. Re-run step 4.
- **Runtime Failure:** Check `LogMoQFfiSupport` output. "MoQ FFI build mismatch (reported '...')" means the DLL is not the IETF Draft 18 build: replace it with this release's DLL, or rebuild with `--features with_moq_draft18`. "missing required symbols" means the DLL is older than the header the module was built against. Otherwise confirm the hashes match the table above.
- **Platform Support:** Only Win64 binaries are available today. The module is not built for other platforms (see above).

For deeper debugging guidance (panic handling, async dispatcher expectations, Cloudflare relay integration, etc.) consult the documentation in `ProjectSandbox/External/moq-ffi`.
