// Copyright 2026 Lifelike & Believable. All Rights Reserved.

#include "O3DVideoEncoderFactory.h"

#include "LibVpx/O3DVideoEncoderLibVpx.h"
#include "NVENC/O3DVideoEncoderNVENC.h"

TArray<FO3DVideoEncoderCapability> FO3DVideoEncoderFactory::GetCapabilities() const
{
	TArray<FO3DVideoEncoderCapability> Capabilities;
	for (const EO3DVideoCodec Codec : { EO3DVideoCodec::H264, EO3DVideoCodec::AV1, EO3DVideoCodec::VP8, EO3DVideoCodec::VP9 })
	{
		TArray<EO3DVideoEncoderBackend> Backends;
		if (FO3DVideoEncoderNVENC::IsCodecSupported(Codec))
		{
			Backends.Add(EO3DVideoEncoderBackend::NVENC);
		}
		if (FO3DVideoEncoderLibVpx::IsCodecSupported(Codec))
		{
			Backends.Add(EO3DVideoEncoderBackend::LibVpx);
		}
		if (Backends.Num() > 0)
		{
			FO3DVideoEncoderCapability& Capability = Capabilities.AddDefaulted_GetRef();
			Capability.Codec = Codec;
			Capability.Backends = MoveTemp(Backends);
		}
	}
	return Capabilities;
}

TUniquePtr<IO3DVideoEncoder> FO3DVideoEncoderFactory::Create(const FO3DVideoEncoderConfig& Config) const
{
	// ADR 0016 item 3: a picture is 1 to 8192 pixels on each side.
	constexpr int32 MaxDimension = 8192;
	if (Config.Width < 1 || Config.Height < 1 || Config.Width > MaxDimension || Config.Height > MaxDimension)
	{
		return nullptr;
	}
	if (FO3DVideoEncoderNVENC::IsCodecSupported(Config.Codec))
	{
		return MakeUnique<FO3DVideoEncoderNVENC>();
	}
	if (FO3DVideoEncoderLibVpx::IsCodecSupported(Config.Codec))
	{
		return MakeUnique<FO3DVideoEncoderLibVpx>();
	}
	return nullptr;
}
