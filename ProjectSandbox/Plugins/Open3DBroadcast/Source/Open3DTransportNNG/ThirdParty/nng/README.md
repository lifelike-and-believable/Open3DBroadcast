# NNG (prebuilt, Win64)

Static library for the NNG transport (`Open3DTransportNNG`). The licence is `LICENSE.txt` (MIT).

## Provenance

Built by `.github/workflows/build-nng.yml`, which fetches the tag, checks that it resolves to the commit below, builds, and uploads the library, the headers and a `build-info.json` with these values.

| Item | Value |
| --- | --- |
| Upstream | https://github.com/nanomsg/nng |
| Version | 1.12.5 (tag `v1.12.5`) |
| Commit | `437a5f746722dee04020dc8869894c1f1f02b177` |
| Built | 2026-12-02T11:19:19Z, [workflow run 46866863648](https://github.com/lifelike-and-believable/Open3DBroadcast/actions/runs/46866863648) at repository commit `0a91ba6eebad900486d23e95a8b7cbd86309c296`, self-hosted runner (Windows X64, Windows 10.0.26300.0) |
| Compiler | MSVC 19.44.35230 for x64 (toolset 14.44.35207, the Visual Studio 2022 toolset, installed in the runner's Visual Studio 2026 Build Tools and selected by `NNG_MSVC_TOOLSET` in the workflow), Windows SDK 10.0.26100.0 |
| Build tools | CMake 4.4.0, Ninja 1.13.2 |
| CMake flags | `-DCMAKE_BUILD_TYPE=Release -DBUILD_SHARED_LIBS=OFF -DNNG_ENABLE_TLS=OFF -DNNG_TESTS=OFF -DNNG_TOOLS=OFF -DNNG_ENABLE_NNGCAT=OFF` |
| Compiler flags | `/DWIN32 /D_WINDOWS /O2 /Ob2 /DNDEBUG` (CMake's Release defaults, as `build-info.json` records them; no `/GL`) |
| TLS | Off (`NNG_ENABLE_TLS=OFF`, so NNG 1.12.5 selects TLS engine `none` and its `nng_tls_*` functions return `NNG_ENOTSUP`). The library holds no `mbedtls_` symbol (`strings -a nng.lib \| grep -c mbedtls_` gives 0) |

Why `v1.12.5`: the latest 1.x release (2.x changes the API). Within 1.x the core and the plugin needed one change: `nng_setopt`, deprecated, is replaced by `nng_socket_set`. The `thirdparty/nng` submodule points at the same commit, so the core tests, the Repeater and the plugin use one NNG source; move the two together.

Why `v1.3.2` before that: the headers tracked before said 1.3.0, and the core's `thirdparty/nng` submodule was pinned to `3fe636344e0d09d7194687fa70ff3881476c27af`, an untagged commit between `v1.3.0` and `v1.3.1`. `v1.3.2` is the last 1.3 patch release and contains that commit.

The library is not reproducible byte for byte (MSVC writes timestamps into it), so another run of the workflow gives another SHA256. The workflow runs on every push to a pull request that changes it; only the run named above produced the tracked file.

Why this toolset: a linker is only guaranteed to read libraries from its own or an older compiler. 14.44 is the oldest toolset that links the plugin (the development machine's); the runner's default, 14.52, is newer.

The file this replaced was an NNG 1.3.0 Release build from the Open3DStream repository's Windows runner, with no recorded commit, build flags or date.

## Artifact inventory (Win64)

| Relative Path | Description | SHA256 |
| --- | --- | --- |
| `lib/Win64/nng.lib` | Static library linked by `Open3DTransportNNG.Build.cs` | `DF164EFF435A02FC2E5647A5C588FA74A9C350E2980158E7005839B4C8C3F961` |
| `include/nng/` | NNG `v1.12.5` headers (the tag's `include/`, which its install copies unchanged) | (text files, not hashed) |

`Build/Scripts/check-third-party-binaries.py` (run in CI) fails when the hash above differs from the tracked file.

## Refreshing

1. In `.github/workflows/build-nng.yml`, set `NNG_TAG` and `NNG_COMMIT` (the commit the tag points to), or `NNG_MSVC_TOOLSET`, and open a pull request; the change starts the build.
2. Download the run's `nng-win64-<tag>` artifact and copy its `lib/`, `include/` and `LICENSE.txt` here.
3. Update the provenance table from the artifact's `build-info.json`, and the SHA256 above, in the same commit.
4. The pull request's UE build and the NNG automation tests show that `Open3DTransportNNG` links and runs with it.
