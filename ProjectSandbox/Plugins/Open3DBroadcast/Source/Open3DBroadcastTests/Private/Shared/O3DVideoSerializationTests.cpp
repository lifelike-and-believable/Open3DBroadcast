// Copyright 2026 Lifelike & Believable. All Rights Reserved.

// O3DVideoSerialization (ADR 0016 item 3, docs/wire-format.md section 2): the version 1 video
// payload. Round trip, the little-endian header layout, every limit with its reject reason,
// truncation, a writer that refuses what a reader rejects, and the reject counters. Mirrors the
// audio payload tests in O3DSharedParserTests.cpp.

#include "O3DTestHarness.h"

#if WITH_DEV_AUTOMATION_TESTS

#include "Misc/AutomationTest.h"
#include "O3DVideoSerialization.h"

#include <limits>

namespace O3DVideoSerializationTests
{
	FO3DVideoAccessUnit MakeValidVideoAccessUnit()
	{
		FO3DVideoAccessUnit AccessUnit;
		AccessUnit.Codec = EO3DVideoCodec::H264;
		AccessUnit.bKeyframe = true;
		AccessUnit.bConfigIncluded = true;
		AccessUnit.FrameSeq = 0x01020304u;
		AccessUnit.Width = 1920;
		AccessUnit.Height = 1080;
		AccessUnit.CaptureTimeSec = 123.25;
		AccessUnit.Timecode = FQualifiedFrameTime(FFrameTime(FFrameNumber(4321), 0.5f), FFrameRate(30000, 1001));
		AccessUnit.SourceGuid = FGuid(0x11111111u, 0x22222222u, 0x33333333u, 0x44444444u);
		AccessUnit.StreamLabel = TEXT("camera");
		AccessUnit.SubjectName = TEXT("Hero");
		AccessUnit.Data.SetNumUninitialized(100);
		for (int32 Index = 0; Index < AccessUnit.Data.Num(); ++Index)
		{
			AccessUnit.Data[Index] = static_cast<uint8>(Index * 3 + 1);
		}
		return AccessUnit;
	}

	TArray<uint8> MakeValidVideoPayload()
	{
		TArray<uint8> Payload;
		O3DVideo::SerializeVideoPayload(MakeValidVideoAccessUnit(), Payload);
		return Payload;
	}

	template <typename T>
	void PokeVideoField(TArray<uint8>& Payload, int32 Offset, T Value)
	{
		FMemory::Memcpy(Payload.GetData() + Offset, &Value, sizeof(T));
	}

	O3DVideo::EVideoParseError ParseVideoError(const TArray<uint8>& Payload)
	{
		FO3DVideoAccessUnit Out;
		O3DVideo::EVideoParseError Error = O3DVideo::EVideoParseError::None;
		O3DVideo::DeserializeVideoPayload(Payload.GetData(), Payload.Num(), Out, &Error);
		return Error;
	}
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FO3DVideoPayloadRoundTripTest, "Open3DBroadcast.Shared.Parsers.VideoPayload.RoundTrip", O3DB_TEST_FLAGS)
bool FO3DVideoPayloadRoundTripTest::RunTest(const FString& Parameters)
{
	using namespace O3DVideoSerializationTests;
	for (const EO3DVideoCodec Codec : { EO3DVideoCodec::H264, EO3DVideoCodec::AV1, EO3DVideoCodec::VP8, EO3DVideoCodec::VP9 })
	{
		FO3DVideoAccessUnit In = MakeValidVideoAccessUnit();
		In.Codec = Codec;
		TArray<uint8> Payload;
		if (!TestTrue(TEXT("Serialize"), O3DVideo::SerializeVideoPayload(In, Payload)))
		{
			return false;
		}
		TestEqual(TEXT("Size: header, names, data"), Payload.Num(), O3DVideo::PayloadHeaderBytes + 6 + 4 + 100);

		FO3DVideoAccessUnit Out;
		O3DVideo::EVideoParseError Error = O3DVideo::EVideoParseError::BadVersion;
		if (!TestTrue(TEXT("Deserialize"), O3DVideo::DeserializeVideoPayload(Payload.GetData(), Payload.Num(), Out, &Error)))
		{
			return false;
		}
		TestTrue(TEXT("No error"), Error == O3DVideo::EVideoParseError::None);
		TestTrue(TEXT("Codec"), Out.Codec == Codec);
		TestTrue(TEXT("Keyframe"), Out.bKeyframe);
		TestTrue(TEXT("Config included"), Out.bConfigIncluded);
		TestEqual(TEXT("Frame seq"), Out.FrameSeq, In.FrameSeq);
		TestEqual(TEXT("Width"), Out.Width, 1920);
		TestEqual(TEXT("Height"), Out.Height, 1080);
		TestEqual(TEXT("Capture time"), Out.CaptureTimeSec, 123.25);
		if (TestTrue(TEXT("Timecode present"), Out.Timecode.IsSet()))
		{
			TestEqual(TEXT("Timecode frame"), Out.Timecode->Time.GetFrame().Value, 4321);
			TestEqual(TEXT("Timecode subframe"), Out.Timecode->Time.GetSubFrame(), 0.5f);
			TestTrue(TEXT("Timecode rate"), Out.Timecode->Rate == FFrameRate(30000, 1001));
		}
		TestEqual(TEXT("Source GUID"), Out.SourceGuid, In.SourceGuid);
		TestEqual(TEXT("Stream label"), Out.StreamLabel, In.StreamLabel);
		TestEqual(TEXT("Subject"), Out.SubjectName, In.SubjectName);
		TestTrue(TEXT("Data byte-exact"), Out.Data == In.Data);
	}

	// A delta frame with no names and no timecode.
	FO3DVideoAccessUnit Bare = MakeValidVideoAccessUnit();
	Bare.bKeyframe = false;
	Bare.bConfigIncluded = false;
	Bare.Timecode.Reset();
	Bare.StreamLabel.Reset();
	Bare.SubjectName.Reset();
	TArray<uint8> Payload;
	TestTrue(TEXT("Serialize the bare access unit"), O3DVideo::SerializeVideoPayload(Bare, Payload));
	FO3DVideoAccessUnit Out;
	TestTrue(TEXT("Deserialize the bare access unit"), O3DVideo::DeserializeVideoPayload(Payload.GetData(), Payload.Num(), Out));
	TestFalse(TEXT("Not a keyframe"), Out.bKeyframe);
	TestFalse(TEXT("No timecode"), Out.Timecode.IsSet());
	TestTrue(TEXT("Empty names"), Out.StreamLabel.IsEmpty() && Out.SubjectName.IsEmpty());
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FO3DVideoPayloadLayoutTest, "Open3DBroadcast.Shared.Parsers.VideoPayload.LittleEndianLayout", O3DB_TEST_FLAGS)
bool FO3DVideoPayloadLayoutTest::RunTest(const FString& Parameters)
{
	using namespace O3DVideoSerializationTests;
	const TArray<uint8> P = MakeValidVideoPayload();
	if (!TestEqual(TEXT("Size"), P.Num(), 170))
	{
		return false;
	}
	TestEqual(TEXT("0: version"), P[0], static_cast<uint8>(1));
	TestEqual(TEXT("1: flags keyframe | config | timecode"), P[1], static_cast<uint8>(0x07));
	TestEqual(TEXT("2: codec H.264"), P[2], static_cast<uint8>(4));
	TestEqual(TEXT("3: reserved"), P[3], static_cast<uint8>(0));
	TestTrue(TEXT("4: frame seq, little-endian"), P[4] == 0x04 && P[5] == 0x03 && P[6] == 0x02 && P[7] == 0x01);
	double Timestamp = 0.0;
	FMemory::Memcpy(&Timestamp, P.GetData() + 8, 8);
	TestEqual(TEXT("8: capture time, f64"), Timestamp, 123.25);
	TestTrue(TEXT("16: width 1920 = 0x0780"), P[16] == 0x80 && P[17] == 0x07);
	TestTrue(TEXT("18: height 1080 = 0x0438"), P[18] == 0x38 && P[19] == 0x04);
	TestTrue(TEXT("20: timecode frame 4321 = 0x10E1"), P[20] == 0xE1 && P[21] == 0x10 && P[22] == 0 && P[23] == 0);
	float Subframe = 0.0f;
	FMemory::Memcpy(&Subframe, P.GetData() + 24, 4);
	TestEqual(TEXT("24: subframe, f32"), Subframe, 0.5f);
	TestTrue(TEXT("28: rate numerator 30000 = 0x7530"), P[28] == 0x30 && P[29] == 0x75 && P[30] == 0 && P[31] == 0);
	TestTrue(TEXT("32: rate denominator 1001 = 0x03E9"), P[32] == 0xE9 && P[33] == 0x03 && P[34] == 0 && P[35] == 0);
	TestTrue(TEXT("36: GUID A"), P[36] == 0x11 && P[39] == 0x11);
	TestTrue(TEXT("48: GUID D"), P[48] == 0x44 && P[51] == 0x44);
	TestTrue(TEXT("52: label size 6"), P[52] == 6 && P[53] == 0);
	TestTrue(TEXT("54: subject size 4"), P[54] == 4 && P[55] == 0);
	TestTrue(TEXT("56: access unit size 100"), P[56] == 100 && P[57] == 0 && P[58] == 0 && P[59] == 0);
	TestTrue(TEXT("60: label bytes"), FMemory::Memcmp(P.GetData() + 60, "camera", 6) == 0);
	TestTrue(TEXT("66: subject bytes"), FMemory::Memcmp(P.GetData() + 66, "Hero", 4) == 0);
	TestTrue(TEXT("70: access unit bytes"), P[70] == 1 && P[71] == 4 && P[169] == static_cast<uint8>(99 * 3 + 1));
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FO3DVideoPayloadLimitsTest, "Open3DBroadcast.Shared.Parsers.VideoPayload.RejectsEachLimitWithItsReason", O3DB_TEST_FLAGS)
bool FO3DVideoPayloadLimitsTest::RunTest(const FString& Parameters)
{
	using namespace O3DVideoSerializationTests;
	using O3DVideo::EVideoParseError;
	const TArray<uint8> Valid = MakeValidVideoPayload();
	TestTrue(TEXT("The valid payload parses"), ParseVideoError(Valid) == EVideoParseError::None);

	auto Expect = [this](const TCHAR* What, const TArray<uint8>& Payload, EVideoParseError Expected)
	{
		const EVideoParseError Got = ParseVideoError(Payload);
		TestEqual(What, static_cast<int32>(Got), static_cast<int32>(Expected));
	};

	TArray<uint8> P = Valid; P[0] = 0; Expect(TEXT("Version 0"), P, EVideoParseError::BadVersion);
	P = Valid; P[0] = 2; Expect(TEXT("Version 2"), P, EVideoParseError::BadVersion);
	P = Valid; P[1] = 0x08 | 0x01; Expect(TEXT("A reserved flag bit"), P, EVideoParseError::BadFlags);
	P = Valid; P[1] = 0x02; Expect(TEXT("Config included without keyframe"), P, EVideoParseError::BadFlags);
	P = Valid; P[2] = 3; Expect(TEXT("Codec 3 (Opus, not video)"), P, EVideoParseError::BadCodec);
	P = Valid; P[2] = 8; Expect(TEXT("Codec 8"), P, EVideoParseError::BadCodec);
	P = Valid; P[3] = 1; Expect(TEXT("Reserved byte set"), P, EVideoParseError::BadReserved);
	P = Valid; PokeVideoField<uint16>(P, 16, 0); Expect(TEXT("Width 0"), P, EVideoParseError::BadDimensions);
	P = Valid; PokeVideoField<uint16>(P, 18, static_cast<uint16>(O3DVideo::MaxDimension + 1)); Expect(TEXT("Height over the limit"), P, EVideoParseError::BadDimensions);
	P = Valid; PokeVideoField<uint16>(P, 16, static_cast<uint16>(O3DVideo::MaxDimension));
	PokeVideoField<uint16>(P, 18, static_cast<uint16>(O3DVideo::MaxDimension)); Expect(TEXT("The largest dimensions"), P, EVideoParseError::None);
	P = Valid; PokeVideoField<double>(P, 8, std::numeric_limits<double>::quiet_NaN()); Expect(TEXT("NaN timestamp"), P, EVideoParseError::BadTimestamp);
	P = Valid; PokeVideoField<double>(P, 8, std::numeric_limits<double>::infinity()); Expect(TEXT("Infinite timestamp"), P, EVideoParseError::BadTimestamp);

	// A label of MaxNameBytes + 1 bytes, present in full so the size check is not a truncation.
	P = Valid;
	PokeVideoField<uint16>(P, 52, static_cast<uint16>(O3DVideo::MaxNameBytes + 1));
	P.InsertZeroed(60, O3DVideo::MaxNameBytes + 1 - 6);
	Expect(TEXT("Label too long"), P, EVideoParseError::NameTooLong);
	P = Valid;
	PokeVideoField<uint16>(P, 52, static_cast<uint16>(O3DVideo::MaxNameBytes));
	P.InsertZeroed(60, O3DVideo::MaxNameBytes - 6);
	Expect(TEXT("A label of MaxNameBytes"), P, EVideoParseError::None);
	P = Valid;
	PokeVideoField<uint16>(P, 54, static_cast<uint16>(O3DVideo::MaxNameBytes + 1));
	P.InsertZeroed(66, O3DVideo::MaxNameBytes + 1 - 4);
	Expect(TEXT("Subject too long"), P, EVideoParseError::NameTooLong);

	P = Valid; PokeVideoField<uint32>(P, 56, 0); P.SetNum(70); Expect(TEXT("Empty access unit"), P, EVideoParseError::BadAccessUnitSize);
	P = Valid;
	PokeVideoField<uint32>(P, 56, static_cast<uint32>(O3DVideo::MaxAccessUnitBytes + 1));
	P.SetNumZeroed(70 + O3DVideo::MaxAccessUnitBytes + 1);
	Expect(TEXT("Access unit over the limit"), P, EVideoParseError::BadAccessUnitSize);
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FO3DVideoPayloadTruncationTest, "Open3DBroadcast.Shared.Parsers.VideoPayload.Truncation", O3DB_TEST_FLAGS)
bool FO3DVideoPayloadTruncationTest::RunTest(const FString& Parameters)
{
	using namespace O3DVideoSerializationTests;
	const TArray<uint8> Valid = MakeValidVideoPayload();
	FO3DVideoAccessUnit Out;
	O3DVideo::EVideoParseError Error = O3DVideo::EVideoParseError::None;
	TestFalse(TEXT("Null buffer"), O3DVideo::DeserializeVideoPayload(nullptr, 100, Out, &Error));
	TestTrue(TEXT("...is Truncated"), Error == O3DVideo::EVideoParseError::Truncated);

	int32 Wrong = 0;
	for (int32 Size = 0; Size < Valid.Num(); ++Size)
	{
		Error = O3DVideo::EVideoParseError::None;
		if (O3DVideo::DeserializeVideoPayload(Valid.GetData(), Size, Out, &Error) || Error != O3DVideo::EVideoParseError::Truncated)
		{
			++Wrong;
		}
	}
	TestEqual(TEXT("Every prefix of a valid payload is Truncated"), Wrong, 0);

	// Bytes after the access unit are not read.
	TArray<uint8> Longer = Valid;
	Longer.Add(0xEE);
	TestTrue(TEXT("Trailing bytes are ignored"), O3DVideo::DeserializeVideoPayload(Longer.GetData(), Longer.Num(), Out) && Out.Data.Num() == 100);
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FO3DVideoPayloadWriterRefusesTest, "Open3DBroadcast.Shared.Parsers.VideoPayload.WriterRefusesWhatReaderRejects", O3DB_TEST_FLAGS)
bool FO3DVideoPayloadWriterRefusesTest::RunTest(const FString& Parameters)
{
	using namespace O3DVideoSerializationTests;
	using O3DVideo::EVideoParseError;

	auto Expect = [this](const TCHAR* What, const FO3DVideoAccessUnit& AccessUnit, EVideoParseError Expected)
	{
		TArray<uint8> Payload;
		EVideoParseError Error = EVideoParseError::None;
		TestFalse(What, O3DVideo::SerializeVideoPayload(AccessUnit, Payload, &Error));
		TestEqual(What, static_cast<int32>(Error), static_cast<int32>(Expected));
	};

	FO3DVideoAccessUnit A = MakeValidVideoAccessUnit(); A.bKeyframe = false; Expect(TEXT("Config included without keyframe"), A, EVideoParseError::BadFlags);
	A = MakeValidVideoAccessUnit(); A.Codec = static_cast<EO3DVideoCodec>(3); Expect(TEXT("Not a video codec"), A, EVideoParseError::BadCodec);
	A = MakeValidVideoAccessUnit(); A.Width = 0; Expect(TEXT("Width 0"), A, EVideoParseError::BadDimensions);
	A = MakeValidVideoAccessUnit(); A.Height = O3DVideo::MaxDimension + 1; Expect(TEXT("Height over the limit"), A, EVideoParseError::BadDimensions);
	A = MakeValidVideoAccessUnit(); A.Width = 70000; Expect(TEXT("Width that does not fit 16 bits"), A, EVideoParseError::BadDimensions);
	A = MakeValidVideoAccessUnit(); A.CaptureTimeSec = std::numeric_limits<double>::quiet_NaN(); Expect(TEXT("NaN timestamp"), A, EVideoParseError::BadTimestamp);
	A = MakeValidVideoAccessUnit(); A.StreamLabel = FString::ChrN(O3DVideo::MaxNameBytes + 1, TEXT('x')); Expect(TEXT("Label too long"), A, EVideoParseError::NameTooLong);
	// Two UTF-8 bytes per character: the limit is in bytes, not characters.
	A = MakeValidVideoAccessUnit(); A.SubjectName = FString::ChrN(O3DVideo::MaxNameBytes / 2 + 1, TEXT('é')); Expect(TEXT("Subject too long in UTF-8 bytes"), A, EVideoParseError::NameTooLong);
	A = MakeValidVideoAccessUnit(); A.Data.Reset(); Expect(TEXT("Empty access unit"), A, EVideoParseError::BadAccessUnitSize);
	A = MakeValidVideoAccessUnit(); A.Data.SetNumZeroed(O3DVideo::MaxAccessUnitBytes + 1); Expect(TEXT("Access unit over the limit"), A, EVideoParseError::BadAccessUnitSize);

	// The largest accepted values are written and read back.
	A = MakeValidVideoAccessUnit();
	A.Width = O3DVideo::MaxDimension;
	A.Height = O3DVideo::MaxDimension;
	A.StreamLabel = FString::ChrN(O3DVideo::MaxNameBytes, TEXT('x'));
	TArray<uint8> Payload;
	FO3DVideoAccessUnit Out;
	TestTrue(TEXT("The limits themselves are accepted"), O3DVideo::SerializeVideoPayload(A, Payload)
		&& O3DVideo::DeserializeVideoPayload(Payload.GetData(), Payload.Num(), Out) && Out.Width == O3DVideo::MaxDimension && Out.StreamLabel == A.StreamLabel);
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FO3DVideoPayloadTimecodeTest, "Open3DBroadcast.Shared.Parsers.VideoPayload.InvalidTimecodeIsAbsent", O3DB_TEST_FLAGS)
bool FO3DVideoPayloadTimecodeTest::RunTest(const FString& Parameters)
{
	using namespace O3DVideoSerializationTests;
	// Writer: a rate with a zero denominator is not a valid scene time, so no timecode is written.
	FO3DVideoAccessUnit In = MakeValidVideoAccessUnit();
	In.Timecode = FQualifiedFrameTime(FFrameTime(FFrameNumber(10)), FFrameRate(30, 0));
	TArray<uint8> Payload;
	if (!TestTrue(TEXT("Serialize"), O3DVideo::SerializeVideoPayload(In, Payload)))
	{
		return false;
	}
	TestEqual(TEXT("No timecode flag"), Payload[1] & O3DVideo::FlagTimecodePresent, 0);
	TestTrue(TEXT("Timecode fields left zero"), Payload[20] == 0 && Payload[28] == 0 && Payload[32] == 0);

	// Reader: the flag with an invalid timecode still yields the access unit, without a timecode.
	Payload[1] |= O3DVideo::FlagTimecodePresent;
	FO3DVideoAccessUnit Out;
	TestTrue(TEXT("Still parses"), O3DVideo::DeserializeVideoPayload(Payload.GetData(), Payload.Num(), Out));
	TestFalse(TEXT("The timecode is absent"), Out.Timecode.IsSet());
	TestTrue(TEXT("The access unit is intact"), Out.Data == In.Data);

	const TArray<uint8> Valid = MakeValidVideoPayload();
	for (const float Subframe : { -0.25f, 1.0f, std::numeric_limits<float>::quiet_NaN() })
	{
		TArray<uint8> P = Valid;
		PokeVideoField<float>(P, 24, Subframe);
		TestTrue(TEXT("Bad subframe still parses"), O3DVideo::DeserializeVideoPayload(P.GetData(), P.Num(), Out) && !Out.Timecode.IsSet());
	}
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FO3DVideoPayloadRejectCountsTest, "Open3DBroadcast.Shared.Parsers.VideoPayload.RejectCountsByReason", O3DB_TEST_FLAGS)
bool FO3DVideoPayloadRejectCountsTest::RunTest(const FString& Parameters)
{
	using O3DVideo::EVideoParseError;
	O3DVideo::FParseRejectCounts Counts;
	TestEqual(TEXT("Starts empty"), Counts.GetTotal(), static_cast<int64>(0));
	Counts.Record(EVideoParseError::Truncated);
	Counts.Record(EVideoParseError::Truncated);
	Counts.Record(EVideoParseError::BadAccessUnitSize);
	Counts.Record(EVideoParseError::None);
	TestEqual(TEXT("Truncated"), Counts.Get(EVideoParseError::Truncated), static_cast<int64>(2));
	TestEqual(TEXT("The last reason"), Counts.Get(EVideoParseError::BadAccessUnitSize), static_cast<int64>(1));
	TestEqual(TEXT("None is not a reject"), Counts.Get(EVideoParseError::None), static_cast<int64>(0));
	TestEqual(TEXT("Total"), Counts.GetTotal(), static_cast<int64>(3));
	return true;
}

#endif // WITH_DEV_AUTOMATION_TESTS
