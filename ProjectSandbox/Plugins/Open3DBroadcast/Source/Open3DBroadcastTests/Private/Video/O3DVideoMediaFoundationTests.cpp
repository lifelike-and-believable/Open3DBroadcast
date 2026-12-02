// Copyright 2026 Lifelike & Believable. All Rights Reserved.

// The Media Foundation H.264 encoder backend (WP-VC4, ADR 0016 item 7) without specific hardware:
// which enumerated MFTs it may use (fake MFTEnumEx attributes), the codec API values a config
// becomes, how an output sample becomes an access unit, and what it reports without a D3D RHI.
// One test encodes through a real hardware MFT when the machine has one and is skipped otherwise.

#include "O3DTestHarness.h"

#if WITH_DEV_AUTOMATION_TESTS

#include "Misc/AutomationTest.h"
#include "O3DVideoAccessUnits.h"
#include "O3DVideoMediaFoundation.h"
#include "DynamicRHI.h"
#include "Testing/O3DVideoTesting.h"

namespace O3DVideoMediaFoundationTests
{
	const TCHAR* const MicrosoftSoftwareEncoderClsid = TEXT("{6CA50344-051A-4DED-9779-A43305165E35}");
	constexpr uint32 IntelVendorId = 0x8086;

	/** An MFT as MFTEnumEx describes it: MFT_ENUM_FLAG_SYNCMFT is 0x1, _ASYNCMFT 0x2, _HARDWARE 0x4 (mfapi.h). */
	FO3DMftEncoderCandidate MakeCandidate(const TCHAR* Name, const TCHAR* Clsid, uint32 EnumFlags, bool bHardwareUrl, const TCHAR* VendorId)
	{
		FO3DMftEncoderCandidate Candidate;
		Candidate.FriendlyName = Name;
		Candidate.Clsid = Clsid;
		Candidate.EnumFlags = EnumFlags;
		Candidate.bHasHardwareUrl = bHardwareUrl;
		Candidate.VendorId = VendorId;
		return Candidate;
	}

	FO3DVideoEncoderConfig MakeConfig()
	{
		FO3DVideoEncoderConfig Config;
		Config.Codec = EO3DVideoCodec::H264;
		Config.Width = 1920;
		Config.Height = 1080;
		Config.FrameRate = 30.0;
		Config.RateControl = EO3DVideoRateControl::CBR;
		Config.BitrateBps = 6000000;
		Config.KeyframeIntervalSec = 1.0;
		return Config;
	}

	// Annex B NAL units (ITU-T H.264 7.4.1.2): 0x67 SPS, 0x68 PPS, 0x65 IDR slice, 0x41 non-IDR slice.
	const TArray<uint8> ParameterSetsAndIdr = { 0, 0, 0, 1, 0x67, 0x4D, 0x00, 0x28, 0, 0, 0, 1, 0x68, 0xEE, 0x3C, 0x80, 0, 0, 0, 1, 0x65, 0x88, 0x84 };
	const TArray<uint8> IdrOnly = { 0, 0, 0, 1, 0x65, 0x88, 0x84, 0x21 };
	const TArray<uint8> NonIdr = { 0, 0, 0, 1, 0x41, 0x9A, 0x02 };
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FO3DVideoMftSelectionHardwareTest, "Open3DBroadcast.Video.MediaFoundation.Selection.HardwareOnly", O3DB_TEST_FLAGS)
bool FO3DVideoMftSelectionHardwareTest::RunTest(const FString& Parameters)
{
	using namespace O3DVideoMediaFoundationTests;
	const TArray<FO3DMftEncoderCandidate> Candidates = {
		MakeCandidate(TEXT("H264 Encoder MFT"), MicrosoftSoftwareEncoderClsid, 0x1, false, TEXT("")),
		MakeCandidate(TEXT("Intel Quick Sync Video H.264 Encoder MFT"), TEXT("{4BE8D3C0-0515-4A37-AD55-E4BAE19AF471}"), 0x4 | 0x2, true, TEXT("VEN_8086")),
		MakeCandidate(TEXT("Claims hardware, no URL"), TEXT("{11111111-1111-1111-1111-111111111111}"), 0x4 | 0x2, false, TEXT("VEN_8086")),
		MakeCandidate(TEXT("Software with a URL"), TEXT("{22222222-2222-2222-2222-222222222222}"), 0x2, true, TEXT("VEN_8086")),
		// Whatever it claims, Microsoft's software encoder is never used (ADR 0016 item 6).
		MakeCandidate(TEXT("Disguised software encoder"), TEXT("{6ca50344-051a-4ded-9779-a43305165e35}"), 0x4, true, TEXT("")),
	};
	TestEqual(TEXT("Only the hardware MFT with a hardware URL remains"), O3DVideo::SelectHardwareH264Encoders(Candidates, IntelVendorId), TArray<int32>{ 1 });
	TestEqual(TEXT("Software MFTs alone: nothing to encode with"),
		O3DVideo::SelectHardwareH264Encoders(TArray<FO3DMftEncoderCandidate>{ Candidates[0], Candidates[3] }, IntelVendorId).Num(), 0);
	TestEqual(TEXT("No MFT at all: nothing to encode with"), O3DVideo::SelectHardwareH264Encoders(TArray<FO3DMftEncoderCandidate>(), IntelVendorId).Num(), 0);
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FO3DVideoMftSelectionVendorTest, "Open3DBroadcast.Video.MediaFoundation.Selection.AdapterVendor", O3DB_TEST_FLAGS)
bool FO3DVideoMftSelectionVendorTest::RunTest(const FString& Parameters)
{
	using namespace O3DVideoMediaFoundationTests;
	// A laptop: Intel's iGPU and NVIDIA's dGPU both register an MFT; only the rendering adapter's can take its device.
	const TArray<FO3DMftEncoderCandidate> Candidates = {
		MakeCandidate(TEXT("NVIDIA H.264 Encoder MFT"), TEXT("{60F44560-5A20-4857-BFEF-D29773CB8040}"), 0x4 | 0x2, true, TEXT("VEN_10DE")),
		MakeCandidate(TEXT("Intel Quick Sync Video H.264 Encoder MFT"), TEXT("{4BE8D3C0-0515-4A37-AD55-E4BAE19AF471}"), 0x4 | 0x2, true, TEXT("ven_8086")),
		MakeCandidate(TEXT("No vendor named"), TEXT("{33333333-3333-3333-3333-333333333333}"), 0x4 | 0x2, true, TEXT("")),
		MakeCandidate(TEXT("Unreadable vendor"), TEXT("{44444444-4444-4444-4444-444444444444}"), 0x4 | 0x2, true, TEXT("VEN_XYZ")),
	};
	TestEqual(TEXT("On Intel: Intel's MFT and those that name no vendor, in enumeration order"),
		O3DVideo::SelectHardwareH264Encoders(Candidates, IntelVendorId), TArray<int32>{ 1, 2, 3 });
	TestEqual(TEXT("On NVIDIA: NVIDIA's first"), O3DVideo::SelectHardwareH264Encoders(Candidates, 0x10DE), TArray<int32>{ 0, 2, 3 });
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FO3DVideoMftSettingsCbrTest, "Open3DBroadcast.Video.MediaFoundation.Settings.CbrLowLatency", O3DB_TEST_FLAGS)
bool FO3DVideoMftSettingsCbrTest::RunTest(const FString& Parameters)
{
	using namespace O3DVideoMediaFoundationTests;
	const FO3DMftH264Settings Settings = O3DVideo::MakeMftH264Settings(MakeConfig());
	TestEqual(TEXT("Width"), Settings.Width, 1920u);
	TestEqual(TEXT("Height"), Settings.Height, 1080u);
	TestEqual(TEXT("30 fps is 30/1"), Settings.FrameRateNumerator, 30u);
	TestEqual(TEXT("30 fps denominator"), Settings.FrameRateDenominator, 1u);
	TestEqual(TEXT("CBR is eAVEncCommonRateControlMode_CBR (0)"), Settings.RateControlMode, 0u);
	TestEqual(TEXT("Mean bitrate"), Settings.MeanBitrateBps, 6000000u);
	TestEqual(TEXT("No max bitrate under CBR"), Settings.MaxBitrateBps, 0u);
	TestEqual(TEXT("A keyframe every second: GOP of 30"), Settings.GopSizeFrames, 30u);
	TestEqual(TEXT("No B-frames"), Settings.BPictureCount, 0u);
	TestEqual(TEXT("Main profile (eAVEncH264VProfile_Main, 77)"), Settings.Profile, 77u);
	TestTrue(TEXT("Low latency mode"), Settings.bLowLatency);
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FO3DVideoMftSettingsEdgesTest, "Open3DBroadcast.Video.MediaFoundation.Settings.VbrAndEdges", O3DB_TEST_FLAGS)
bool FO3DVideoMftSettingsEdgesTest::RunTest(const FString& Parameters)
{
	using namespace O3DVideoMediaFoundationTests;
	FO3DVideoEncoderConfig Vbr = MakeConfig();
	Vbr.RateControl = EO3DVideoRateControl::VBR;
	const FO3DMftH264Settings VbrSettings = O3DVideo::MakeMftH264Settings(Vbr);
	TestEqual(TEXT("VBR is peak-constrained (1)"), VbrSettings.RateControlMode, 1u);
	TestEqual(TEXT("VBR peaks at twice the mean"), VbrSettings.MaxBitrateBps, 12000000u);

	// WebRTC's host encoder: keyframes only when libwebrtc asks.
	FO3DVideoEncoderConfig OnRequest = MakeConfig();
	OnRequest.KeyframeIntervalSec = 0.0;
	TestEqual(TEXT("No interval: the MFT's default GOP"), O3DVideo::MakeMftH264Settings(OnRequest).GopSizeFrames, 0u);

	FO3DVideoEncoderConfig Ntsc = MakeConfig();
	Ntsc.FrameRate = 29.97;
	const FO3DMftH264Settings NtscSettings = O3DVideo::MakeMftH264Settings(Ntsc);
	TestEqual(TEXT("29.97 fps numerator"), NtscSettings.FrameRateNumerator, 2997u);
	TestEqual(TEXT("29.97 fps denominator"), NtscSettings.FrameRateDenominator, 100u);

	FO3DVideoEncoderConfig Odd = MakeConfig();
	Odd.Width = 1281;
	Odd.Height = 1;
	Odd.FrameRate = 0.0;
	Odd.BitrateBps = 10;
	const FO3DMftH264Settings OddSettings = O3DVideo::MakeMftH264Settings(Odd);
	TestEqual(TEXT("NV12 needs an even width"), OddSettings.Width, 1280u);
	TestEqual(TEXT("At least two rows"), OddSettings.Height, 2u);
	TestEqual(TEXT("No frame rate: 30"), OddSettings.FrameRateNumerator, 30u);
	TestEqual(TEXT("The bitrate is at least 1 kbit/s"), OddSettings.MeanBitrateBps, 1000u);

	FO3DVideoEncoderConfig Huge = MakeConfig();
	Huge.BitrateBps = int64(1) << 40;
	TestEqual(TEXT("The bitrate is at most 2^31-1"), O3DVideo::MakeMftH264Settings(Huge).MeanBitrateBps, static_cast<uint32>(MAX_int32));
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FO3DVideoMftOutputTest, "Open3DBroadcast.Video.MediaFoundation.Output.KeyframeParameterSets", O3DB_TEST_FLAGS)
bool FO3DVideoMftOutputTest::RunTest(const FString& Parameters)
{
	using namespace O3DVideoMediaFoundationTests;
	TArray<uint8> Remembered;

	TArray<uint8> First = ParameterSetsAndIdr;
	bool bFirstKeyframe = true;
	O3DVideo::PrepareMftH264AccessUnit(First, bFirstKeyframe, Remembered);
	TestEqual(TEXT("A keyframe with SPS and PPS is left as it is"), First, ParameterSetsAndIdr);
	const TArray<uint8> ExpectedSets = { 0, 0, 0, 1, 0x67, 0x4D, 0x00, 0x28, 0, 0, 0, 1, 0x68, 0xEE, 0x3C, 0x80 };
	TestEqual(TEXT("Its SPS and PPS are remembered"), Remembered, ExpectedSets);

	TArray<uint8> Delta = NonIdr;
	bool bDeltaKeyframe = false;
	O3DVideo::PrepareMftH264AccessUnit(Delta, bDeltaKeyframe, Remembered);
	TestFalse(TEXT("A non-IDR slice is no keyframe"), bDeltaKeyframe);
	TestEqual(TEXT("A delta frame gets nothing in front"), Delta, NonIdr);

	// An MFT that neither marks the clean point nor repeats SPS and PPS on a later IDR.
	TArray<uint8> Later = IdrOnly;
	bool bLaterKeyframe = false;
	O3DVideo::PrepareMftH264AccessUnit(Later, bLaterKeyframe, Remembered);
	TestTrue(TEXT("An IDR slice makes a keyframe"), bLaterKeyframe);
	TestTrue(TEXT("The remembered SPS and PPS go in front"), O3DVideo::HasCodecConfig(EO3DVideoCodec::H264, Later));
	TestEqual(TEXT("Parameter sets, then the IDR"), Later.Num(), ExpectedSets.Num() + IdrOnly.Num());
	const FO3DVideoAccessUnit AccessUnit = O3DVideo::MakeAccessUnit(EO3DVideoCodec::H264, bLaterKeyframe, Later, 1920, 1080, 1.0);
	TestTrue(TEXT("The access unit carries its configuration (ADR 0016 item 3)"), AccessUnit.bKeyframe && AccessUnit.bConfigIncluded);

	// The output type's MF_MT_MPEG_SEQUENCE_HEADER seeds the sets before the first sample.
	TArray<uint8> Seeded;
	TestTrue(TEXT("A sequence header with SPS and PPS is taken"), O3DVideo::UpdateH264ParameterSets(ExpectedSets, Seeded));
	TestFalse(TEXT("A slice alone is not"), O3DVideo::UpdateH264ParameterSets(IdrOnly, Seeded));
	TestEqual(TEXT("and leaves the sets as they were"), Seeded, ExpectedSets);
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FO3DVideoMftCapabilityTest, "Open3DBroadcast.Video.MediaFoundation.Capability.H264OnD3D", O3DB_TEST_FLAGS)
bool FO3DVideoMftCapabilityTest::RunTest(const FString& Parameters)
{
	for (const EO3DVideoCodec Codec : { EO3DVideoCodec::AV1, EO3DVideoCodec::VP8, EO3DVideoCodec::VP9 })
	{
		TestFalse(FString::Printf(TEXT("%s is never Media Foundation's"), O3DVideo::CodecName(Codec)), FO3DVideoMediaFoundationTestAccess::IsCodecSupported(Codec));
	}
	const ERHIInterfaceType InterfaceType = RHIGetInterfaceType();
	if (InterfaceType != ERHIInterfaceType::D3D11 && InterfaceType != ERHIInterfaceType::D3D12)
	{
		TestFalse(TEXT("Without a D3D RHI (NullRHI) no H.264 is reported"), FO3DVideoMediaFoundationTestAccess::IsCodecSupported(EO3DVideoCodec::H264));
	}
	else
	{
		AddInfo(TEXT("A D3D RHI is running: whether H.264 is reported depends on this machine's MFTs, so only the other codecs were checked."));
	}
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FO3DVideoMftEncodeTest, "Open3DBroadcast.Video.MediaFoundation.Encode.SyntheticIdr", O3DB_TEST_FLAGS)
bool FO3DVideoMftEncodeTest::RunTest(const FString& Parameters)
{
	TArray<FO3DVideoAccessUnit> AccessUnits;
	FString SkipReason;
	FString Error;
	const bool bRan = FO3DVideoMediaFoundationTestAccess::EncodeSyntheticFrames(320, 240, 5, AccessUnits, SkipReason, Error);
	if (!SkipReason.IsEmpty())
	{
		AddInfo(FString::Printf(TEXT("Skipped: %s"), *SkipReason));
		return true;
	}
	TestTrue(FString::Printf(TEXT("The hardware MFT encodes (%s)"), *Error), bRan);
	if (!TestTrue(TEXT("Access units came out"), AccessUnits.Num() > 0))
	{
		return true;
	}
	const FO3DVideoAccessUnit& First = AccessUnits[0];
	TestTrue(TEXT("The first is an IDR"), First.bKeyframe);
	TestTrue(TEXT("with SPS and PPS"), First.bConfigIncluded && O3DVideo::HasCodecConfig(EO3DVideoCodec::H264, First.Data));
	TestEqual(TEXT("Annex B: it starts with a start code"), First.Data.Num() >= 4 && First.Data[0] == 0 && First.Data[1] == 0, true);
	TestEqual(TEXT("Its size"), FIntPoint(First.Width, First.Height), FIntPoint(320, 240));
	TestEqual(TEXT("Its capture time is the first frame's"), First.CaptureTimeSec, 0.0);
	return true;
}

#endif // WITH_DEV_AUTOMATION_TESTS
