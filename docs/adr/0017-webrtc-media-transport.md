# 0017: WebRTC media transport: mocap, audio and video

- **Status:** Accepted (maintainer sign-off 2026-12-03, after the work packages merged); the open questions and needs-verification items that are still open keep the default or state given beside them, and the desk checks stay owed (ADR 0018, G-W5). The maintainer approved working to this plan on 2026-12-01 and the work packages have merged. [As built](#as-built-2026-12-04) records what was built, where it differs from the text below, and which questions are still open.
- **Date:** 2026-12-01
- **Work package:** WR-1 (this ADR). WR-0 to WR-8 are listed under *Implementation outline*.
- **Related:** [ADR 0002](0002-webrtc-and-moq-in-first-fab-release.md) (WebRTC outside Fab, the codec scan, counsel questions L1 to L5), [ADR 0005](0005-wire-resync-and-loss-contract.md) (loss contract), [ADR 0007](0007-transport-abstraction-and-registry.md) (transport building blocks, PR 4f addendum), [ADR 0008](0008-sender-pipeline-threading.md) (sender clock), [ADR 0011](0011-control-channel.md) (`__o3d.ctl`), [ADR 0015](0015-webrtc-reconnect.md) (reconnect), [ADR 0016](0016-video-over-moq.md) (video over MoQ), [ADR 0018](0018-webrtc-and-video-in-fab-1-0.md) (WebRTC and video in Fab 1.0); [`docs/webrtc-codec-removal-plan.md`](../webrtc-codec-removal-plan.md), [`docs/livekit_ffi_feature_request.md`](../livekit_ffi_feature_request.md)

Citations used below:

- `AddOn/` is `ProjectSandbox/Plugins/Open3DBroadcastWebRTC/Source/Open3DTransportWebRTC/`; `Plugin/` is the main plugin, as in the [README](README.md).
  The add-on is gone since WP-F12 (#488): the module is now `Plugin/Source/Open3DTransportWebRTC/`, so read `AddOn/` as that folder. The line numbers are those of 2026-12-01.
- `livekit-ffi:` is `lifelike-and-believable/livekit-ffi` at tag `v0.4.0` (e2f21ef); `livekit-ffi@v0.2.7:` is the release the add-on ships.
- `livekit 0.7.24:`, `libwebrtc 0.3.19:` and `webrtc-sys 0.3.16:` are the Rust SDK crates both FFI versions pin, read from the published crate sources.
- `UE:` is the `lifelike-and-believable/UnrealEngine` `release` branch, which is UE 5.8.4 (`UE:Engine/Build/Build.version:2-4`). UE 5.7 was not read; see V5.

## Context

**What the add-on ships.** `livekit_ffi.dll` v0.2.7 (`AddOn/ThirdParty/livekit_ffi/README.md:20`, 23,449,088 bytes) still
links ffmpeg and OpenH264, so `Build/Scripts/check-no-video-codecs.sh --addon` fails by design
(`Build/Scripts/check-no-video-codecs.sh:14-18`). Its C header has no video function and no version query
(`AddOn/ThirdParty/livekit_ffi/include/livekit_ffi.h`, 417 lines).

**The fork has moved on.** livekit-ffi 0.4.0 (`livekit-ffi:livekit_ffi/Cargo.toml:3`) still pins livekit 0.7.24
(`:35-37`) but builds against a self-built H.264-free libwebrtc m137, release `libwebrtc-m137-noh264-1`
(`livekit-ffi:libwebrtc.lock.json:3-8`). The libwebrtc job runs on the self-hosted Windows runner and flips
`rtc_use_h264` to false (`livekit-ffi:.github/workflows/build-libwebrtc.yml:44`, `:147-154`). The FFI job checks the
pinned digest and fails if ffmpeg or OpenH264 is in the DLL (`livekit-ffi:.github/workflows/build-ffi.yml:66-98`,
`:108-116`). No webrtc-sys patch was needed for that (`livekit-ffi:docs/WEBRTC_CODEC_REMOVAL.md:49-84`). 0.4.0 also adds:

- `lk_set_lossy_unreliable`: `LkLossy` goes out as unreliable, unordered data packets; off by default, and receivers
  older than 0.4 drop such packets (`livekit-ffi:livekit_ffi/include/livekit_ffi.h:403-413`;
  `livekit-ffi:livekit_ffi/src/backend_livekit.rs:1545-1554`).
- Bounded sends: `lk_send_data_ex` no longer holds the client lock and returns 204 at once while not connected, but
  the send itself may still block up to `lk_set_send_timeout_ms` (default 1000 ms) (`livekit-ffi:livekit_ffi/include/livekit_ffi.h:415-422`).
- A written delivery contract: reliable data from one sender arrives once and in order while the session stays up
  (`livekit-ffi:livekit_ffi/include/livekit_ffi.h:424-455`). This answers the ordering half of ADR 0005 Q4 for 0.4.
- A participant callback (`:239`) and an MIT `LICENSE` at the repository root (`livekit-ffi:LICENSE:1-3`).

So `docs/webrtc-codec-removal-plan.md` ("plan only — no build has been attempted", `:6-8`) and the data-channel parts
of `docs/livekit_ffi_feature_request.md` (§12, `:197-207`) describe the state before 0.4.

**How mocap travels today.** The pose pipeline's worker calls `SendSerialized`
(`Plugin/Source/Open3DSender/Private/O3DSenderPipeline.cpp:397`), which calls `lk_send_data_ex` on that thread with no
queue (`AddOn/Private/Sender/WebRTCSender.cpp:466-492`, `:539-546`; ADR 0007 PR 4f addendum,
`docs/adr/0007-transport-abstraction-and-registry.md:395-399`). Frames are reliable unless `webrtc.prefer_lossy` is set
(`AddOn/Private/Shared/WebRTCUtils.h:75`, `:113-115`); with it, payloads over 1,300 bytes are promoted to reliable and
over 15,000 are refused (`AddOn/Private/Sender/WebRTCSender.cpp:500-534`). Every send is ordered (`:544`). In v0.2.7
"lossy" is not lossy: every send, `LkLossy` included, is a reliable byte stream sent under `block_on`
(`livekit-ffi@v0.2.7:livekit_ffi/src/backend_livekit.rs:1289-1293`, `:1328-1341`). `SendSerialized` reads `ClientHandle`
outside the lifetime gate that `SendControl` takes (`AddOn/Private/Sender/WebRTCSender.cpp:578-582`;
`docs/roadmap/handoff/HANDOFF.md:383`). Control is reliable and ordered on `__o3d.ctl`
(`AddOn/Private/Shared/WebRTCUtils.h:51`; ADR 0011).

**Audio** is PCM16 into one FFI-side Opus track per stream label (`AddOn/Private/Sender/WebRTCSender.cpp:43-48`,
`:97`, `:155`); the receiver gets PCM16 per participant and track (`AddOn/Private/Receiver/WebRTCReceiver.cpp:269`).

**No video anywhere in the plugins.** `FO3DTransportCapabilities` has flags for send, receive, audio, control,
back-channel and peer join, and no video flag (`Plugin/Source/Open3DShared/Public/Transport/O3DTransportTypes.h:162-181`).
`O3D_TRANSPORT_API_VERSION` is 5 and no release has carried it yet
(`Plugin/Source/Open3DShared/Public/Transport/O3DTransportApiVersion.h:66-100`). The WebRTC conformance profile is
still deferred to WP-T2e (`docs/roadmap/handoff/HANDOFF.md:453`), which the roadmap does not define
(`docs/roadmap/mid-project-review-2026-10-06.md:170`).

**What the Rust SDK offers.**

- Raw-frame video send and receive: `NativeVideoSource::capture_frame` and `NativeVideoStream`
  (`libwebrtc 0.3.19:src/native/video_source.rs:94-111`, `src/native/video_stream.rs:32-39`) over I420, I420A, I422,
  I444, I010 and NV12 buffers (`libwebrtc 0.3.19:src/video_frame.rs:45-53`). BGRA input converts with the SDK's libyuv
  helpers (`argb_to_nv12`, `libwebrtc 0.3.19:src/native/yuv_helper.rs:842`).
- `TrackPublishOptions` with `video_codec` (VP8, H264, VP9, AV1, H265), `video_encoding` (bitrate, frame rate) and
  `simulcast`, which **defaults to on** (`livekit 0.7.24:src/room/options.rs:21-26`, `:79-101`).
- No hardware encoder on Windows: webrtc-sys builds its NVENC and VAAPI encoders, H.264 only, on Linux alone; on Windows
  the VAAPI lines are commented out (`webrtc-sys 0.3.16:build.rs:115-149`, `:150-203`).
- Native frame buffers exist only for Apple `CVPixelBuffer` (`libwebrtc 0.3.19:src/native/video_frame.rs:150-165`).
- One encoder seam: `InternalFactory::factories_`. The constructor pushes platform factories into it, `Create` asks
  them before the built-in template, and `GetSupportedFormats` adds their formats
  (`webrtc-sys 0.3.16:src/video_encoder_factory.cpp:60-96`, `:109-129`). `QueryCodecSupport` asks only the built-in
  template (`:98-107`). Every encoder is wrapped in a `SimulcastEncoderAdapter` (`:146-155`). The decoder factory has
  the same `factories_` seam (`webrtc-sys 0.3.16:src/video_decoder_factory.cpp:64`, `:102`).
- Built-in codecs depend on the libwebrtc build's defines, which webrtc-sys copies (`webrtc-sys 0.3.16:build.rs:104-107`):
  libaom AV1 encode needs `RTC_USE_LIBAOM_AV1_ENCODER` (`src/video_encoder_factory.cpp:27-29`, `:55-57`) and dav1d
  decode needs `RTC_DAV1D_IN_INTERNAL_DECODER_FACTORY` (`src/video_decoder_factory.cpp:30-31`, `:117-119`). The fork's
  release note says VP8, VP9 and AV1 are retained (`livekit-ffi:.github/workflows/build-libwebrtc.yml:307`); the defines
  themselves were not checked (V2).
- One process-wide runtime: `LkRuntime::instance()` returns the live runtime or makes a new one with a new
  `PeerConnectionFactory` (`livekit 0.7.24:src/rtc_engine/lk_runtime.rs:24-25`, `:39-49`), and the factory builds its
  encoder and decoder factories once (`webrtc-sys 0.3.16:src/peer_connection_factory.cpp:72-74`). A host encoder must
  therefore be registered before the first room exists.
- Send-side timing: `on_captured_frame` re-stamps every frame through a `TimestampAligner` onto libwebrtc's clock
  (`webrtc-sys 0.3.16:src/video_track.cpp:139-140`). It may crop and scale the frame (`:151-159`) and converts it to
  I420 when it has to rotate (`:162-166`). None of the three crates mentions absolute capture time (a search for
  `capture_time` and `absolute_capture` finds only the Linux NVENC encoder).

**What the engine offers (UE 5.8.4).** AVCodecs is Experimental and off by default
(`UE:Engine/Plugins/Experimental/AVCodecs/NVCodecs/NVCodecs.uplugin:12-14`).

- NVENC registers H.264, H.265 and AV1 for D3D11 and D3D12; AV1 is offered only when the GPU reports it
  (`UE:Engine/Plugins/Experimental/AVCodecs/NVCodecs/Source/NVENC/Private/NVENCModule.cpp:177-213`, `:269-305`).
- AMF registers H.264 only; H.265 is disabled (UE-239424)
  (`UE:Engine/Plugins/Experimental/AVCodecs/AMFCodecs/Source/AMFCodecs/Private/AMFCodecsModule.cpp:25-38`).
- LibVpxCodecs has software VP8 and VP9 encoders and decoders
  (`UE:Engine/Plugins/Experimental/AVCodecs/LibVpxCodecs/Source/LibVpxCodecs/Private/LibVpxCodecsModule.cpp:24-56`).
  WMFCodecs registers AAC audio only (`UE:Engine/Plugins/Experimental/AVCodecs/WMFCodecs/Source/WMFCodecs/Private/WMFCodecsModule.cpp:19-21`).
  There is no Intel encoder module.
- NVDEC decodes H.264, H.265 and AV1 (`UE:Engine/Plugins/Experimental/AVCodecs/NVCodecs/Source/NVDEC/Private/NVDECModule.cpp:46-90`).
- Electra has an AV1 decoder on dav1d (`UE:Engine/Plugins/Media/AV1DecoderElectra/Source/AV1DecoderElectra/AV1DecoderElectra.Build.cs:18`),
  a VPx decoder (`UE:Engine/Plugins/Media/VPxDecoderElectra/`) and a Media Foundation H.264 decoder
  (`UE:Engine/Plugins/Media/ElectraCodecs/Source/ElectraDecoders/Private/Windows/h264/H264_VideoDecoder_Windows.cpp`).
- Pixel Streaming 2 offers H.264, AV1, VP8 and VP9 (`UE:Engine/Plugins/Media/PixelStreaming2/Source/PixelStreaming2/Internal/UtilsVideo.h:11`)
  through AVCodecs encoders handed to EpicRtc (`UE:Engine/Plugins/Media/PixelStreaming2/Source/PixelStreaming2RTC/Internal/EpicRtcVideoEncoderInitializer.h:16-29`),
  and falls back to VP8 when no NVIDIA encoder session is free
  (`UE:Engine/Plugins/Media/PixelStreaming2/Source/PixelStreaming2RTC/Private/EpicRtcVideoEncoderInitializer.cpp:108-142`).

**Licensing.** ADR 0002 lets WebRTC return to Fab once (a) the codec scan passes, (b) the upstream licence text and
generated notices exist (FAB-11), and (c) counsel signs off (`docs/adr/0002-webrtc-and-moq-in-first-fab-release.md`,
Decision item 1). The add-on is distributed from the website, not Fab (AGENTS.md, "Project decisions"), but the same
three conditions are the bar for shipping it cleanly. Today the add-on's notices are a hand-recovered stopgap
(`AddOn/ThirdParty/livekit_ffi/THIRD_PARTY_NOTICES.md:15-17`); libwebrtc's per-build `LICENSE.md` and `PATENTS` are not
vendored (`:129-138`). The fork now has its own `LICENSE` but no generated third-party notices.

**Why decide now.** The maintainer wants video beside mocap and audio. ADR 0016 (video over MoQ, to be written) puts
capture, encode and display in shared code; WebRTC needs the same seams, and its FFI needs new functions that have to
be requested from the fork's developers (AGENTS.md, "External sources of truth").

## Decision drivers

1. Mocap latency stays first: video must never delay or displace a pose frame.
2. No codec bytes we cannot ship: the codec scan keeps passing, and H.264 stays off until counsel answers (W1).
3. One video pipeline for MoQ and WebRTC, with the transport-specific part small.
4. Use what LiveKit and libwebrtc already do well (RTP, pacing, bandwidth estimation, NACK, keyframe requests) rather
   than rebuild it.
5. Nothing blocks the game thread (AGENTS.md).
6. Changes to the fork stay small enough to offer upstream.

## Options considered

### Stack

#### Option S1: keep LiveKit (chosen)
- Pros: an SFU, the room and token model the add-on already uses (ADR 0015), a fork we control with CI and a codec gate.
- Cons: no video in the FFI yet; no hardware encode on Windows in the SDK.
- Cost / effort: M (the FFI work in WR-3 and WR-4).
- Risk: medium. The webrtc-sys patch must follow SDK upgrades.

#### Option S2: Pixel Streaming 2 / EpicRtc
- Pros: ships with the engine; AVCodecs encoders already plugged in.
- Cons: made for one engine streaming to browsers through a signalling server, not engine-to-engine through an SFU; its
  RTC headers are `Internal` (`UE:Engine/Plugins/Media/PixelStreaming2/Source/PixelStreaming2RTC/Internal/`) and change
  between engine releases, which ADR 0014's two engines would have to track.
- Cost / effort: L. Risk: high.

#### Option S3: raw libwebrtc or libdatachannel
- Pros: full control.
- Cons: we would own signalling, an SFU and reconnect. ADR 0002 Option D already rated this L and high risk.
- Cost / effort: L. Risk: high.

### Video encoder

#### Option E1: libwebrtc's software encoders only (Path A)
- Pros: no SDK patch; works on any machine.
- Cons: GPU to CPU readback every frame; CPU cost at 1080p30 unmeasured (V8).

#### Option E2: a host encoder through the FFI (Path B)
- Pros: NVENC from the engine with no GPU round trip; the codec is a host setting, so H.264 later needs no libwebrtc rebuild.
- Cons: a webrtc-sys patch series to carry.

#### Option E3: send encoded frames as data packets
- Cons: loses RTP, pacing, bandwidth estimation and keyframe requests; capped at 15 KiB a message. Rejected.

E1 and E2 share one track API, so the decision takes both: E1 first, E2 for hardware.

## Decision

1. **Keep LiveKit** (S1), on the fork.

2. **One room, three kinds of traffic.**

   | Traffic | Carriage | Why |
   |---|---|---|
   | Mocap frames | Unreliable, unordered data packets (`lk_set_lossy_unreliable`, livekit-ffi 0.4) | A late pose is worthless; ADR 0005's resync contract already handles loss |
   | Full-sync frames and control | Reliable, ordered data; control on `__o3d.ctl` as today | Must arrive |
   | Audio | One Opus track per stream label, encoded in the FFI (unchanged) | Works; libwebrtc handles jitter and lip sync |
   | Video | One WebRTC video track per stream label | RTP, congestion control, NACK and keyframe requests; any LiveKit client can watch |

   The WebRTC sender gets an `FO3DSendQueue` and a worker like the other transports, so `SendSerialized` returns at once
   and a send that blocks inside the FFI (up to the send timeout) never holds up the pose pipeline. Mocap goes
   `DropOldest`; full-sync frames (`FO3DSendPayload::bFullSync`, `Plugin/Source/Open3DShared/Public/Transport/O3DTransportTypes.h:209`)
   go reliable; control keeps its own budget. This is the change the ADR 0007 PR 4f addendum named for this case
   (`docs/adr/0007-transport-abstraction-and-registry.md:399`), and it moves the tests that addendum lists.

3. **Video: one track API, two encoder paths.**
   - **Path A.** The host pushes I420, NV12 or BGRA frames and libwebrtc encodes VP8, VP9 or AV1 in software.
   - **Path B.** The host registers an encoder per codec through new C callbacks: create with settings, encode (with
     "keyframe requested"), set rates, destroy, convert a native frame to I420, release a native frame; it returns
     access units through `lk_encoder_deliver`. In a vendored, patched webrtc-sys this is a `HostVideoEncoderFactory`
     pushed into `InternalFactory::factories_`, plus a native `VideoFrameBuffer` that wraps a host handle (a D3D12
     texture and fence), so the frame never leaves the GPU. The patch also makes `QueryCodecSupport` ask
     `factories_`. libwebrtc keeps packetization, pacing, bandwidth estimation, NACK and keyframe requests.
     libwebrtc itself is not rebuilt for Path B.
   - Registration is process-wide and must happen before the first connect (`LkRuntime`).
   - A native frame stays on the GPU only if libwebrtc does not scale or rotate it: `on_captured_frame` may crop and
     scale (`webrtc-sys 0.3.16:src/video_track.cpp:151-159`), which on a native buffer means a readback through
     `native_to_i420`. Path B tracks therefore publish with "keep resolution" degradation and rotation 0, and the host
     scales before submitting (V9).
   - In Unreal, Path B uses AVCodecs NVENC through the encoder wrapper shared with MoQ video (item 7). On MoQ our
     settings drive it; on WebRTC libwebrtc's rate control and keyframe requests do.

4. **Codecs (a recommendation until counsel answers W1 and W2).**

   | Codec | Encoder | Shipped codec bytes | Status |
   |---|---|---|---|
   | AV1 | NVENC through Path B, where the GPU reports AV1 (RTX 40 and newer, V6) | None; the driver encodes | Default where available |
   | VP8 | libvpx through Path A | libvpx, already in the DLL | Fallback everywhere else |
   | VP9 | libvpx through Path A | libvpx, already in the DLL | Optional |
   | AV1 software | libaom through Path A | libaom, if the build has it (V2) | Probably too slow for live 1080p (V8) |
   | H.264 | NVENC or AMF through Path B | None | **Off** until counsel clears it (W1). Then a host setting plus a host decoder; no libwebrtc rebuild, and the codec scan keeps passing |

   AVCodecs encodes AV1 only on NVENC. AMD, Intel and older NVIDIA cards get software VP8 until H.264 is cleared (W3).
   Turning H.264 on later rests on two unverified points: that libwebrtc's H.264 RTP packetizer is compiled with
   `rtc_use_h264=false`, and that SDP offers H.264 when only a host factory advertises it (V1). On the receive side the
   built-in H.264 decoder returns nothing in this build (`livekit-ffi:docs/WEBRTC_CODEC_REMOVAL.md:81-84`), so H.264
   receive needs the host decoder in item 5.

5. **Receive.** libwebrtc decodes (dav1d for AV1, libvpx for VP8 and VP9) and the FFI delivers I420 frames through a
   new callback; Unreal uploads them to a texture on the render thread. A host decoder hook through the decoder
   factory's `factories_` comes later: it is needed for H.264 receive (Electra Media Foundation, shared with MoQ) and
   for NVDEC at 4K.

6. **Timing.** libwebrtc lip-syncs one participant's audio and video through RTCP. Mocap has no RTP clock and keeps
   the sender clock (ADR 0008 item 7). Video frames enter with the same capture timestamp, but libwebrtc re-stamps it
   (`webrtc-sys 0.3.16:src/video_track.cpp:139-140`) and the SDK exposes no absolute capture time, so carrying the
   sender's capture time to the receiver needs an FFI and webrtc-sys change through the absolute-capture-time header
   extension (V4). It is needed only if W6 is answered "aligned"; until then video shows when decoded.

7. **Shared with MoQ video.** One pipeline in the main plugin, shaped like audio's sinks
   (`IO3DSenderAudioSink`, `Plugin/Source/Open3DShared/Public/Transport/O3DSenderInterface.h:25`;
   `IO3DReceiverAudioSink`, `Plugin/Source/Open3DShared/Public/Transport/O3DReceiverInterface.h:25`):

   | Piece | Shared | MoQ | WebRTC |
   |---|---|---|---|
   | Capture | `UO3DSenderVideoCaptureComponent`: render-thread copy into a `PF_B8G8R8A8` texture, fence wait off the game thread | | |
   | Sender seam | `IO3DSenderVideoSink::SubmitFrame(label, texture and fence, capture time)` | | |
   | Encoder | `FO3DVideoEncoder` over AVCodecs: codec, rates, keyframe on demand | Fixed settings, IDR every 1 s | Driven by libwebrtc through Path B |
   | Carriage | | `video/<session>/<track>` objects | Video track |
   | Receiver seam | `IO3DReceiverVideoSink` delivering a texture | Electra Media Foundation decode | libwebrtc decode to I420 |
   | Display | `UO3DRemoteVideoComponent`, a texture for a material | | |
   | Capabilities | `bVideoSend` and `bVideoReceive` in `FO3DTransportCapabilities` | | |

   The capability flags take **one** `O3D_TRANSPORT_API_VERSION` change for both transports: folded into 5 if no
   release has carried 5 by then, as every change since v0.9.6 has been
   (`Plugin/Source/Open3DShared/Public/Transport/O3DTransportApiVersion.h:66-97`), otherwise 6. The video code depends
   on Electra and AVCodecs, so it lives in its own runtime module (working name `Open3DVideo`), and the core plugin does not.

8. **FFI API (sketch for the fork's developers).** Every new struct starts with `struct_size`, and
   `lk_get_abi_version()` lets the plugin refuse a DLL it does not understand.

   ```c
   /* Tracks */
   typedef enum { LkVideoCodecVP8 = 1, LkVideoCodecVP9, LkVideoCodecAV1, LkVideoCodecH264 } LkVideoCodec;
   typedef struct {
     uint32_t struct_size; const char* track_name;
     uint32_t width, height; double max_fps; uint64_t max_bitrate_bps;
     LkVideoCodec codec;     /* preferred; the FFI falls back to VP8 if unsupported */
     int32_t simulcast;      /* 0 by default; the SDK's own default is on */
     int32_t degradation;    /* keep frame rate | keep resolution | balanced */
   } LkVideoTrackConfig;
   LkResult lk_video_track_create(LkClientHandle*, const LkVideoTrackConfig*, LkVideoTrackHandle* out);
   LkResult lk_video_track_capture_i420(LkVideoTrackHandle, const LkI420Planes*, int64_t capture_time_us);
   LkResult lk_video_track_capture_bgra(LkVideoTrackHandle, const uint8_t*, uint32_t stride, uint32_t w, uint32_t h, int64_t capture_time_us);
   LkResult lk_video_track_capture_native(LkVideoTrackHandle, void* host_frame, uint32_t w, uint32_t h, int64_t capture_time_us);
   LkResult lk_video_track_destroy(LkVideoTrackHandle);

   /* Host encoder: process-wide, before the first connect */
   typedef struct {
     uint32_t struct_size; void* user;
     int32_t (*create)(void* user, LkVideoCodec, const LkEncoderSettings*, LkEncoderSink sink, void** encoder);
     int32_t (*encode)(void* encoder, void* host_frame_or_null, const LkI420Planes* i420_or_null, int64_t capture_time_us, int32_t keyframe_requested);
     void    (*set_rates)(void* encoder, uint64_t bitrate_bps, double fps);
     void    (*destroy)(void* encoder);
     int32_t (*native_to_i420)(void* user, void* host_frame, LkI420Planes* out);
     void    (*release_native)(void* user, void* host_frame);
   } LkVideoEncoderCallbacks;
   LkResult lk_register_video_encoder(LkVideoCodec, const LkVideoEncoderCallbacks*, const LkEncoderInfo*);
   void     lk_encoder_deliver(LkEncoderSink, const uint8_t* au, size_t len, const LkEncodedInfo*);

   /* Receive and stats */
   typedef void (*LkVideoFrameCallback)(void* user, const char* participant, const char* track, const LkVideoFrameI420*);
   LkResult lk_client_set_video_callback(LkClientHandle*, LkVideoFrameCallback, void* user);
   LkResult lk_set_video_subscription(LkClientHandle*, const char* participant, const char* track, int32_t enabled, uint32_t max_w, uint32_t max_h);
   LkResult lk_get_video_stats(LkVideoTrackHandle, LkVideoStats* out);
   ```

   Threading follows the header's rules: API calls are thread-safe and callbacks must not block
   (`AddOn/ThirdParty/livekit_ffi/include/livekit_ffi.h:402-410`). `encode` runs on libwebrtc's encoder queue and
   returns at once. Whether `lk_encoder_deliver` may be called from any thread or must post back to the encoder queue
   depends on libwebrtc's `EncodedImageCallback` contract (V3).

9. **Build, CI and licensing.**
   - livekit-ffi keeps `build-libwebrtc.yml` and `build-ffi.yml` with the codec scan as a hard gate, and adds: the
     vendored webrtc-sys with a short patch series (`[patch.crates-io]`, offered upstream); a loopback test on the
     Windows runner against `livekit-server --dev` that publishes video through a fake host encoder (a pre-encoded AV1
     and VP8 clip) and checks it arrives; an NVENC test only if the self-hosted runner has an RTX 40 card (W7).
   - ADR 0002's three conditions: (a) the codec scan passes once the add-on takes the fork's v0.4.0 DLL (WR-0);
     (b) generated notices for libwebrtc (`LICENSE.md` and `PATENTS`), libvpx, libaom, dav1d, Opus, BoringSSL, Abseil
     and the Rust crates (`cargo about`) replace the hand-recovered list; (c) counsel signs off, with W1 and W2 added
     to the brief.

## Consequences

- **Easier.** Video reaches any LiveKit client, browsers included (W8). The H.264 question becomes a switch, not a
  rebuild. MoQ and WebRTC share capture, encoder and display. The send queue takes the last blocking FFI call off the
  pose pipeline's worker.
- **Harder.** The fork carries a webrtc-sys patch series that every SDK upgrade must re-apply (W4). Hardware video is
  NVIDIA RTX 40 and newer only until H.264 is cleared (W3). The add-on depends on Experimental engine plugins
  (AVCodecs is `IsExperimentalVersion`, off by default).
- **Mocap on unreliable packets changes what the sender may send.** With frames unreliable, the transport reports
  `Unreliable`, so ADR 0005 (iii) turns residual coding off over WebRTC and the sender uses quantized mode instead
  (`docs/adr/0005-wire-resync-and-loss-contract.md:75-79`). Deltas can now overtake the reliable full sync they refer
  to; `ref_seq` (ADR 0005 (viii), (ix)) makes the receiver drop them rather than misapply them.
- **Packet size.** An unreliable packet holds at most 1,300 bytes; the FFI promotes anything larger to reliable
  (`livekit-ffi:livekit_ffi/src/backend_livekit.rs:1469`, `:1495-1501`). Large skeletons would quietly go reliable
  again (W5).
- **Mixed versions.** A receiver built on livekit-ffi older than 0.4 drops unreliable packets
  (`livekit-ffi:livekit_ffi/include/livekit_ffi.h:408-411`), so both ends move to 0.4 together (WR-0).
- **Constrains** ADR 0016: its encoder wrapper must take rates and keyframe requests from outside, not only fixed settings.

## Implementation outline

| WP | Content | Depends on |
|---|---|---|
| WR-0 | Take the fork's v0.4.0 DLL and header into `AddOn/ThirdParty/livekit_ffi/`; update its README and notices; refresh `docs/webrtc-codec-removal-plan.md` and `docs/livekit_ffi_feature_request.md`. `check-no-video-codecs.sh --addon` goes green. In progress. | nothing |
| WR-1 | This ADR; then the shared seams (video sink interfaces, capability flags, the one API version change), together with ADR 0016's transport plumbing. | maintainer sign-off |
| WR-2 | Mocap done properly in `AddOn/Private/Sender/WebRTCSender.cpp`: `FO3DSendQueue` and worker, unreliable frames, reliable full sync, the lifetime gate in `SendSerialized`; update the tests the ADR 0007 addendum lists. | WR-0 |
| WR-3 | FFI video, Path A: raw-frame tracks, the receive callback, stats, `lk_get_abi_version`, loopback CI. In livekit-ffi; requested through `docs/livekit_ffi_feature_request.md`. | WR-0 |
| WR-4 | FFI host encoder, Path B: the webrtc-sys patch, native frames, fake-encoder tests. | WR-3 |
| WR-5 | Unreal sender: the WebRTC video sink, first over Path A with BGRA readback, then Path B with the shared NVENC AV1 encoder. | WR-1, WR-3 (Path B: WR-4) |
| WR-6 | Unreal receiver: I420 to texture through the shared remote video component. | WR-1, WR-3 |
| WR-7 | Notices, user docs, and the WebRTC conformance profile (deferred WP-T2e) with a video case. | WR-5, WR-6 |
| WR-8 | Desk verification (below). | all |

WR-0 and WR-2 depend on no open question. WR-3 can start once the maintainer accepts the shape.

## Verification / acceptance

- WR-0: `bash Build/Scripts/check-no-video-codecs.sh --addon` passes; the add-on's tests pass on the new DLL.
- WR-2: tests on the fake LiveKit show `SendSerialized` returns without calling the FFI; mocap goes `LkLossy` with
  unreliable on and full sync `LkReliable`; a `Stop` during sends reaches no destroyed client.
- WR-3 and WR-4: the fork's loopback test publishes video through Path A and through a fake host encoder and receives
  it; the codec scan still passes.
- WR-5 and WR-6: automation tests with a fake video FFI; a game-thread cost check.
- WR-8 (desk, not verifiable in CI): glass-to-glass latency; AV1 (NVENC) and VP8 CPU and GPU cost at 1080p30; mocap
  latency with video on; a browser viewer; a real network; the engine's Pixel Streaming enabled in the same process (W10).

## Open questions for the maintainer

| # | Question | Who | Assumed until answered |
|---|---|---|---|
| W1 (answered 2026-12-01: cleared if no H.264 code ships) | Can a plugin drive H.264 through NVENC, AMF or Media Foundation with no codec bytes shipped? (The same as ADR 0016's Q1.) | Counsel, through the maintainer | No: H.264 off |
| W2 | Are AV1, VP8 and VP9 acceptable given third-party patent-pool claims against them (for example Sisvel)? Add beside L1 to L5. | Counsel | Yes |
| W3 | Is it acceptable that only RTX 40 and newer get hardware video, and every other machine software VP8 until H.264 is cleared? | Maintainer | Yes, documented |
| W4 | Vendor and patch webrtc-sys in the fork, or wait for LiveKit upstream? Move to a newer SDK (webrtc-sys 0.3.39, m144) first? | Maintainer | Vendor and patch on the current pin; move later |
| W5 | How big are real mocap frames? Over 1,300 bytes goes reliable. Raise the cap (a lost fragment loses the frame) or split per subject? | Maintainer, from real takes | Measure before choosing |
| W6 | Does the receiver need video aligned to mocap time? (ADR 0016's Q5.) | Maintainer | Show when decoded |
| W7 | Does the self-hosted Windows runner have an RTX 40 GPU for NVENC tests? | Maintainer | No: NVENC tested at the desk only |
| W8 | Are browser viewers (video and audio only, mocap ignored) in scope? | Maintainer | Yes, untested |
| W9 | One ADR for the shared pipeline, or two? | Maintainer | Two (0016 MoQ, 0017 WebRTC) over shared seams |
| W10 | Does our statically linked libwebrtc conflict with the engine's own WebRTC when Pixel Streaming is enabled in the same process? | Desk test | No conflict (guess) |
| W11 | Is simulcast wanted? | Maintainer | Off engine-to-engine; an option for browser viewers |

**needs-verification** (not checkable from these sources):

- **V1.** libwebrtc m137 compiles its H.264 RTP packetizer with `rtc_use_h264=false`, and SDP offers H.264 when only a
  host factory advertises it.
- **V2.** The fork's H.264-free libwebrtc defines `RTC_USE_LIBAOM_AV1_ENCODER` and `RTC_DAV1D_IN_INTERNAL_DECODER_FACTORY`,
  so libaom AV1 encode and dav1d decode are in the DLL.
- **V3.** Whether `lk_encoder_deliver` may be called from any thread, per libwebrtc's `EncodedImageCallback` contract.
- **V4.** That libwebrtc m137 negotiates the absolute-capture-time header extension with LiveKit and can be fed the
  host's capture time; the SDK exposes neither today.
- **V5.** That UE 5.7's AVCodecs registers the same encoders as UE 5.8.4 (only 5.8.4 was read).
- **V6.** That NVENC AV1 needs an RTX 40 (Ada) or newer GPU (NVIDIA's support matrix; the engine only asks the GPU).
- **V7.** That libwebrtc does not block or reorder data-channel sends behind a congested video track (W10's desk run
  also covers this).
- **V8.** CPU cost of VP8, VP9, libaom AV1 and dav1d at 1080p30.
- **V9.** That "keep resolution" degradation stops `AdaptFrame` from scaling native frames.

## Maintainer decisions, 2026-12-01

Recorded while the ADR is still Proposed; they narrow it, they do not accept it.

- **Scope moves to Fab 1.0.** The maintainer said "1.0 will ship with them", answering whether Fab 1.0 ships without
  WebRTC and video. WebRTC moves into the main plugin (WR-9, ADR 0018), and video ships on both MoQ and WebRTC.
  ADR 0002's conditions (b), the notices, and (c), counsel, still gate publishing a Fab package that contains WebRTC.
- **Software codecs only in 1.0.** WebRTC video in 1.0 uses Path A only (VP8, VP9, AV1 in libwebrtc). Path B, the host
  encoder with NVENC (WR-4), moves to 1.1, so W4 is deferred rather than answered.
- **H.264 uses the OS's hardware encoders, on both transports.** The maintainer, 2026-12-01: "Assume H.264 support
  for both WebRTC and MoQ leverages native OS hardware encoders". No H.264 codec code ships in the plugin or in
  `livekit_ffi.dll`, so the codec scan keeps passing. On WebRTC that makes H.264 a Path B codec: libwebrtc never
  encodes it. The host encoder wraps a Windows Media Foundation H.264 encoder MFT, which in turn drives NVENC, AMF or
  Quick Sync, so it works on all three vendors and not only on NVIDIA. Receiving H.264 needs the matching host decoder
  hook through Media Foundation or Electra. The MoQ path and WebRTC Path B share the encoder seam (`FO3DVideoEncoder`)
  with a Media Foundation H.264 backend. AVCodecs' WMF module is AAC-only, so that backend is ours to write
  (**needs-verification** that the MFT exposes low-latency CBR and keyframe on demand). H.264 stays behind W1, the
  counsel question. On WebRTC it arrives with Path B.
- **Path B moves into 1.0** (the maintainer, 2026-12-01, choosing "Bring the host encoder into 1.0"). This replaces
  the earlier "software codecs only in 1.0" call and answers W4: vendor and patch webrtc-sys on the current pin. Path B
  in 1.0 includes a host decoder hook, because receiving H.264 needs one.
- **W1 answered: H.264 is cleared.** The maintainer, relaying counsel, 2026-12-01: "counsel has cleared usage, so long as
  no H.264 code ships with plugin". So H.264 is allowed, but only through the OS and vendor encoders and decoders
  driven by the host. libwebrtc stays built with `rtc_use_h264=false`. The codec scan, which is required on
  `livekit_ffi.dll` and on the Fab package, is the guard that keeps any H.264 codec code out of what ships. The WebRTC default codec now matches the MoQ default
  (ADR 0016): H.264 through Path B when a hardware encoder is present, with AV1 on NVENC and VP8, VP9 and AV1 in software
  still selectable. This replaces "H.264 off" in the codec table above. H.264 also gives Safari viewers a codec they
  can decode.
- **Shared video seams.** The video-over-MoQ work (ADR 0016) owns and lands the shared seams first: the `Open3DVideo`
  module, the sinks, a CPU BGRA readback off the game thread, and a receiver sink that takes I420 planes as well as a
  texture. WR-5 and WR-6 build the WebRTC sink and receiver on top of them.

## As built, 2026-12-04

Everything above is the proposal of 2026-12-01 and is left as written. This section records what `develop` holds on
2026-12-04 and where it differs. Paths are as in the README; `ffi.h` is
`Plugin/Source/Open3DTransportWebRTC/ThirdParty/livekit_ffi/include/livekit_ffi.h` (livekit_ffi v0.6.1, ABI 1.1).

**Work packages.**

| WP | Where it landed | State |
|---|---|---|
| WR-0 | #484: livekit_ffi v0.4.0, the codec scan passes | Merged |
| WR-1 | This ADR (#483). The shared seams came with ADR 0016's WP-V2 | Merged |
| WR-2 | #485: send queue and worker, optional unreliable frames, the lifetime gate | Merged |
| WR-3, WR-4 | livekit-ffi #19 (video tracks, ABI 1.1) and #21 (host encoder and decoder); released as v0.6.0 | Merged |
| WR-5, WR-6 | #490, with #498 (frame storage) and the GPU fence wait (WP-VC6) | Merged |
| WR-7 | Notices: livekit-ffi #20 and #22, plugin #509. User guide: done. Conformance profile: **not done**, still deferred to WP-T2e (`Plugin/Source/Open3DBroadcastTests/Private/Conformance/O3DConformanceProfiles.cpp:487`) | Partly |
| WR-8 | Desk verification | **Not run** |
| WR-9 | ADR 0018, WP-F12: #488 moved WebRTC into the main plugin (`Open3DBroadcast.uplugin:86`); the add-on is gone | Merged |

livekit_ffi went 0.4.0, 0.6.0, 0.6.1 (#510: each video track gets the codec it asked for, which LiveKit Cloud needs).
The libwebrtc pin is unchanged: m137, `libwebrtc-m137-noh264-1`, with a vendored webrtc-sys 0.3.16 carrying the
host-codec patches (W4).

**Where the build differs from the Decision.**

- **Item 2, mocap is reliable by default.** The queue and worker are in (`Plugin/Source/Open3DTransportWebRTC/Private/Sender/WebRTCSender.cpp:364`),
  `SendSerialized` only enqueues, and the worker sends under the lifetime gate (`:747`). But frames go unreliable only
  with the sender option `webrtc.prefer_lossy`, which is off by default (`:1539`); then full sync stays reliable and a
  frame over 1,300 bytes goes reliable too (`ChooseReliability`, `:54-57`). The transport reports `Unreliable` only
  with the option on (`:1113`). The default waits on real frame sizes (W5) and a live test, as AGENTS.md asks of any
  default change.
- **Item 3, Path B.** Both paths are built. Host encoders are registered for H.264 and AV1 only, and only when the
  encoder factory reports a hardware backend (`Plugin/Source/Open3DTransportWebRTC/Private/Shared/WebRTCHostVideoCodecs.cpp:264-270`);
  VP8 and VP9 always go through libwebrtc's software encoders (Path A), and VP9 cannot be a host codec. Native frames
  stay on the GPU (`lk_video_track_capture_native`, `WebRTCSender.cpp:1307`). There is no "keep resolution"
  degradation setting: the FFI skips resolution adaptation for native frames and fixes rotation at 0 (`ffi.h:942-950`),
  which settles V9. Simulcast must be 0 on a host-encoded track (`ffi.h:612-613`) and the plugin sets it to 0 always (W11).
- **Item 4, codecs.** The table is superseded twice: by the 2026-12-01 decisions above, then by
  [ADR 0016, Amendment 1](0016-video-over-moq.md#amendment-1-2026-12-02-vp8-default-h264-opt-in) (2026-12-02).
  `webrtc.video_codec` takes `auto`, `h264`, `vp8`, `vp9` or `av1`; **`auto` is VP8**, and H.264 is sent only when
  chosen and a host encoder is registered, otherwise VP8 with a warning
  (`Plugin/Source/Open3DTransportWebRTC/Private/Shared/WebRTCVideo.h:17-23`). AV1 is selectable, never the default.
  H.264 is encoded by NVENC, AMF or the Media Foundation encoder, picked per GPU (ADR 0016 item 7), so not by Media
  Foundation alone as the 2026-12-01 decision says.
- **Item 5, receive.** The host decoder hook is in 1.0, for H.264 only (`WebRTCHostVideoCodecs.cpp:291`); Electra's
  Media Foundation decoder does the work. libwebrtc decodes VP8, VP9 and AV1.
- **Item 6, timing.** Unchanged from the fallback: video shows when decoded. Subscribers do not receive the capture
  time (`ffi.h:658-661`), and W6 was answered "no" (ADR 0016 Q4).
- **Item 7, shared pipeline.** The module is `Open3DVideo`. The encoder is the interface `IO3DVideoEncoder` with
  `IO3DVideoEncoderFactory` (`Plugin/Source/Open3DShared/Public/O3DVideoEncoder.h:77`, `:118`), not a class
  `FO3DVideoEncoder`, and there is a matching `IO3DVideoDecoder`. MoQ has its own sink pair for encoded access units
  (`IO3DSenderEncodedVideoSink`, `IO3DReceiverEncodedVideoSink`). The other names are as proposed. The capability flags
  were folded into `O3D_TRANSPORT_API_VERSION` 5 (`Plugin/Source/Open3DShared/Public/Transport/O3DTransportTypes.h:182`, `:187`).
- **Item 8, FFI.** The sketch's functions exist with small changes, plus `lk_register_video_decoder` and
  `lk_decoder_deliver` (`ffi.h:933`, `:939`). `lk_set_video_subscription` was not built: every remote video track is
  subscribed (`ffi.h:756-758`). `LkVideoTrackConfig` has no `degradation` field. Registration after the first connect
  returns 607.
- **Item 9, notices.** Generated notices replaced the hand-recovered list: `NOTICE.md`,
  `THIRD_PARTY_LICENSES_RUST.md` (`cargo about`), `THIRD_PARTY_LICENSES_LIBWEBRTC.md` and the libwebrtc, libvpx and
  libaom patent grants sit beside the DLL, and `fab-package.py` requires them (ADR 0018, G-W2).

**Open questions, as they stand.**

| # | State |
|---|---|
| W1 | Cleared by counsel on 2026-12-01, then reopened on 2026-12-02: H.264 on NVIDIA and AMD goes through the engine's NVCodecs and AMFCodecs, not only Media Foundation as counsel had been told. Until counsel answers the revised question, H.264 is opt-in (ADR 0016, Amendment 1) |
| W2 | Open; with counsel (ADR 0018, G-W3) |
| W3 | Yes, documented (ADR 0016 Q3) |
| W4 | Vendored and patched on the current pin; a newer SDK was not taken |
| W5 | Open: real frame sizes are not measured, so unreliable mocap stays opt-in |
| W6 | No: show when decoded (ADR 0016 Q4) |
| W7 | No record; NVENC is tested at the desk only |
| W8 | In scope as a desk check (ADR 0018, G-W5); not run |
| W9 | Two ADRs (0016, 0017), with 0018 for the Fab scope |
| W10 | Narrowed (maintainer, 2026-12-03): Pixel Streaming on the broadcasting machine is not a use case; on a receiving machine it may be, so a receiver-side desk check is owed (ADR 0018, G-W5). The maintainer has run WebRTC video into a machine that was Pixel Streaming before, though not with this plugin's `livekit_ffi` |
| W11 | Off (`WebRTCSender.cpp:1379`) |

Of the needs-verification items, V3 is answered (delivery may come from any thread, `ffi.h:781-786`), V4 is confirmed
as a limit (no capture time reaches receivers) and V9 is settled in the FFI. V1, V2, V5, V6, V7 and V8 have no recorded
result; a live room at the desk covers V1, V7 and V8.

**Not verified.** No live-room run is recorded for WebRTC video: two machines, a browser viewer, LiveKit Cloud with
v0.6.1, H.264 through each hardware backend, mocap latency with video on, and a receiver with Pixel Streaming running
(W10, receiver side only). These are the WR-8 list above and gate G-W5 of ADR 0018.

## References

- Findings: TRF-5 (synchronous sends), FAB-11 (notices), CI-8 (codec gate).
- `docs/adr/0002-webrtc-and-moq-in-first-fab-release.md`; `docs/adr/0005-wire-resync-and-loss-contract.md`;
  `docs/adr/0007-transport-abstraction-and-registry.md` (PR 4f addendum); `docs/adr/0015-webrtc-reconnect.md`.
- livekit-ffi v0.4.0 (e2f21ef): `libwebrtc.lock.json`, `.github/workflows/build-libwebrtc.yml`, `.github/workflows/build-ffi.yml`,
  `docs/WEBRTC_CODEC_REMOVAL.md`, `livekit_ffi/include/livekit_ffi.h`, read 2026-12-01.
- Crate sources livekit 0.7.24, libwebrtc 0.3.19, webrtc-sys 0.3.16 (crates.io), read 2026-12-01.
- UnrealEngine `release` (5.8.4): `Engine/Plugins/Experimental/AVCodecs`, `Engine/Plugins/Media/PixelStreaming2`,
  `Engine/Plugins/Media/AV1DecoderElectra`, `Engine/Plugins/Media/VPxDecoderElectra`, read 2026-12-01.
- Design notes (maintainer's working documents, 2026-12-01): "WebRTC media transport: mocap, audio and video" and
  "Video over MoQ: design changes from the spike".
