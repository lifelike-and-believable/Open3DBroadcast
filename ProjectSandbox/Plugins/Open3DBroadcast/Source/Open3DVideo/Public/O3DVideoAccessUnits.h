// Copyright 2026 Lifelike & Believable. All Rights Reserved.

#pragma once

#include "CoreMinimal.h"
#include "O3DVideoEncoder.h"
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

	/**
	 * The frames an encoder forces as keyframes when it repeats the codec configuration only on
	 * keyframes it is asked for (AMF, ADR 0016 item 3): the first frame, each frame a keyframe was
	 * requested for, and every IntervalFrames frames after the last keyframe (never when 0).
	 */
	class FKeyframeSchedule
	{
	public:
		explicit FKeyframeSchedule(uint32 InIntervalFrames = 0) : IntervalFrames(InIntervalFrames) {}

		void SetIntervalFrames(uint32 InIntervalFrames) { IntervalFrames = InIntervalFrames; }

		/** Whether the next frame is a keyframe, bRequested when one was asked for it; counts the frame. */
		OPEN3DVIDEO_API bool Next(bool bRequested);

	private:
		uint32 IntervalFrames = 0;
		uint32 FramesSinceKeyframe = 0;
		bool bStarted = false;
	};

	/**
	 * The first SPS and the first PPS (NAL unit types 7 and 8) of an Annex B access unit, each
	 * without its start code and without the zero bytes before the next start code. False, and
	 * both outputs empty, unless both are there.
	 */
	OPEN3DVIDEO_API bool ExtractH264ParameterSets(TConstArrayView<uint8> Data, TArray<uint8>& OutSps, TArray<uint8>& OutPps);

	/**
	 * The RFC 6381 codec string of an H.264 stream, "avc1." and three bytes of the SPS in hex:
	 * profile_idc, the constraint flags and level_idc (ISO/IEC 14496-15 annex E, e.g.
	 * "avc1.640028"). Electra's Media Foundation decoder needs the profile in it (ADR 0016, "What
	 * the spike showed"). Sps is one SPS NAL unit with its header byte, as ExtractH264ParameterSets
	 * gives it; empty when it is not one.
	 */
	OPEN3DVIDEO_API FString H264CodecString(TConstArrayView<uint8> Sps);

	/**
	 * The RFC 6381 codec string of an AV1 stream, "av01.P.LLT.DD" (AV1 Codec ISOBMFF Binding
	 * 5, e.g. "av01.0.08M.08"): seq_profile, seq_level_idx[0], seq_tier[0] and the bit depth of
	 * the first sequence header OBU in Data, a temporal unit in the low-overhead format. Electra
	 * picks its AV1 decoder by it (UE 5.8). Empty when Data has no well-formed sequence header.
	 */
	OPEN3DVIDEO_API FString AV1CodecString(TConstArrayView<uint8> Data);

	/** "H.264", "AV1", "VP8" or "VP9", for logs. */
	OPEN3DVIDEO_API const TCHAR* CodecName(EO3DVideoCodec Codec);

	/** "NVENC", "AMF", "MediaFoundation" or "LibVpx", for logs. */
	OPEN3DVIDEO_API const TCHAR* EncoderBackendName(EO3DVideoEncoderBackend Backend);
}
