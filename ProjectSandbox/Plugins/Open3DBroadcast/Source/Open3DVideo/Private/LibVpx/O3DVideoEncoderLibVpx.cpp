// Copyright 2026 Lifelike & Believable. All Rights Reserved.

#include "LibVpx/O3DVideoEncoderLibVpx.h"

#include "AVDevice.h"
#include "AVInstance.h"
#include "HAL/PlatformMisc.h"
#include "Misc/ScopeLock.h"
#include "O3DEngineCompat.h"
#include "O3DVideoAccessUnits.h"
#include "O3DVideoLogs.h"
#include "O3DVideoPixels.h"
#include "Video/VideoPacket.h"

namespace
{
	// Named for this file, as IsEncoderSupportedOnCpu: a unity build puts the other encoders' and
	// the LibVpx decoder's anonymous namespaces in the same translation unit.
	int32 ClampLibVpxBitrate(int64 BitrateBps)
	{
		// AVCodecs keeps bitrates as int32; 1 kbit/s is the least that makes sense.
		return static_cast<int32>(FMath::Clamp<int64>(BitrateBps, 1000, MAX_int32));
	}

	/** The rate settings both codecs share, in AVCodecs' terms (VideoEncoder.h, FVideoEncoderConfig). */
	void ApplyRates(FVideoEncoderConfig& Out, const FO3DVideoEncoderConfig& In)
	{
		Out.TargetFramerate = static_cast<uint32>(FMath::Max(1.0, FMath::RoundToDouble(In.FrameRate)));
		Out.TargetBitrate = ClampLibVpxBitrate(In.BitrateBps);
		// The VP9 wrapper opens its session at MinBitrate (VideoEncoderLibVpxVP9.hpp,
		// InitAndSetControlSettings) and takes later changes from Bitrates[0][0] (ApplyConfig).
		Out.MinBitrate = Out.TargetBitrate;
		Out.Bitrates[0][0] = Out.TargetBitrate;
	}

	void ApplyConfig(FVideoEncoderConfig& Out, const FO3DVideoEncoderConfig& In)
	{
		Out.Width = static_cast<uint32>(In.Width);
		Out.Height = static_cast<uint32>(In.Height);
		ApplyRates(Out, In);
		// Both wrappers always run libvpx in CBR (rc_end_usage VPX_CBR), whatever is asked.
		Out.RateControlMode = ERateControlMode::CBR;
		// 0 disables the SVC allocator's cap, which multiplies MaxBitrate by 1000 as if it were
		// kbit/s and so overflows for a bit/s value (VideoBitrateAllocatorSVC.cpp, Allocate).
		// VP8 does not read MaxBitrate.
		Out.MaxBitrate = 0;
		// QP 2 to 56, the range libwebrtc's realtime VP8 and VP9 use; the Default preset's 15 to
		// 47 would hold the rate above target on hard content. TransformConfig maps quality q to
		// QP 63 * (1 - q / 100) (VideoEncoderConfigLibVpx.cpp).
		Out.MinQuality = 11;
		Out.MaxQuality = 96;
		// libvpx's own key frames at this many frames (VP8 kf_max_dist), or forced by the VP9
		// wrapper on the interval; 0 means only when asked.
		Out.KeyframeInterval = O3DVideo::KeyframeIntervalFrames(In.KeyframeIntervalSec, In.FrameRate);
		// A spatial layer with a target bitrate counts as explicitly configured, and the VP9
		// wrapper then derives a scale factor from its default 1920x1080 size, which fails for
		// other sizes (VideoEncoderLibVpxVP9.hpp, ExplicitlyConfiguredSpatialLayers).
		Out.SpatialLayers[0].TargetBitrate = 0;
		Out.NumberOfSpatialLayers = 1;
		Out.NumberOfTemporalLayers = 1;
		// FVideoEncoderConfig leaves it uninitialized.
		Out.NumberOfSimulcastStreams = 1;
	}

	template <typename TAVConfig>
	bool IsEncoderSupportedOnCpu()
	{
		return FVideoEncoder::IsSupported<FVideoResourceCPU, TAVConfig>(FAVDevice::GetSoftwareDevice(), MakeShared<FAVInstance>());
	}
}

bool FO3DVideoEncoderLibVpx::IsCodecSupported(EO3DVideoCodec Codec)
{
	switch (Codec)
	{
	case EO3DVideoCodec::VP8:
		return IsEncoderSupportedOnCpu<FVideoEncoderConfigVP8>();
	case EO3DVideoCodec::VP9:
		return IsEncoderSupportedOnCpu<FVideoEncoderConfigVP9>();
	default:
		return false;
	}
}

bool FO3DVideoEncoderLibVpx::Initialize(const FO3DVideoEncoderConfig& Config)
{
	VP8Encoder.Reset();
	VP9Encoder.Reset();
	ActiveConfig = Config;
	FrameIndex = 0;
	if (!IsCodecSupported(Config.Codec))
	{
		return false;
	}

	const int32 Cores = FPlatformMisc::NumberOfCores();
	switch (Config.Codec)
	{
	case EO3DVideoCodec::VP8:
	{
		FVideoEncoderConfigVP8 AVConfig(EAVPreset::Default);
		ApplyConfig(AVConfig, Config);
		AVConfig.NumberOfCores = Cores;
		VP8Encoder = FVideoEncoder::Create<FVideoResourceCPU>(FAVDevice::GetSoftwareDevice(), AVConfig);
		return VP8Encoder.IsValid();
	}
	case EO3DVideoCodec::VP9:
	{
		FVideoEncoderConfigVP9 AVConfig(EAVPreset::Default);
		ApplyConfig(AVConfig, Config);
		AVConfig.NumberOfCores = Cores;
		VP9Encoder = FVideoEncoder::Create<FVideoResourceCPU>(FAVDevice::GetSoftwareDevice(), AVConfig);
		return VP9Encoder.IsValid();
	}
	default:
		return false;
	}
}

bool FO3DVideoEncoderLibVpx::Encode(const FO3DVideoFrame& Frame, double CaptureTimeSec, TArray<FO3DVideoAccessUnit>& OutAccessUnits)
{
	if (Frame.Storage != EO3DVideoFrameStorage::CpuBgra || Frame.Width != ActiveConfig.Width || Frame.Height != ActiveConfig.Height)
	{
		return false;
	}
	if (VP8Encoder.IsValid())
	{
		return EncodeWith(*VP8Encoder, Frame, CaptureTimeSec, OutAccessUnits);
	}
	if (VP9Encoder.IsValid())
	{
		return EncodeWith(*VP9Encoder, Frame, CaptureTimeSec, OutAccessUnits);
	}
	return false;
}

template <typename TAVConfig>
bool FO3DVideoEncoderLibVpx::EncodeWith(TVideoEncoder<FVideoResourceCPU, TAVConfig>& AVEncoder, const FO3DVideoFrame& Frame, double CaptureTimeSec, TArray<FO3DVideoAccessUnit>& OutAccessUnits)
{
	if (!O3DVideo::BgraToI420(Frame, I420))
	{
		return false;
	}

	{
		FScopeLock Lock(&RatesMutex);
		if (bRatesPending)
		{
			bRatesPending = false;
			ActiveConfig.BitrateBps = PendingBitrateBps;
			ActiveConfig.FrameRate = PendingFrameRate;
			// Applied by the next SendFrame (TVideoEncoder::TWrapper::SendFrame calls ApplyConfig).
			ApplyRates(AVEncoder.EditPendingConfig(), ActiveConfig);
		}
	}

	const bool bForceKeyframe = bKeyframeRequested.exchange(false, std::memory_order_acq_rel);
	// libvpx reads the planes only inside SendFrame (g_lag_in_frames 0), so the resource borrows
	// the reused buffer rather than owning a copy.
	const TSharedPtr<FVideoResourceCPU> Resource = MakeShared<FVideoResourceCPU>(
		FAVDevice::GetSoftwareDevice(),
		TSharedPtr<uint8>(I420.GetData(), [](uint8*) {}),
		FAVLayout(static_cast<uint32>(Frame.Width), 0, static_cast<uint32>(I420.Num())),
		FVideoDescriptor(EVideoFormat::YUV420, static_cast<uint32>(Frame.Width), static_cast<uint32>(Frame.Height)));

	FAVResult Result = AVEncoder.SendFrame(Resource, FrameIndex++, bForceKeyframe);
	if (Result.IsNotSuccess())
	{
		O3D_CLOG(!bLoggedError, LogO3DVideo, Error, "LibVpx could not encode a %ls frame: %ls", O3DVideo::CodecName(ActiveConfig.Codec), *Result.Message);
		bLoggedError = true;
		// Logged here once; AVCodecs would log every failing frame when the result is destroyed.
		Result.bHandled = true;
		return false;
	}

	// libvpx encodes inside SendFrame and the wrapper queues the packet there (VP8:
	// GetEncodedPartitions; VP9: the output callback), so what is ready now belongs to this
	// frame. A frame libvpx dropped to hold the rate yields none.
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

void FO3DVideoEncoderLibVpx::SetRates(int64 BitrateBps, double FrameRate)
{
	FScopeLock Lock(&RatesMutex);
	bRatesPending = true;
	PendingBitrateBps = BitrateBps;
	PendingFrameRate = FrameRate > 0.0 ? FrameRate : ActiveConfig.FrameRate;
}

void FO3DVideoEncoderLibVpx::RequestKeyframe()
{
	bKeyframeRequested.store(true, std::memory_order_release);
}
