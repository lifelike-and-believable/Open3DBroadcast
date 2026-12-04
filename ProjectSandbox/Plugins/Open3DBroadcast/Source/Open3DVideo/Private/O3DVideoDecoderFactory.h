// Copyright 2026 Lifelike & Believable. All Rights Reserved.

#pragma once

#include "O3DVideoDecoder.h"

/**
 * Open3DVideo's IO3DVideoDecoderFactory (ADR 0016 item 8), registered on the default
 * FO3DRuntimeContext by the module, as FO3DVideoEncoderFactory is. H.264 goes to Electra's Media
 * Foundation decoder (FO3DVideoDecoderElectra); VP8 and VP9 to libvpx (FO3DVideoDecoderLibVpx);
 * AV1 to NVDEC (FO3DVideoDecoderNVDEC) where the GPU has it, else on UE 5.8 to Electra's dav1d
 * decoder (O3DVideo::ChooseAV1Decoder). Every backend hands out CPU pictures, so it creates
 * decoders for EO3DVideoDecodeOutput::CpuI420 only. Any thread.
 */
class FO3DVideoDecoderFactory final : public IO3DVideoDecoderFactory
{
public:
	virtual TArray<EO3DVideoCodec> GetSupportedCodecs() const override;
	virtual TUniquePtr<IO3DVideoDecoder> Create(EO3DVideoCodec Codec, EO3DVideoDecodeOutput Output) const override;
};
