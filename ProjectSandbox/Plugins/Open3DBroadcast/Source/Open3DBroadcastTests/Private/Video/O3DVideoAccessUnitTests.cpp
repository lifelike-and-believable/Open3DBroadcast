// Copyright 2026 Lifelike & Believable. All Rights Reserved.

// How Open3DVideo turns an encoder's packet into an access unit (WP-V3): the keyframe and
// config-included flags (ADR 0016 item 3) and the keyframe interval in frames NVENC takes; and
// what the receive side reads from one (WP-V4): the SPS and PPS and the codec string Electra's
// decoder is chosen by.

#include "O3DTestHarness.h"

#if WITH_DEV_AUTOMATION_TESTS

#include "Misc/AutomationTest.h"
#include "O3DVideoAccessUnits.h"

#include <limits>

namespace O3DVideoAccessUnitTests
{
	// Annex B NAL units (ITU-T H.264 7.4.1.2): 0x67 SPS, 0x68 PPS, 0x65 IDR slice, 0x41 non-IDR slice.
	const TArray<uint8> H264Idr = { 0, 0, 0, 1, 0x67, 0x64, 0x00, 0x1F, 0, 0, 0, 1, 0x68, 0xEE, 0x3C, 0x80, 0, 0, 1, 0x65, 0x88, 0x84 };
	const TArray<uint8> H264IdrNoParameterSets = { 0, 0, 0, 1, 0x65, 0x88, 0x84, 0x21 };
	const TArray<uint8> H264SpsOnly = { 0, 0, 0, 1, 0x67, 0x64, 0x00, 0x1F, 0, 0, 0, 1, 0x65, 0x88 };

	// AV1 OBUs (AV1 spec 5.3.2): header byte type << 3 | has_size_field (0x02), then a leb128 size.
	// 0x12 temporal delimiter, 0x0A sequence header, 0x32 frame.
	const TArray<uint8> AV1Keyframe = { 0x12, 0x00, 0x0A, 0x02, 0xAA, 0xBB, 0x32, 0x01, 0x10 };
	const TArray<uint8> AV1DeltaFrame = { 0x12, 0x00, 0x32, 0x02, 0x30, 0x00 };
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FO3DVideoH264ConfigTest, "Open3DBroadcast.Video.AccessUnits.H264ParameterSets", O3DB_TEST_FLAGS)
bool FO3DVideoH264ConfigTest::RunTest(const FString& Parameters)
{
	using namespace O3DVideoAccessUnitTests;
	TestTrue(TEXT("SPS and PPS before the IDR slice"), O3DVideo::HasCodecConfig(EO3DVideoCodec::H264, H264Idr));
	TestFalse(TEXT("An IDR slice alone"), O3DVideo::HasCodecConfig(EO3DVideoCodec::H264, H264IdrNoParameterSets));
	TestFalse(TEXT("An SPS without a PPS"), O3DVideo::HasCodecConfig(EO3DVideoCodec::H264, H264SpsOnly));
	TestFalse(TEXT("Empty data"), O3DVideo::HasCodecConfig(EO3DVideoCodec::H264, TConstArrayView<uint8>()));
	TestFalse(TEXT("H.264 bytes read as VP8 carry no config"), O3DVideo::HasCodecConfig(EO3DVideoCodec::VP8, H264Idr));
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FO3DVideoAV1ConfigTest, "Open3DBroadcast.Video.AccessUnits.AV1SequenceHeader", O3DB_TEST_FLAGS)
bool FO3DVideoAV1ConfigTest::RunTest(const FString& Parameters)
{
	using namespace O3DVideoAccessUnitTests;
	TestTrue(TEXT("A sequence header after the temporal delimiter"), O3DVideo::HasCodecConfig(EO3DVideoCodec::AV1, AV1Keyframe));
	TestFalse(TEXT("A frame without a sequence header"), O3DVideo::HasCodecConfig(EO3DVideoCodec::AV1, AV1DeltaFrame));
	const TArray<uint8> Forbidden = { 0x8A, 0x00 };
	TestFalse(TEXT("The forbidden bit set"), O3DVideo::HasCodecConfig(EO3DVideoCodec::AV1, Forbidden));
	const TArray<uint8> Truncated = { 0x12, 0x05, 0x00 };
	TestFalse(TEXT("An OBU size past the end"), O3DVideo::HasCodecConfig(EO3DVideoCodec::AV1, Truncated));
	const TArray<uint8> NoSizeField = { 0x30, 0x0A };
	TestFalse(TEXT("An OBU without a size field ends the walk"), O3DVideo::HasCodecConfig(EO3DVideoCodec::AV1, NoSizeField));
	// The extension byte (0x04) is skipped before the size.
	const TArray<uint8> WithExtension = { 0x16, 0x00, 0x00, 0x0A, 0x00 };
	TestTrue(TEXT("A sequence header after an OBU with an extension byte"), O3DVideo::HasCodecConfig(EO3DVideoCodec::AV1, WithExtension));
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FO3DVideoMakeAccessUnitTest, "Open3DBroadcast.Video.AccessUnits.FlagsFromPacket", O3DB_TEST_FLAGS)
bool FO3DVideoMakeAccessUnitTest::RunTest(const FString& Parameters)
{
	using namespace O3DVideoAccessUnitTests;
	const FO3DVideoAccessUnit Key = O3DVideo::MakeAccessUnit(EO3DVideoCodec::H264, true, H264Idr, 1920, 1080, 12.5);
	TestTrue(TEXT("Codec"), Key.Codec == EO3DVideoCodec::H264);
	TestTrue(TEXT("Keyframe"), Key.bKeyframe);
	TestTrue(TEXT("Config included"), Key.bConfigIncluded);
	TestEqual(TEXT("Width"), Key.Width, 1920);
	TestEqual(TEXT("Height"), Key.Height, 1080);
	TestEqual(TEXT("Capture time"), Key.CaptureTimeSec, 12.5);
	TestTrue(TEXT("Data byte-exact"), Key.Data == H264Idr);

	const FO3DVideoAccessUnit KeyWithoutConfig = O3DVideo::MakeAccessUnit(EO3DVideoCodec::H264, true, H264IdrNoParameterSets, 64, 64, 0.0);
	TestTrue(TEXT("A keyframe without parameter sets is still a keyframe"), KeyWithoutConfig.bKeyframe);
	TestFalse(TEXT("but does not claim its config"), KeyWithoutConfig.bConfigIncluded);

	const FO3DVideoAccessUnit Delta = O3DVideo::MakeAccessUnit(EO3DVideoCodec::H264, false, H264Idr, 64, 64, 0.0);
	TestFalse(TEXT("Not a keyframe"), Delta.bKeyframe);
	TestFalse(TEXT("Config is claimed only on keyframes"), Delta.bConfigIncluded);

	const FO3DVideoAccessUnit AV1Key = O3DVideo::MakeAccessUnit(EO3DVideoCodec::AV1, true, AV1Keyframe, 64, 64, 0.0);
	TestTrue(TEXT("AV1 codec"), AV1Key.Codec == EO3DVideoCodec::AV1);
	TestTrue(TEXT("AV1 keyframe carries its sequence header"), AV1Key.bConfigIncluded);
	TestTrue(TEXT("Stream label and subject are the caller's"), AV1Key.StreamLabel.IsEmpty() && AV1Key.SubjectName.IsEmpty());
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FO3DVideoKeyframeIntervalTest, "Open3DBroadcast.Video.AccessUnits.KeyframeIntervalFrames", O3DB_TEST_FLAGS)
bool FO3DVideoKeyframeIntervalTest::RunTest(const FString& Parameters)
{
	TestEqual(TEXT("1 s at 30 fps"), O3DVideo::KeyframeIntervalFrames(1.0, 30.0), 30u);
	TestEqual(TEXT("1 s at 29.97 fps rounds"), O3DVideo::KeyframeIntervalFrames(1.0, 29.97), 30u);
	TestEqual(TEXT("2 s at 60 fps"), O3DVideo::KeyframeIntervalFrames(2.0, 60.0), 120u);
	TestEqual(TEXT("Never below one frame"), O3DVideo::KeyframeIntervalFrames(0.001, 30.0), 1u);
	TestEqual(TEXT("0 s: the encoder's own default"), O3DVideo::KeyframeIntervalFrames(0.0, 30.0), 0u);
	TestEqual(TEXT("No frame rate: the encoder's own default"), O3DVideo::KeyframeIntervalFrames(1.0, 0.0), 0u);
	TestEqual(TEXT("NaN: the encoder's own default"), O3DVideo::KeyframeIntervalFrames(std::numeric_limits<double>::quiet_NaN(), 30.0), 0u);
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FO3DVideoKeyframeScheduleTest, "Open3DBroadcast.Video.AccessUnits.KeyframeSchedule", O3DB_TEST_FLAGS)
bool FO3DVideoKeyframeScheduleTest::RunTest(const FString& Parameters)
{
	const auto Run = [](O3DVideo::FKeyframeSchedule& Schedule, TArray<bool> Requested)
	{
		TArray<int32> Keyframes;
		for (int32 Frame = 0; Frame < Requested.Num(); ++Frame)
		{
			if (Schedule.Next(Requested[Frame]))
			{
				Keyframes.Add(Frame);
			}
		}
		return Keyframes;
	};
	const TArray<bool> NoRequests = { false, false, false, false, false, false, false };

	O3DVideo::FKeyframeSchedule EveryThird(3);
	TestEqual(TEXT("The first frame, then every third"), Run(EveryThird, NoRequests), TArray<int32>{ 0, 3, 6 });

	O3DVideo::FKeyframeSchedule WithRequest(3);
	TestEqual(TEXT("A requested keyframe restarts the count"), Run(WithRequest, { false, false, true, false, false, false, false }), TArray<int32>{ 0, 2, 5 });

	O3DVideo::FKeyframeSchedule OnlyWhenAsked(0);
	TestEqual(TEXT("Interval 0: the first frame and requested ones"), Run(OnlyWhenAsked, { false, false, false, true, false, false, false }), TArray<int32>{ 0, 3 });

	O3DVideo::FKeyframeSchedule Changed(2);
	Run(Changed, { false, false });
	Changed.SetIntervalFrames(4);
	TestEqual(TEXT("A new interval counts from the last keyframe"), Run(Changed, NoRequests), TArray<int32>{ 2, 6 });
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FO3DVideoExtractParameterSetsTest, "Open3DBroadcast.Video.AccessUnits.ExtractH264ParameterSets", O3DB_TEST_FLAGS)
bool FO3DVideoExtractParameterSetsTest::RunTest(const FString& Parameters)
{
	using namespace O3DVideoAccessUnitTests;
	TArray<uint8> Sps;
	TArray<uint8> Pps;
	TestTrue(TEXT("Both found"), O3DVideo::ExtractH264ParameterSets(H264Idr, Sps, Pps));
	TestTrue(TEXT("The SPS without its start code or the next one's leading zero"), Sps == TArray<uint8>({ 0x67, 0x64, 0x00, 0x1F }));
	TestTrue(TEXT("The PPS"), Pps == TArray<uint8>({ 0x68, 0xEE, 0x3C, 0x80 }));

	// Three-byte start codes, trailing_zero_8bits after the SPS, and a second SPS that is ignored.
	const TArray<uint8> Padded = { 0, 0, 1, 0x67, 0x42, 0xC0, 0x1E, 0, 0, 0, 0, 1, 0x68, 0xCE, 0x38, 0x80, 0, 0, 1, 0x67, 0x4D, 0x00, 0x28, 0, 0, 1, 0x65, 0x88 };
	TestTrue(TEXT("Found with padding"), O3DVideo::ExtractH264ParameterSets(Padded, Sps, Pps));
	TestTrue(TEXT("The first SPS, zeros trimmed"), Sps == TArray<uint8>({ 0x67, 0x42, 0xC0, 0x1E }));
	TestTrue(TEXT("Its PPS"), Pps == TArray<uint8>({ 0x68, 0xCE, 0x38, 0x80 }));

	TestFalse(TEXT("An IDR slice alone"), O3DVideo::ExtractH264ParameterSets(H264IdrNoParameterSets, Sps, Pps));
	TestTrue(TEXT("Both outputs emptied"), Sps.Num() == 0 && Pps.Num() == 0);
	TestFalse(TEXT("An SPS without a PPS"), O3DVideo::ExtractH264ParameterSets(H264SpsOnly, Sps, Pps));
	TestTrue(TEXT("The SPS is not handed out alone"), Sps.Num() == 0 && Pps.Num() == 0);
	TestFalse(TEXT("Empty data"), O3DVideo::ExtractH264ParameterSets(TConstArrayView<uint8>(), Sps, Pps));
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FO3DVideoH264CodecStringTest, "Open3DBroadcast.Video.AccessUnits.H264CodecString", O3DB_TEST_FLAGS)
bool FO3DVideoH264CodecStringTest::RunTest(const FString& Parameters)
{
	// profile_idc, constraint flags and level_idc in lowercase hex, as Electra's own demuxers
	// write it (ElectraPlayerRuntime ParserISO13818-1.cpp:2408).
	const TArray<uint8> High40 = { 0x67, 0x64, 0x00, 0x28, 0xAC };
	TestEqual(TEXT("High profile, level 4.0"), O3DVideo::H264CodecString(High40), FString(TEXT("avc1.640028")));
	const TArray<uint8> ConstrainedBaseline = { 0x67, 0x42, 0xC0, 0x1E };
	TestEqual(TEXT("Constrained Baseline, level 3.0"), O3DVideo::H264CodecString(ConstrainedBaseline), FString(TEXT("avc1.42c01e")));
	const TArray<uint8> Pps = { 0x68, 0x64, 0x00, 0x28 };
	TestTrue(TEXT("Not an SPS"), O3DVideo::H264CodecString(Pps).IsEmpty());
	const TArray<uint8> TooShort = { 0x67, 0x64, 0x00 };
	TestTrue(TEXT("Too short"), O3DVideo::H264CodecString(TooShort).IsEmpty());
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FO3DVideoAV1CodecStringTest, "Open3DBroadcast.Video.AccessUnits.AV1CodecString", O3DB_TEST_FLAGS)
bool FO3DVideoAV1CodecStringTest::RunTest(const FString& Parameters)
{
	// Sequence header OBUs written by real encoders (ffmpeg's libaom-av1 and librav1e); ffprobe
	// reads the same profile, level and size from each.
	const TArray<uint8> Main8Bit = { 0x12, 0x00, 0x0A, 0x0A, 0x00, 0x00, 0x00, 0x02, 0xAF, 0xF7, 0x9B, 0x5F, 0x20, 0x08, 0x32, 0x01, 0x10 };
	TestEqual(TEXT("Main, level 2.0, 8-bit, after a temporal delimiter"), O3DVideo::AV1CodecString(Main8Bit), FString(TEXT("av01.0.00M.08")));
	const TArray<uint8> Main10Bit = { 0x0A, 0x0A, 0x00, 0x00, 0x00, 0x02, 0xAF, 0xF7, 0x9B, 0x5F, 0x28, 0x08 };
	TestEqual(TEXT("Main, 10-bit"), O3DVideo::AV1CodecString(Main10Bit), FString(TEXT("av01.0.00M.10")));
	const TArray<uint8> High444 = { 0x0A, 0x0A, 0x20, 0x00, 0x00, 0x02, 0xAF, 0xF7, 0x9B, 0x5F, 0x20, 0x40 };
	TestEqual(TEXT("High profile"), O3DVideo::AV1CodecString(High444), FString(TEXT("av01.1.00M.08")));
	const TArray<uint8> Professional12Bit = { 0x0A, 0x0A, 0x40, 0x00, 0x00, 0x02, 0xAF, 0xF7, 0x9B, 0x5F, 0x2C, 0x44 };
	TestEqual(TEXT("Professional profile, 12-bit"), O3DVideo::AV1CodecString(Professional12Bit), FString(TEXT("av01.2.00M.12")));
	const TArray<uint8> Main1080p = { 0x0A, 0x0B, 0x00, 0x00, 0x00, 0x42, 0xAB, 0xBF, 0xC3, 0x73, 0x2B, 0xE4, 0x01 };
	TestEqual(TEXT("Level 4.0 reads the tier bit"), O3DVideo::AV1CodecString(Main1080p), FString(TEXT("av01.0.08M.08")));
	// The same header with seq_tier[0] set.
	const TArray<uint8> HighTier = { 0x0A, 0x0B, 0x00, 0x00, 0x00, 0x46, 0xAB, 0xBF, 0xC3, 0x73, 0x2B, 0xE4, 0x01 };
	TestEqual(TEXT("High tier"), O3DVideo::AV1CodecString(HighTier), FString(TEXT("av01.0.08H.08")));
	const TArray<uint8> Level31 = { 0x0A, 0x0E, 0x00, 0x00, 0x00, 0xFA, 0xAB, 0xBF, 0xC3, 0x71, 0x08, 0x56, 0x40, 0x80, 0x80, 0x85 };
	TestEqual(TEXT("Level 31 (no level), rav1e"), O3DVideo::AV1CodecString(Level31), FString(TEXT("av01.0.31M.08")));
	// libaom with timing-info=model: timing info, a decoder model and its operating parameters.
	const TArray<uint8> DecoderModel = { 0x0A, 0x1D, 0x04, 0x00, 0x00, 0x00, 0x04, 0x00, 0x00, 0x00, 0x79, 0x78, 0x00, 0x00, 0x00, 0x0A,
		0x53, 0x00, 0x00, 0x03, 0x5F, 0x91, 0x5F, 0x90, 0xBA, 0xAF, 0xF7, 0x9B, 0x5F, 0x20, 0x08 };
	TestEqual(TEXT("Timing info and decoder model skipped"), O3DVideo::AV1CodecString(DecoderModel), FString(TEXT("av01.0.00M.08")));

	using namespace O3DVideoAccessUnitTests;
	TestTrue(TEXT("No sequence header"), O3DVideo::AV1CodecString(AV1DeltaFrame).IsEmpty());
	TestTrue(TEXT("A sequence header too short for its fields"), O3DVideo::AV1CodecString(AV1Keyframe).IsEmpty());
	const TArray<uint8> Truncated = { 0x0A, 0x03, 0x00, 0x00, 0x00 };
	TestTrue(TEXT("Fields past the end of the OBU"), O3DVideo::AV1CodecString(Truncated).IsEmpty());
	TestTrue(TEXT("Empty data"), O3DVideo::AV1CodecString(TConstArrayView<uint8>()).IsEmpty());
	return true;
}

#endif // WITH_DEV_AUTOMATION_TESTS
