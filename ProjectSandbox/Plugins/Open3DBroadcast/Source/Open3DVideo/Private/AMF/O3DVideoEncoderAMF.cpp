// Copyright 2026 Lifelike & Believable. All Rights Reserved.

#include "AMF/O3DVideoEncoderAMF.h"

#include "AVCodecs/O3DAVCodecsEncoding.h"
#include "AVDevice.h"
#include "DynamicRHI.h"
#include "Misc/ScopeLock.h"
#include "O3DEngineCompat.h"
#include "O3DVideoLogs.h"
#include "RHI.h"

namespace
{
	void ApplyAMFConfig(FVideoEncoderConfig& Out, const FO3DVideoEncoderConfig& In)
	{
		O3DAVCodecs::ApplyCommonConfig(Out, In);
		// AMF's own IDR period off (0, VideoEncoderConfigAMF.cpp): whether its keyframes carry SPS
		// and PPS depends on its usage (HeaderInsertionSpacing, VideoEncoderVCE.h), while a forced
		// keyframe always does, so FKeyframeSchedule forces each one instead.
		Out.KeyframeInterval = 0;
	}

	uint32 AMFKeyframeIntervalFrames(const FO3DVideoEncoderConfig& Config)
	{
		return O3DVideo::KeyframeIntervalFrames(Config.KeyframeIntervalSec, Config.FrameRate);
	}
}

bool FO3DVideoEncoderAMF::IsCodecSupported(EO3DVideoCodec Codec)
{
	if (Codec != EO3DVideoCodec::H264 || !GDynamicRHI || !IsRHIDeviceAMD())
	{
		return false;
	}
	TSharedRef<FAVDevice>& Device = FAVDevice::GetHardwareDevice();
	// AVCodecsCoreRHI gives the device its D3D context at PostEngineInit (AVCodecsCoreRHIModule.cpp),
	// and AMF opens its own context on that one (VideoEncoderAMF.cpp, SetupContext); before then
	// AMF would accept the device and fail on the first frame.
	if (!Device->HasContext<FVideoContextRHI>())
	{
		return false;
	}
	return O3DAVCodecs::IsSupportedOnRHI<FVideoEncoderConfigH264>(Device);
}

bool FO3DVideoEncoderAMF::Initialize(const FO3DVideoEncoderConfig& Config)
{
	Encoder.Reset();
	ActiveConfig = Config;
	FrameIndex = 0;
	Keyframes = O3DVideo::FKeyframeSchedule(AMFKeyframeIntervalFrames(Config));
	if (!IsCodecSupported(Config.Codec))
	{
		return false;
	}

	// NVENC's H.264 session (FO3DVideoEncoderNVENC): High profile, CBR, parameter sets on keyframes.
	FVideoEncoderConfigH264 AVConfig(EAVPreset::Default);
	ApplyAMFConfig(AVConfig, Config);
	AVConfig.Profile = EH264Profile::High;
	AVConfig.RepeatSPSPPS = true;
	Encoder = FVideoEncoder::Create<FVideoResourceRHI>(FAVDevice::GetHardwareDevice(), AVConfig);
	return Encoder.IsValid();
}

bool FO3DVideoEncoderAMF::Encode(const FO3DVideoFrame& Frame, double CaptureTimeSec, TArray<FO3DVideoAccessUnit>& OutAccessUnits)
{
	if (!Encoder.IsValid() || Frame.Storage != EO3DVideoFrameStorage::GpuTexture || !Frame.Texture.IsValid()
		|| Frame.Width != ActiveConfig.Width || Frame.Height != ActiveConfig.Height)
	{
		return false;
	}

	bool bFrameRateChanged = false;
	{
		FScopeLock Lock(&RatesMutex);
		if (bRatesPending)
		{
			bRatesPending = false;
			ActiveConfig.BitrateBps = PendingBitrateBps;
			ActiveConfig.FrameRate = PendingFrameRate;
			// Applied by the next SendFrame (TVideoEncoderRHI::SendFrame calls ApplyConfig).
			FVideoEncoderConfigH264& Pending = Encoder->EditPendingConfig();
			const uint32 PreviousFramerate = Pending.TargetFramerate;
			ApplyAMFConfig(Pending, ActiveConfig);
			bFrameRateChanged = Pending.TargetFramerate != PreviousFramerate;
			Keyframes.SetIntervalFrames(AMFKeyframeIntervalFrames(ActiveConfig));
		}
	}

	// AMF rebuilds its encoder when the frame rate changes (VideoEncoderAMF.hpp, ApplyConfig), so
	// the new encoder's first picture is forced too, to carry SPS and PPS.
	const bool bRequested = bKeyframeRequested.exchange(false, std::memory_order_acq_rel);
	const bool bForceKeyframe = Keyframes.Next(bRequested || bFrameRateChanged);
	FAVResult Result = O3DAVCodecs::EncodeFrame(*Encoder, ActiveConfig.Codec, Frame, FrameIndex++, bForceKeyframe, CaptureTimeSec, OutAccessUnits);
	if (Result.IsNotSuccess())
	{
		O3D_CLOG(!bLoggedError, LogO3DVideo, Error, "AMF could not encode a frame: %ls", *Result.Message);
		bLoggedError = true;
		// Logged here once; AVCodecs would log every failing frame when the result is destroyed.
		Result.bHandled = true;
		return false;
	}
	return true;
}

void FO3DVideoEncoderAMF::SetRates(int64 BitrateBps, double FrameRate)
{
	FScopeLock Lock(&RatesMutex);
	bRatesPending = true;
	PendingBitrateBps = BitrateBps;
	PendingFrameRate = FrameRate > 0.0 ? FrameRate : ActiveConfig.FrameRate;
}

void FO3DVideoEncoderAMF::RequestKeyframe()
{
	bKeyframeRequested.store(true, std::memory_order_release);
}
