// Copyright 2026 Lifelike & Believable. All Rights Reserved.

#pragma once

#include "CoreMinimal.h"
#include "HAL/CriticalSection.h"
#include "O3DVideoEncoder.h"
#include "Video/Encoders/Configs/VideoEncoderConfigVP8.h"
#include "Video/Encoders/Configs/VideoEncoderConfigVP9.h"
#include "Video/Resources/VideoResourceCPU.h"
#include "Video/VideoEncoder.h"

#include <atomic>

/**
 * IO3DVideoEncoder over the engine's AVCodecs with libvpx (ADR 0016 item 7): VP8 and VP9 in
 * software, the fallback where no hardware encoder takes the chosen codec. The engine's
 * LibVpxCodecs plugin registers the encoders behind AVCodecsCore, so no codec code ships with the
 * plugin (ADR 0016 item 6).
 *
 * The encoder is AVCodecs' CPU encoder (FVideoEncoder::Create<FVideoResourceCPU>), which takes
 * tightly packed I420 (VideoEncoderLibVpxVP8.hpp, SendFrame), so it encodes CpuBgra frames only:
 * Encode converts them with O3DVideo::BgraToI420. Both codecs run libvpx's realtime one-pass CBR
 * with no lag (g_lag_in_frames 0), so each frame's packet is ready when SendFrame returns. VP8
 * places keyframes itself at the interval (kf_max_dist); the VP9 wrapper forces them on the
 * interval. VP8 and VP9 carry no separate configuration, so bConfigIncluded stays false.
 *
 * Threading as IO3DVideoEncoder: Initialize and Encode on the encode worker.
 */
class FO3DVideoEncoderLibVpx final : public IO3DVideoEncoder
{
public:
	/** Whether LibVpxCodecs has registered an encoder for Codec (VP8 or VP9). Any thread. */
	static bool IsCodecSupported(EO3DVideoCodec Codec);

	virtual EO3DVideoEncoderBackend GetBackend() const override { return EO3DVideoEncoderBackend::LibVpx; }
	virtual bool Initialize(const FO3DVideoEncoderConfig& Config) override;
	virtual bool Encode(const FO3DVideoFrame& Frame, double CaptureTimeSec, TArray<FO3DVideoAccessUnit>& OutAccessUnits) override;
	virtual void SetRates(int64 BitrateBps, double FrameRate) override;
	virtual void RequestKeyframe() override;

private:
	template <typename TAVConfig>
	bool EncodeWith(TVideoEncoder<FVideoResourceCPU, TAVConfig>& AVEncoder, const FO3DVideoFrame& Frame, double CaptureTimeSec, TArray<FO3DVideoAccessUnit>& OutAccessUnits);

	TSharedPtr<TVideoEncoder<FVideoResourceCPU, FVideoEncoderConfigVP8>> VP8Encoder;
	TSharedPtr<TVideoEncoder<FVideoResourceCPU, FVideoEncoderConfigVP9>> VP9Encoder;
	/** The config Initialize got, with the rates SetRates applied since. Encode worker only. */
	FO3DVideoEncoderConfig ActiveConfig;
	/** The frame in I420, reused from frame to frame; libvpx reads it only inside SendFrame. */
	TArray<uint8> I420;
	/** Counts frames; AVCodecs' frame timestamp. */
	uint32 FrameIndex = 0;
	bool bLoggedError = false;

	FCriticalSection RatesMutex;
	bool bRatesPending = false;
	int64 PendingBitrateBps = 0;
	double PendingFrameRate = 0.0;

	std::atomic<bool> bKeyframeRequested{ false };
};
