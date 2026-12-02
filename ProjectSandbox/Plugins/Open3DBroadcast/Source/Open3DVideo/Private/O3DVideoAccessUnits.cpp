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

	/**
	 * Walks the OBUs (AV1 spec 5.3) to the first sequence header (type 1) and sets OutPayload to
	 * its payload. False when there is none, or an OBU up to it is malformed.
	 */
	bool FindAV1SequenceHeader(TConstArrayView<uint8> Data, TConstArrayView<uint8>& OutPayload)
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
			Pos += bHasExtension ? 2 : 1;
			if (Pos > Data.Num())
			{
				return false;
			}
			if (!bHasSizeField)
			{
				// Without a size field the OBU runs to the end of the data.
				if (ObuType != 1)
				{
					return false;
				}
				OutPayload = Data.Slice(Pos, Data.Num() - Pos);
				return true;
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
			if (ObuType == 1)
			{
				OutPayload = Data.Slice(Pos, static_cast<int32>(ObuSize));
				return true;
			}
			Pos += static_cast<int32>(ObuSize);
		}
		return false;
	}

	bool HasAV1SequenceHeader(TConstArrayView<uint8> Data)
	{
		TConstArrayView<uint8> Payload;
		return FindAV1SequenceHeader(Data, Payload);
	}

	/** The AV1 spec's f(n) and uvlc() (4.10.2, 4.10.3); reading past the end gives zeros and is remembered. */
	class FAV1BitReader
	{
	public:
		explicit FAV1BitReader(TConstArrayView<uint8> InData) : Data(InData) {}

		uint32 Read(int32 NumBits)
		{
			uint32 Value = 0;
			for (int32 Index = 0; Index < NumBits; ++Index)
			{
				Value = (Value << 1) | ReadBit();
			}
			return Value;
		}

		void SkipUvlc()
		{
			int32 LeadingZeros = 0;
			while (!bOverrun && ReadBit() == 0)
			{
				++LeadingZeros;
			}
			if (LeadingZeros < 32)
			{
				Read(LeadingZeros);
			}
		}

		bool HasOverrun() const { return bOverrun; }

	private:
		uint32 ReadBit()
		{
			if (BitPos >= static_cast<int64>(Data.Num()) * 8)
			{
				bOverrun = true;
				return 0;
			}
			const uint32 Bit = (Data[static_cast<int32>(BitPos / 8)] >> (7 - BitPos % 8)) & 1;
			++BitPos;
			return Bit;
		}

		TConstArrayView<uint8> Data;
		int64 BitPos = 0;
		bool bOverrun = false;
	};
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

bool O3DVideo::FKeyframeSchedule::Next(bool bRequested)
{
	const bool bKeyframe = bRequested || !bStarted || (IntervalFrames > 0 && FramesSinceKeyframe >= IntervalFrames);
	bStarted = true;
	FramesSinceKeyframe = bKeyframe ? 1 : FramesSinceKeyframe + 1;
	return bKeyframe;
}

bool O3DVideo::ExtractH264ParameterSets(TConstArrayView<uint8> Data, TArray<uint8>& OutSps, TArray<uint8>& OutPps)
{
	OutSps.Reset();
	OutPps.Reset();
	// Start of each NAL unit's payload (after 00 00 01), then its end at the next start code.
	TArray<int32, TInlineAllocator<8>> Starts;
	for (int32 Index = 0; Index + 2 < Data.Num(); ++Index)
	{
		if (Data[Index] == 0 && Data[Index + 1] == 0 && Data[Index + 2] == 1)
		{
			Starts.Add(Index + 3);
			Index += 2;
		}
	}
	for (int32 Unit = 0; Unit < Starts.Num(); ++Unit)
	{
		const int32 Begin = Starts[Unit];
		int32 End = Unit + 1 < Starts.Num() ? Starts[Unit + 1] - 3 : Data.Num();
		// A NAL unit ends in its rbsp trailing bits, never a zero byte, so zeros before the next
		// start code are trailing_zero_8bits or a four-byte start code's first byte.
		while (End > Begin && Data[End - 1] == 0)
		{
			--End;
		}
		if (End <= Begin)
		{
			continue;
		}
		const uint8 NalType = Data[Begin] & 0x1F;
		TArray<uint8>& Target = NalType == 7 ? OutSps : OutPps;
		if ((NalType == 7 || NalType == 8) && Target.Num() == 0)
		{
			Target.Append(Data.GetData() + Begin, End - Begin);
		}
	}
	if (OutSps.Num() == 0 || OutPps.Num() == 0)
	{
		OutSps.Reset();
		OutPps.Reset();
		return false;
	}
	return true;
}

FString O3DVideo::H264CodecString(TConstArrayView<uint8> Sps)
{
	if (Sps.Num() < 4 || (Sps[0] & 0x1F) != 7)
	{
		return FString();
	}
	return FString::Printf(TEXT("avc1.%02x%02x%02x"), Sps[1], Sps[2], Sps[3]);
}

FString O3DVideo::AV1CodecString(TConstArrayView<uint8> Data)
{
	TConstArrayView<uint8> Payload;
	if (!FindAV1SequenceHeader(Data, Payload))
	{
		return FString();
	}

	// sequence_header_obu() as far as color_config's bit depth (AV1 spec 5.5.1 to 5.5.2).
	FAV1BitReader Bits(Payload);
	const uint32 Profile = Bits.Read(3);
	Bits.Read(1); // still_picture
	const bool bReducedStillPictureHeader = Bits.Read(1) != 0;
	uint32 Level = 0;
	uint32 Tier = 0;
	if (bReducedStillPictureHeader)
	{
		Level = Bits.Read(5);
	}
	else
	{
		bool bDecoderModelInfo = false;
		int32 BufferDelayLength = 0;
		if (Bits.Read(1)) // timing_info_present_flag
		{
			Bits.Read(32); // num_units_in_display_tick
			Bits.Read(32); // time_scale
			if (Bits.Read(1)) // equal_picture_interval
			{
				Bits.SkipUvlc();
			}
			bDecoderModelInfo = Bits.Read(1) != 0;
			if (bDecoderModelInfo)
			{
				BufferDelayLength = static_cast<int32>(Bits.Read(5)) + 1;
				Bits.Read(32); // num_units_in_decoding_tick
				Bits.Read(10); // buffer_removal_time_length_minus_1, frame_presentation_time_length_minus_1
			}
		}
		const bool bInitialDisplayDelay = Bits.Read(1) != 0;
		const uint32 NumOperatingPoints = Bits.Read(5) + 1;
		for (uint32 Index = 0; Index < NumOperatingPoints; ++Index)
		{
			Bits.Read(12); // operating_point_idc
			const uint32 SeqLevel = Bits.Read(5);
			const uint32 SeqTier = SeqLevel > 7 ? Bits.Read(1) : 0;
			if (Index == 0)
			{
				Level = SeqLevel;
				Tier = SeqTier;
			}
			if (bDecoderModelInfo && Bits.Read(1)) // decoder_model_present_for_this_op
			{
				Bits.Read(BufferDelayLength); // decoder_buffer_delay
				Bits.Read(BufferDelayLength); // encoder_buffer_delay
				Bits.Read(1); // low_delay_mode_flag
			}
			if (bInitialDisplayDelay && Bits.Read(1)) // initial_display_delay_present_for_this_op
			{
				Bits.Read(4);
			}
		}
	}
	const int32 WidthBits = static_cast<int32>(Bits.Read(4)) + 1;
	const int32 HeightBits = static_cast<int32>(Bits.Read(4)) + 1;
	Bits.Read(WidthBits); // max_frame_width_minus_1
	Bits.Read(HeightBits); // max_frame_height_minus_1
	if (!bReducedStillPictureHeader && Bits.Read(1)) // frame_id_numbers_present_flag
	{
		Bits.Read(7); // delta_frame_id_length_minus_2, additional_frame_id_length_minus_1
	}
	Bits.Read(3); // use_128x128_superblock, enable_filter_intra, enable_intra_edge_filter
	if (!bReducedStillPictureHeader)
	{
		Bits.Read(4); // enable_interintra_compound, enable_masked_compound, enable_warped_motion, enable_dual_filter
		const bool bOrderHint = Bits.Read(1) != 0;
		if (bOrderHint)
		{
			Bits.Read(2); // enable_jnt_comp, enable_ref_frame_mvs
		}
		uint32 ForceScreenContentTools = 2; // SELECT_SCREEN_CONTENT_TOOLS
		if (!Bits.Read(1)) // seq_choose_screen_content_tools
		{
			ForceScreenContentTools = Bits.Read(1);
		}
		if (ForceScreenContentTools > 0 && !Bits.Read(1)) // seq_choose_integer_mv
		{
			Bits.Read(1); // seq_force_integer_mv
		}
		if (bOrderHint)
		{
			Bits.Read(3); // order_hint_bits_minus_1
		}
	}
	Bits.Read(3); // enable_superres, enable_cdef, enable_restoration
	const bool bHighBitDepth = Bits.Read(1) != 0;
	uint32 BitDepth = bHighBitDepth ? 10 : 8;
	if (Profile == 2 && bHighBitDepth && Bits.Read(1)) // twelve_bit
	{
		BitDepth = 12;
	}
	if (Bits.HasOverrun() || Profile > 2)
	{
		return FString();
	}
	return FString::Printf(TEXT("av01.%u.%02u%c.%02u"), Profile, Level, Tier ? TEXT('H') : TEXT('M'), BitDepth);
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

const TCHAR* O3DVideo::EncoderBackendName(EO3DVideoEncoderBackend Backend)
{
	switch (Backend)
	{
	case EO3DVideoEncoderBackend::NVENC: return TEXT("NVENC");
	case EO3DVideoEncoderBackend::AMF: return TEXT("AMF");
	case EO3DVideoEncoderBackend::MediaFoundation: return TEXT("MediaFoundation");
	case EO3DVideoEncoderBackend::LibVpx: return TEXT("LibVpx");
	default: return TEXT("unknown");
	}
}
