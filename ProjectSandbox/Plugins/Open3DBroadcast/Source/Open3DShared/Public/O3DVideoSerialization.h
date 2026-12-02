// Copyright 2026 Lifelike & Believable. All Rights Reserved.

#pragma once

#include "CoreMinimal.h"
#include "Transport/O3DVideoTypes.h"

/*
 * The video payload, version 1 (ADR 0016 item 3; docs/wire-format.md section 2): a 60-byte
 * little-endian header, the stream label, the subject name, then one access unit. MoQ carries it
 * with no envelope, one object per access unit. Modelled on the audio payload version 2
 * (O3DAudioSerialization.h).
 */
namespace O3DVideo
{
	/**
	 * Why a wire buffer was rejected. Receivers count rejects by reason (FParseRejectCounts)
	 * instead of logging each payload from an untrusted peer, as for audio (SHR-8).
	 */
	enum class EVideoParseError : uint8
	{
		None = 0,
		/** Null buffer, a buffer shorter than the header, or L + S + N past its end. */
		Truncated,
		/** A version other than 1. */
		BadVersion,
		/** A reserved flag bit set, or "config included" without "keyframe". */
		BadFlags,
		/** A codec byte other than 4 to 7. */
		BadCodec,
		/** The reserved byte is not 0. */
		BadReserved,
		/** Width or height outside 1 to MaxDimension. */
		BadDimensions,
		/** The timestamp is NaN or infinite. */
		BadTimestamp,
		/** Stream label or subject longer than MaxNameBytes. */
		NameTooLong,
		/** An access unit of 0 bytes or more than MaxAccessUnitBytes. */
		BadAccessUnitSize,
	};

	/** Number of EVideoParseError values. */
	inline constexpr int32 VideoParseErrorCount = 10;

	/** Bytes before the stream label. */
	inline constexpr int32 PayloadHeaderBytes = 60;

	/** The payload version this build writes and reads. */
	inline constexpr uint8 PayloadVersion = 1;

	/** Flag bits of byte 1. */
	inline constexpr uint8 FlagKeyframe = 1 << 0;
	inline constexpr uint8 FlagConfigIncluded = 1 << 1;
	inline constexpr uint8 FlagTimecodePresent = 1 << 2;

	/** Largest width or height, in pixels. */
	inline constexpr int32 MaxDimension = 8192;

	/** Largest stream label or subject name, in UTF-8 bytes (as audio). */
	inline constexpr int32 MaxNameBytes = 256;

	/** Largest access unit: 8 MiB, which keeps a whole payload under moq-ffi's 16 MiB. */
	inline constexpr int32 MaxAccessUnitBytes = 8 * 1024 * 1024;

	/**
	 * Writes AccessUnit as a version 1 payload into OutPayload: its codec, flags, FrameSeq, size,
	 * capture time, timecode (only a valid one, as O3DS::IsValidSceneTime defines it; an invalid
	 * one is left out), SourceGuid, names and Data. Refuses what a reader would reject; OutError,
	 * when given, says why. Any thread.
	 */
	OPEN3DSHARED_API bool SerializeVideoPayload(const FO3DVideoAccessUnit& AccessUnit, TArray<uint8>& OutPayload, EVideoParseError* OutError = nullptr);

	/**
	 * Reads a version 1 payload. Every limit of ADR 0016 item 3 is checked before any field is
	 * used; OutError, when given, says why a buffer was rejected. An invalid timecode is read as
	 * absent and the access unit is still returned. Any thread.
	 */
	OPEN3DSHARED_API bool DeserializeVideoPayload(const uint8* Payload, int32 PayloadSize, FO3DVideoAccessUnit& OutAccessUnit, EVideoParseError* OutError = nullptr);

	/** Rejected payloads, counted by reason. Not thread-safe: one per receiving thread. */
	struct FParseRejectCounts
	{
		int64 Counts[VideoParseErrorCount] = {};

		void Record(EVideoParseError Error)
		{
			const int32 Index = static_cast<int32>(Error);
			if (Index > 0 && Index < VideoParseErrorCount)
			{
				++Counts[Index];
			}
		}

		int64 Get(EVideoParseError Error) const
		{
			const int32 Index = static_cast<int32>(Error);
			return (Index > 0 && Index < VideoParseErrorCount) ? Counts[Index] : 0;
		}

		int64 GetTotal() const
		{
			int64 Total = 0;
			for (int32 Index = 1; Index < VideoParseErrorCount; ++Index)
			{
				Total += Counts[Index];
			}
			return Total;
		}
	};
}
