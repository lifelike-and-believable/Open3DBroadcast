# NNG (prebuilt, Win64)

Static library for the NNG transport (`Open3DTransportNNG`). The licence is `LICENSE.txt` (MIT).

## Provenance

Built by `.github/workflows/build-nng.yml`, which fetches the tag, checks that it resolves to the commit below, builds, and uploads the library, the headers and a `build-info.json` with these values.

| Item | Value |
| --- | --- |
| Upstream | https://github.com/nanomsg/nng |
| Version | 1.3.2 (tag `v1.3.2`) |
| Commit | `32b12a311e1f490f0d5c629ce887edfbf18f2d2c` |
| Built | 2026-11-30T15:05:15Z, by [workflow run 46446157297](https://github.com/lifelike-and-believable/Open3DBroadcast/actions/runs/46446157297) at repository commit `865c49c5720cf46d6992fa8c1cf41dee8bd6139d`, on the self-hosted Windows runner that builds the plugin |
| Compiler | MSVC 19.52.37029 for x64 (toolset 14.52.37025, Visual Studio 2026 Build Tools), Windows SDK 10.0.26100.0 |
| Build tools | CMake 4.4.0, Ninja 1.13.2 |
| CMake flags | `-DCMAKE_BUILD_TYPE=Release -DBUILD_SHARED_LIBS=OFF -DNNG_ENABLE_TLS=OFF -DNNG_TESTS=OFF -DNNG_TOOLS=OFF -DNNG_ENABLE_NNGCAT=OFF -DCMAKE_POLICY_VERSION_MINIMUM=3.5` |
| Compiler flags | `/DWIN32 /D_WINDOWS /W3 /MD /O2 /Ob2 /DNDEBUG` (CMake's Release defaults; no `/GL`) |
| TLS | Off. The `nng_tls_*` symbols in the library are NNG's TLS interface with no engine behind it; the library holds no `mbedtls_` symbol |

Why this tag: the headers tracked before said 1.3.0, and the core's `thirdparty/nng` submodule is pinned to `3fe636344e0d09d7194687fa70ff3881476c27af`, an untagged commit between `v1.3.0` and `v1.3.1`. `v1.3.2` is the last 1.3 patch release and contains that commit.

The library is not reproducible byte for byte (MSVC writes timestamps into it), so another run of the workflow gives another SHA256. The workflow runs on every push to a pull request that changes it; only the run named above produced the tracked file.

The toolset is newer than the MSVC 14.44 that Visual Studio 2022 ships. A linker is only guaranteed to read libraries from its own or an older compiler, so linking this file with a 14.44 toolchain is not covered by that guarantee; the runner cannot build with one: its two Visual Studio 2026 installs hold toolsets 14.50, 14.51 and 14.52 and no Visual Studio 2022 toolset (listed by the workflow on 2026-11-30).

The file this replaced was an NNG 1.3.0 Release build from the Open3DStream repository's Windows runner, with no recorded commit, build flags or date.

## Artifact inventory (Win64)

| Relative Path | Description | SHA256 |
| --- | --- | --- |
| `lib/Win64/nng.lib` | Static library linked by `Open3DTransportNNG.Build.cs` | `5673D020509DF3765C036F07F8369944D39CAA02FC94ED16A95C0B25D8CD8A8B` |
| `include/nng/` | NNG headers, as installed by the same build | (text files, not hashed) |

`Build/Scripts/check-third-party-binaries.py` (run in CI) fails when the hash above differs from the tracked file.

## Refreshing

1. In `.github/workflows/build-nng.yml`, set `NNG_TAG` and `NNG_COMMIT` (the commit the tag points to) and open a pull request; the change starts the build.
2. Download the run's `nng-win64-<tag>` artifact and copy its `lib/`, `include/` and `LICENSE.txt` here.
3. Update the provenance table from the artifact's `build-info.json`, and the SHA256 above, in the same commit.
4. The pull request's UE build and the NNG automation tests show that `Open3DTransportNNG` links and runs with it.
