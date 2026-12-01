// Copyright 2026 Lifelike & Believable. All Rights Reserved.

#include "O3DVideoSerialization.h"

#include "Containers/StringConv.h"
#include "HAL/UnrealMemory.h"
#include "Math/UnrealMathUtility.h"

THIRD_PARTY_INCLUDES_START
#include "o3ds/wire_format.h"
THIRD_PARTY_INCLUDES_END

// A named namespace rather than an anonymous one: in a unity build this file shares a translation
// unit with O3DAudioSerialization.cpp, whose anonymous-namespace helpers have the obvious names.
namespace O3DVideoSerializationPrivate
{
	// Fields are copied as they are, so the host must be little-endian, as the payload is.
	static_assert(PLATFORM_LITTLE_ENDIAN, "The video payload is little-endian and is copied as it is");
	static_assert(sizeof(float) == 4 && sizeof(double) == 8, "Unexpected floating-point sizes");

	// Byte offsets, docs/wire-format.md section 2.
	constexpr int32 VideoVersionOffset = 0;
	constexpr int32 VideoFlagsOffset = 1;
	constexpr int32 VideoCodecOffset = 2;
	constexpr int32 VideoReservedOffset = 3;
	constexpr int32 VideoSeqOffset = 4;
	constexpr int32 VideoTimestampOffset = 8;
	constexpr int32 VideoWidthOffset = 16;
	constexpr int32 VideoHeightOffset = 18;
	constexpr int32 VideoTimecodeFrameOffset = 20;
	constexpr int32 VideoTimecodeSubframeOffset = 24;
	constexpr int32 VideoTimecodeRateNumOffset = 28;
	constexpr int32 VideoTimecodeRateDenOffset = 32;
	constexpr int32 VideoGuidOffset = 36;
	constexpr int32 VideoLabelSizeOffset = 52;
	constexpr int32 VideoSubjectSizeOffset = 54;
	constexpr int32 VideoDataSizeOffset = 56;
	static_assert(VideoDataSizeOffset + 4 == O3DVideo::PayloadHeaderBytes, "Header layout");

	constexpr uint8 KnownVideoFlags = O3DVideo::FlagKeyframe | O3DVideo::FlagConfigIncluded | O3DVideo::FlagTimecodePresent;

	template <typename T>
	void WriteVideoField(uint8* Buffer, int32 Offset, T Value)
	{
		FMemory::Memcpy(Buffer + Offset, &Value, sizeof(T));
	}

	template <typename T>
	T ReadVideoField(const uint8* Buffer, int32 Offset)
	{
		T Value;
		FMemory::Memcpy(&Value, Buffer + Offset, sizeof(T));
		return Value;
	}

	bool FailVideoParse(O3DVideo::EVideoParseError* OutError, O3DVideo::EVideoParseError Error)
	{
		if (OutError)
		{
			*OutError = Error;
		}
		return false;
	}

	bool IsVideoCodecByte(uint8 Codec)
	{
		return Codec >= static_cast<uint8>(EO3DVideoCodec::H264) && Codec <= static_cast<uint8>(EO3DVideoCodec::VP9);
	}

	bool IsValidVideoDimension(int32 Value)
	{
		return Value >= 1 && Value <= O3DVideo::MaxDimension;
	}

	O3DS::SceneTime ToVideoSceneTime(const FQualifiedFrameTime& Time)
	{
		O3DS::SceneTime Out;
		Out.frame = Time.Time.GetFrame().Value;
		Out.subframe = Time.Time.GetSubFrame();
		Out.rate_numerator = Time.Rate.Numerator;
		Out.rate_denominator = Time.Rate.Denominator;
		return Out;
	}

	FString ReadVideoUtf8(const uint8* Data, int32 NumBytes)
	{
		if (NumBytes <= 0)
		{
			return FString();
		}
		FUTF8ToTCHAR Converted(reinterpret_cast<const ANSICHAR*>(Data), NumBytes);
		return FString::ConstructFromPtrSize(Converted.Get(), Converted.Length());
	}
}

namespace O3DVideo
{
	bool SerializeVideoPayload(const FO3DVideoAccessUnit& AccessUnit, TArray<uint8>& OutPayload, EVideoParseError* OutError)
	{
		using namespace O3DVideoSerializationPrivate;
		if (OutError)
		{
			*OutError = EVideoParseError::None;
		}

		if (AccessUnit.bConfigIncluded && !AccessUnit.bKeyframe)
		{
			return FailVideoParse(OutError, EVideoParseError::BadFlags);
		}
		if (!IsVideoCodecByte(static_cast<uint8>(AccessUnit.Codec)))
		{
			return FailVideoParse(OutError, EVideoParseError::BadCodec);
		}
		if (!IsValidVideoDimension(AccessUnit.Width) || !IsValidVideoDimension(AccessUnit.Height))
		{
			return FailVideoParse(OutError, EVideoParseError::BadDimensions);
		}
		if (!FMath::IsFinite(AccessUnit.CaptureTimeSec))
		{
			return FailVideoParse(OutError, EVideoParseError::BadTimestamp);
		}
		if (AccessUnit.Data.Num() < 1 || AccessUnit.Data.Num() > MaxAccessUnitBytes)
		{
			return FailVideoParse(OutError, EVideoParseError::BadAccessUnitSize);
		}

		const FTCHARToUTF8 Label(*AccessUnit.StreamLabel);
		const FTCHARToUTF8 Subject(*AccessUnit.SubjectName);
		if (Label.Length() > MaxNameBytes || Subject.Length() > MaxNameBytes)
		{
			return FailVideoParse(OutError, EVideoParseError::NameTooLong);
		}

		O3DS::SceneTime Timecode;
		bool bTimecode = false;
		if (AccessUnit.Timecode.IsSet())
		{
			Timecode = ToVideoSceneTime(AccessUnit.Timecode.GetValue());
			bTimecode = O3DS::IsValidSceneTime(Timecode);
		}

		const uint8 Flags = static_cast<uint8>((AccessUnit.bKeyframe ? FlagKeyframe : 0)
			| (AccessUnit.bConfigIncluded ? FlagConfigIncluded : 0)
			| (bTimecode ? FlagTimecodePresent : 0));

		// At most 60 + 2 * 256 + 8 MiB, far below MAX_int32.
		const int32 Total = PayloadHeaderBytes + Label.Length() + Subject.Length() + AccessUnit.Data.Num();
		OutPayload.SetNumZeroed(Total);
		uint8* Buffer = OutPayload.GetData();
		Buffer[VideoVersionOffset] = PayloadVersion;
		Buffer[VideoFlagsOffset] = Flags;
		Buffer[VideoCodecOffset] = static_cast<uint8>(AccessUnit.Codec);
		Buffer[VideoReservedOffset] = 0;
		WriteVideoField<uint32>(Buffer, VideoSeqOffset, AccessUnit.FrameSeq);
		WriteVideoField<double>(Buffer, VideoTimestampOffset, AccessUnit.CaptureTimeSec);
		WriteVideoField<uint16>(Buffer, VideoWidthOffset, static_cast<uint16>(AccessUnit.Width));
		WriteVideoField<uint16>(Buffer, VideoHeightOffset, static_cast<uint16>(AccessUnit.Height));
		if (bTimecode)
		{
			WriteVideoField<int32>(Buffer, VideoTimecodeFrameOffset, Timecode.frame);
			WriteVideoField<float>(Buffer, VideoTimecodeSubframeOffset, Timecode.subframe);
			WriteVideoField<int32>(Buffer, VideoTimecodeRateNumOffset, Timecode.rate_numerator);
			WriteVideoField<int32>(Buffer, VideoTimecodeRateDenOffset, Timecode.rate_denominator);
		}
		WriteVideoField<uint32>(Buffer, VideoGuidOffset + 0, AccessUnit.SourceGuid.A);
		WriteVideoField<uint32>(Buffer, VideoGuidOffset + 4, AccessUnit.SourceGuid.B);
		WriteVideoField<uint32>(Buffer, VideoGuidOffset + 8, AccessUnit.SourceGuid.C);
		WriteVideoField<uint32>(Buffer, VideoGuidOffset + 12, AccessUnit.SourceGuid.D);
		WriteVideoField<uint16>(Buffer, VideoLabelSizeOffset, static_cast<uint16>(Label.Length()));
		WriteVideoField<uint16>(Buffer, VideoSubjectSizeOffset, static_cast<uint16>(Subject.Length()));
		WriteVideoField<uint32>(Buffer, VideoDataSizeOffset, static_cast<uint32>(AccessUnit.Data.Num()));

		int32 Offset = PayloadHeaderBytes;
		if (Label.Length() > 0)
		{
			FMemory::Memcpy(Buffer + Offset, Label.Get(), Label.Length());
			Offset += Label.Length();
		}
		if (Subject.Length() > 0)
		{
			FMemory::Memcpy(Buffer + Offset, Subject.Get(), Subject.Length());
			Offset += Subject.Length();
		}
		FMemory::Memcpy(Buffer + Offset, AccessUnit.Data.GetData(), AccessUnit.Data.Num());
		check(Offset + AccessUnit.Data.Num() == Total);
		return true;
	}

	bool DeserializeVideoPayload(const uint8* Payload, int32 PayloadSize, FO3DVideoAccessUnit& OutAccessUnit, EVideoParseError* OutError)
	{
		using namespace O3DVideoSerializationPrivate;
		if (OutError)
		{
			*OutError = EVideoParseError::None;
		}
		if (!Payload || PayloadSize < PayloadHeaderBytes)
		{
			return FailVideoParse(OutError, EVideoParseError::Truncated);
		}

		const uint16 LabelSize = ReadVideoField<uint16>(Payload, VideoLabelSizeOffset);
		const uint16 SubjectSize = ReadVideoField<uint16>(Payload, VideoSubjectSizeOffset);
		const uint32 DataSize = ReadVideoField<uint32>(Payload, VideoDataSizeOffset);
		if (static_cast<int64>(PayloadHeaderBytes) + LabelSize + SubjectSize + DataSize > PayloadSize)
		{
			return FailVideoParse(OutError, EVideoParseError::Truncated);
		}
		if (Payload[VideoVersionOffset] != PayloadVersion)
		{
			return FailVideoParse(OutError, EVideoParseError::BadVersion);
		}
		const uint8 Flags = Payload[VideoFlagsOffset];
		if ((Flags & ~KnownVideoFlags) != 0 || ((Flags & FlagConfigIncluded) != 0 && (Flags & FlagKeyframe) == 0))
		{
			return FailVideoParse(OutError, EVideoParseError::BadFlags);
		}
		if (!IsVideoCodecByte(Payload[VideoCodecOffset]))
		{
			return FailVideoParse(OutError, EVideoParseError::BadCodec);
		}
		if (Payload[VideoReservedOffset] != 0)
		{
			return FailVideoParse(OutError, EVideoParseError::BadReserved);
		}
		const int32 Width = ReadVideoField<uint16>(Payload, VideoWidthOffset);
		const int32 Height = ReadVideoField<uint16>(Payload, VideoHeightOffset);
		if (!IsValidVideoDimension(Width) || !IsValidVideoDimension(Height))
		{
			return FailVideoParse(OutError, EVideoParseError::BadDimensions);
		}
		const double TimestampSec = ReadVideoField<double>(Payload, VideoTimestampOffset);
		if (!FMath::IsFinite(TimestampSec))
		{
			return FailVideoParse(OutError, EVideoParseError::BadTimestamp);
		}
		if (LabelSize > MaxNameBytes || SubjectSize > MaxNameBytes)
		{
			return FailVideoParse(OutError, EVideoParseError::NameTooLong);
		}
		if (DataSize < 1 || DataSize > static_cast<uint32>(MaxAccessUnitBytes))
		{
			return FailVideoParse(OutError, EVideoParseError::BadAccessUnitSize);
		}

		FO3DVideoAccessUnit AccessUnit;
		AccessUnit.Codec = static_cast<EO3DVideoCodec>(Payload[VideoCodecOffset]);
		AccessUnit.bKeyframe = (Flags & FlagKeyframe) != 0;
		AccessUnit.bConfigIncluded = (Flags & FlagConfigIncluded) != 0;
		AccessUnit.FrameSeq = ReadVideoField<uint32>(Payload, VideoSeqOffset);
		AccessUnit.Width = Width;
		AccessUnit.Height = Height;
		AccessUnit.CaptureTimeSec = TimestampSec;
		if ((Flags & FlagTimecodePresent) != 0)
		{
			O3DS::SceneTime Timecode;
			Timecode.frame = ReadVideoField<int32>(Payload, VideoTimecodeFrameOffset);
			Timecode.subframe = ReadVideoField<float>(Payload, VideoTimecodeSubframeOffset);
			Timecode.rate_numerator = ReadVideoField<int32>(Payload, VideoTimecodeRateNumOffset);
			Timecode.rate_denominator = ReadVideoField<int32>(Payload, VideoTimecodeRateDenOffset);
			// An invalid timecode is absent; the access unit is still used (ADR 0016 item 3).
			if (O3DS::IsValidSceneTime(Timecode))
			{
				AccessUnit.Timecode = FQualifiedFrameTime(FFrameTime(FFrameNumber(Timecode.frame), Timecode.subframe),
					FFrameRate(static_cast<uint32>(Timecode.rate_numerator), static_cast<uint32>(Timecode.rate_denominator)));
			}
		}
		AccessUnit.SourceGuid = FGuid(ReadVideoField<uint32>(Payload, VideoGuidOffset + 0), ReadVideoField<uint32>(Payload, VideoGuidOffset + 4),
			ReadVideoField<uint32>(Payload, VideoGuidOffset + 8), ReadVideoField<uint32>(Payload, VideoGuidOffset + 12));

		int32 Offset = PayloadHeaderBytes;
		AccessUnit.StreamLabel = ReadVideoUtf8(Payload + Offset, LabelSize);
		Offset += LabelSize;
		AccessUnit.SubjectName = ReadVideoUtf8(Payload + Offset, SubjectSize);
		Offset += SubjectSize;
		AccessUnit.Data.Append(Payload + Offset, static_cast<int32>(DataSize));

		OutAccessUnit = MoveTemp(AccessUnit);
		return true;
	}
}
