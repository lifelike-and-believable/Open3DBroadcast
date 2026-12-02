// Copyright 2026 Lifelike & Believable. All Rights Reserved.

#pragma once

#include "HAL/CriticalSection.h"
#include "O3DVideoAccessUnits.h"
#include "O3DVideoEncoder.h"
#include "Templates/SharedPointer.h"
#include "Video/Encoders/Configs/VideoEncoderConfigH264.h"
#include "Video/Resources/VideoResourceRHI.h"
#include "Video/VideoEncoder.h"

#include <atomic>

/**
 * IO3DVideoEncoder over the engine's AVCodecs with AMD's Advanced Media Framework (ADR 0016 item
 * 7): H.264 only, the one codec the engine's AMFCodecs registers (AMFCodecsModule.cpp). AMF is
 * part of the GPU driver; AVCodecs (AMFCodecs) reaches it, so no codec code ships with the plugin
 * (ADR 0016 item 6).
 *
 * The encoder is AVCodecs' RHI encoder, as FO3DVideoEncoderNVENC's: on an AMD GPU it wraps AMF's
 * D3D12 (or D3D11) encoder, which takes a PF_B8G8R8A8 texture (AMF_SURFACE_BGRA,
 * VideoEncoderAMF.hpp). AMFCodecs sets AMF's low-latency usage and no B-frames
 * (VideoEncoderConfigAMF.cpp). AMFCodecs inserts SPS and PPS only into keyframes it is asked
 * for (VideoEncoderAMF.hpp, SendFrame), so this class places every keyframe itself
 * (O3DVideo::FKeyframeSchedule) and a late joiner still needs no init segment (ADR 0016 item 3).
 *
 * Threading as IO3DVideoEncoder: Initialize and Encode on the encode worker.
 */
class FO3DVideoEncoderAMF final : public IO3DVideoEncoder
{
public:
	/**
	 * Whether AMF can encode Codec on this machine: H.264, an AMD GPU, a D3D12 or D3D11 RHI, and
	 * AMF's runtime in the driver. Any thread.
	 */
	static bool IsCodecSupported(EO3DVideoCodec Codec);

	virtual EO3DVideoEncoderBackend GetBackend() const override { return EO3DVideoEncoderBackend::AMF; }
	virtual bool Initialize(const FO3DVideoEncoderConfig& Config) override;
	virtual bool Encode(const FO3DVideoFrame& Frame, double CaptureTimeSec, TArray<FO3DVideoAccessUnit>& OutAccessUnits) override;
	virtual void SetRates(int64 BitrateBps, double FrameRate) override;
	virtual void RequestKeyframe() override;

private:
	TSharedPtr<TVideoEncoder<FVideoResourceRHI, FVideoEncoderConfigH264>> Encoder;
	/** The config Initialize got, with the rates SetRates applied since. Encode worker only. */
	FO3DVideoEncoderConfig ActiveConfig;
	O3DVideo::FKeyframeSchedule Keyframes;
	/** Counts frames; AVCodecs' frame timestamp. */
	uint32 FrameIndex = 0;
	bool bLoggedError = false;

	FCriticalSection RatesMutex;
	bool bRatesPending = false;
	int64 PendingBitrateBps = 0;
	double PendingFrameRate = 0.0;

	std::atomic<bool> bKeyframeRequested{ false };
};
