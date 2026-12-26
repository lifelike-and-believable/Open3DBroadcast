# Fab requirements for Open3DBroadcast (WP-F0)

Drafted 2026-12-01 by a cloud session for the maintainer to review (WP-F0's acceptance is that review). It records what Fab asks of a code plugin, where each rule comes from, and where `develop` (dafb348) stands against it. The status column replaces the 2026-09-29 checklist in [`fab-ci-docs.md`](../review/2026-09-plugin-review/fab-ci-docs.md#fab-submission-checklist), which is kept as the record of that review.

## How these rules were read, and what is still unverified

The live Fab Technical Requirements page (`https://www.fab.com/technical-requirements`, also `support.fab.com` and `dev.epicgames.com`) is rendered by JavaScript, and the cloud session's network blocks those hosts outright. What could be read on 2026-12-01:

- **Read directly (marked F):** Epic's "Asset file format and structure requirements in Fab" (`https://dev.epicgames.com/documentation/fab/asset-file-format-and-structure-requirements-in-fab`, through a fetch service), Epic staff posts on the Unreal forums, and Epic's May 2025 announcement on AI-generated products.
- **Second-hand (marked S):** TR numbers quoted by other projects preparing Fab submissions (for example `github.com/GhzGarage/MantleCore/issues/33` and `github.com/CarlxsMG/UEAgent/pull/28`). The TR numbers agree with the ones this repository already cites (TR 4.3.6.1.b in `Build/README.md`).

**Maintainer step:** open the live TR page in a browser and check every S row below against it, plus the "Plugin Compilation Environment" page. Note the date you checked here.

## Requirements and status

| # | Requirement | Source | Status on `develop` | Evidence |
|---|---|---|---|---|
| 1 | One `.zip` per plugin and engine version, not encrypted, downloadable without permissions | F | pass | `fab-package.py --engine-version` writes one zip per engine with a single top-level `Open3DBroadcast/` folder (`Build/README.md`, "Fab source package") |
| 2 | Layout: `.uplugin`, `Source`, `Config`, optional `Content`/`Resources`; at least one code module | F | pass | Zip holds `Source/` (9 modules plus `Open3DBroadcastBuildFlags` and `ThirdParty`), `Config/FilterPlugin.ini`, `Resources/Icon128.png` |
| 3 | Fab builds the plugin from source for each selected engine; a failed build returns the submission to draft | F | pass in CI | `Build-FabZip.ps1` runs BuildPlugin with `-FailOnWarnings` on the zip's contents for UE 5.7, 5.8 and 5.9 (ADR 0019). The first CI build of #473 with #474 was still running on 2026-12-01 |
| 4 | No `Binaries/`, `Intermediate/`, `Saved/`; no `.exe`/`.msi`; paths under 170 characters (TR 4.3.7.3.a) | S | pass, path length close | `fab-package.py` fails on `Binaries/`, `Intermediate/`, `.pdb`, `.py`. Nothing checks path length. The longest zip path is 98 characters (`Open3DBroadcast/Source/Open3DTransportNNG/ThirdParty/nng/include/nng/transport/zerotier/zerotier.h`), about 160 under `C:/Program Files/Epic Games/UE_5.7/Engine/Plugins/Marketplace/`. Confirm how Fab counts the limit |
| 5 | Source for every code module (TR 4.3.6.1.a); BuildPlugin passes on a launcher engine (TR 4.3.6.2.b) | S | pass | The core library ships as source (`Source/ThirdParty/Open3DStreamCore`, ADR 0003). **Unverified:** whether Fab accepts the prebuilt third-party binaries (`moq_ffi.dll`, `moq_ffi.dll.lib`, `nng.lib`, and with ADR 0018 `livekit_ffi.dll` and its `.lib`). No source read says either way; ask Fab support if the TR page is silent |
| 6 | File and folder names use letters, digits and underscores | S | check | Not checked by any script. One shipped folder has a hyphen: `Source/Open3DTransportMoQ/ThirdParty/moq-ffi/` (referenced from `Open3DTransportMoQ.Build.cs` and `MoQFfiSupport.cpp`). Confirm whether the rule covers third-party folders before renaming it |
| 7 | Copyright notice with publisher and year in every source file, including `.Build.cs` (TR 4.3.6.1.b) | S | pass | `check-copyright-headers.py`: 353 checked, 0 allowlisted |
| 8 | `EngineVersion` set to the target engine (TR 4.3.6.a) | S | pass | Stamped `5.7.0`, `5.8.0` or `5.9.0` by `fab-package.py` (rule O3D-005) |
| 9 | `PlatformAllowList` or `PlatformDenyList` on every module (TR 4.3.6.b) | S | pass | Every module has `"PlatformAllowList": [ "Win64" ]`; `fab-package.py` fails without it |
| 10 | `FabURL` (formerly `MarketplaceURL`) set once the listing exists (TR 4.3.6.c) | S | open, maintainer | `MarketplaceURL` is empty. Fill it after the first submission creates the listing; check whether the key is now `FabURL` |
| 11 | Works when installed to `Engine/Plugins/Marketplace` (TR 4.3.6.3.a) | S | not verified | WP-F10 dry run, at the desk |
| 12 | Dependencies on Experimental or Beta engine plugins declared (TR 4.3.1.d); no dependency on another seller's plugin | S | open (ADR 0018) | LiveLink ships with the engine. Video adds the engine's AVCodecs plugins, which are Experimental (ADR 0017): declare them in `Open3DBroadcast.uplugin` and in the listing, and confirm Fab's farm builds the plugin with them (ADR 0018 gate G-W4) |
| 13 | Third-party software declared, with licences (TR 4.2.5) | S | open | `THIRD_PARTY_LICENSES.md` covers the shipped binaries. MoQ gate G3 is open for the ICU/`ring` notices (L3, counsel; ADR 0002). L2 (where the OpenSSL/SSLeay acknowledgement appears) applied only to `moq_ffi.dll` and is resolved by moq-ffi v0.2.3: its `aws-lc-sys` 0.47.0 has no OpenSSL licence term (AWS-LC relicensed that code to Apache-2.0), so no acknowledgement is required. Crypto export (L4) is settled: mass market, ECCN 5D992.c (maintainer, 2026-12-01). With WebRTC in the package (ADR 0018), `livekit_ffi.dll` ships generated notices for libwebrtc, its bundled libraries and its Rust crates; the patent grants of webrtc, libvpx and libaom ship with it (gate G-W2 met). L3 now covers the Rust notices of both DLLs. Opus comes from the engine's `libOpus` module (#479) |
| 14 | Required dependencies and external services named in the description | F (Unity section; assumed for Unreal) | open, listing text | The listing must say that MoQ needs a draft-18 relay and WebRTC a LiveKit server, that video is H.264 (through Windows' own hardware codecs; Windows N needs the Media Feature Pack), VP8, VP9 and AV1, and which GPUs encode in hardware |
| 15 | "Created with AI" / generative-AI field answered correctly | F (May 2025) | decided | Maintainer, 2026-12-01: the code was written with AI coding assistance and the product contains no generative-AI content (no generated images, models, audio or text assets). Answer the field accordingly; Epic's May 2025 announcement concerns generated content, and has not ruled on AI-assisted code |
| 16 | Free English documentation covering use and setup | F | pass, URL to fix | `README.md`, `USER_GUIDE.md` ship in the zip. `DocsURL` points at a `develop` blob, not a versioned page (FAB-13) |
| 17 | Base functionality stands on its own; paid or licensed extras only if the base meets the bar | F | pass | All transports, WebRTC included, are in the Fab package (ADR 0018); nothing is sold separately |
| 18 | Listing media: icon, gallery images, video | S (seller blog, not Epic) | open, maintainer | Commonly cited: 512×512 thumbnail, at least 5 gallery images at 1920×1080, a 60–90 s video. Check the live listing form |
| 19 | No errors or consequential warnings | S | pass in CI | BuildPlugin with `-FailOnWarnings`, plus a strict build |
| 20 | Engine versions | F | 5.7, 5.8 and 5.9 (ADR 0019) | Fab is not limited to the three newest versions (Epic staff, forum). Confirm 5.8 and 5.9 are selectable in the listing form (WP-V8b) |

## Work left before submission

The 2026-12-01 batch is done: #476 (MoQ "Experimental" label and one-time draft-18 Warning), #477 (CHANGELOG in the Fab zip, licence-index check), #478 (findings markers, draft-07 leftovers), #479 (engine `libOpus`) and #480 (`LICENSE`) merged. #481 (site URLs) waits for the pages.

**Scope change, 2026-12-01 ([ADR 0018](../adr/0018-webrtc-and-video-in-fab-1-0.md)):** 1.0 ships WebRTC inside the main plugin and video over MoQ and WebRTC. Submission now also waits on:

- **G-W1 codec scan:** `check-no-video-codecs.sh` passes on the Fab zip with `livekit_ffi` v0.4.0 in it (WR-0, #484).
- **G-W2 notices:** generated notices for everything in `livekit_ffi.dll`, checked by the licence index (#488). The DLL on `develop` ships `NOTICE.md`, `THIRD_PARTY_LICENSES_LIBWEBRTC.md` and `THIRD_PARTY_LICENSES_RUST.md` from the release, and `fab-package.py` requires them. It uses the OS certificate store, so `webpki-roots` (MPL-2.0) is no longer in it (livekit-ffi #20). The patent grants of webrtc, libvpx (VP8/VP9) and libaom (AOMedia Patent License 1.0) ship beside them as `PATENTS_*.txt` and `fab-package.py` requires them too (maintainer, 2026-12-02; livekit-ffi #22). Met.
- **G-W3 counsel:** L1 reframed for the codec-free DLL in Fab, W2 (patent-pool claims on VP8, VP9 and AV1). W1 is settled: counsel cleared H.264 through the OS's codecs on 2026-12-01, provided no H.264 code ships, which G-W1's codec scan enforces.
- **G-W4 Fab rules:** the Experimental AVCodecs dependency declared and building on Fab's farm; prebuilt `livekit_ffi.dll` accepted (row 5).
- **G-W5 the work:** WP-F12 (WebRTC back in the main plugin), ADR 0016 (MoQ video) written and accepted, ADR 0017 (WebRTC media) accepted, their work packages merged with tests, and the desk runs in ADR 0018. Both ADRs were accepted on 2026-12-03; the desk runs are still owed.

Decided by the maintainer (2026-12-01):

- **First Fab release is 1.0.0.** The descriptor's `1.0` placeholder is replaced by the release gate from the tag `open3dbroadcast-v1.0.0`; before tagging, merge a `## [1.0.0] - <date>` CHANGELOG section naming the protocol, transport API and core versions (`Build/README.md`, "Releases").
- **URLs** (`CreatedByURL`, `DocsURL`, `SupportURL`) will be pages on the Lifelike & Believable site, which links to the repository. The descriptors and docs change once those pages exist.
- **A sample map ships** (WP-U5, UX-1). It is authored in the editor at the desk; the plugin then needs `"CanContainContent": true` and a `Content/` folder, and the map may use only engine content and the plugin's own assets (the sandbox maps rely on project and template content).
- **AI disclosure:** see row 15.
- **WebRTC and video ship in 1.0** inside the main plugin (ADR 0018, WP-F12).

Still open:

- **The LiveLink source name** (UX-5).
- **Counsel question L3** (MoQ gate G3), the reframed L1 and W2 (ADR 0018 gate G-W3). L2 is resolved: moq-ffi v0.2.3 links `aws-lc-sys` 0.47.0, which has no OpenSSL licence term. W1 (H.264 through the OS's hardware codecs) is settled: counsel cleared it on 2026-12-01 while no H.264 code ships. L4 is settled (mass market, maintainer, 2026-12-01), and mlkem-native is under its MIT option (#477).

At the desk:

- Check the S rows against the live TR page; answer rows 5, 6 and 15 with Fab support if the page is silent.
- WP-F10: install the CI Fab zip into a clean UE 5.7 project (and 5.8 and 5.9) under `Engine/Plugins/Marketplace`, enable it, run the USER_GUIDE quick start.
- Video over MoQ and WebRTC between two machines, a browser viewer on WebRTC, and a receiving machine with the engine's Pixel Streaming running in the same process (ADR 0018, G-W5; W10, receiver side only since 2026-12-03).
- MoQ against Cloudflare's draft-18 relay (`docs/dev/Open3DTransportMoQ/CLOUDFLARE_RELAY_TESTING.md`); never run with the plugin.
- A release dry run (`open3dbroadcast-plugin-release.yml`, manual), which produces the Fab zips; then the tag.
- Fab seller account, listing text (Beta; MoQ Experimental, draft-18; video codecs and GPU note; the Experimental AVCodecs dependency; any counsel-required acknowledgement), media, and the upload.
