// Copyright 2026 Lifelike & Believable. All Rights Reserved.

#pragma once

#include "CoreMinimal.h"
#include "Transport/O3DVideoTypes.h"

/*
 * The backend-neutral video encoder (ADR 0016 item 7, ADR 0017 item 7). One interface for MoQ,
 * which drives it with fixed settings (CBR, a keyframe every second, a keyframe after a queue
 * drop), and for WebRTC's host encoder path, where libwebrtc drives it through SetRates and
 * RequestKeyframe. The backends (NVENC, AMF, the Media Foundation MFT, LibVpx) come in WP-V3.
 *
 * H.264 is encoded only by the OS and driver hardware encoders (NVENC, AMF, the Media
 * Foundation MFT): no H.264 code ships with the plugin (ADR 0016 item 6, counsel's condition).
 */

/** Which encoder implementation runs (ADR 0016 item 7). */
enum class EO3DVideoEncoderBackend : uint8
{
	/** NVIDIA, through AVCodecs: H.264, and AV1 where the GPU reports it. */
	NVENC,
	/** AMD, through AVCodecs: H.264. */
	AMF,
	/** The Windows Media Foundation H.264 encoder MFT (Intel Quick Sync and other vendors' hardware MFTs). */
	MediaFoundation,
	/** libvpx in the engine's LibVpxCodecs, software: VP8 and VP9. */
	LibVpx,
};

/** How the encoder spends its bitrate. */
enum class EO3DVideoRateControl : uint8
{
	/** Constant bitrate: what MoQ uses (ADR 0016 item 7). */
	CBR,
	VBR,
};

/** What an encoder is created for. */
struct FO3DVideoEncoderConfig
{
	EO3DVideoCodec Codec = EO3DVideoCodec::H264;
	/** Display size in pixels, 1 to 8192 (the video payload's limit). */
	int32 Width = 0;
	int32 Height = 0;
	/** Frames per second the caller expects to submit. */
	double FrameRate = 30.0;
	EO3DVideoRateControl RateControl = EO3DVideoRateControl::CBR;
	/** Target bitrate in bits per second. */
	int64 BitrateBps = 0;
	/**
	 * Seconds between keyframes; 0 means only when RequestKeyframe asks. MoQ uses 1: nothing asks
	 * for a keyframe on MoQ, so this bounds a late join and the recovery from a loss (ADR 0005 Q6).
	 */
	double KeyframeIntervalSec = 1.0;
};

/**
 * One encoder instance for one stream.
 *
 * Threading: Initialize and Encode run on one worker, the stream's encode thread, never the game
 * or render thread; they may take milliseconds. SetRates and RequestKeyframe may be called from
 * any thread (the send queue's producer, libwebrtc's threads), never block, and take effect at
 * the next Encode.
 */
class FO3DVideoEncoder
{
public:
	virtual ~FO3DVideoEncoder() = default;

	/** The backend this instance uses. Any thread. */
	virtual EO3DVideoEncoderBackend GetBackend() const = 0;

	/** Creates the backend's session for Config. False when the backend cannot encode it (codec, size, GPU). */
	virtual bool Initialize(const FO3DVideoEncoderConfig& Config) = 0;

	/**
	 * Encodes one frame captured at CaptureTimeSec (sender clock) and appends what the encoder
	 * produced to OutAccessUnits: zero, one or more access units, each with Codec, bKeyframe,
	 * bConfigIncluded (on every H.264 and AV1 keyframe), Width, Height, CaptureTimeSec and Data
	 * set. A GpuTexture frame is read only after its fence has signalled. False on an encoder error.
	 */
	virtual bool Encode(const FO3DVideoFrame& Frame, double CaptureTimeSec, TArray<FO3DVideoAccessUnit>& OutAccessUnits) = 0;

	/** New target bitrate (bits per second) and frame rate. */
	virtual void SetRates(int64 BitrateBps, double FrameRate) = 0;

	/** The next encoded frame is a keyframe. */
	virtual void RequestKeyframe() = 0;
};
