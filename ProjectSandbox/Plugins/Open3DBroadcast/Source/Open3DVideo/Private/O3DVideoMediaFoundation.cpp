// Copyright 2026 Lifelike & Believable. All Rights Reserved.

#include "O3DVideoMediaFoundation.h"

#include "Math/UnrealMathUtility.h"
#include "Misc/Char.h"
#include "Misc/Parse.h"
#include "O3DVideoAccessUnits.h"

namespace
{
	/** CLSID_CMSH264EncoderMFT (wmcodecdsp.h): Windows' own software H.264 encoder. */
	const TCHAR* const MicrosoftSoftwareH264EncoderClsid = TEXT("{6CA50344-051A-4DED-9779-A43305165E35}");

	/** The xxxx of "VEN_xxxx" as a number, or INDEX_NONE when VendorId is not of that form. */
	int64 ParseVendorId(const FString& VendorId)
	{
		const FString Prefix = TEXT("VEN_");
		if (!VendorId.StartsWith(Prefix, ESearchCase::IgnoreCase) || VendorId.Len() < Prefix.Len() + 4)
		{
			return INDEX_NONE;
		}
		int64 Value = 0;
		for (int32 Index = Prefix.Len(); Index < Prefix.Len() + 4; ++Index)
		{
			const TCHAR Char = VendorId[Index];
			if (!FChar::IsHexDigit(Char))
			{
				return INDEX_NONE;
			}
			Value = Value * 16 + FParse::HexDigit(Char);
		}
		return Value;
	}

	bool HasIdrSlice(TConstArrayView<uint8> Data)
	{
		for (int32 Index = 0; Index + 3 < Data.Num(); ++Index)
		{
			if (Data[Index] == 0 && Data[Index + 1] == 0 && Data[Index + 2] == 1)
			{
				if ((Data[Index + 3] & 0x1F) == 5)
				{
					return true;
				}
				Index += 2;
			}
		}
		return false;
	}

	// Not ClampBitrate: a unity build puts the AVCodecs helpers' anonymous namespace in the same
	// translation unit.
	uint32 ClampMftBitrate(int64 BitrateBps)
	{
		return static_cast<uint32>(FMath::Clamp<int64>(BitrateBps, 1000, MAX_int32));
	}
}

TArray<int32> O3DVideo::SelectHardwareH264Encoders(TConstArrayView<FO3DMftEncoderCandidate> Candidates, uint32 AdapterVendorId)
{
	TArray<int32> Selected;
	for (int32 Index = 0; Index < Candidates.Num(); ++Index)
	{
		const FO3DMftEncoderCandidate& Candidate = Candidates[Index];
		if ((Candidate.EnumFlags & MftEnumFlagHardware) == 0 || !Candidate.bHasHardwareUrl
			|| Candidate.Clsid.Equals(MicrosoftSoftwareH264EncoderClsid, ESearchCase::IgnoreCase))
		{
			continue;
		}
		const int64 Vendor = ParseVendorId(Candidate.VendorId);
		if (Vendor != INDEX_NONE && Vendor != static_cast<int64>(AdapterVendorId))
		{
			continue;
		}
		Selected.Add(Index);
	}
	return Selected;
}

FO3DMftH264Settings O3DVideo::MakeMftH264Settings(const FO3DVideoEncoderConfig& Config)
{
	FO3DMftH264Settings Settings;
	Settings.Width = static_cast<uint32>(FMath::Max(2, Config.Width & ~1));
	Settings.Height = static_cast<uint32>(FMath::Max(2, Config.Height & ~1));

	const double FrameRate = Config.FrameRate > 0.0 ? FMath::Min(Config.FrameRate, 1000.0) : 30.0;
	const double Whole = FMath::RoundToDouble(FrameRate);
	if (FMath::Abs(FrameRate - Whole) < 0.001)
	{
		Settings.FrameRateNumerator = static_cast<uint32>(FMath::Max(1.0, Whole));
		Settings.FrameRateDenominator = 1;
	}
	else
	{
		uint32 Numerator = static_cast<uint32>(FMath::RoundToDouble(FrameRate * 1000.0));
		uint32 Denominator = 1000;
		uint32 A = Numerator;
		uint32 B = Denominator;
		while (B != 0)
		{
			const uint32 Remainder = A % B;
			A = B;
			B = Remainder;
		}
		Settings.FrameRateNumerator = Numerator / A;
		Settings.FrameRateDenominator = Denominator / A;
	}

	Settings.MeanBitrateBps = ClampMftBitrate(Config.BitrateBps);
	if (Config.RateControl == EO3DVideoRateControl::CBR)
	{
		Settings.RateControlMode = MftRateControlCbr;
		Settings.MaxBitrateBps = 0;
	}
	else
	{
		Settings.RateControlMode = MftRateControlPeakConstrainedVbr;
		Settings.MaxBitrateBps = ClampMftBitrate(Config.BitrateBps * 2);
	}
	Settings.GopSizeFrames = KeyframeIntervalFrames(Config.KeyframeIntervalSec, FrameRate);
	Settings.BPictureCount = 0;
	// Main, not NVENC's High: every hardware encoder MFT offers Baseline, Main and High, and every
	// H.264 decoder the receivers use (Electra's Media Foundation decoder, libwebrtc's) decodes Main.
	Settings.Profile = MftH264ProfileMain;
	Settings.bLowLatency = true;
	return Settings;
}

bool O3DVideo::UpdateH264ParameterSets(TConstArrayView<uint8> Data, TArray<uint8>& InOutParameterSets)
{
	TArray<uint8> Sps;
	TArray<uint8> Pps;
	if (!ExtractH264ParameterSets(Data, Sps, Pps))
	{
		return false;
	}
	static const uint8 StartCode[] = { 0, 0, 0, 1 };
	InOutParameterSets.Reset(Sps.Num() + Pps.Num() + 8);
	InOutParameterSets.Append(StartCode, UE_ARRAY_COUNT(StartCode));
	InOutParameterSets.Append(Sps);
	InOutParameterSets.Append(StartCode, UE_ARRAY_COUNT(StartCode));
	InOutParameterSets.Append(Pps);
	return true;
}

void O3DVideo::PrepareMftH264AccessUnit(TArray<uint8>& InOutData, bool& bInOutKeyframe, TArray<uint8>& InOutParameterSets)
{
	const bool bHasParameterSets = UpdateH264ParameterSets(InOutData, InOutParameterSets);
	bInOutKeyframe = bInOutKeyframe || HasIdrSlice(InOutData);
	if (bInOutKeyframe && !bHasParameterSets && InOutParameterSets.Num() > 0)
	{
		InOutData.Insert(InOutParameterSets, 0);
	}
}
