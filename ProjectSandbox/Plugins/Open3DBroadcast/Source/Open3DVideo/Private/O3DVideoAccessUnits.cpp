// Copyright 2026 Lifelike & Believable. All Rights Reserved.

#include "O3DVideoAccessUnits.h"

namespace
{
	/** NAL unit types after each Annex B start code (00 00 01; a 00 00 00 01 code ends in one). */
	bool HasH264ParameterSets(TConstArrayView<uint8> Data)
	{
		bool bSps = false;
		bool bPps = false;
		for (int32 Index = 0; Index + 3 < Data.Num(); ++Index)
		{
			if (Data[Index] == 0 && Data[Index + 1] == 0 && Data[Index + 2] == 1)
			{
				const uint8 NalType = Data[Index + 3] & 0x1F;
				bSps |= NalType == 7;
				bPps |= NalType == 8;
				Index += 2;
			}
		}
		return bSps && bPps;
	}

	/** Walks the OBUs (AV1 spec 5.3); false on a malformed one. */
	bool HasAV1SequenceHeader(TConstArrayView<uint8> Data)
	{
		int32 Pos = 0;
		while (Pos < Data.Num())
		{
			const uint8 Header = Data[Pos];
			if (Header & 0x80)
			{
				return false;
			}
			const uint8 ObuType = (Header >> 3) & 0x0F;
			const bool bHasExtension = (Header & 0x04) != 0;
			const bool bHasSizeField = (Header & 0x02) != 0;
			if (ObuType == 1)
			{
				return true;
			}
			Pos += bHasExtension ? 2 : 1;
			if (!bHasSizeField)
			{
				// Without a size field the OBU runs to the end of the data.
				return false;
			}
			uint64 ObuSize = 0;
			int32 Shift = 0;
			for (;;)
			{
				if (Pos >= Data.Num() || Shift > 56)
				{
					return false;
				}
				const uint8 Byte = Data[Pos++];
				ObuSize |= static_cast<uint64>(Byte & 0x7F) << Shift;
				Shift += 7;
				if (!(Byte & 0x80))
				{
					break;
				}
			}
			if (ObuSize > static_cast<uint64>(Data.Num() - Pos))
			{
				return false;
			}
			Pos += static_cast<int32>(ObuSize);
		}
		return false;
	}
}

bool O3DVideo::HasCodecConfig(EO3DVideoCodec Codec, TConstArrayView<uint8> Data)
{
	switch (Codec)
	{
	case EO3DVideoCodec::H264:
		return HasH264ParameterSets(Data);
	case EO3DVideoCodec::AV1:
		return HasAV1SequenceHeader(Data);
	default:
		return false;
	}
}

FO3DVideoAccessUnit O3DVideo::MakeAccessUnit(EO3DVideoCodec Codec, bool bKeyframe, TConstArrayView<uint8> Data, int32 Width, int32 Height, double CaptureTimeSec)
{
	FO3DVideoAccessUnit AccessUnit;
	AccessUnit.Codec = Codec;
	AccessUnit.bKeyframe = bKeyframe;
	AccessUnit.bConfigIncluded = bKeyframe && HasCodecConfig(Codec, Data);
	AccessUnit.Width = Width;
	AccessUnit.Height = Height;
	AccessUnit.CaptureTimeSec = CaptureTimeSec;
	AccessUnit.Data = TArray<uint8>(Data.GetData(), Data.Num());
	return AccessUnit;
}

uint32 O3DVideo::KeyframeIntervalFrames(double IntervalSec, double FrameRate)
{
	if (!(IntervalSec > 0.0) || !(FrameRate > 0.0))
	{
		return 0;
	}
	return static_cast<uint32>(FMath::Max(1.0, FMath::RoundToDouble(FMath::Min(IntervalSec * FrameRate, 1.0e6))));
}

const TCHAR* O3DVideo::CodecName(EO3DVideoCodec Codec)
{
	switch (Codec)
	{
	case EO3DVideoCodec::H264: return TEXT("H.264");
	case EO3DVideoCodec::AV1: return TEXT("AV1");
	case EO3DVideoCodec::VP8: return TEXT("VP8");
	case EO3DVideoCodec::VP9: return TEXT("VP9");
	default: return TEXT("unknown");
	}
}
