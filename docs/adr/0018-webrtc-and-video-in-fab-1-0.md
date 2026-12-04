# 0018: WebRTC and video in the Fab 1.0 release

- **Status:** Accepted for scope (maintainer, 2026-12-01: "1.0 will ship with them"). The implementation details are open below.
- **Date:** 2026-12-01
- **Supersedes:** Decision item 1 of [ADR 0002](0002-webrtc-and-moq-in-first-fab-release.md) (WebRTC left out of the Fab package and shipped as a separate add-on) and [WP-F11](../roadmap/plugin-hardening-and-fab-readiness.md). ADR 0002's MoQ decisions (items 3 to 5) still hold.
- **Related:** ADR 0017 (WebRTC mocap, audio and video; Proposed, #483), [ADR 0016](0016-video-over-moq.md) (video over MoQ, Proposed), [`docs/fab/requirements.md`](../fab/requirements.md)

**In one line:** Fab 1.0 ships WebRTC inside the main `Open3DBroadcast` plugin, and video over both MoQ and WebRTC. There is no separate add-on. Submission now waits on the video work and on the gates below.

## Context

- ADR 0002 kept WebRTC out of Fab because `livekit_ffi.dll` contained ffmpeg (LGPL-2.1) and OpenH264. It shipped WebRTC as the `Open3DBroadcastWebRTC` add-on from the website (WP-F11). WebRTC could come back once three conditions held: (a) `check-no-video-codecs.sh` passes, (b) the upstream licence text and generated notices exist (FAB-11), and (c) counsel signs off.
- WR-0 (#484) moves the add-on to the fork's `livekit_ffi` v0.4.0, which is built on the H.264-free libwebrtc `libwebrtc-m137-noh264-1`. The codec scan passes with it, and the fork's MIT `LICENSE` ships. That meets condition (a) and half of (b).
- ADR 0017 adds video tracks to WebRTC: software VP8, VP9 and AV1 from libwebrtc, and a host encoder (NVENC through the engine's AVCodecs). H.264 stays off until counsel answers W1. ADR 0016 is to do the same for MoQ and share capture, encode and display with WebRTC.
- On 2026-12-01 the maintainer decided that 1.0 ships with both.

## Decision

1. **One plugin.** `Open3DTransportWebRTC` moves back into `ProjectSandbox/Plugins/Open3DBroadcast/Source/` (with `git mv`) and is listed in `Open3DBroadcast.uplugin`. The `Open3DBroadcastWebRTC` add-on plugin, its download page and the add-on release asset are retired. `fab-package.py` stops rejecting WebRTC (`ADDON_ONLY_MODULES`), and the codec scan runs on the whole Fab package as a required gate.
2. **Video ships in 1.0 on MoQ and WebRTC.** It is labelled the same way as the transport it rides on. MoQ stays Experimental and the whole plugin stays Beta (ADR 0002 item 4). Video is off unless the user turns it on.
3. **H.264 through the operating system's hardware encoders** (maintainer, 2026-12-01). On both MoQ and WebRTC, H.264 is encoded and decoded only by the OS's native codecs (Media Foundation on Windows, which uses the GPU's NVENC, AMF or Quick Sync encoder), so no H.264 code ships in the plugin and the codec scan keeps passing. VP8, VP9 and AV1 ship as well (software in libwebrtc; AV1 also through NVENC on RTX 40 and newer). Counsel cleared this on 2026-12-01 (W1), on the condition that no H.264 code ships with the plugin. H.264 may therefore be on by default when video is on, and the codec scan (G-W1) is what keeps the condition true. Amended 2026-12-02 (maintainer, W1): H.264 is not the default; VP8 is, on MoQ and WebRTC, and H.264 is opt-in ([ADR 0016, Amendment 1](0016-video-over-moq.md#amendment-1-2026-12-02-vp8-default-h264-opt-in)).
4. **What gates the Fab submission** (in addition to the gates already in `docs/fab/requirements.md`):
   - **G-W1 codec scan:** `check-no-video-codecs.sh` passes on the Fab zip with `livekit_ffi` in it (ADR 0002 condition a; WR-0).
   - **G-W2 notices:** generated notices for everything in `livekit_ffi.dll` replace the hand-recovered list: libwebrtc `LICENSE.md` and `PATENTS`, libvpx, libaom, dav1d, Opus, BoringSSL, Abseil, and the Rust crates through `cargo about`. The licence-index check (#477) covers the DLL and its `.lib` (ADR 0002 condition b; FAB-11).
   - **G-W3 counsel:** L1 is reframed for the codec-free DLL in Fab (notice placement, including BoringSSL's OpenSSL/SSLeay clauses, which go with L2; 2026-12-02: the BoringSSL in the pinned m137 libwebrtc is Apache-2.0 only and its shipped notice has no OpenSSL/SSLeay text, so this part does not arise); W2 is added (are VP8, VP9 and AV1 acceptable given third-party patent-pool claims?) (ADR 0002 condition c). W1 (H.264 through the OS's codecs) is settled: cleared by counsel on 2026-12-01 while no H.264 code ships.
   - **G-W4 Fab rules:** the dependency on the engine's Experimental AVCodecs plugins is declared in the `.uplugin` and the listing (TR 4.3.1.d), and the plugin builds on Fab's farm with it. Fab support confirms prebuilt `livekit_ffi.dll` is accepted (the same question as `moq_ffi.dll`, requirements row 5).
   - **How the gates are enforced.** G-W1 and G-W2 are checks in `fab-package.py`, which runs on every PR: the codec scan, and the licence index (#477) naming every shipped binary, with `livekit_ffi`'s generated notices present. G-W3 and G-W4 are answers from people, not files a script can test. They are recorded in `docs/fab/requirements.md` and checked at the WP-F10 dry run before upload. A script gate for them would fail every PR's Fab zip job until counsel answers, and prove nothing a checklist doesn't.
   - **G-W5 the work itself:** ADR 0016 written and accepted, ADR 0017 accepted, and their work packages merged with tests. At the desk: video over MoQ and WebRTC between two machines, a browser viewer on WebRTC. A receiving machine with the engine's Pixel Streaming running in the same process (W10; narrowed 2026-12-03 by the maintainer: Pixel Streaming from the broadcasting machine is not a use case, from a receiving machine it may be).

## Consequences

- **Easier:** one plugin to install, document, version and support. The interface-version check and the cross-plugin unload work that the add-on needed (WP-F11) are no longer needed.
- **Harder:** 1.0 now waits on the video work, which has no estimate yet, and on two more counsel answers (reframed L1, W2). The Fab package grows by about 20 MB (`livekit_ffi.dll` v0.4.0 is 20,588,544 bytes). Hardware H.264 depends on the user's Windows install having the Media Foundation H.264 codec (Windows N editions need the Media Feature Pack) and a GPU encoder; without them, video falls back to the software codecs.
- **Docs:** USER_GUIDE, README, the transport comparison and the listing text describe WebRTC as part of the plugin. AGENTS.md's project decision about the add-on changes.

## Open questions for the maintainer

| # | Question | Default if unanswered |
|---|---|---|
| S1 | ~~Does 1.0 wait for H.264?~~ Answered 2026-12-01: H.264 is in 1.0 through the OS's hardware encoders; counsel cleared it the same day (W1). | — |
| S2 | Is the add-on folder kept as a migration path for anyone who installed it, or deleted outright? | Deleted; nobody outside the team runs it |
| S3 | Should video be labelled Experimental on both transports for 1.0? | Yes |
