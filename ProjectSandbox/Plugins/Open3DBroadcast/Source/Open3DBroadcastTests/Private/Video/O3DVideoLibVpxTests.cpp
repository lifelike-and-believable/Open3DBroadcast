// Copyright 2026 Lifelike & Believable. All Rights Reserved.

// VP8 and VP9 through the engine's libvpx (ADR 0016 items 7 and 10, WP-VC2), for real: libvpx
// runs on the CPU, so these need no GPU. The encoders and decoders come from the factories the
// module registers on the default context, as the capture and display components get them. The
// bitstream checks follow RFC 6386 section 9.1 (VP8 frame tag and start code) and the VP9
// bitstream specification section 6.2 (frame marker, frame type, sync code).

#include "O3DTestHarness.h"

#if WITH_DEV_AUTOMATION_TESTS

#include "Misc/AutomationTest.h"
#include "O3DRuntimeContext.h"
#include "O3DVideoDecoder.h"
#include "O3DVideoDecodingSink.h"
#include "O3DVideoEncoder.h"
#include "O3DVideoPixels.h"
#include "Testing/O3DVideoTesting.h"

namespace O3DVideoLibVpxTests
{
	/** Not a multiple of 16, so libvpx pads to whole macroblocks and the decoder crops back. */
	constexpr int32 Width = 66;
	constexpr int32 Height = 50;

	/** A smooth gradient with a square that moves with Index, so frames differ. */
	FO3DVideoFrame MakeFrame(int32 Index)
	{
		FO3DVideoFrame Frame;
		Frame.Storage = EO3DVideoFrameStorage::CpuBgra;
		Frame.Width = Width;
		Frame.Height = Height;
		Frame.StrideBytes = Width * 4;
		Frame.Bgra.SetNumUninitialized(Frame.StrideBytes * Height);
		for (int32 Row = 0; Row < Height; ++Row)
		{
			for (int32 Column = 0; Column < Width; ++Column)
			{
				uint8* Pixel = Frame.Bgra.GetData() + Row * Frame.StrideBytes + Column * 4;
				const bool bSquare = Column >= 8 + 2 * Index && Column < 24 + 2 * Index && Row >= 16 && Row < 32;
				Pixel[0] = static_cast<uint8>(bSquare ? 40 : 60 + Row * 2);
				Pixel[1] = static_cast<uint8>(bSquare ? 200 : 40 + Column * 2);
				Pixel[2] = static_cast<uint8>(bSquare ? 220 : 180 - Column);
				Pixel[3] = 255;
			}
		}
		return Frame;
	}

	TUniquePtr<IO3DVideoEncoder> CreateEncoder(FAutomationTestBase& Test, EO3DVideoCodec Codec)
	{
		const TSharedPtr<IO3DVideoEncoderFactory, ESPMode::ThreadSafe> Factory = FO3DRuntimeContext::Default()->GetVideoEncoderFactory();
		if (!Test.TestTrue(TEXT("An encoder factory on the default context"), Factory.IsValid()))
		{
			return nullptr;
		}
		FO3DVideoEncoderConfig Config;
		Config.Codec = Codec;
		Config.Width = Width;
		Config.Height = Height;
		Config.FrameRate = 30.0;
		// Ample for 66x50, so the round trip measures the conversions rather than the rate control.
		Config.BitrateBps = 4000000;
		Config.KeyframeIntervalSec = 1.0;
		TUniquePtr<IO3DVideoEncoder> Encoder = Factory->Create(Config);
		if (!Test.TestTrue(TEXT("The factory creates an encoder"), Encoder.IsValid())
			|| !Test.TestTrue(TEXT("It initializes"), Encoder->Initialize(Config)))
		{
			return nullptr;
		}
		Test.TestTrue(TEXT("Backed by LibVpx"), Encoder->GetBackend() == EO3DVideoEncoderBackend::LibVpx);
		return Encoder;
	}

	/** Encodes frame Index; the one access unit libvpx gives for it, or none (logged as a failure). */
	TOptional<FO3DVideoAccessUnit> EncodeOne(FAutomationTestBase& Test, IO3DVideoEncoder& Encoder, int32 Index)
	{
		TArray<FO3DVideoAccessUnit> AccessUnits;
		if (!Test.TestTrue(FString::Printf(TEXT("Frame %d encodes"), Index), Encoder.Encode(MakeFrame(Index), Index, AccessUnits))
			|| !Test.TestEqual(FString::Printf(TEXT("Frame %d gives one access unit"), Index), AccessUnits.Num(), 1))
		{
			return {};
		}
		return MoveTemp(AccessUnits[0]);
	}

	bool IsVP8Keyframe(const TArray<uint8>& Data)
	{
		// The frame tag's lowest bit is 0 on a key frame, which then carries the start code.
		return Data.Num() >= 10 && (Data[0] & 0x01) == 0 && Data[3] == 0x9D && Data[4] == 0x01 && Data[5] == 0x2A;
	}

	bool IsVP9Keyframe(const TArray<uint8>& Data)
	{
		// Profile 0: frame marker 0b10, profile bits, show_existing_frame, then frame_type (0: key)
		// in bit 2; a key frame's sync code follows in the next three bytes.
		return Data.Num() >= 4 && (Data[0] & 0xC0) == 0x80 && (Data[0] & 0x04) == 0
			&& Data[1] == 0x49 && Data[2] == 0x83 && Data[3] == 0x42;
	}

	void TestStartsWithKeyframe(FAutomationTestBase& Test, EO3DVideoCodec Codec, bool (*IsKeyframe)(const TArray<uint8>&))
	{
		const TUniquePtr<IO3DVideoEncoder> Encoder = CreateEncoder(Test, Codec);
		if (!Encoder.IsValid())
		{
			return;
		}
		const TOptional<FO3DVideoAccessUnit> First = EncodeOne(Test, *Encoder, 0);
		if (First.IsSet())
		{
			Test.TestTrue(TEXT("The codec is set"), First->Codec == Codec);
			Test.TestTrue(TEXT("The first frame is a keyframe"), First->bKeyframe);
			Test.TestTrue(TEXT("And its bitstream says so"), IsKeyframe(First->Data));
			Test.TestFalse(TEXT("No separate configuration in VP8 and VP9 (ADR 0016 item 3)"), First->bConfigIncluded);
			Test.TestTrue(TEXT("Size and capture time"), First->Width == Width && First->Height == Height && First->CaptureTimeSec == 0.0);
		}
		const TOptional<FO3DVideoAccessUnit> Second = EncodeOne(Test, *Encoder, 1);
		if (Second.IsSet())
		{
			Test.TestFalse(TEXT("The second is not"), Second->bKeyframe || IsKeyframe(Second->Data));
		}
		Encoder->RequestKeyframe();
		const TOptional<FO3DVideoAccessUnit> Third = EncodeOne(Test, *Encoder, 2);
		if (Third.IsSet())
		{
			Test.TestTrue(TEXT("A requested keyframe comes on the next frame"), Third->bKeyframe && IsKeyframe(Third->Data));
		}

		FO3DVideoFrame Gpu;
		Gpu.Width = Width;
		Gpu.Height = Height;
		TArray<FO3DVideoAccessUnit> Ignored;
		Test.TestFalse(TEXT("GPU frames are refused"), Encoder->Encode(Gpu, 3.0, Ignored));
	}

	/** Mean absolute difference of two planes of the same size. */
	double MeanAbsDiff(TConstArrayView<uint8> A, TConstArrayView<uint8> B)
	{
		if (A.Num() != B.Num() || A.Num() == 0)
		{
			return 255.0;
		}
		int64 Sum = 0;
		for (int32 Index = 0; Index < A.Num(); ++Index)
		{
			Sum += FMath::Abs(static_cast<int32>(A[Index]) - static_cast<int32>(B[Index]));
		}
		return static_cast<double>(Sum) / A.Num();
	}

	void TestRoundTrip(FAutomationTestBase& Test, EO3DVideoCodec Codec)
	{
		const TUniquePtr<IO3DVideoEncoder> Encoder = CreateEncoder(Test, Codec);
		const TSharedPtr<IO3DVideoDecoderFactory, ESPMode::ThreadSafe> DecoderFactory = FO3DRuntimeContext::Default()->GetVideoDecoderFactory();
		if (!Encoder.IsValid() || !Test.TestTrue(TEXT("A decoder factory on the default context"), DecoderFactory.IsValid()))
		{
			return;
		}
		const TUniquePtr<IO3DVideoDecoder> Decoder = DecoderFactory->Create(Codec, EO3DVideoDecodeOutput::CpuI420);
		if (!Test.TestTrue(TEXT("The factory creates a decoder"), Decoder.IsValid()) || !Test.TestTrue(TEXT("It initializes"), Decoder->Initialize()))
		{
			return;
		}

		constexpr int32 Frames = 5;
		// libvpx at this rate stays within a few levels of the source; a wrong plane order,
		// stride or colour matrix is off by tens.
		constexpr double Tolerance = 4.0;
		int32 Decoded = 0;
		for (int32 Index = 0; Index < Frames; ++Index)
		{
			TOptional<FO3DVideoAccessUnit> AccessUnit = EncodeOne(Test, *Encoder, Index);
			if (!AccessUnit.IsSet())
			{
				return;
			}
			AccessUnit->StreamLabel = TEXT("cam");
			AccessUnit->SubjectName = TEXT("Hero");
			TArray<FO3DDecodedVideoFrame> Out;
			if (!Test.TestTrue(FString::Printf(TEXT("Frame %d decodes"), Index), Decoder->Decode(*AccessUnit, Out))
				|| !Test.TestEqual(FString::Printf(TEXT("Frame %d gives one picture"), Index), Out.Num(), 1))
			{
				return;
			}
			const FO3DDecodedVideoFrame& Picture = Out[0];
			Test.TestTrue(TEXT("I420 at the display size"), Picture.Format == EO3DDecodedVideoFormat::I420 && Picture.Width == Width && Picture.Height == Height);
			Test.TestTrue(TEXT("Carries the access unit's label, subject and capture time"),
				Picture.StreamLabel == TEXT("cam") && Picture.SubjectName == TEXT("Hero") && Picture.CaptureTimeSec == Index);

			TArray<uint8> Source;
			O3DVideo::BgraToI420(MakeFrame(Index), Source);
			const int32 LumaBytes = Width * Height;
			const int32 ChromaBytes = ((Width + 1) / 2) * ((Height + 1) / 2);
			const TConstArrayView<uint8> SourceView(Source);
			const double ErrorY = MeanAbsDiff(Picture.PlaneY, SourceView.Slice(0, LumaBytes));
			const double ErrorU = MeanAbsDiff(Picture.PlaneU, SourceView.Slice(LumaBytes, ChromaBytes));
			const double ErrorV = MeanAbsDiff(Picture.PlaneV, SourceView.Slice(LumaBytes + ChromaBytes, ChromaBytes));
			Test.TestTrue(FString::Printf(TEXT("Frame %d within %.0f levels: Y %.2f, U %.2f, V %.2f"), Index, Tolerance, ErrorY, ErrorU, ErrorV),
				ErrorY <= Tolerance && ErrorU <= Tolerance && ErrorV <= Tolerance);
			++Decoded;
		}
		Test.TestEqual(TEXT("Every frame decoded"), Decoded, Frames);
		TArray<FO3DDecodedVideoFrame> Late;
		Test.TestTrue(TEXT("Nothing held back"), Decoder->PollFrames(Late) && Late.Num() == 0);
	}

	/** Stands in for FO3DRemoteVideoMailbox: keeps every frame. */
	class FFakeDisplay final : public IO3DReceiverVideoSink
	{
	public:
		virtual void SubmitDecodedFrame(FO3DDecodedVideoFrame&& Frame) override { Frames.Add(MoveTemp(Frame)); }

		TArray<FO3DDecodedVideoFrame> Frames;
	};
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FO3DVideoLibVpxVP8KeyframeTest, "Open3DBroadcast.Video.LibVpx.VP8StartsWithKeyframe", O3DB_TEST_FLAGS)
bool FO3DVideoLibVpxVP8KeyframeTest::RunTest(const FString& Parameters)
{
	O3DVideoLibVpxTests::TestStartsWithKeyframe(*this, EO3DVideoCodec::VP8, &O3DVideoLibVpxTests::IsVP8Keyframe);
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FO3DVideoLibVpxVP9KeyframeTest, "Open3DBroadcast.Video.LibVpx.VP9StartsWithKeyframe", O3DB_TEST_FLAGS)
bool FO3DVideoLibVpxVP9KeyframeTest::RunTest(const FString& Parameters)
{
	O3DVideoLibVpxTests::TestStartsWithKeyframe(*this, EO3DVideoCodec::VP9, &O3DVideoLibVpxTests::IsVP9Keyframe);
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FO3DVideoLibVpxVP8RoundTripTest, "Open3DBroadcast.Video.LibVpx.VP8RoundTrip", O3DB_TEST_FLAGS)
bool FO3DVideoLibVpxVP8RoundTripTest::RunTest(const FString& Parameters)
{
	O3DVideoLibVpxTests::TestRoundTrip(*this, EO3DVideoCodec::VP8);
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FO3DVideoLibVpxVP9RoundTripTest, "Open3DBroadcast.Video.LibVpx.VP9RoundTrip", O3DB_TEST_FLAGS)
bool FO3DVideoLibVpxVP9RoundTripTest::RunTest(const FString& Parameters)
{
	O3DVideoLibVpxTests::TestRoundTrip(*this, EO3DVideoCodec::VP9);
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FO3DVideoLibVpxDecodingSinkTest, "Open3DBroadcast.Video.LibVpx.DecodingSinkShowsVP8Stream", O3DB_TEST_FLAGS)
bool FO3DVideoLibVpxDecodingSinkTest::RunTest(const FString& Parameters)
{
	using namespace O3DVideoLibVpxTests;
	const TUniquePtr<IO3DVideoEncoder> Encoder = CreateEncoder(*this, EO3DVideoCodec::VP8);
	const TSharedPtr<IO3DVideoDecoderFactory, ESPMode::ThreadSafe> DecoderFactory = FO3DRuntimeContext::Default()->GetVideoDecoderFactory();
	if (!Encoder.IsValid() || !TestTrue(TEXT("A decoder factory on the default context"), DecoderFactory.IsValid()))
	{
		return false;
	}
	const TSharedRef<FFakeDisplay, ESPMode::ThreadSafe> Display = MakeShared<FFakeDisplay, ESPMode::ThreadSafe>();
	const TSharedRef<FO3DVideoDecodingSink, ESPMode::ThreadSafe> Sink = MakeShared<FO3DVideoDecodingSink, ESPMode::ThreadSafe>(
		DecoderFactory.ToSharedRef(), Display, FO3DVideoDecodingSettings());

	// The access units as the MoQ reader hands them over: numbered per stream, the second and
	// third arriving swapped, so the gate puts them back in order before libvpx sees them.
	TArray<FO3DVideoAccessUnit> AccessUnits;
	for (int32 Index = 0; Index < 4; ++Index)
	{
		TOptional<FO3DVideoAccessUnit> AccessUnit = EncodeOne(*this, *Encoder, Index);
		if (!AccessUnit.IsSet())
		{
			return false;
		}
		AccessUnit->FrameSeq = static_cast<uint32>(Index);
		AccessUnit->SourceGuid = FGuid(1, 2, 3, 4);
		AccessUnit->StreamLabel = TEXT("cam");
		AccessUnits.Add(MoveTemp(AccessUnit.GetValue()));
	}
	AccessUnits.Swap(1, 2);
	for (FO3DVideoAccessUnit& AccessUnit : AccessUnits)
	{
		Sink->SubmitAccessUnit(MoveTemp(AccessUnit));
	}
	FO3DVideoDecodingSinkTestAccess::ProcessPending(*Sink, 0.0);

	if (TestEqual(TEXT("Every access unit reaches the display"), Display->Frames.Num(), 4))
	{
		for (int32 Index = 0; Index < 4; ++Index)
		{
			TestEqual(TEXT("In capture order"), Display->Frames[Index].CaptureTimeSec, static_cast<double>(Index));
		}
	}
	const FO3DVideoDecodingStats Stats = Sink->GetStats();
	TestEqual(TEXT("No decode errors"), Stats.DecodeErrors, static_cast<int64>(0));
	TestEqual(TEXT("A decoder was found"), Stats.NoDecoder, static_cast<int64>(0));
	Sink->Stop();
	return true;
}

#endif // WITH_DEV_AUTOMATION_TESTS
