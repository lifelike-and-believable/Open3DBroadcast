// Copyright 2026 Lifelike & Believable. All Rights Reserved.

#include "NVENC/O3DVideoEncoderNVENC.h"

#include "AVCodecs/O3DAVCodecsEncoding.h"
#include "AVDevice.h"
#include "DynamicRHI.h"
#include "Misc/ScopeLock.h"
#include "O3DEngineCompat.h"
#include "O3DVideoLogs.h"
#include "RHI.h"

bool FO3DVideoEncoderNVENC::IsCodecSupported(EO3DVideoCodec Codec)
{
	if (!GDynamicRHI || !IsRHIDeviceNVIDIA())
	{
		return false;
	}
	TSharedRef<FAVDevice>& Device = FAVDevice::GetHardwareDevice();
	// AVCodecsCoreRHI gives the device its RHI contexts at PostEngineInit
	// (AVCodecsCoreRHIModule.cpp), and NVENC keeps its first answer per codec in a function-local
	// static (NVENCModule.cpp), so a question asked before then would be answered "no" for the
	// whole session.
	if (!Device->HasContext<FVideoContextRHI>())
	{
		return false;
	}
	switch (Codec)
	{
	case EO3DVideoCodec::H264:
		return O3DAVCodecs::IsSupportedOnRHI<FVideoEncoderConfigH264>(Device);
	case EO3DVideoCodec::AV1:
		return O3DAVCodecs::IsSupportedOnRHI<FVideoEncoderConfigAV1>(Device);
	default:
		return false;
	}
}

bool FO3DVideoEncoderNVENC::Initialize(const FO3DVideoEncoderConfig& Config)
{
	H264Encoder.Reset();
	AV1Encoder.Reset();
	ActiveConfig = Config;
	FrameIndex = 0;
	if (!IsCodecSupported(Config.Codec))
	{
		return false;
	}

	// The spike's working session: H.264 High, CBR, IDR period, repeatSPSPPS, preset Default (ADR 0016).
	switch (Config.Codec)
	{
	case EO3DVideoCodec::H264:
	{
		FVideoEncoderConfigH264 AVConfig(EAVPreset::Default);
		O3DAVCodecs::ApplyCommonConfig(AVConfig, Config);
		AVConfig.Profile = EH264Profile::High;
		AVConfig.RepeatSPSPPS = true;
		H264Encoder = FVideoEncoder::Create<FVideoResourceRHI>(FAVDevice::GetHardwareDevice(), AVConfig);
		return H264Encoder.IsValid();
	}
	case EO3DVideoCodec::AV1:
	{
		FVideoEncoderConfigAV1 AVConfig(EAVPreset::Default);
		O3DAVCodecs::ApplyCommonConfig(AVConfig, Config);
		AVConfig.Profile = EAV1Profile::Main;
		AVConfig.RepeatSeqHdr = true;
		AV1Encoder = FVideoEncoder::Create<FVideoResourceRHI>(FAVDevice::GetHardwareDevice(), AVConfig);
		return AV1Encoder.IsValid();
	}
	default:
		return false;
	}
}

bool FO3DVideoEncoderNVENC::Encode(const FO3DVideoFrame& Frame, double CaptureTimeSec, TArray<FO3DVideoAccessUnit>& OutAccessUnits)
{
	if (Frame.Storage != EO3DVideoFrameStorage::GpuTexture || !Frame.Texture.IsValid()
		|| Frame.Width != ActiveConfig.Width || Frame.Height != ActiveConfig.Height)
	{
		return false;
	}
	if (H264Encoder.IsValid())
	{
		return EncodeWith(*H264Encoder, Frame, CaptureTimeSec, OutAccessUnits);
	}
	if (AV1Encoder.IsValid())
	{
		return EncodeWith(*AV1Encoder, Frame, CaptureTimeSec, OutAccessUnits);
	}
	return false;
}

template <typename TAVConfig>
bool FO3DVideoEncoderNVENC::EncodeWith(TVideoEncoder<FVideoResourceRHI, TAVConfig>& AVEncoder, const FO3DVideoFrame& Frame, double CaptureTimeSec, TArray<FO3DVideoAccessUnit>& OutAccessUnits)
{
	{
		FScopeLock Lock(&RatesMutex);
		if (bRatesPending)
		{
			bRatesPending = false;
			ActiveConfig.BitrateBps = PendingBitrateBps;
			ActiveConfig.FrameRate = PendingFrameRate;
			// Applied by the next SendFrame (TVideoEncoderRHI::SendFrame calls ApplyConfig).
			O3DAVCodecs::ApplyCommonConfig(AVEncoder.EditPendingConfig(), ActiveConfig);
		}
	}

	const bool bForceKeyframe = bKeyframeRequested.exchange(false, std::memory_order_acq_rel);
	FAVResult Result = O3DAVCodecs::EncodeFrame(AVEncoder, ActiveConfig.Codec, Frame, FrameIndex++, bForceKeyframe, CaptureTimeSec, OutAccessUnits);
	if (Result.IsNotSuccess())
	{
		O3D_CLOG(!bLoggedError, LogO3DVideo, Error, "NVENC could not encode a frame: %ls", *Result.Message);
		bLoggedError = true;
		// Logged here once; AVCodecs would log every failing frame when the result is destroyed.
		Result.bHandled = true;
		return false;
	}
	return true;
}

void FO3DVideoEncoderNVENC::SetRates(int64 BitrateBps, double FrameRate)
{
	FScopeLock Lock(&RatesMutex);
	bRatesPending = true;
	PendingBitrateBps = BitrateBps;
	PendingFrameRate = FrameRate > 0.0 ? FrameRate : ActiveConfig.FrameRate;
}

void FO3DVideoEncoderNVENC::RequestKeyframe()
{
	bKeyframeRequested.store(true, std::memory_order_release);
}
