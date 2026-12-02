// Copyright 2026 Lifelike & Believable. All Rights Reserved.

#include "AVCodecs/O3DAVCodecsEncoding.h"

#include "Math/UnrealMathUtility.h"

namespace
{
	int32 ClampBitrate(int64 BitrateBps)
	{
		// AVCodecs keeps bitrates as int32; 1 kbit/s is the least that makes sense.
		return static_cast<int32>(FMath::Clamp<int64>(BitrateBps, 1000, MAX_int32));
	}
}

void O3DAVCodecs::ApplyCommonConfig(FVideoEncoderConfig& Out, const FO3DVideoEncoderConfig& In)
{
	Out.Width = static_cast<uint32>(In.Width);
	Out.Height = static_cast<uint32>(In.Height);
	Out.TargetFramerate = static_cast<uint32>(FMath::Max(1.0, FMath::RoundToDouble(In.FrameRate)));
	Out.RateControlMode = In.RateControl == EO3DVideoRateControl::CBR ? ERateControlMode::CBR : ERateControlMode::VBR;
	Out.TargetBitrate = ClampBitrate(In.BitrateBps);
	// Under CBR the maximum is the target: NVENC ignores it (VideoEncoderConfigNVENC.cpp) and AMF
	// takes it as the peak (VideoEncoderConfigAMF.cpp). VBR may peak at twice the target.
	Out.MaxBitrate = In.RateControl == EO3DVideoRateControl::CBR ? Out.TargetBitrate : ClampBitrate(In.BitrateBps * 2);
	// NVENC's idrPeriod, in frames (VideoEncoderConfigNVENC.cpp); 0 keeps the driver's default.
	Out.KeyframeInterval = O3DVideo::KeyframeIntervalFrames(In.KeyframeIntervalSec, In.FrameRate);
}
