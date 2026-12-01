# Third-Party Licenses: Open3DBroadcastWebRTC

The Open3DBroadcastWebRTC add-on plugin (the WebRTC transport for
Open3DBroadcast) redistributes one prebuilt third-party binary,
`livekit_ffi.dll`. This file is the inventory of what ships inside this plugin
folder and the license obligations that attach to redistributing it.
Open3DBroadcast itself has its own `THIRD_PARTY_LICENSES.md`, which covers the
code this add-on links against (the Open3DStream core, FlatBuffers, CRC++,
Opus).

This add-on was split out of Open3DBroadcast so that the Fab package of
Open3DBroadcast contains none of the code below (ADR 0002, WP-F11). It is
distributed from the Open3DBroadcast website, not through Fab.

---

## ffmpeg and OpenH264: removed

Up to livekit_ffi v0.2.7, the version this add-on shipped before, `livekit_ffi.dll` statically linked ffmpeg (LGPL) and
OpenH264, which LiveKit's prebuilt libwebrtc brought in with H.264 enabled.
Neither was reachable from this add-on, which carries mocap over the data channel
plus Opus audio, but LGPL attaches to distributing the bytes.

The DLL here is livekit_ffi v0.4.0, built against a libwebrtc with H.264 disabled
(`rtc_use_h264 = false`), so neither is in it.
`Build/Scripts/check-no-video-codecs.sh --addon` checks that in CI. Plan and history:
[`docs/webrtc-codec-removal-plan.md`](../../../docs/webrtc-codec-removal-plan.md); component list:
[`Source/Open3DTransportWebRTC/ThirdParty/livekit_ffi/THIRD_PARTY_NOTICES.md`](Source/Open3DTransportWebRTC/ThirdParty/livekit_ffi/THIRD_PARTY_NOTICES.md).

`moq_ffi.dll` in Open3DBroadcast was checked for the same components and is clean.

---

## 1. The plugin itself

| Component | License | Text |
| --- | --- | --- |
| Open3DBroadcastWebRTC (`Source/Open3DTransportWebRTC`) | © Lifelike & Believable; portions derived from Open3DStream: MIT | [`LICENSE`](LICENSE) |

---

## 2. Prebuilt binaries vendored in the plugin

| Component | Version | License | Text | Consumed by |
| --- | --- | --- | --- | --- |
| livekit_ffi | 0.4.0 | MIT | [`LICENSE`](Source/Open3DTransportWebRTC/ThirdParty/livekit_ffi/LICENSE); bundled code: [`THIRD_PARTY_NOTICES.md`](Source/Open3DTransportWebRTC/ThirdParty/livekit_ffi/THIRD_PARTY_NOTICES.md) | `Open3DTransportWebRTC` |

### livekit_ffi

`livekit_ffi.dll` is a statically linked Rust binary built from
[`lifelike-and-believable/livekit-ffi`](https://github.com/lifelike-and-believable/livekit-ffi).
Full provenance, artifact hashes, and the recovered dependency graph are in
[`Source/Open3DTransportWebRTC/ThirdParty/livekit_ffi/README.md`](Source/Open3DTransportWebRTC/ThirdParty/livekit_ffi/README.md),
with the per-crate license inventory in
[`THIRD_PARTY_NOTICES.md`](Source/Open3DTransportWebRTC/ThirdParty/livekit_ffi/THIRD_PARTY_NOTICES.md)
next to it.

Two obligations attach to redistributing it:

1. **The wrapper's own MIT license** is
   [`LICENSE`](Source/Open3DTransportWebRTC/ThirdParty/livekit_ffi/LICENSE), copied from
   the upstream repository; it must accompany the DLL.
2. **The DLL is a combined work.** `livekit`, `livekit-api`, and
   `livekit-protocol` are Apache-2.0 and are statically linked into it with LTO,
   so Apache-2.0 §4 attribution and NOTICE obligations apply to the DLL itself.
   Google's libwebrtc (BSD-3-Clause, plus its own bundled third-party code) is
   also linked in via `webrtc-sys`.

---

## 3. Plugin dependencies

`Open3DBroadcastWebRTC.uplugin` declares one plugin dependency, Open3DBroadcast,
which is installed separately (from Fab or from a GitHub release). No
Open3DBroadcast code is redistributed in this plugin.
