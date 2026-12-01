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
| 3 | Fab builds the plugin from source for each selected engine; a failed build returns the submission to draft | F | pass in CI | `Build-FabZip.ps1` runs BuildPlugin with `-FailOnWarnings` on the zip's contents for UE 5.7 and 5.8 (ADR 0014). The first CI build of #473 with #474 was still running on 2026-12-01 |
| 4 | No `Binaries/`, `Intermediate/`, `Saved/`; no `.exe`/`.msi`; paths under 170 characters (TR 4.3.7.3.a) | S | pass, path length close | `fab-package.py` fails on `Binaries/`, `Intermediate/`, `.pdb`, `.py`. Nothing checks path length. The longest zip path is 98 characters (`Open3DBroadcast/Source/Open3DTransportNNG/ThirdParty/nng/include/nng/transport/zerotier/zerotier.h`), about 160 under `C:/Program Files/Epic Games/UE_5.7/Engine/Plugins/Marketplace/`. Confirm how Fab counts the limit |
| 5 | Source for every code module (TR 4.3.6.1.a); BuildPlugin passes on a launcher engine (TR 4.3.6.2.b) | S | pass | The core library ships as source (`Source/ThirdParty/Open3DStreamCore`, ADR 0003). **Unverified:** whether Fab accepts the prebuilt third-party binaries (`moq_ffi.dll`, `moq_ffi.dll.lib`, `nng.lib`, `opus.lib`). No source read says either way; ask Fab support if the TR page is silent |
| 6 | File and folder names use letters, digits and underscores | S | check | Not checked by any script. One shipped folder has a hyphen: `Source/Open3DTransportMoQ/ThirdParty/moq-ffi/` (referenced from `Open3DTransportMoQ.Build.cs` and `MoQFfiSupport.cpp`). Confirm whether the rule covers third-party folders before renaming it |
| 7 | Copyright notice with publisher and year in every source file, including `.Build.cs` (TR 4.3.6.1.b) | S | pass | `check-copyright-headers.py`: 353 checked, 0 allowlisted |
| 8 | `EngineVersion` set to the target engine (TR 4.3.6.a) | S | pass | Stamped `5.7.0` or `5.8.0` by `fab-package.py` (rule O3D-005) |
| 9 | `PlatformAllowList` or `PlatformDenyList` on every module (TR 4.3.6.b) | S | pass | Every module has `"PlatformAllowList": [ "Win64" ]`; `fab-package.py` fails without it |
| 10 | `FabURL` (formerly `MarketplaceURL`) set once the listing exists (TR 4.3.6.c) | S | open, maintainer | `MarketplaceURL` is empty. Fill it after the first submission creates the listing; check whether the key is now `FabURL` |
| 11 | Works when installed to `Engine/Plugins/Marketplace` (TR 4.3.6.3.a) | S | not verified | WP-F10 dry run, at the desk |
| 12 | Dependencies on Experimental or Beta engine plugins declared (TR 4.3.1.d); no dependency on another seller's plugin | S | pass | Only LiveLink, which ships with the engine. The WebRTC add-on depends on this plugin, but it is not on Fab |
| 13 | Third-party software declared, with licences (TR 4.2.5) | S | open | `THIRD_PARTY_LICENSES.md` covers the shipped binaries. MoQ gate G3 is open: the OpenSSL/SSLeay acknowledgement placement is a counsel question (L2), and the ICU/`ring` notices (L3) and crypto export (L4) too (ADR 0002). Opus provenance is open (`Source/ThirdParty/opus/README.md`) |
| 14 | Required dependencies and external services named in the description | F (Unity section; assumed for Unreal) | open, listing text | The listing must say that MoQ needs a draft-18 relay, and that WebRTC is a separate free add-on |
| 15 | "Created with AI" / generative-AI field answered correctly | F (May 2025) | decided | Maintainer, 2026-12-01: the code was written with AI coding assistance and the product contains no generative-AI content (no generated images, models, audio or text assets). Answer the field accordingly; Epic's May 2025 announcement concerns generated content, and has not ruled on AI-assisted code |
| 16 | Free English documentation covering use and setup | F | pass, URL to fix | `README.md`, `USER_GUIDE.md` ship in the zip. `DocsURL` points at a `develop` blob, not a versioned page (FAB-13) |
| 17 | Base functionality stands on its own; paid or licensed extras only if the base meets the bar | F | pass | All transports except WebRTC are in the Fab package; the add-on is free |
| 18 | Listing media: icon, gallery images, video | S (seller blog, not Epic) | open, maintainer | Commonly cited: 512×512 thumbnail, at least 5 gallery images at 1920×1080, a 60–90 s video. Check the live listing form |
| 19 | No errors or consequential warnings | S | pass in CI | BuildPlugin with `-FailOnWarnings`, plus a strict build |
| 20 | Engine versions | F | 5.7 and 5.8 (ADR 0014) | Fab is not limited to the three newest versions (Epic staff, forum). Confirm 5.8 is selectable in the listing form (WP-V8b) |

## Work left before submission

Agent work in the repository (each its own PR):

- **MoQ "Experimental" label** in the transport picker and a one-time Warning naming draft-18 (ADR 0002 §4 and its draft-18 note; FAB-12's code half).
- **CHANGELOG in the Fab zip** (ADR 0009 item 5) and the **licence-index check** in `fab-package.py` (ADR 0002 §5, WP-F5 acceptance).
- **Bookkeeping:** `Status:` markers for findings fixed by later PRs (FAB-10/SHR-23 partly, FAB-13, UX-5 partly, RCV-8, SHR-38 and others the 2026-12-01 audit listed); HANDOFF §0a for #471 to #474 and §5's stale branch-protection line; draft-07 leftovers in `.gitmodules` (moq-rs `branch`) and `docs/dev/Open3DTransportMoQ/`.

Decided by the maintainer (2026-12-01):

- **First Fab release is 1.0.0.** The descriptor's `1.0` placeholder is replaced by the release gate from the tag `open3dbroadcast-v1.0.0`; before tagging, merge a `## [1.0.0] - <date>` CHANGELOG section naming the protocol, transport API and core versions (`Build/README.md`, "Releases").
- **URLs** (`CreatedByURL`, `DocsURL`, `SupportURL`, the WebRTC add-on download link) will be pages on the Lifelike & Believable site, which links to the repository. The descriptors and docs change once those pages exist.
- **A sample map ships** (WP-U5, UX-1). It is authored in the editor at the desk; the plugin then needs `"CanContainContent": true` and a `Content/` folder, and the map may use only engine content and the plugin's own assets (the sandbox maps rely on project and template content).
- **AI disclosure:** see row 15.

Still open:

- **`LICENSE`.** It is MIT, "Copyright (c) 2020-2024 Alastair Macleod" only, while the rights holder is Lifelike & Believable. Fab sells under its own Standard License; decide what licence text ships in the Fab package and whose notice it carries.
- **The LiveLink source name** (UX-5).
- **Counsel questions L2–L4** (MoQ gate G3), and the mlkem-native licence to elect (`Apache-2.0 OR ISC OR MIT`).
- **Opus:** fix the vendored snapshot's provenance, or link the engine's libOpus.

At the desk:

- Check the S rows against the live TR page; answer rows 5, 6 and 15 with Fab support if the page is silent.
- WP-F10: install the CI Fab zip into a clean UE 5.7 project (and 5.8) under `Engine/Plugins/Marketplace`, enable it, run the USER_GUIDE quick start.
- MoQ against Cloudflare's draft-18 relay (`docs/dev/Open3DTransportMoQ/CLOUDFLARE_RELAY_TESTING.md`); never run with the plugin.
- A release dry run (`open3dbroadcast-plugin-release.yml`, manual), which produces the Fab zips; then the tag.
- Fab seller account, listing text (Beta; MoQ Experimental, draft-18; WebRTC add-on link; any counsel-required acknowledgement), media, and the upload.
