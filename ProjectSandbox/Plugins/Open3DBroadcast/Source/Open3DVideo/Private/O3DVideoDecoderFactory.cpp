// Copyright 2026 Lifelike & Believable. All Rights Reserved.

#include "O3DVideoDecoderFactory.h"

#include "Electra/O3DVideoDecoderElectra.h"
#include "LibVpx/O3DVideoDecoderLibVpx.h"

TArray<EO3DVideoCodec> FO3DVideoDecoderFactory::GetSupportedCodecs() const
{
	TArray<EO3DVideoCodec> Codecs;
	if (FO3DVideoDecoderElectra::IsAvailable())
	{
		Codecs.Add(EO3DVideoCodec::H264);
	}
	for (const EO3DVideoCodec Codec : { EO3DVideoCodec::VP8, EO3DVideoCodec::VP9 })
	{
		if (FO3DVideoDecoderLibVpx::IsCodecSupported(Codec))
		{
			Codecs.Add(Codec);
		}
	}
	return Codecs;
}

TUniquePtr<IO3DVideoDecoder> FO3DVideoDecoderFactory::Create(EO3DVideoCodec Codec, EO3DVideoDecodeOutput Output) const
{
	// Electra's Media Foundation decoder hands out its picture in an IMFSample (CPU memory) or a
	// raw ID3D12Resource buffer, and libvpx in CPU memory, not an RHI texture, so GpuNv12 would
	// need a texture upload this factory does not do yet.
	if (Output != EO3DVideoDecodeOutput::CpuI420)
	{
		return nullptr;
	}
	if (Codec == EO3DVideoCodec::H264 && FO3DVideoDecoderElectra::IsAvailable())
	{
		return MakeUnique<FO3DVideoDecoderElectra>();
	}
	if (FO3DVideoDecoderLibVpx::IsCodecSupported(Codec))
	{
		return MakeUnique<FO3DVideoDecoderLibVpx>(Codec);
	}
	return nullptr;
}
