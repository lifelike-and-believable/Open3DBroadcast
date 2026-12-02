// Copyright 2026 Lifelike & Believable. All Rights Reserved.

#pragma once

#include "O3DVideoEncoder.h"
#include "Templates/Function.h"
#include "Templates/UniquePtr.h"

/**
 * One row of Open3DVideo's encoder backend table (ADR 0016 item 7). The factory tries the rows in
 * order when the config leaves the backend to it (Auto), and only the matching row when the config
 * names one.
 */
struct FO3DVideoEncoderBackendEntry
{
	EO3DVideoEncoderBackend Backend = EO3DVideoEncoderBackend::NVENC;
	/** Whether this machine can encode the codec with this backend. Any thread. */
	TFunction<bool(EO3DVideoCodec)> IsCodecSupported;
	/** A new encoder of this backend, not yet initialized. Any thread. */
	TFunction<TUniquePtr<IO3DVideoEncoder>()> Create;
};
