// Copyright 2026 Lifelike & Believable. All Rights Reserved.

#pragma once

#include "O3DVideoDecoder.h"

/**
 * Open3DVideo's IO3DVideoDecoderFactory (ADR 0016 item 8), registered on the default
 * FO3DRuntimeContext by the module, as FO3DVideoEncoderFactory is. Its backends are Electra's
 * Media Foundation H.264 decoder (FO3DVideoDecoderElectra) and libvpx for VP8 and VP9
 * (FO3DVideoDecoderLibVpx). Both hand out CPU pictures, so it creates decoders for
 * EO3DVideoDecodeOutput::CpuI420 only. AV1 (AV1DecoderElectra) is not offered yet. Any thread.
 */
class FO3DVideoDecoderFactory final : public IO3DVideoDecoderFactory
{
public:
	virtual TArray<EO3DVideoCodec> GetSupportedCodecs() const override;
	virtual TUniquePtr<IO3DVideoDecoder> Create(EO3DVideoCodec Codec, EO3DVideoDecodeOutput Output) const override;
};
