// Copyright 2026 Lifelike & Believable. All Rights Reserved.

#pragma once

#include "CoreMinimal.h"

/** The backends Open3DVideo's decoder factory decodes AV1 with (ADR 0016 item 6). */
enum class EO3DAV1DecoderBackend : uint8
{
	None,
	/** NVIDIA's hardware decoder (AVCodecs NVDEC): UE 5.7 and later, NVIDIA GPUs with AV1 decode (RTX 30 and newer). */
	NVDEC,
	/** Electra's software decoder (AV1DecoderElectra, dav1d): UE 5.8 and later, any GPU. */
	Electra,
};

/** Which AV1 backends this process can use now. */
struct FO3DAV1DecoderAvailability
{
	bool bNvdec = false;
	bool bElectra = false;
};

namespace O3DVideo
{
	/** Asks each AV1 backend whether it can decode here. Any thread. */
	OPEN3DVIDEO_API FO3DAV1DecoderAvailability ProbeAV1Decoders();

	/** The backend the factory uses: NVDEC first (hardware), then Electra, else None. */
	OPEN3DVIDEO_API EO3DAV1DecoderBackend ChooseAV1Decoder(const FO3DAV1DecoderAvailability& Available);
}
