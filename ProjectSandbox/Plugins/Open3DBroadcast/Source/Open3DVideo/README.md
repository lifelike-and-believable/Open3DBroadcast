# Open3DVideo (Experimental)

Video beside mocap and audio (ADR 0016). The sender side captures a texture, encodes it on the
GPU (or, for VP8 and VP9, with libvpx on the CPU) and hands it to the sender's transport (WP-V3,
WP-VC2). The receiver side puts the access units a transport received back in order, decodes
them (H.264 with Electra; VP8 and VP9 with libvpx; AV1 with NVDEC or, on UE 5.8 and later, Electra's AV1
decoder) and shows the newest frame in a texture (WP-V4, WP-VC5).

## What is here

| Type | What it does | Threads |
|---|---|---|
| `UO3DSenderVideoCaptureComponent` | Copies a Media Texture or Texture Render Target 2D at **Target Frame Rate** into a pooled `PF_B8G8R8A8` texture and writes a GPU fence; at most 3 frames in flight, a newer one is dropped. Binds to the Open3DBroadcast sender on the same actor. | Game thread enqueues from the core ticker; the copy runs on the render thread. |
| `FO3DVideoEncodingSink` | The sink the capture feeds when the transport takes encoded access units (MoQ). Picks its codec when created: the capture's, or VP8 when the factory has no encoder for it; asks for CPU frames when that codec's first backend is LibVpx, GPU frames otherwise. Queues 2 frames (drop newest), polls the oldest frame's fence, encodes, and submits access units; on `DroppedBackpressure` it asks for a keyframe, on `NotRunning` it stops and the capture binds the next session. | `SubmitFrame` never blocks; its own encode worker. |
| `FO3DVideoEncoderNVENC` | `IO3DVideoEncoder` over the engine's AVCodecs (NVCodecs): H.264 High, and AV1 where the GPU reports it. SPS/PPS or the AV1 sequence header repeat on every keyframe. | Encode worker. |
| `FO3DVideoEncoderAMF` | `IO3DVideoEncoder` over the engine's AVCodecs (AMFCodecs) on an AMD GPU: H.264 High only, low-latency usage, no B-frames. AMF's own IDR period is off; the encoder forces every keyframe itself (`O3DVideo::FKeyframeSchedule`), so SPS/PPS repeat on each one. Shares the config mapping and the encode call with NVENC (`Private/AVCodecs/O3DAVCodecsEncoding.h`). | Encode worker. |
| `FO3DVideoEncoderMediaFoundation` | `IO3DVideoEncoder` over a hardware H.264 encoder MFT of Windows Media Foundation (Intel Quick Sync, and any GPU whose driver registers one); never Microsoft's software MFT, never another vendor's than the rendering adapter's (`O3DVideoMediaFoundation.h`). Opens the capture's Shared BGRA texture on its own D3D11 device on the RHI's adapter, converts to NV12 (BT.709 limited range) with the video processor and feeds the asynchronous MFT through an `IMFDXGIDeviceManager`; no CPU readback. Low latency, CBR, GOP from the keyframe interval, no B-frames, Main profile; SPS/PPS put in front of any keyframe that lacks them. | Encode worker; COM (MTA) per call. |
| `FO3DVideoEncoderLibVpx` | `IO3DVideoEncoder` over the engine's AVCodecs (LibVpxCodecs): VP8 and VP9 in software from CPU frames, converted to packed I420 (`O3DVideo::BgraToI420`); realtime CBR with no lag, keyframes at the interval and on request. | Encode worker. |
| `FO3DVideoEncoderFactory` | `IO3DVideoEncoderFactory`, registered on the default `FO3DRuntimeContext` in `StartupModule`. An ordered table of backends (`DefaultBackends`, rows of `FO3DVideoEncoderBackendEntry`): `Create` takes the first row that encodes the codec, or only `FO3DVideoEncoderConfig::PreferredBackend` when it is set (no fallback; one warning per backend and codec). The rows: NVENC (H.264, AV1; none without an NVIDIA GPU or a D3D RHI), then AMF (H.264; none without an AMD GPU or a D3D RHI), then MediaFoundation (H.264; none without a hardware H.264 MFT or a D3D RHI), then LibVpx (VP8, VP9). The first call asks NVENC, which opens a short session per codec. A new backend is one line in `DefaultBackends` and an enumerator in `EO3DVideoCaptureEncoderBackend`. | Any thread. |
| `O3DVideoMediaFoundation.h` | Pure helpers of the Media Foundation backend: which enumerated MFTs it may use, the codec API values of a config, keyframe and SPS/PPS handling of an output sample. | Any thread. |
| `O3DVideoAccessUnits.h` | Pure helpers: config-included detection, access-unit flags, keyframe interval in frames, the keyframe schedule an encoder forces; on the receive side the H.264 SPS and PPS, the `avc1.` codec string, and the `av01.` codec string read from an AV1 sequence header. | Any thread. |

### Receive side

```
receiver source (bEnableVideo) --access units--> FO3DVideoBus --> FO3DVideoDecodingSink
                               --decoded frames (WebRTC)-------------------------+
FO3DVideoDecodingSink --I420--> FO3DRemoteVideoMailbox --BGRA--> UO3DRemoteVideoComponent
```

| Type | What it does | Threads |
|---|---|---|
| `FO3DVideoBus` (Open3DShared) | One per runtime context. A receiver source with **Enable Video** publishes the access units its transport parses (MoQ) and the frames a transport decodes itself (WebRTC); listeners are held weakly. | Any thread; listeners are called on the publishing thread. |
| `FO3DVideoReceiveGate` | Per stream: nothing before the first keyframe; frame seq put back in order in a window of 16 access units or 50 ms; a hole given up on drops everything to the next keyframe; a far jump with a keyframe is a restarted sender. | The decode worker. |
| `FO3DVideoDecodingSink` | `IO3DReceiverEncodedVideoSink`. Queues at most 64 access units, then on its own worker: one stream at a time (filters, released after 1 s quiet), the gate, a decoder from the factory at each keyframe of a new codec or size, and the frames to its output sink. A decode error waits for the next keyframe. | `SubmitAccessUnit` never blocks; its own decode worker. |
| `FO3DVideoDecoderElectra` | `IO3DVideoDecoder` over Electra's decoder factory: H.264 through the Media Foundation decoder with `force_cpu_output` (on UE 5.7, which lacks that option, the module sets `Electra.Win.H264UseOldOutputPath=1` at startup, which also affects Electra Media Player), the picture read from its `IMFSample` and copied from NV12 to cropped I420 (`O3DVideoPixels.h`). | Decode worker. |
| `FO3DVideoDecoderElectra` for AV1 (UE 5.8 and later) | The same class built for AV1: Electra's AV1DecoderElectra plugin (dav1d, software, Beta), found by the `av01.` codec string of the keyframe's sequence header. Its picture is NV12 in a CPU buffer, or under a D3D12 RHI in an upload-heap buffer, which is copied out in one piece and converted to I420; on UE 5.9 it is separate Y, U and V planes. | Decode worker. |
| `FO3DVideoDecoderNVDEC` | `IO3DVideoDecoder` for AV1 over AVCodecs' NVDEC (NVCodecs): NVIDIA's hardware decoder, on every supported engine (on UE 5.9 built and tested without a GPU only). NVDEC copies each picture into a CUDA array this class supplies; it is copied to CPU memory and to cropped I420. Opened at a keyframe that carries a sequence header. | Decode worker. |
| `FO3DVideoDecoderLibVpx` | `IO3DVideoDecoder` over the engine's AVCodecs (LibVpxCodecs): VP8 and VP9 to I420 at the display size, inside `Decode`. Opened at the first keyframe, closed after an error until the next one. | Decode worker. |
| `FO3DVideoDecoderFactory` | `IO3DVideoDecoderFactory`, registered on the default context in `StartupModule`. `CpuI420` output only. H.264 where ElectraCodecFactory is loaded on Windows; VP8 and VP9 through LibVpx; AV1 by `O3DVideo::ChooseAV1Decoder` (`O3DVideoDecoderBackends.h`): NVDEC where AVCodecs' device has a CUDA context and NVDEC reports AV1, else Electra's AV1 decoder on UE 5.8 and later, else none. `GpuNv12` returns null, because the backends hand out CPU pictures, an `IMFSample` or raw D3D12 or CUDA memory, not an RHI texture. | Any thread. |
| `FO3DRemoteVideoMailbox` | Between the decoder and the display. Latest frame wins: keeps the newest I420 frame, converts it to BGRA on a background task (BT.709 limited range), keeps the newest picture. | Any thread. |
| `UO3DRemoteVideoComponent` | "O3D Remote Video (Experimental)". Joins its context's video bus with its own decoding sink and mailbox, and uploads the newest picture to a transient `PF_B8G8R8A8` sRGB `UTexture2D` with `UpdateTextureRegions`. **Get Video Texture**, **On Video Texture Changed**, **Get Video Stats**. | Game thread swaps pointers and enqueues the upload; the copy runs on the render thread. |

A transport that encodes video itself (the WebRTC add-on) hands out an `IO3DSenderVideoSink`
instead; the capture then sends it frames directly, read back to CPU memory when the sink asks
for `CpuBgra` (`GetFrameStorage`).

## Codecs and licensing

VP8 is the default codec and H.264 is opt-in (ADR 0016, Amendment 1, 2026-12-02): the capture
component's **Codec** and `FO3DVideoEncoderConfig::Codec` default to VP8, which the encoding sink
encodes with LibVpx from read-back CPU frames.
No codec code ships with the plugin. NVENC is part of the NVIDIA driver and AMF of the AMD
driver; the module reaches them through the engine's AVCodecsCore, NVCodecs and AMFCodecs
plugins, which the `.uplugin` enables on Win64.
The Media Foundation backend drives the hardware encoder MFT that Windows and the GPU driver
register; the module links `mfplat.lib` and `mfuuid.lib` and delay-loads `mfplat.dll`, so it
loads on Windows N editions without the Media Feature Pack (the backend then reports nothing).
VP8 and VP9 go through the engine's LibVpxCodecs plugin (libvpx, part of the engine), also
enabled on Win64; the module depends on it.
Decoding goes through the engine's Electra plugins (ElectraCodecs and ElectraUtil, enabled on
Win64; the module depends on ElectraBase, ElectraCodecFactory and ElectraDecoders), whose H.264
decoder is the Windows Media Foundation one. AV1 is decoded by NVIDIA's NVDEC, in the GPU
driver, through NVCodecs' NVDEC module (the module depends on NVCodecs and CUDA), or on UE 5.8
and later by the AV1DecoderElectra plugin (dav1d, in the engine). The `.uplugin` names AV1DecoderElectra
as an optional plugin: UE 5.7 has none and skips the entry (UBT and the plugin manager ignore a
missing optional plugin), 5.8 and later enable it.
`Build/Scripts/check-no-video-codecs.sh` keeps codec libraries out of the package.

## Not yet

- The Media Foundation backend has not been run on Intel hardware; a CPU-readback input path
  for a GPU whose video processor or MFT refuses the shared texture.
- The CPU cost of LibVpx at 1080p30 is not measured (ADR 0016 V4); VP8 as the fallback rather
  than VP9 waits on that measurement.
- AV1 on a UE 5.7 receiver without an NVIDIA GPU (RTX 30 or newer): 5.7 has no Electra AV1
  decoder, so such a receiver cannot decode AV1.
- A `GpuNv12` decode output (an RHI texture from Electra's D3D12 output) with
  display through a shader instead of the CPU conversion.
- Display components share nothing: two on the same stream decode it twice.
- Per-stream video metrics in `FO3DPerformanceMetrics`; the sinks keep their own counters.

Tests: `Open3DBroadcast.Video.*` in `Open3DBroadcastTests/Private/Video/`. They run without a
GPU; nothing here has been run against NVENC, AMF or Electra by the test suite, except
`.MediaFoundation.Encode.SyntheticIdr`, which encodes through a hardware MFT where the machine
has one and reports itself skipped otherwise. The `Open3DBroadcast.Video.LibVpx.*` tests encode
and decode real VP8 and VP9 with libvpx.
