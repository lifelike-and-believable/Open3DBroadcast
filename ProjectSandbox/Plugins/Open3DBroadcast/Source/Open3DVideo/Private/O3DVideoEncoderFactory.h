// Copyright 2026 Lifelike & Believable. All Rights Reserved.

#pragma once

#include "O3DVideoEncoder.h"

/**
 * Open3DVideo's IO3DVideoEncoderFactory (ADR 0016 item 8), registered on the default
 * FO3DRuntimeContext by the module. Its one backend so far is NVENC (FO3DVideoEncoderNVENC); a
 * machine without an NVIDIA GPU, or a run without a D3D RHI (NullRHI, commandlets), reports no
 * codec and Create gives nullptr. Any thread.
 */
class FO3DVideoEncoderFactory final : public IO3DVideoEncoderFactory
{
public:
	virtual TArray<FO3DVideoEncoderCapability> GetCapabilities() const override;
	virtual TUniquePtr<IO3DVideoEncoder> Create(const FO3DVideoEncoderConfig& Config) const override;
};
