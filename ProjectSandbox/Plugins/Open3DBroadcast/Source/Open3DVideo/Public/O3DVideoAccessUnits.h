// Copyright 2026 Lifelike & Believable. All Rights Reserved.

#pragma once

#include "CoreMinimal.h"
#include "Transport/O3DVideoTypes.h"

/*
 * From an encoder's packet to the access unit the video payload carries (ADR 0016 item 3). Pure
 * functions, so the mapping is tested without a GPU.
 */
namespace O3DVideo
{
	/**
	 * Whether Data carries the codec configuration: an H.264 SPS and PPS (NAL unit types 7 and 8,
	 * Annex B start codes) or an AV1 sequence header OBU (type 1, low-overhead format with size
	 * fields). Always false for VP8 and VP9, which have no separate configuration.
	 */
	OPEN3DVIDEO_API bool HasCodecConfig(EO3DVideoCodec Codec, TConstArrayView<uint8> Data);

	/**
	 * The access unit for one encoded packet: Codec, Width, Height, CaptureTimeSec and a copy of
	 * Data; bKeyframe as the encoder reported it; bConfigIncluded on a keyframe whose data carries
	 * the configuration (HasCodecConfig), since a reader rejects it on anything else. The caller
	 * adds the stream label, subject and timecode.
	 */
	OPEN3DVIDEO_API FO3DVideoAccessUnit MakeAccessUnit(EO3DVideoCodec Codec, bool bKeyframe, TConstArrayView<uint8> Data, int32 Width, int32 Height, double CaptureTimeSec);

	/**
	 * Frames between keyframes for a keyframe every IntervalSec at FrameRate: 0 when IntervalSec
	 * is 0 or less (keyframes only when asked for), otherwise the nearest whole number, at least 1.
	 */
	OPEN3DVIDEO_API uint32 KeyframeIntervalFrames(double IntervalSec, double FrameRate);

	/** "H.264", "AV1", "VP8" or "VP9", for logs. */
	OPEN3DVIDEO_API const TCHAR* CodecName(EO3DVideoCodec Codec);
}
