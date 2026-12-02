# NNG (prebuilt, Win64)

Static library for the NNG transport (`Open3DTransportNNG`). The licence is `LICENSE.txt` (MIT).

## Provenance

Built by `.github/workflows/build-nng.yml`, which fetches the tag, checks that it resolves to the commit below, builds, and uploads the library, the headers and a `build-info.json` with these values.

**Pending rebuild.** The headers and `LICENSE.txt` here are NNG `v1.12.5`, copied from the tag (identical to what its `cmake --install` installs). `lib/Win64/nng.lib` is still the `v1.3.2` build below until `.github/workflows/build-nng.yml` has run for `v1.12.5` and its artifact replaces it; the rows marked "pending" and the SHA256 in the inventory are filled in from that run's `build-info.json`.

| Item | Value |
| --- | --- |
| Upstream | https://github.com/nanomsg/nng |
| Version | 1.12.5 (tag `v1.12.5`) |
| Commit | `437a5f746722dee04020dc8869894c1f1f02b177` |
| Built | Pending the `build-nng.yml` run for `v1.12.5`. The tracked `nng.lib` is the `v1.3.2` build (commit `32b12a311e1f490f0d5c629ce887edfbf18f2d2c`) of 2026-11-30T15:15:58Z, [workflow run 46448257288](https://github.com/lifelike-and-believable/Open3DBroadcast/actions/runs/46448257288) at repository commit `769d516f9281a1113d9b63cd7a7449c719664fd1` |
| Compiler | Pending. The `v1.3.2` build used MSVC 19.44.35230 for x64 (toolset 14.44.35207, the Visual Studio 2022 toolset, installed in the runner's Visual Studio 2026 Build Tools and selected by `NNG_MSVC_TOOLSET` in the workflow), Windows SDK 10.0.26100.0 |
| Build tools | Pending. The `v1.3.2` build used CMake 4.4.0, Ninja 1.13.2 |
| CMake flags | `-DCMAKE_BUILD_TYPE=Release -DBUILD_SHARED_LIBS=OFF -DNNG_ENABLE_TLS=OFF -DNNG_TESTS=OFF -DNNG_TOOLS=OFF -DNNG_ENABLE_NNGCAT=OFF` (the `v1.3.2` build also passed `-DCMAKE_POLICY_VERSION_MINIMUM=3.5`; NNG 1.12 requires CMake 3.15 and no longer needs it) |
| Compiler flags | Pending. The `v1.3.2` build used `/DWIN32 /D_WINDOWS /W3 /MD /O2 /Ob2 /DNDEBUG` (CMake's Release defaults; no `/GL`) |
| TLS | Off (`NNG_ENABLE_TLS=OFF`, so NNG 1.12.5 selects TLS engine `none` and its `nng_tls_*` functions return `NNG_ENOTSUP`). The `mbedtls_` symbol scan is pending the new library; the `v1.3.2` library held none |

Why `v1.12.5`: the latest 1.x release (2.x changes the API). Within 1.x the core and the plugin needed one change: `nng_setopt`, deprecated, is replaced by `nng_socket_set`. The `thirdparty/nng` submodule points at the same commit, so the core tests, the Repeater and the plugin use one NNG source; move the two together.

Why `v1.3.2` before that: the headers tracked before said 1.3.0, and the core's `thirdparty/nng` submodule was pinned to `3fe636344e0d09d7194687fa70ff3881476c27af`, an untagged commit between `v1.3.0` and `v1.3.1`. `v1.3.2` is the last 1.3 patch release and contains that commit.

The library is not reproducible byte for byte (MSVC writes timestamps into it), so another run of the workflow gives another SHA256. The workflow runs on every push to a pull request that changes it; only the run named above produced the tracked file.

Why this toolset: a linker is only guaranteed to read libraries from its own or an older compiler. 14.44 is the oldest toolset that links the plugin (the development machine's); the runner's default, 14.52, is newer.

The file this replaced was an NNG 1.3.0 Release build from the Open3DStream repository's Windows runner, with no recorded commit, build flags or date.

## Artifact inventory (Win64)

| Relative Path | Description | SHA256 |
| --- | --- | --- |
| `lib/Win64/nng.lib` | Static library linked by `Open3DTransportNNG.Build.cs` (still the `v1.3.2` build; the `v1.12.5` build and its hash are pending) | `41E55947070E6551F0C3D878E669EFE801F1B3BC0BB6F89ABA9288E55C30370B` |
| `include/nng/` | NNG `v1.12.5` headers (the tag's `include/`, which its install copies unchanged) | (text files, not hashed) |

`Build/Scripts/check-third-party-binaries.py` (run in CI) fails when the hash above differs from the tracked file.

## Refreshing

1. In `.github/workflows/build-nng.yml`, set `NNG_TAG` and `NNG_COMMIT` (the commit the tag points to), or `NNG_MSVC_TOOLSET`, and open a pull request; the change starts the build.
2. Download the run's `nng-win64-<tag>` artifact and copy its `lib/`, `include/` and `LICENSE.txt` here.
3. Update the provenance table from the artifact's `build-info.json`, and the SHA256 above, in the same commit.
4. The pull request's UE build and the NNG automation tests show that `Open3DTransportNNG` links and runs with it.
