// Copyright 2026 Lifelike & Believable. All Rights Reserved.

#pragma once

#include "Containers/Array.h"
#include "Containers/ArrayView.h"
#include "Containers/UnrealString.h"
#include "O3DVideoEncoder.h"

/*
 * The decisions of the Media Foundation H.264 encoder backend (ADR 0016 item 7) as pure functions,
 * so they are tested without Windows, a GPU or a hardware encoder: which enumerated encoder MFTs
 * the backend may use, the codec API values a config becomes, and how an output sample becomes an
 * access unit. FO3DVideoEncoderMediaFoundation applies them to the OS's MFTs.
 */

/** What MFTEnumEx's activation object says about one H.264 encoder MFT (its attributes, mftransform.h). */
struct FO3DMftEncoderCandidate
{
	/** MFT_FRIENDLY_NAME_Attribute, for logs. */
	FString FriendlyName;
	/** MFT_TRANSFORM_CLSID_Attribute as StringFromGUID2 writes it: "{6CA50344-051A-4DED-9779-A43305165E35}". */
	FString Clsid;
	/** MF_TRANSFORM_FLAGS_Attribute: the MFT_ENUM_FLAG_* bits the MFT registered with. */
	uint32 EnumFlags = 0;
	/** MFT_ENUM_HARDWARE_URL_Attribute is set: only hardware MFTs have one. */
	bool bHasHardwareUrl = false;
	/** MFT_ENUM_HARDWARE_VENDOR_ID_Attribute ("VEN_8086"); empty when the MFT gives none. */
	FString VendorId;
};

/** The media type and ICodecAPI values (codecapi.h) an FO3DVideoEncoderConfig becomes. */
struct FO3DMftH264Settings
{
	/** MF_MT_FRAME_SIZE: the config's size rounded down to even, since the MFT takes NV12 (4:2:0). */
	uint32 Width = 0;
	uint32 Height = 0;
	/** MF_MT_FRAME_RATE. */
	uint32 FrameRateNumerator = 30;
	uint32 FrameRateDenominator = 1;
	/** CODECAPI_AVEncCommonRateControlMode, an eAVEncCommonRateControlMode. */
	uint32 RateControlMode = 0;
	/** CODECAPI_AVEncCommonMeanBitRate and MF_MT_AVG_BITRATE, bits per second. */
	uint32 MeanBitrateBps = 0;
	/** CODECAPI_AVEncCommonMaxBitRate; 0 under CBR, where it is not set. */
	uint32 MaxBitrateBps = 0;
	/** CODECAPI_AVEncMPVGOPSize in frames; 0 leaves the MFT's default (keyframes when asked for). */
	uint32 GopSizeFrames = 0;
	/** CODECAPI_AVEncMPVDefaultBPictureCount: B-frames would delay every frame by one. */
	uint32 BPictureCount = 0;
	/** MF_MT_MPEG2_PROFILE, an eAVEncH264VProfile. */
	uint32 Profile = 0;
	/** CODECAPI_AVLowLatencyMode. */
	bool bLowLatency = true;
};

namespace O3DVideo
{
	/** MFT_ENUM_FLAG_HARDWARE (mfapi.h). */
	constexpr uint32 MftEnumFlagHardware = 0x4;
	/** eAVEncCommonRateControlMode_CBR and _PeakConstrainedVBR (codecapi.h). */
	constexpr uint32 MftRateControlCbr = 0;
	constexpr uint32 MftRateControlPeakConstrainedVbr = 1;
	/** eAVEncH264VProfile_Main (codecapi.h). */
	constexpr uint32 MftH264ProfileMain = 77;

	/**
	 * The candidates the backend may use, as indices into Candidates in their order (MFTEnumEx's
	 * merit order): hardware MFTs only (MFT_ENUM_FLAG_HARDWARE and a hardware URL), never
	 * Microsoft's software H.264 encoder whatever it reports (ADR 0016 item 6), and none of a
	 * vendor other than the adapter's (AdapterVendorId, the DXGI vendor ID), since the MFT gets
	 * that adapter's D3D11 device. A candidate that names no vendor is kept.
	 */
	OPEN3DVIDEO_API TArray<int32> SelectHardwareH264Encoders(TConstArrayView<FO3DMftEncoderCandidate> Candidates, uint32 AdapterVendorId);

	/**
	 * The MFT settings for Config: CBR or peak-constrained VBR at twice the mean (as NVENC), the
	 * bitrate clamped to 1 kbit/s .. 2^31-1, a GOP of KeyframeIntervalFrames, no B-frames, low
	 * latency, Main profile; a frame rate of 0 or less is taken as 30.
	 */
	OPEN3DVIDEO_API FO3DMftH264Settings MakeMftH264Settings(const FO3DVideoEncoderConfig& Config);

	/**
	 * Remembers the SPS and PPS in Data (Annex B), as "00 00 00 01 SPS 00 00 00 01 PPS", in
	 * InOutParameterSets. False, and InOutParameterSets unchanged, when Data has not both.
	 */
	OPEN3DVIDEO_API bool UpdateH264ParameterSets(TConstArrayView<uint8> Data, TArray<uint8>& InOutParameterSets);

	/**
	 * Makes one MFT output sample (Annex B) what IO3DVideoEncoder::Encode promises: a sample with an
	 * IDR slice (NAL unit type 5) is a keyframe even when the MFT did not mark it a clean point, and
	 * a keyframe without SPS and PPS gets the last ones seen (InOutParameterSets, from earlier
	 * samples or the output type's MF_MT_MPEG_SEQUENCE_HEADER) in front, since not every hardware
	 * MFT repeats them on each IDR.
	 */
	OPEN3DVIDEO_API void PrepareMftH264AccessUnit(TArray<uint8>& InOutData, bool& bInOutKeyframe, TArray<uint8>& InOutParameterSets);
}
