# moq-ffi Vendored Artifacts

This directory contains the prebuilt **moq-ffi** package used by the `Open3DTransportMoQ` module. The binaries bridge Unreal Engine C++ code to Cloudflare's Media over QUIC transport implementation, `moq-transport` from [cloudflare/moq-rs](https://github.com/cloudflare/moq-rs), built for IETF draft-ietf-moq-transport-18.

> ℹ️ For full production-readiness details, build notes, and diagnostic procedures see `ProjectSandbox/External/moq-ffi/README.md`.

## Upstream Provenance

| Item | Value |
| --- | --- |
| Repository | https://github.com/lifelike-and-believable/moq-ffi |
| Release tag | `v0.2.0` (published 2026-12-01) |
| Commit | `2b25bd1e40c36aed1074d5f123a08b98391c789c` (the merge commit on `main` the tag points at; the same commit `ProjectSandbox/External/moq-ffi` pins) |
| MoQ transport | crates.io `moq-transport =0.17.1` (Cloudflare moq-rs `main`), IETF draft-18; no longer the moq-rs `draft-ietf-moq-transport-07` branch |
| Build Profile | `cargo build --release --locked --features with_moq_draft18`, `x86_64-pc-windows-msvc`, static CRT (`RUSTFLAGS=-C target-feature=+crt-static`), Rust 1.87.0 |
| Build | moq-ffi's `.github/workflows/build-ffi.yml`, job "Windows (MSVC) Release" of run `46543896233` (release event for `v0.2.0`), runner image `windows-2025-vs2026` 20261123.321.1 (Visual Studio Enterprise 2026 18.12; the DLL's PE header records linker 14.52) |
| Drop Date | 2026-12-01 |

Only Win64 artifacts are shipped, and the module is Win64-only (`PlatformAllowList` in `Open3DBroadcast.uplugin`, ADR 0001). If the module is ever configured for another platform, `O3D_WITH_TRANSPORT_MOQ` is forced to 0 and it builds as a stub. `Open3DTransportMoQ.Build.cs` has no Linux or macOS paths (BUILD-2); add them together with the binaries.

## Artifact Inventory (Win64)

| Relative Path | Description | SHA256 |
| --- | --- | --- |
| `bin/Win64/Release/moq_ffi.dll` | Runtime DLL loaded by the module through `FO3DFfiLibrary` (Open3DShared) | `0E6F9588CE9605069B0E8EBF444A40B49C9EE64C821384853882677B1E5E843C` |
| `moq_ffi.pdb` (not in the tree; release asset, see `Build/README.md`, "Debug symbols") | Debug symbols for crash triage | `091AC49A3D47708B4623559D162B50125F48B6CB6196FA2321A02BB1C0C381AF` |
| `lib/Win64/Release/moq_ffi.dll.lib` | Import library linked at build time | `084494C2DA6E5D457FF0315FB4A7653CD2AA8AF974214E59E843FECEF6AADBED` |
| `include/moq_ffi.h` | C API header | (text file, not hashed—see upstream repo) |

Release assets they came from: `moq-ffi-plugin-windows-x64.zip` (SHA256 `B14C46063F6749A53C840D1784A6769B7CC5E14CFAABB8A833A05D7059284A9B`) and, for the `.pdb` hash cross-check, `moq-ffi-sdk-windows-x64.zip` (SHA256 `DF479136BE3DE724CCDDAAFF0D95EAC712CB99F9EDC9E3CBD3D8261C96392250`). Both hashes match the digests GitHub records for the assets.

> **Provenance verified 2026-12-01.** The tracked `moq_ffi.dll` and `moq_ffi.dll.lib` are byte-identical to those in `moq-ffi-plugin-windows-x64.zip` of release `v0.2.0`, and the DLL, import library and `.pdb` in `moq-ffi-sdk-windows-x64.zip` are byte-identical to the plugin zip's. `include/moq_ffi.h` is byte-identical to the release's header modulo line endings (the release ships it with CRLF; `.gitattributes` stores text with LF), and to `moq_ffi/include/moq_ffi.h` at commit `2b25bd1`. The DLL reports `moq_ffi 0.1.0 (IETF Draft 18)` (read with `strings`, not by running it), and `llvm-objdump -p` lists the 14 exports `FMoQFfiApi` binds among its 20 `moq_*` exports; the import library names the same 20. The DLL imports no MSVC runtime DLL (static CRT). The release job compiled only the `moq_ffi` crate itself: every dependency, including the C code of `aws-lc-sys`, was restored from the workflow's Rust cache (`Swatinem/rust-cache`, key `v0-rust-windows-msvc-Windows_NT-x64-3b7079ed-8048abef`) built by an earlier run of the same workflow, so the toolset that compiled those objects is not recorded in this run's log. The embedded source paths name only the CI runner's `C:\Users\runneradmin\.cargo\registry` (panic locations); no personal paths. Before this drop the tree held `v0.1.7` (commit `f0f2501`, draft-07, DLL SHA256 `BB722F44...46FF`).

### Known issues in `v0.2.0`

Both are upstream wording or behaviour, recorded here so a reader of the header does not rely on them; neither is worked around in the plugin.

- **Stream mode does not keep publish order across objects.** The `v0.2.0` header says data arrives "in publish order within each active period". That is not guaranteed: in stream mode every payload travels on a QUIC stream of its own, and streams are not ordered relative to each other, so two objects published 20 ms apart were seen arriving swapped against Cloudflare's relay (2026-12-01). The wording is being corrected upstream. How the plugin copes is in the module README, "Ordering".
- **A stream reset in the middle of an object can deliver a truncated payload** to the data callback. Fixed upstream after `v0.2.0`. The plugin rejects such a payload on every track before it is used: a mocap frame's CRC-32 over the whole payload and the FlatBuffers verifier fail (`CheckFrame` in `src/o3ds/model.cpp`, run by `PeekPacketMeta` and `SubjectList::Parse`); an audio payload's declared label, subject and data sizes exceed what arrived (`DeserializeAudioImpl` in `Open3DShared/Private/O3DAudioSerialization.cpp` returns `Truncated`); a control envelope's declared payload size exceeds what arrived (`ReadEnvelopeHeader` in `src/o3ds/wire_format.cpp`), and the control message inside is FlatBuffers-verified (`src/o3ds/control.cpp`). The frame counts as a receive error or a rejected packet.

## Refresh Workflow

1. Clone or update the upstream repository under `ProjectSandbox/External/moq-ffi`, and point the submodule at the release's commit.
2. Prefer the release assets: download `moq-ffi-plugin-windows-x64.zip` from the release, check its SHA256 against the digest GitHub shows, and inspect its file list before extracting it.
3. To build instead (or to check a build), on Win64 with the Rust version `build-ffi.yml` pins (1.87.0 for `v0.2.0`):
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
