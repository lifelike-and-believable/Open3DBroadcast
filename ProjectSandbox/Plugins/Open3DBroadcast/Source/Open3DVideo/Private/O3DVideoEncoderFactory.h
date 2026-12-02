// Copyright 2026 Lifelike & Believable. All Rights Reserved.

#pragma once

#include "O3DVideoEncoder.h"

/**
 * Open3DVideo's IO3DVideoEncoderFactory (ADR 0016 item 8), registered on the default
 * FO3DRuntimeContext by the module. Its backends, in the order Create tries them: NVENC
 * (FO3DVideoEncoderNVENC: H.264 and AV1 on an NVIDIA GPU with a D3D RHI), then LibVpx
 * (FO3DVideoEncoderLibVpx: VP8 and VP9 in software, wherever the engine's LibVpxCodecs plugin is
 * loaded). A machine without an NVIDIA GPU, or a run without a D3D RHI (NullRHI, commandlets),
 * reports VP8 and VP9 only. Any thread.
 */
class FO3DVideoEncoderFactory final : public IO3DVideoEncoderFactory
{
public:
	virtual TArray<FO3DVideoEncoderCapability> GetCapabilities() const override;
	virtual TUniquePtr<IO3DVideoEncoder> Create(const FO3DVideoEncoderConfig& Config) const override;
};
