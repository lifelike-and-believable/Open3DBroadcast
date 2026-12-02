// Copyright 2026 Lifelike & Believable. All Rights Reserved.

#include "O3DVideoDecoderFactory.h"

#include "Electra/O3DVideoDecoderElectra.h"
#include "NVDEC/O3DVideoDecoderNVDEC.h"
#include "O3DVideoDecoderBackends.h"

TArray<EO3DVideoCodec> FO3DVideoDecoderFactory::GetSupportedCodecs() const
{
	TArray<EO3DVideoCodec> Codecs;
	if (FO3DVideoDecoderElectra::IsAvailable())
	{
		Codecs.Add(EO3DVideoCodec::H264);
	}
	if (O3DVideo::ChooseAV1Decoder(O3DVideo::ProbeAV1Decoders()) != EO3DAV1DecoderBackend::None)
	{
		Codecs.Add(EO3DVideoCodec::AV1);
	}
	return Codecs;
}

TUniquePtr<IO3DVideoDecoder> FO3DVideoDecoderFactory::Create(EO3DVideoCodec Codec, EO3DVideoDecodeOutput Output) const
{
	// Both AV1 backends give CPU pictures only (NVDEC's through a copy from its CUDA array).
	if (Codec == EO3DVideoCodec::AV1 && Output == EO3DVideoDecodeOutput::CpuI420)
	{
		switch (O3DVideo::ChooseAV1Decoder(O3DVideo::ProbeAV1Decoders()))
		{
		case EO3DAV1DecoderBackend::NVDEC:
			return MakeUnique<FO3DVideoDecoderNVDEC>();
		case EO3DAV1DecoderBackend::Electra:
			return MakeUnique<FO3DVideoDecoderElectra>(EO3DVideoCodec::AV1);
		default:
			return nullptr;
		}
	}

	// Electra's Media Foundation decoder hands out its picture in an IMFSample (CPU memory) or a
	// raw ID3D12Resource buffer, not an RHI texture, so GpuNv12 would need a texture upload this
	// factory does not do yet.
	if (Codec != EO3DVideoCodec::H264 || Output != EO3DVideoDecodeOutput::CpuI420 || !FO3DVideoDecoderElectra::IsAvailable())
	{
		return nullptr;
	}
	return MakeUnique<FO3DVideoDecoderElectra>();
}
