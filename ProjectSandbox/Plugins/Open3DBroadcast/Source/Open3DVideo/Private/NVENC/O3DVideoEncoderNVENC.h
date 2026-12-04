// Copyright 2026 Lifelike & Believable. All Rights Reserved.

#pragma once

#include "CoreMinimal.h"
#include "HAL/CriticalSection.h"
#include "O3DVideoEncoder.h"
#include "Video/Encoders/Configs/VideoEncoderConfigAV1.h"
#include "Video/Encoders/Configs/VideoEncoderConfigH264.h"
#include "Video/Resources/VideoResourceRHI.h"
#include "Video/VideoEncoder.h"

#include <atomic>

/**
 * IO3DVideoEncoder over the engine's AVCodecs with NVIDIA's NVENC (ADR 0016 item 7): H.264, and
 * AV1 where the GPU reports it. NVENC is part of the GPU driver; AVCodecs (NVCodecs) reaches it,
 * so no codec code ships with the plugin (ADR 0016 item 6).
 *
 * The encoder is AVCodecs' RHI encoder (FVideoEncoder::Create<FVideoResourceRHI>), which wraps the
 * D3D12 (or D3D11) NVENC encoder for the running RHI. It takes GPU frames only: a PF_B8G8R8A8
 * texture, the one input NVENC takes under D3D12 (VideoEncoderNVENCD3D12.cpp, SendFrame). H.264
 * repeats SPS and PPS and AV1 the sequence header on every keyframe, so a late joiner needs no
 * init segment (ADR 0016 item 3).
 *
 * Threading as IO3DVideoEncoder: Initialize and Encode on the encode worker.
 */
class FO3DVideoEncoderNVENC final : public IO3DVideoEncoder
{
public:
	/**
	 * Whether NVENC can encode Codec on this machine: an NVIDIA GPU, a D3D12 or D3D11 RHI, and
	 * NVENC's own check for the codec. Any thread. The first call per codec opens and closes a
	 * short NVENC session (NVENCModule.cpp, CheckCodecSupport), so the first answer may take a
	 * few milliseconds.
	 */
	static bool IsCodecSupported(EO3DVideoCodec Codec);

	virtual EO3DVideoEncoderBackend GetBackend() const override { return EO3DVideoEncoderBackend::NVENC; }
	virtual bool Initialize(const FO3DVideoEncoderConfig& Config) override;
	virtual bool Encode(const FO3DVideoFrame& Frame, double CaptureTimeSec, TArray<FO3DVideoAccessUnit>& OutAccessUnits) override;
	virtual void SetRates(int64 BitrateBps, double FrameRate) override;
	virtual void RequestKeyframe() override;

private:
	template <typename TAVConfig>
	bool EncodeWith(TVideoEncoder<FVideoResourceRHI, TAVConfig>& AVEncoder, const FO3DVideoFrame& Frame, double CaptureTimeSec, TArray<FO3DVideoAccessUnit>& OutAccessUnits);

	TSharedPtr<TVideoEncoder<FVideoResourceRHI, FVideoEncoderConfigH264>> H264Encoder;
	TSharedPtr<TVideoEncoder<FVideoResourceRHI, FVideoEncoderConfigAV1>> AV1Encoder;
	/** The config Initialize got, with the rates SetRates applied since. Encode worker only. */
	FO3DVideoEncoderConfig ActiveConfig;
	/** Counts frames; AVCodecs' frame timestamp. */
	uint32 FrameIndex = 0;
	bool bLoggedError = false;

	FCriticalSection RatesMutex;
	bool bRatesPending = false;
	int64 PendingBitrateBps = 0;
	double PendingFrameRate = 0.0;

	std::atomic<bool> bKeyframeRequested{ false };
};
