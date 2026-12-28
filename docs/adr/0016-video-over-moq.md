# 0016: Video over MoQ

- **Status:** Accepted (maintainer sign-off 2026-12-03, after the work packages merged); the open questions and needs-verification items that are still open keep the default or state given beside them, and the desk checks stay owed (ADR 0018, G-W5). Before that: on 2026-12-01 the maintainer decided the default codec (Decision item 6) and how H.264 is encoded (item 7), and counsel cleared H.264 on the condition that no H.264 code ships with the plugin (Q1); the other open questions are not answered.
- **Date:** 2026-12-01
- **Work package:** WP-V1 (this ADR and the wire definition). WP-V2 to WP-V6 are listed under *Implementation outline*.
- **Related:** [ADR 0005](0005-wire-resync-and-loss-contract.md) (loss contract; MoQ is `Unreliable`; Q6, no receiver keyframe request), [ADR 0007](0007-transport-abstraction-and-registry.md) (transport building blocks, the send queue), [ADR 0008](0008-sender-pipeline-threading.md) (sender clock, item 7; audio bypasses the pose pipe, item 8), [ADR 0009](0009-protocol-versioning.md) (versioning), [ADR 0011](0011-control-channel.md) (unknown envelope kinds are ignored; eager MoQ publishers), [ADR 0012](0012-runtime-services-and-global-state.md) (runtime context), [ADR 0013](0013-livelink-timecode.md) (timecode representation), [ADR 0014](0014-supported-engine-versions.md) (UE 5.7 and 5.8), ADR 0017 (WebRTC media, proposed in PR #483; its Decision item 7 fixes the seams shared with this ADR); [`docs/wire-format.md`](../wire-format.md)

Citations used below:

- `Plugin/` is `ProjectSandbox/Plugins/Open3DBroadcast/`, as in the [README](README.md).
- **The spike** is the video spike report, 2026-12-01, maintainer's machine, spike branches `spike/moq-video` and
  `spike/moq-video-ue58` at `3e483ffe`, local only. It is not in the repository; its numbers and engine-source line
  references are quoted from it.
- `UE:` is the `lifelike-and-believable/UnrealEngine` `release` branch (UE 5.8.4), as read for ADR 0017.

## Context

**What exists.** The MoQ transport publishes three tracks per sender, `mocap/`, `audio/` and `control/<session>/<track>`
(`Plugin/Source/Open3DTransportMoQ/README.md`, "Track naming"; `Plugin/Source/Open3DTransportMoQ/Private/Shared/MoQHelpers.h:115-121`).
Audio on MoQ travels with no envelope: the audio payload carries its own codec, timestamp and names
([`docs/wire-format.md`](../wire-format.md) section 2; `Plugin/Source/Open3DShared/Private/O3DAudioSerialization.cpp`).
The envelope has kinds Mocap 0, Audio 1 and Control 2 and codecs 0 to 3 (`src/o3ds/wire_format.h`, before this ADR).
moq-ffi delivers a payload of at most 16 MiB; the size a payload announces is not trusted
(`Plugin/Source/Open3DTransportMoQ/ThirdParty/moq-ffi/include/moq_ffi.h:93-98`). In stream mode a group is a 20 ms
window of payloads; order holds within a group, not across groups (`moq_ffi.h:100-107`), which is why ADR 0005
keeps MoQ `Unreliable`. `FO3DTransportCapabilities` has no video flag
(`Plugin/Source/Open3DShared/Public/Transport/O3DTransportTypes.h:162-181`); `O3D_TRANSPORT_API_VERSION` is 5 and
unreleased (`Plugin/Source/Open3DShared/Public/Transport/O3DTransportApiVersion.h:100`). The send queue knows
Mocap, Audio and Control items (`Plugin/Source/Open3DShared/Public/Transport/O3DSendQueue.h:46-57`).

**What the spike showed** (NVIDIA RTX 6000 Ada, driver 581.42, D3D12, UE 5.7 and UE 5.8.4, moq-ffi v0.2.0,
Cloudflare's draft-18 relay, sender and receiver on one machine). Webcam and synthetic 1080p frames were captured
through a `UMediaPlayer`, encoded as H.264 with AVCodecs NVENC, sent as one MoQ object per access unit, and decoded
by Electra on a second instance onto a mesh.

| Measure | Result |
|---|---|
| Encode 1080p30 | median 5.2 ms, p99 7.7 (5.8: 5.5 / 7.7) |
| Decode 1080p30 | 5.7 median 0.48 ms (Electra's background copy excluded); 5.8 median 8.4 ms, max 10.6 |
| Capture to displayed (machine-side proxy, not glass to glass) | median 34 ms (5.7, 1080p), 37 ms (webcam 720p), 41 ms (5.8) |
| Mocap latency, video off / on | p99 19.8 ms / 19.2 ms (a 200-byte probe track at 60 Hz, not the real O3DS sender) |
| Game-thread cost | max 0.185 ms |
| Late join, keyframe every 1 s | median 523 ms, max 967 ms (8 joins) |
| Ordering and loss | 0 out of order, 0 missing, 0 duplicate in about 9,500 payloads |

Not run: a second GPU vendor, glass to glass, the real O3DS sender with video on, a real network.

Facts from the spike that shape the design:

- **NVENC under D3D12 takes only `PF_B8G8R8A8`**, from a `RenderTargetable|Shared` texture, and does not wait for
  the copy into it, so the sender waits on a GPU fence first: median 6 to 8 ms.
- **The media texture is not BGRA when the media sink fires** (game thread, TickPreEngine); the conversion runs
  later on the render thread. A copy enqueued from the core ticker runs after it.
- **NVENC repeats SPS and PPS on every keyframe** (`repeatSPSPPS`), so a late joiner needs no init segment. Electra's
  Media Foundation decoder takes Annex B access units as they are; the codec string must carry the profile
  (`avc1.640028`), derived from the SPS.
- **Electra's D3D12 decoder stalls** after one or two frames on 5.7 and 5.8 ("waited too long for a reference frame
  fence", about 100 ms per call). It is off by default on Win64 (`ElectraDecoders.bDoNotUseD3D12Video`). The decoder
  that works, Media Foundation, copies every frame through the CPU on both engines.
- **Electra's factory API changed in 5.8**: 5.7 has `IElectraCodecFactory::SupportsFormat`; 5.8 has
  `SupportsDecoding`, `GetBestDecoderFactoryForFormat` and `CreateDecoder(Electra::FCodecTypeFormat)`. 5.8's MFT copy
  is synchronous inside `DecodeAccessUnit` (the 8.4 ms above); 5.7 ran it in a background task.
- **External `moq-pub` feeds** (fMP4, init segment published once) cannot be decoded by a late moq-ffi subscriber and
  carry no wall clock or timecode.
- `moq_subscribe_catalog` never delivered a catalog; moq-ffi v0.2.0 reports version 0.1.0; its data callback carries
  no group or object id.

**What the engine offers** (UE 5.8.4, as read for ADR 0017). AVCodecs is Experimental and off by default. NVENC
encodes H.264, HEVC and AV1 (AV1 only when the GPU reports it); AMF encodes H.264 only; LibVpxCodecs encodes and
decodes VP8 and VP9 in software; NVDEC decodes H.264, HEVC and AV1. There is no Intel encoder module, and WMFCodecs
is audio only, so AVCodecs has no Media Foundation video encoder. Electra decoders: Media Foundation H.264 (proven
on MoQ), D3D12 H.264 (stalls, must stay off), and the `AV1DecoderElectra` plugin (Experimental, Beta,
`EnabledByDefault` false; dav1d with a DX12 output path; not tried on MoQ, and it may share the D3D12 stall).
Only H.264 was proven end to end.

**Why decide now.** The maintainer wants video beside mocap and audio, and it ships in 1.0 inside the main Fab
plugin (maintainer, 2026-12-01). ADR 0017 needs the shared seams fixed before the WebRTC work builds on them, and
later PRs need a fixed wire contract.

## Decision drivers

1. Mocap latency stays first: video never delays or displaces a pose frame, an audio frame or a control message.
2. Nothing blocks the game thread (AGENTS.md; ADR 0008); encode and decode never run on the game or render thread.
3. No codec bytes we cannot ship: `check-no-video-codecs.sh` keeps passing, and no H.264 code ships with the plugin (the condition of counsel's clearance, Q1).
4. One pipeline for MoQ and WebRTC (ADR 0017 item 7); the MoQ-specific part stays small.
5. A late joiner and a receiver after loss recover with no back-channel (ADR 0005 Q6) and no init segment.
6. Builds on UE 5.7 and 5.8 (ADR 0014).

## Options considered

### Carriage on MoQ

#### Option C1: one object per access unit, with a video payload header, no envelope (chosen)
- Pros: same shape as audio on MoQ; the header carries what a receiver needs (codec, keyframe, size, time, names);
  any access unit with the keyframe flag can start a decoder.
- Cons: our own format; a generic MoQ player cannot read it.
- Cost / effort: S. Risk: low (the spike used this shape).

#### Option C2: fMP4 / CMAF over MoQ (the `moq-pub` shape)
- Pros: generic MoQ players and OBS-style tools could exchange streams with us.
- Cons: needs an init segment that moq-ffi late joiners never receive (no FETCH, no start from group 0); no wall
  clock or timecode survives `moq-pub`; a muxer and demuxer to write.
- Cost / effort: M to L. Risk: high until moq-ffi gains FETCH. Rejected for 1.0 (Q5).

#### Option C3: the unified envelope around the video payload on MoQ
- Pros: one framing everywhere.
- Cons: 24 bytes of duplicated codec, time and sequence; audio on MoQ already set the envelope-less precedent.
- Rejected for MoQ; the envelope kind is reserved for UDP and NNG (item 4).

### Default codec

#### Option D1: match ADR 0017: AV1 on NVENC where the GPU has it, software VP8/VP9 elsewhere, H.264 behind a switch
- Pros: one codec policy for both transports; no H.264 until counsel answers.
- Cons: AV1 and VP8 on MoQ are unproven (no Electra AV1 or VPx decode was tried); software VP8 costs CPU
  (unmeasured); hardware encode on NVIDIA RTX 40 and newer only.
- Chosen while Q1 was open; replaced by D2 once counsel cleared H.264.

#### Option D2: H.264 through the OS and driver hardware encoders (chosen)
- Pros: the only codec the spike proved; hardware encode on NVIDIA, AMD and, through the Media Foundation MFT, Intel
  and other vendors.
- Cons: needed counsel's answer (Q1, now given); AMF and the MFT backend are unverified.

## Decision

1. **Scope.** Video is a fourth media kind beside mocap, audio and control. MoQ carries it with the wire format
   below. WebRTC carries video as a real WebRTC track (ADR 0017), not through this header. Video ships in 1.0 inside
   the main Fab plugin, Win64, UE 5.7 and 5.8, marked Experimental and **off by default**.

2. **Module.** A runtime module `Open3DVideo` in the main plugin holds capture, encode, decode and display. It depends
   on the engine's Electra and AVCodecs plugins (engine plugins, so Fab's rule against user-made plugin dependencies
   does not apply); no other module of the plugin depends on it. How `Open3DVideo` depends on Electra and AVCodecs is
   an open question (Q10, maintainer).
   The byte layout of the video payload (item 3) is plain serialization, needed by the MoQ transport without Electra
   or AVCodecs, so it lives in `Open3DShared` as `O3DVideoSerialization`, beside `O3DAudioSerialization`.

3. **Video payload, version 1.** Little-endian, modelled on the audio payload version 2; one payload per access unit.

   | Bytes | Field |
   |---|---|
   | 0 | version: 1 |
   | 1 | flags: bit 0 keyframe; bit 1 config included; bit 2 timecode present; bits 3-7 are 0 |
   | 2 | codec, as the envelope codec byte: 4 H.264, 5 AV1, 6 VP8, 7 VP9 |
   | 3 | reserved, 0 |
   | 4-7 | frame seq (u32): per stream, +1 per access unit, wraps |
   | 8-15 | timestamp in seconds (f64), sender clock at capture (ADR 0008 item 7) |
   | 16-17 | width (u16), display pixels |
   | 18-19 | height (u16), display pixels |
   | 20-35 | timecode: frame (i32), subframe (f32), rate numerator (i32), rate denominator (i32); all 0 when bit 2 is clear |
   | 36-51 | source GUID, four u32 |
   | 52-53 | stream label size L (u16) |
   | 54-55 | subject name size S (u16) |
   | 56-59 | access unit bytes N (u32) |
   | 60 | L bytes of UTF-8 stream label, S bytes of UTF-8 subject name, then N bytes of the access unit |

   - **Keyframe** means a decoder can start here: an H.264 IDR, an AV1 key frame, a VP8/VP9 key frame. **Config
     included** means the codec configuration is in this access unit (H.264 SPS and PPS, the AV1 sequence header OBU).
     Writers set both on every H.264 and AV1 keyframe, and only keyframe for VP8 and VP9, which have no separate
     configuration.
   - **Bitstreams.** H.264: Annex B with start codes, SPS and PPS repeated on every keyframe (NVENC `repeatSPSPPS`).
     AV1: one temporal unit in the low-overhead OBU format, with the sequence header OBU on every keyframe. VP8 and
     VP9: the frame as the encoder produced it (a VP9 superframe stays one access unit). So no init segment exists,
     and a late joiner starts at the next keyframe.
   - **Timecode** uses ADR 0013's `SceneTime` representation, the fields of `FQualifiedFrameTime`, read from
     `FApp::GetCurrentFrameTime()` when the frame is captured. Valid means the same as `O3DS::IsValidSceneTime`: a
     positive rate and a finite subframe in [0, 1). Writers set bit 2 only for a valid one; readers treat an invalid
     one as absent and still use the frame.
   - **Limits, checked by the reader before anything is used (SEC-002).** Header at least 60 bytes and L + S + N within
     the buffer; version 1; no reserved flag bit set; config included only with keyframe; codec 4 to 7; reserved
     byte 0; width and height 1 to 8192; timestamp finite; L and S at most 256 (as audio); N from 1 to 8 MiB
     (8,388,608 bytes), which keeps a whole payload under moq-ffi's 16 MiB. A writer refuses what a reader would reject.
     Rejections are counted by reason, not logged per payload, as `O3DAudio::EAudioParseError` does.

4. **Envelope transports.** Envelope kind **3 Video** and codecs **4 H.264, 5 AV1, 6 VP8, 7 VP9** are reserved
   (`src/o3ds/wire_format.h`, [`docs/wire-format.md`](../wire-format.md) section 2). An envelope of kind Video holds
   one video payload whole; its codec byte equals the payload's and its `seq` and `timestamp_us` come from the payload.
   No transport sends it in 1.0. Readers ignore a kind they do not know (ADR 0011), so the change is additive. It
   joins protocol 2, which is unreleased (ADR 0009 item 2; [`docs/wire-format.md`](../wire-format.md) section 8:
   "until a protocol version is first released, wire changes join it"): `O3DS_PROTOCOL_VERSION` stays 2,
   `O3DS_VERSION_TAG` stays 1.1.0, as for `SubjectUpdate.ref_seq`. Once protocol 2 has shipped, the same change
   would be the row "appended field or enum value that old readers may safely ignore".

5. **MoQ carriage.**
   - Track `video/<session>/<track>`, built like the audio and control namespaces (`MoQHelpers.h`), with a publisher
     created on every connect beside the mocap, audio and control publishers, so a receiver can subscribe before the
     first frame (ADR 0011, CTL-5).
   - One MoQ object per access unit, as the payload in item 3, no envelope. Always `MOQ_DELIVERY_STREAM`, whatever
     `delivery_mode` says: an access unit is larger than a datagram (1,127 bytes).
   - The sender's capabilities report `bVideoSend`, the receiver's `bVideoReceive` (item 8).

6. **Codecs.** History: on 2026-12-01 the maintainer first matched ADR 0017 (option D1: AV1 on NVENC, software
   VP8/VP9, H.264 behind a switch until counsel answered). Later that day counsel cleared H.264 on the condition that
   no H.264 code ships with the plugin (Q1), and the default on MoQ became H.264 (option D2): it is the codec the spike
   proved, and its hardware encoders cover every GPU vendor.

   | Codec | Encoder backend | Decoder | Status |
   |---|---|---|---|
   | H.264 | NVENC, AMF or the Media Foundation encoder MFT, picked per GPU (item 7) | Electra Media Foundation | Default until 2026-12-02; selectable since ([Amendment 1](#amendment-1-2026-12-02-vp8-default-h264-opt-in)). Proven by the spike on NVIDIA (NVENC, MF decode); AMF and the MFT unverified (Q7) |
   | AV1 | NVENC, where the GPU reports AV1 (RTX 40 and newer) | NVDEC (AVCodecs, UE 5.7 and 5.8, NVIDIA RTX 30 and newer) first, else Electra `AV1DecoderElectra` (dav1d, UE 5.8 only); none on a 5.7 receiver without NVDEC AV1 (maintainer, 2026-12-02; WP-VC5) | Selectable. Unproven on MoQ: desk check owed (Q7) |
   | VP8 | LibVpx (AVCodecs), software | LibVpx (AVCodecs) | **Default** since 2026-12-02 ([Amendment 1](#amendment-1-2026-12-02-vp8-default-h264-opt-in)), and the fallback when no encoder takes the chosen codec (WP-VC2). Encode and decode tested in CI; unproven on MoQ: desk check owed (Q7) |
   | VP9 | LibVpx (AVCodecs), software | LibVpx (AVCodecs) | Selectable (WP-VC2). Encode and decode tested in CI; unproven on MoQ: desk check owed (Q7) |

   **Counsel's condition, which the code keeps:** H.264 is encoded only by OS and driver hardware encoders and decoded
   only by Electra's Media Foundation decoder; no H.264 code ships with the plugin; `check-no-video-codecs.sh` is the
   guard. The receiver creates its decoder from the payload's codec byte and re-creates it at the next keyframe when the
   codec or size changes. A decoder that cannot be created for a codec is reported once through the runtime context,
   and that stream is dropped.

7. **Encoder: `IO3DVideoEncoder`, backend-neutral** (ADR 0017 item 7). It takes a codec, resolution, frame rate,
   rate control and keyframe interval, encodes BGRA frames, and exposes `SetRates(bitrate, fps)` and
   `RequestKeyframe()` so a caller outside it can drive it (ADR 0017 *Consequences*). The backend is one of
   **NVENC | AMF | MediaFoundation | LibVpx**, picked per codec and GPU:
   - NVENC (AVCodecs): H.264 and AV1 on NVIDIA. AMF (AVCodecs): H.264 on AMD. LibVpx (AVCodecs): VP8 and VP9 anywhere.
     For H.264 the backend is picked per GPU: NVENC on NVIDIA, AMF on AMD, the MFT otherwise.
     The factory holds the backends as an ordered table and, by default (Auto), takes the first that encodes the
     codec; the user can name one instead (`FO3DVideoEncoderConfig::PreferredBackend`, the capture component's
     **Encoder Backend**), and then gets that backend or no encoder, never a silent fallback (WP-VC1).
   - **AMF** (WP-VC3): the engine's AMFCodecs (enabled by the `.uplugin`) behind the same AVCodecs RHI encoder as
     NVENC, on an AMD GPU under D3D12 or D3D11; H.264 High, low-latency usage, no B-frames. AMFCodecs inserts SPS
     and PPS only into keyframes it is asked for, so AMF's own IDR period is off and the encoder forces every
     keyframe on the configured interval (`O3DVideo::FKeyframeSchedule`). **Unverified:** not yet run on AMD
     hardware (Q7).
   - **LibVpx** (WP-VC2): the engine's LibVpxCodecs plugin, enabled from the `.uplugin`, in libvpx's realtime one-pass
     CBR mode with no lag. It encodes from CPU memory (tightly packed I420), so the encoding sink asks the capture for
     read-back BGRA frames (`GetFrameStorage`) when the codec's first backend is LibVpx, and GPU frames otherwise.
     When the chosen codec has no encoder on the machine (H.264 or AV1 without a hardware encoder) and the backend is
     Auto, the capture sends **VP8** instead, logs one warning naming both codecs, and reports VP8 in its stats. VP8 rather than VP9
     as the fallback is a guess pending the CPU cost measurements at the desk (V4). A named backend never falls back
     to VP8; forcing LibVpx makes the sink take CPU frames whatever the codec.
   - **MediaFoundation**: the Windows Media Foundation H.264 encoder MFT, an operating-system component that reaches
     Intel Quick Sync and other vendors' hardware MFTs. AVCodecs has no Media Foundation video encoder (WMFCodecs is
     audio only), so this backend is our own small wrapper behind `IO3DVideoEncoder` (WP-VC4,
     `FO3DVideoEncoderMediaFoundation`). It enumerates hardware MFTs only (never Microsoft's software H.264 MFT,
     never another vendor's than the rendering adapter's), opens the capture's Shared texture on its own D3D11 device
     on the RHI's adapter, converts it to NV12 with the D3D11 video processor and feeds the asynchronous MFT through
     an `IMFDXGIDeviceManager`, so frames never leave the GPU. It is the last hardware row of the factory's table
     (NVENC, AMF, MediaFoundation, then LibVpx): in Auto the GPU vendors' own encoders come first, the MFT catches
     Intel and the rest, and the software fallback comes after it. **Unverified:** not yet run on
     Intel hardware or measured against the 1080p30 budget.
   - H.264 on MoQ and WebRTC uses only these OS and driver encoders (maintainer, 2026-12-01; counsel's condition,
     Q1). The plugin ships no H.264 code, and no codec library of its own: NVENC and AMF are in the GPU driver, the
     MFT in Windows, and libvpx in the engine's LibVpxCodecs. **So `Build/Scripts/check-no-video-codecs.sh` stays
     green**: video adds no vendored binary for it to flag, and it keeps failing the build if one ever brings ffmpeg
     or OpenH264 in.
   - **MoQ settings:** CBR, a keyframe every 1 s (the recovery bound, since nothing asks for a keyframe, ADR 0005 Q6),
     and a keyframe on demand when the send queue drops video (item 9).

8. **Shared seams** (ADR 0017 item 7, binding on both transports; working names, fixed in WP-V2):

   | Piece | Name | Notes |
   |---|---|---|
   | Capture | `UO3DSenderVideoCaptureComponent` | Render-thread copy into a `PF_B8G8R8A8` shared render target, then **either** a GPU texture with a fence **or** a CPU BGRA readback; a worker polls the fence (`FRHIGPUFence::Wait` is render-thread only) and maps the readback, never the game thread |
   | Sender seam | `IO3DSenderVideoSink::SubmitFrame(label, frame, capture time)` | `frame` is the texture and fence, or the CPU BGRA buffer (the readback path, for WebRTC Path A) |
   | Encoder | `IO3DVideoEncoder`, `IO3DVideoEncoderFactory` | Item 7. The factory creates an encoder for a codec and config and reports which backends this machine has per codec |
   | Decoder | `IO3DVideoDecoder`, `IO3DVideoDecoderFactory` | `Decode` appends the frames ready now and `PollFrames` those ready later (Electra delivers asynchronously); one worker per stream, never the game or render thread. The factory creates a decoder for a codec and lists the codecs it supports |
   | Receiver seam | `IO3DReceiverVideoSink` | Delivers an NV12 GPU texture (Electra) or I420 planes (WebRTC, LibVpx) |
   | Display | `UO3DRemoteVideoComponent` | A texture for a material |
   | Capabilities | `bVideoSend`, `bVideoReceive` in `FO3DTransportCapabilities` | Folded into `O3D_TRANSPORT_API_VERSION` 5, which no release has carried |

   On MoQ the sink is `Open3DVideo`'s encoding sink: it encodes and hands each access unit to the transport, so
   `Open3DTransportMoQ` does not depend on Electra or AVCodecs.

   The codec interfaces and factories live in `Open3DShared`, not `Open3DVideo`, because transports cannot depend on
   `Open3DVideo` and the WebRTC transport (ADR 0017 Path B) needs our encoders, and our Media Foundation decoder to
   receive H.264. `Open3DVideo` registers its factories on the runtime context (ADR 0012) with
   `FO3DRuntimeContext::SetVideoEncoderFactory` and `SetVideoDecoderFactory`; a transport asks its context with
   `GetVideoEncoderFactory` and `GetVideoDecoderFactory`. None registered (nullptr) means the transport falls back:
   MoQ sends no video and delivers received access units only; WebRTC uses libwebrtc's own codecs.

9. **Sender threading** (ADR 0008).
   - The capture component copies on the render thread after the media texture's BGRA conversion, enqueued from the
     core ticker; the game thread only enqueues. A worker polls the fence until the copy is done (median 6 to 8 ms; `FRHIGPUFence::Wait` may be called only on the render thread) and then encodes.
   - Video bypasses the pose pipe, as audio does (ADR 0008 item 8). It enters `FO3DSendQueue` as its own item kind
     (`EO3DSendItemKind::Video`) with its own byte budget. On overflow the queue drops video up to the next keyframe
     and asks the encoder for one; video never displaces mocap, audio or control (ADR 0007 item 7).
     The queue only fills when its worker falls behind, and moq-ffi v0.2.3 takes every payload at once however slow
     the uplink is. Later moq-ffi builds refuse a payload when the uplink is behind (`MOQ_ERROR_BACKLOGGED`), and the
     sender then drops video to the next keyframe in the same way.

10. **Receiver threading.**
    - The MoQ data callback only parses the header and enqueues.
    - A worker per video stream reorders by frame seq in a short window (MoQ orders nothing across groups, ADR 0005),
      drops everything until the first keyframe, and after a gap drops the rest of the group of pictures and waits for
      the next keyframe. It decodes on that worker, never the game or render thread (5.8's MFT decode blocks for a
      median 8.4 ms at 1080p).
    - Electra's factory API differs between 5.7 and 5.8, so one shim in `O3DEngineCompat.h` (ADR 0014) creates the
      decoder. `ElectraDecoders.bDoNotUseD3D12Video` stays at its default (on), so the D3D12 decoder is never picked.
    - Frames go out through `IO3DReceiverVideoSink` to `UO3DRemoteVideoComponent`. Counters (received, decoded,
      dropped to keyframe, out of order, gaps, parse rejects by reason, decode errors) go through `FO3DRuntimeContext`
      (ADR 0012).

11. **Timing.** A frame is shown when it is decoded. Aligning video to LiveLink time is open (Q4, the same as ADR 0017 W6).

12. **Out of scope for 1.0:** external fMP4 feeds (`moq-pub`, OBS) (Q5). moq-ffi follow-ups, not needed for 1.0, go
    to its developers through the maintainer: a correct version string (v0.2.0 reports 0.1.0), priority per
    publisher, a flag that starts a new group on a keyframe, subscribing from the start of the latest group or FETCH,
    group and object ids in the data callback, and fixing or removing `moq_subscribe_catalog`.

## Consequences

- **Easier.** One capture, encoder and display path for MoQ and WebRTC. A late joiner needs nothing but the next
  keyframe. The default codec is the one the spike proved, hardware-encoded on every GPU vendor, and no codec bytes ship.
- **Harder.** The main plugin gains a module that depends on Experimental engine plugins (AVCodecs; Electra's AV1
  decoder is Beta), which must be enabled for video. H.264 through AMF and the Media Foundation MFT is unproven, as
  are AV1 and VP8/VP9 on MoQ (Q7); the MFT wrapper is ours to write and keep. Every received frame takes
  a CPU copy inside Electra on D3D12.
- **Wire.** Envelope kind 3 and codecs 4 to 7 are taken; the video payload version 1 is fixed. Changing either later
  follows [`docs/wire-format.md`](../wire-format.md) section 8.
- **Constrains** ADR 0017: the seams in item 8, including the CPU readback path and I420 receive, are shared.
- **Not part of this:** the unity-build collision of `MocapNamespace` between
  `Plugin/Source/Open3DBroadcastTests/Private/Transport/MoQ/MoQFunctionalTests.cpp:44` and `MoQPublisherTests.cpp:20`
  (and `ControlNamespace` in `MoQSessionEndTests.cpp`), seen on the spike branch. It is a separate fix.

## Implementation outline

| WP | Content | Depends on |
|---|---|---|
| WP-V1 | This ADR; envelope kind 3 and codecs 4 to 7 in `src/o3ds/wire_format.h` with a core test; the video payload in `docs/wire-format.md`; the MoQ track name reserved in the transport README; CHANGELOG. | nothing |
| WP-V2 | Shared seams and MoQ plumbing. Headers first, for the WebRTC thread: `IO3DSenderVideoSink`, `IO3DReceiverVideoSink`, the capability flags, `EO3DSendItemKind::Video`. Then `O3DVideoSerialization` in `Open3DShared` with UE tests (`Open3DBroadcast.Shared.VideoSerialization.*`), the `video/` publisher and subscriber in `Open3DTransportMoQ`, the conformance profile's video case. | maintainer sign-off |
| WP-V3 | Sender: `Open3DVideo` module, `UO3DSenderVideoCaptureComponent`, the `IO3DVideoEncoder` backends (NVENC, AMF, MediaFoundation, LibVpx) and their `IO3DVideoEncoderFactory`, the encoding sink. | WP-V2 |
| WP-V4 | Receiver: per-stream worker, reorder and keyframe gate, the `IO3DVideoDecoder` backends (Electra decode with the 5.7/5.8 shim, LibVpx) and their `IO3DVideoDecoderFactory`, `UO3DRemoteVideoComponent`, runtime-context metrics. | WP-V2 |
| WP-V5 | A sample map and the user docs. | WP-V3, WP-V4 |
| WP-V6 | Desk verification (below). | all |

## Verification / acceptance

- WP-V1: `core.wire_format_tests` `Envelope_VideoKindAndCodecsHaveTheirReservedValues`; the docs checks.
- WP-V2: UE tests for the payload: round trip; each limit in item 3 rejected with its reason; a writer refuses what a
  reader rejects. MoQ tests with the fake: the `video/` track is announced on connect, an access unit round-trips.
- WP-V3 and WP-V4: tests with a fake encoder and decoder: the queue drops to the next keyframe and never drops mocap,
  audio or control for video; the receiver drops until a keyframe, reorders within its window, and waits for a
  keyframe after a gap; nothing runs on the game thread (a game-thread cost check).
- WP-V6 (desk, not verifiable in CI): glass to glass; H.264 through AMF and through the Media Foundation MFT on a
  second GPU vendor; AV1 (NVENC) and VP8/VP9 (LibVpx) end to end on MoQ, with their decoders; the real O3DS sender with video on, mocap p99 unchanged; a real network; late join.

## Open questions for the maintainer

| # | Question | Who | Assumed until answered |
|---|---|---|---|
| Q1 | May the plugin drive H.264 through NVENC, AMF or the Media Foundation MFT with no codec bytes shipped? (ADR 0017 W1.) **Answered 2026-12-01:** counsel cleared H.264 as long as no H.264 code ships with the plugin: OS and driver hardware encoders and Electra Media Foundation decode only, with `check-no-video-codecs.sh` as the guard. | Counsel, through the maintainer | Answered |
| Q2 | Default codec. **Decided 2026-12-01:** H.264 through the hardware backends (option D2), after first matching ADR 0017 (option D1) while Q1 was open. **Reversed 2026-12-02:** VP8 by default, H.264 opt-in ([Amendment 1](#amendment-1-2026-12-02-vp8-default-h264-opt-in)). | Maintainer | Answered |
| Q3 | Is it acceptable that hardware AV1 is NVIDIA RTX 40 and newer only, with software VP8/VP9 as the other selectable codecs? (ADR 0017 W3.) | Maintainer | Yes, documented |
| Q4 | Does the receiver need video aligned to LiveLink time? (ADR 0017 W6.) | Maintainer | No: show when decoded |
| Q5 | Are external fMP4 feeds (`moq-pub`, OBS) in scope? | Maintainer | No, not for 1.0 |
| Q6 | Report the Electra D3D12 decoder stall and 5.8's synchronous MFT copy to Epic? | Maintainer | Not reported |
| Q7 | Desk checks: glass to glass; a second GPU vendor, with H.264 through AMF and the Media Foundation MFT; AV1 and VP8/VP9 on MoQ (encode and Electra or LibVpx decode); the real O3DS sender with video on; a real network. | Maintainer at the desk | Not verified |
| Q8 | Has the relay publish token exposed during the spike been rotated? | Maintainer | Not confirmed |
| Q9 | If another component (VMCLiveLink, Open3DPuppet) will consume video, write the contract in `live-virtual-performance` first. | Maintainer | No other consumer in 1.0 |
| Q10 | Enable Electra and AVCodecs from the plugin's .uplugin (loaded in every project; AVCodecs is Experimental) or ship video as a second plugin in the package? | Maintainer | Enable from the .uplugin |

**needs-verification:**

- **V1.** `AV1DecoderElectra` decodes AV1 from MoQ without the D3D12 decoder's stall.
- **V2.** The Media Foundation H.264 encoder MFT takes BGRA (or an NV12 conversion) at 1080p30 within the encode budget.
- **V3.** UE 5.7's AVCodecs registers the same encoders as UE 5.8.4 (ADR 0017 V5).
- **V4.** CPU cost of LibVpx VP8 encode and decode at 1080p30.

## Amendments

### Amendment 1 (2026-12-02): VP8 default, H.264 opt-in

The maintainer decided on 2026-12-02 (decision card in the Fab readiness thread): "VP8 default, H.264 opt-in" for
1.0. This reverses Q2 and option D2 above, which stay as written for the record. Reason (counsel question W1):
encoding H.264 on NVIDIA and AMD goes through the engine's NVCodecs and AMFCodecs, vendor SDKs whose terms put codec
licensing on the developer, and not only through Media Foundation as counsel had been told.

- VP8 (LibVpx, software, on any machine) is the default codec of the capture component and of the encoder types;
  WebRTC's `webrtc.video_codec` = `auto` is VP8 too, through libwebrtc's own encoder (WP-VC7).
- H.264 stays fully available when the user chooses it, through the same backends (item 7); AV1 and VP9 are
  unchanged. VP8 remains the fallback when no encoder takes the chosen codec.
- Video stays off by default (item 1). No wire change.
- The *Consequences* line that the default codec is the one the spike proved, hardware-encoded on every GPU vendor,
  no longer holds: VP8 costs CPU on the sender (V4, unmeasured) and is unproven on MoQ (Q7).

## References

- The video spike report, 2026-12-01, maintainer's machine, spike branches `spike/moq-video` and
  `spike/moq-video-ue58` at `3e483ffe`, local only.
- ADR 0017 (PR #483, proposed): Decision items 4 and 7, *Consequences*.
- `Plugin/Source/Open3DTransportMoQ/ThirdParty/moq-ffi/include/moq_ffi.h:85-130`;
  `Plugin/Source/Open3DShared/Private/O3DAudioSerialization.cpp`; `src/o3ds/wire_format.h`.
- Design note (maintainer's working document, 2026-12-01): "Video over MoQ: design changes from the spike".
