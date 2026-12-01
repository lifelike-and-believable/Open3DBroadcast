# Open3DVideo (Experimental)

Video beside mocap and audio (ADR 0016). This module holds the sender side today: capture a
texture, encode it on the GPU, and hand it to the sender's transport. Decode and display on the
receiver come in WP-V4.

## What is here

| Type | What it does | Threads |
|---|---|---|
| `UO3DSenderVideoCaptureComponent` | Copies a Media Texture or Texture Render Target 2D at **Target Frame Rate** into a pooled `PF_B8G8R8A8` texture and writes a GPU fence; at most 3 frames in flight, a newer one is dropped. Binds to the Open3DBroadcast sender on the same actor. | Game thread enqueues from the core ticker; the copy runs on the render thread. |
| `FO3DVideoEncodingSink` | The sink the capture feeds when the transport takes encoded access units (MoQ). Queues 2 frames (drop newest), polls the oldest frame's fence, encodes, and submits access units; on `DroppedBackpressure` it asks for a keyframe, on `NotRunning` it stops and the capture binds the next session. | `SubmitFrame` never blocks; its own encode worker. |
| `FO3DVideoEncoderNVENC` | `IO3DVideoEncoder` over the engine's AVCodecs (NVCodecs): H.264 High, and AV1 where the GPU reports it. SPS/PPS or the AV1 sequence header repeat on every keyframe. | Encode worker. |
| `FO3DVideoEncoderFactory` | `IO3DVideoEncoderFactory`, registered on the default `FO3DRuntimeContext` in `StartupModule`. Reports what NVENC answers; empty without an NVIDIA GPU or a D3D RHI. | Any thread. |
| `O3DVideoAccessUnits.h` | Pure helpers: config-included detection, access-unit flags, keyframe interval in frames. | Any thread. |

A transport that encodes video itself (the WebRTC add-on) hands out an `IO3DSenderVideoSink`
instead; the capture then sends it frames directly, read back to CPU memory when the sink asks
for `CpuBgra` (`GetFrameStorage`).

## Codecs and licensing

No codec code ships with the plugin. NVENC is part of the NVIDIA driver; the module reaches it
through the engine's AVCodecsCore and NVCodecs plugins, which the `.uplugin` enables on Win64.
`Build/Scripts/check-no-video-codecs.sh` keeps codec libraries out of the package.

## Not yet

- Other encoder backends: AMD AMF, the Windows Media Foundation H.264 MFT, libvpx (VP8/VP9).
- Decode and display (WP-V4).

Tests: `Open3DBroadcast.Video.*` in `Open3DBroadcastTests/Private/Video/`. They run without a
GPU; nothing here has been run against NVENC by the test suite.
