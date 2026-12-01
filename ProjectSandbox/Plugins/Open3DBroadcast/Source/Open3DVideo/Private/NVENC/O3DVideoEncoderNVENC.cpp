// Copyright 2026 Lifelike & Believable. All Rights Reserved.

#include "NVENC/O3DVideoEncoderNVENC.h"

#include "AVDevice.h"
#include "AVInstance.h"
#include "DynamicRHI.h"
#include "Misc/ScopeLock.h"
#include "O3DEngineCompat.h"
#include "O3DVideoAccessUnits.h"
#include "O3DVideoLogs.h"
#include "RHI.h"
#include "Video/Resources/D3D/VideoResourceD3D.h"
#include "Video/VideoPacket.h"

namespace
{
	int32 ClampBitrate(int64 BitrateBps)
	{
		// AVCodecs keeps bitrates as int32; 1 kbit/s is the least that makes sense.
		return static_cast<int32>(FMath::Clamp<int64>(BitrateBps, 1000, MAX_int32));
	}

	/** The settings both codecs share, in AVCodecs' terms (VideoEncoder.h, FVideoEncoderConfig). */
	void ApplyCommonConfig(FVideoEncoderConfig& Out, const FO3DVideoEncoderConfig& In)
	{
		Out.Width = static_cast<uint32>(In.Width);
		Out.Height = static_cast<uint32>(In.Height);
		Out.TargetFramerate = static_cast<uint32>(FMath::Max(1.0, FMath::RoundToDouble(In.FrameRate)));
		Out.RateControlMode = In.RateControl == EO3DVideoRateControl::CBR ? ERateControlMode::CBR : ERateControlMode::VBR;
		Out.TargetBitrate = ClampBitrate(In.BitrateBps);
		// NVENC ignores the maximum under CBR (VideoEncoderConfigNVENC.cpp); VBR may peak at twice the target.
		Out.MaxBitrate = In.RateControl == EO3DVideoRateControl::CBR ? Out.TargetBitrate : ClampBitrate(In.BitrateBps * 2);
		// NVENC's idrPeriod, in frames (VideoEncoderConfigNVENC.cpp); 0 keeps the driver's default.
		Out.KeyframeInterval = O3DVideo::KeyframeIntervalFrames(In.KeyframeIntervalSec, In.FrameRate);
	}

	template <typename TAVConfig>
	bool IsSupportedOnRHI(TSharedRef<FAVDevice> const& Device)
	{
		const TSharedRef<FAVInstance> Instance = MakeShared<FAVInstance>();
		switch (RHIGetInterfaceType())
		{
#if AVCODECS_USE_D3D
		case ERHIInterfaceType::D3D12:
			return FVideoEncoder::IsSupported<FVideoResourceD3D12, TAVConfig>(Device, Instance);
		case ERHIInterfaceType::D3D11:
			return FVideoEncoder::IsSupported<FVideoResourceD3D11, TAVConfig>(Device, Instance);
#endif
		default:
			return false;
		}
	}
}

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
		return IsSupportedOnRHI<FVideoEncoderConfigH264>(Device);
	case EO3DVideoCodec::AV1:
		return IsSupportedOnRHI<FVideoEncoderConfigAV1>(Device);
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
		ApplyCommonConfig(AVConfig, Config);
		AVConfig.Profile = EH264Profile::High;
		AVConfig.RepeatSPSPPS = true;
		H264Encoder = FVideoEncoder::Create<FVideoResourceRHI>(FAVDevice::GetHardwareDevice(), AVConfig);
		return H264Encoder.IsValid();
	}
	case EO3DVideoCodec::AV1:
	{
		FVideoEncoderConfigAV1 AVConfig(EAVPreset::Default);
		ApplyCommonConfig(AVConfig, Config);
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
			ApplyCommonConfig(AVEncoder.EditPendingConfig(), ActiveConfig);
		}
	}

	const bool bForceKeyframe = bKeyframeRequested.exchange(false, std::memory_order_acq_rel);
	// No AVCodecs fence: the capture's GPU fence has already signalled (FO3DVideoEncodingSink),
	// as SimpleVideoEncoder.cpp passes a texture without one.
	const TSharedPtr<FVideoResourceRHI> Resource = MakeShared<FVideoResourceRHI>(
		FAVDevice::GetHardwareDevice(),
		FVideoResourceRHI::FRawData{ Frame.Texture, nullptr, 0 });

	FAVResult Result = AVEncoder.SendFrame(Resource, FrameIndex++, bForceKeyframe);
	if (Result.IsNotSuccess())
	{
		O3D_CLOG(!bLoggedError, LogO3DVideo, Error, "NVENC could not encode a frame: %ls", *Result.Message);
		bLoggedError = true;
		// Logged here once; AVCodecs would log every failing frame when the result is destroyed.
		Result.bHandled = true;
		return false;
	}

	// NVENC encodes inside SendFrame and queues the packet there (VideoEncoderNVENC.cpp,
	// FEncoderNVENC::SendFrame), so what is ready now belongs to this frame.
	FVideoPacket Packet;
	while (AVEncoder.ReceivePacket(Packet).IsSuccess())
	{
		if (Packet.IsEmpty() || Packet.DataSize > static_cast<uint64>(MAX_int32))
		{
			continue;
		}
		OutAccessUnits.Add(O3DVideo::MakeAccessUnit(ActiveConfig.Codec, Packet.bIsKeyframe != 0,
			TConstArrayView<uint8>(Packet.DataPtr.Get(), static_cast<int32>(Packet.DataSize)),
			Frame.Width, Frame.Height, CaptureTimeSec));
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
