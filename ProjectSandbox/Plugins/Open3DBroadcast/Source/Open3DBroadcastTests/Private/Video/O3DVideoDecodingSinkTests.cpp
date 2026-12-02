// Copyright 2026 Lifelike & Believable. All Rights Reserved.

// Open3DVideo's decode path without a GPU (ADR 0016 item 10, WP-V4): the decoding sink driven
// through FO3DVideoDecodingSinkTestAccess with a fake decoder factory and a fake display sink,
// and the decoder factory the module registers.

#include "O3DTestHarness.h"

#if WITH_DEV_AUTOMATION_TESTS

#include "Misc/AutomationTest.h"
#include "Modules/ModuleManager.h"
#include "O3DRuntimeContext.h"
#include "O3DVideoDecoderBackends.h"
#include "O3DVideoDecodingSink.h"
#include "Testing/O3DVideoTesting.h"

namespace O3DVideoDecodingSinkTests
{
	/** What the fake decoders did; shared so a test sees decoders the sink created and owns. */
	struct FFakeDecoderLog
	{
		int32 Creates = 0;
		int32 Decodes = 0;
		TArray<EO3DVideoDecodeOutput> Outputs;
		bool bFailCreate = false;
		bool bFailNextDecode = false;
	};

	/**
	 * Models FO3DVideoDecoderElectra as the sink drives it: one I420 frame per access unit of the
	 * access unit's size, carrying its label, subject, source and capture time (Electra's MF H.264
	 * decoder has no reorder delay for streams without B-frames, VideoDecoderH264_DX.cpp), and
	 * false from Decode on a decoder error.
	 */
	class FFakeDecoder final : public IO3DVideoDecoder
	{
	public:
		explicit FFakeDecoder(TSharedRef<FFakeDecoderLog> InLog) : Log(MoveTemp(InLog)) {}

		virtual bool Initialize() override { return true; }
		virtual bool Decode(const FO3DVideoAccessUnit& AccessUnit, TArray<FO3DDecodedVideoFrame>& OutFrames) override
		{
			if (Log->bFailNextDecode)
			{
				Log->bFailNextDecode = false;
				return false;
			}
			++Log->Decodes;
			FO3DDecodedVideoFrame& Frame = OutFrames.AddDefaulted_GetRef();
			Frame.Format = EO3DDecodedVideoFormat::I420;
			Frame.Width = AccessUnit.Width;
			Frame.Height = AccessUnit.Height;
			Frame.StreamLabel = AccessUnit.StreamLabel;
			Frame.SubjectName = AccessUnit.SubjectName;
			Frame.SourceGuid = AccessUnit.SourceGuid;
			Frame.CaptureTimeSec = AccessUnit.CaptureTimeSec;
			return true;
		}
		virtual bool PollFrames(TArray<FO3DDecodedVideoFrame>& OutFrames) override { return true; }

	private:
		TSharedRef<FFakeDecoderLog> Log;
	};

	class FFakeDecoderFactory final : public IO3DVideoDecoderFactory
	{
	public:
		explicit FFakeDecoderFactory(TSharedRef<FFakeDecoderLog> InLog) : Log(MoveTemp(InLog)) {}

		virtual TArray<EO3DVideoCodec> GetSupportedCodecs() const override { return { EO3DVideoCodec::H264 }; }
		virtual TUniquePtr<IO3DVideoDecoder> Create(EO3DVideoCodec Codec, EO3DVideoDecodeOutput Output) const override
		{
			++Log->Creates;
			Log->Outputs.Add(Output);
			if (Log->bFailCreate)
			{
				return nullptr;
			}
			return MakeUnique<FFakeDecoder>(Log);
		}

	private:
		TSharedRef<FFakeDecoderLog> Log;
	};

	/** Stands in for FO3DRemoteVideoMailbox: keeps every frame. */
	class FFakeDisplay final : public IO3DReceiverVideoSink
	{
	public:
		virtual void SubmitDecodedFrame(FO3DDecodedVideoFrame&& Frame) override { Frames.Add(MoveTemp(Frame)); }

		TArray<FO3DDecodedVideoFrame> Frames;
	};

	struct FFixture
	{
		TSharedRef<FFakeDecoderLog> Log = MakeShared<FFakeDecoderLog>();
		TSharedRef<FFakeDisplay, ESPMode::ThreadSafe> Display = MakeShared<FFakeDisplay, ESPMode::ThreadSafe>();
		TSharedRef<FO3DVideoDecodingSink, ESPMode::ThreadSafe> Sink;
		FGuid Source = FGuid(1, 2, 3, 4);

		explicit FFixture(const FO3DVideoDecodingSettings& Settings = FO3DVideoDecodingSettings())
			: Sink(MakeShared<FO3DVideoDecodingSink, ESPMode::ThreadSafe>(
				MakeShared<FFakeDecoderFactory, ESPMode::ThreadSafe>(Log), Display, Settings))
		{
		}

		void Submit(uint32 Seq, bool bKeyframe, int32 Width = 4, int32 Height = 2, const TCHAR* Label = TEXT("cam"))
		{
			FO3DVideoAccessUnit AccessUnit;
			// The fake factory decodes H.264 only; VP8 is the default codec since WP-VC7.
			AccessUnit.Codec = EO3DVideoCodec::H264;
			AccessUnit.FrameSeq = Seq;
			AccessUnit.bKeyframe = bKeyframe;
			AccessUnit.bConfigIncluded = bKeyframe;
			AccessUnit.Width = Width;
			AccessUnit.Height = Height;
			AccessUnit.SourceGuid = Source;
			AccessUnit.StreamLabel = Label;
			AccessUnit.SubjectName = TEXT("Hero");
			AccessUnit.CaptureTimeSec = Seq;
			AccessUnit.Data.Init(0xAB, 8);
			Sink->SubmitAccessUnit(MoveTemp(AccessUnit));
		}

		uint32 Process(double NowSec = 0.0)
		{
			return FO3DVideoDecodingSinkTestAccess::ProcessPending(*Sink, NowSec);
		}
	};
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FO3DVideoDecodingSinkDecodeTest, "Open3DBroadcast.Video.DecodingSink.DecodesFromFirstKeyframe", O3DB_TEST_FLAGS)
bool FO3DVideoDecodingSinkDecodeTest::RunTest(const FString& Parameters)
{
	using namespace O3DVideoDecodingSinkTests;
	FFixture Fixture;
	Fixture.Submit(0, false);
	Fixture.Submit(1, true);
	Fixture.Submit(2, false);
	TestEqual(TEXT("Queued only: nothing decodes on the submitting thread"), Fixture.Log->Creates, 0);
	const uint32 WaitMs = Fixture.Process();

	TestEqual(TEXT("One decoder, created at the keyframe"), Fixture.Log->Creates, 1);
	TestTrue(TEXT("Asked for CPU I420 frames"), Fixture.Log->Outputs.Num() == 1 && Fixture.Log->Outputs[0] == EO3DVideoDecodeOutput::CpuI420);
	if (TestEqual(TEXT("The keyframe and the frame after it reach the display"), Fixture.Display->Frames.Num(), 2))
	{
		const FO3DDecodedVideoFrame& First = Fixture.Display->Frames[0];
		TestEqual(TEXT("Stream label"), First.StreamLabel, FString(TEXT("cam")));
		TestEqual(TEXT("Subject"), First.SubjectName, FString(TEXT("Hero")));
		TestEqual(TEXT("Capture time of seq 1"), First.CaptureTimeSec, 1.0);
	}
	TestEqual(TEXT("Polls often while the stream is live"), WaitMs, 2u);

	const FO3DVideoDecodingStats Stats = Fixture.Sink->GetStats();
	TestEqual(TEXT("Decoded"), Stats.FramesDecoded, static_cast<int64>(2));
	TestEqual(TEXT("Dropped before the keyframe"), Stats.Gate.DroppedToKeyframe, static_cast<int64>(1));

	Fixture.Sink->Stop();
	Fixture.Submit(3, false);
	Fixture.Process();
	TestEqual(TEXT("Nothing is taken after Stop"), Fixture.Display->Frames.Num(), 2);
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FO3DVideoDecodingSinkResizeTest, "Open3DBroadcast.Video.DecodingSink.NewDecoderAtResizeKeyframe", O3DB_TEST_FLAGS)
bool FO3DVideoDecodingSinkResizeTest::RunTest(const FString& Parameters)
{
	using namespace O3DVideoDecodingSinkTests;
	FFixture Fixture;
	Fixture.Submit(0, true);
	Fixture.Process();
	// The sender changed size: the delta frame at the new size cannot be decoded before its keyframe.
	Fixture.Submit(1, false, 8, 4);
	Fixture.Process();
	TestEqual(TEXT("No decoder without the new size's keyframe"), Fixture.Log->Creates, 1);
	TestEqual(TEXT("Counted as having no decoder"), Fixture.Sink->GetStats().NoDecoder, static_cast<int64>(1));

	Fixture.Submit(2, true, 8, 4);
	Fixture.Process();
	TestEqual(TEXT("A new decoder at the keyframe"), Fixture.Log->Creates, 2);
	if (TestEqual(TEXT("Two frames shown"), Fixture.Display->Frames.Num(), 2))
	{
		TestTrue(TEXT("The second at the new size"), Fixture.Display->Frames[1].Width == 8 && Fixture.Display->Frames[1].Height == 4);
	}
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FO3DVideoDecodingSinkErrorTest, "Open3DBroadcast.Video.DecodingSink.DecodeErrorWaitsForKeyframe", O3DB_TEST_FLAGS)
bool FO3DVideoDecodingSinkErrorTest::RunTest(const FString& Parameters)
{
	using namespace O3DVideoDecodingSinkTests;
	FFixture Fixture;
	Fixture.Submit(0, true);
	Fixture.Process();
	AddExpectedMessage(TEXT("Video decode failed on stream 'cam'"), EAutomationExpectedMessageFlags::Contains, 1);
	Fixture.Log->bFailNextDecode = true;
	Fixture.Submit(1, false);
	Fixture.Process();
	Fixture.Submit(2, false);
	Fixture.Process();
	Fixture.Submit(3, true);
	Fixture.Process();

	TestEqual(TEXT("The decoder is kept"), Fixture.Log->Creates, 1);
	if (TestEqual(TEXT("Frames 0 and 3 shown"), Fixture.Display->Frames.Num(), 2))
	{
		TestEqual(TEXT("Then the keyframe"), Fixture.Display->Frames[1].CaptureTimeSec, 3.0);
	}
	const FO3DVideoDecodingStats Stats = Fixture.Sink->GetStats();
	TestEqual(TEXT("One decode error"), Stats.DecodeErrors, static_cast<int64>(1));
	TestEqual(TEXT("Frame 2 refers to the failed one, so it is dropped"), Stats.Gate.DroppedToKeyframe, static_cast<int64>(1));
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FO3DVideoDecodingSinkNoDecoderTest, "Open3DBroadcast.Video.DecodingSink.NoDecoderTriedOnce", O3DB_TEST_FLAGS)
bool FO3DVideoDecodingSinkNoDecoderTest::RunTest(const FString& Parameters)
{
	using namespace O3DVideoDecodingSinkTests;
	FFixture Fixture;
	Fixture.Log->bFailCreate = true;
	AddExpectedMessage(TEXT("No video decoder for H.264 on this machine"), EAutomationExpectedMessageFlags::Contains, 1);
	Fixture.Submit(0, true);
	Fixture.Process();
	Fixture.Submit(1, true);
	Fixture.Process();
	TestEqual(TEXT("One attempt per codec, not per keyframe"), Fixture.Log->Creates, 1);
	TestEqual(TEXT("Both dropped"), Fixture.Sink->GetStats().NoDecoder, static_cast<int64>(2));
	TestEqual(TEXT("Nothing shown"), Fixture.Display->Frames.Num(), 0);
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FO3DVideoDecodingSinkStreamLockTest, "Open3DBroadcast.Video.DecodingSink.OneStreamUntilQuiet", O3DB_TEST_FLAGS)
bool FO3DVideoDecodingSinkStreamLockTest::RunTest(const FString& Parameters)
{
	using namespace O3DVideoDecodingSinkTests;
	{
		FFixture Fixture;
		Fixture.Submit(0, true, 4, 2, TEXT("a"));
		Fixture.Process(0.0);
		Fixture.Submit(0, true, 4, 2, TEXT("b"));
		Fixture.Process(0.5);
		TestEqual(TEXT("The second stream is left out while the first is live"), Fixture.Sink->GetStats().OtherStreams, static_cast<int64>(1));

		Fixture.Submit(5, true, 4, 2, TEXT("b"));
		Fixture.Process(0.5 + FO3DVideoDecodingSink::StreamIdleReleaseSec + 0.1);
		if (TestEqual(TEXT("Taken once the first went quiet"), Fixture.Display->Frames.Num(), 2))
		{
			TestEqual(TEXT("From the second stream"), Fixture.Display->Frames[1].StreamLabel, FString(TEXT("b")));
		}
		TestEqual(TEXT("Waits for input once nothing is live"), Fixture.Process(10.0), 100u);
	}
	{
		FO3DVideoDecodingSettings Settings;
		Settings.StreamLabelFilter = TEXT("B");
		FFixture Fixture(Settings);
		Fixture.Submit(0, true, 4, 2, TEXT("a"));
		Fixture.Submit(0, true, 4, 2, TEXT("b"));
		Fixture.Process();
		if (TestEqual(TEXT("Only the filtered stream, case-insensitive"), Fixture.Display->Frames.Num(), 1))
		{
			TestEqual(TEXT("Stream b"), Fixture.Display->Frames[0].StreamLabel, FString(TEXT("b")));
		}
	}
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FO3DVideoDecoderFactoryRegisteredTest, "Open3DBroadcast.Video.Module.RegistersDecoderFactory", O3DB_TEST_FLAGS)
bool FO3DVideoDecoderFactoryRegisteredTest::RunTest(const FString& Parameters)
{
	TestTrue(TEXT("Open3DVideo is loaded"), FModuleManager::Get().IsModuleLoaded(TEXT("Open3DVideo")));
	const TSharedPtr<IO3DVideoDecoderFactory, ESPMode::ThreadSafe> Factory = FO3DRuntimeContext::Default()->GetVideoDecoderFactory();
	if (!TestTrue(TEXT("A decoder factory on the default context"), Factory.IsValid()))
	{
		return false;
	}

	// H.264 on Windows where Electra's codec factory is loaded; VP8 and VP9 from LibVpx, which the
	// .uplugin enables; AV1 where NVDEC or (UE 5.8) Electra's AV1 decoder is (WP-VC5).
	const TArray<EO3DVideoCodec> Codecs = Factory->GetSupportedCodecs();
	for (const EO3DVideoCodec Codec : Codecs)
	{
		TestTrue(TEXT("H.264, VP8, VP9 or AV1"), Codec == EO3DVideoCodec::H264 || Codec == EO3DVideoCodec::VP8 || Codec == EO3DVideoCodec::VP9 || Codec == EO3DVideoCodec::AV1);
	}
	TestTrue(TEXT("VP8 and VP9 supported"), Codecs.Contains(EO3DVideoCodec::VP8) && Codecs.Contains(EO3DVideoCodec::VP9));
	TestTrue(TEXT("A VP8 decoder with CPU I420 output"), Factory->Create(EO3DVideoCodec::VP8, EO3DVideoDecodeOutput::CpuI420).IsValid());
	TestTrue(TEXT("A VP9 decoder with CPU I420 output"), Factory->Create(EO3DVideoCodec::VP9, EO3DVideoDecodeOutput::CpuI420).IsValid());
	const bool bAV1Backend = O3DVideo::ChooseAV1Decoder(O3DVideo::ProbeAV1Decoders()) != EO3DAV1DecoderBackend::None;
	TestTrue(TEXT("AV1 is reported exactly when a backend can decode it"), Codecs.Contains(EO3DVideoCodec::AV1) == bAV1Backend);
	TestTrue(TEXT("An AV1 decoder exactly when AV1 is reported"), Factory->Create(EO3DVideoCodec::AV1, EO3DVideoDecodeOutput::CpuI420).IsValid() == bAV1Backend);
	TestFalse(TEXT("No GPU NV12 output yet"), Factory->Create(EO3DVideoCodec::H264, EO3DVideoDecodeOutput::GpuNv12).IsValid());
	TestFalse(TEXT("Nor for VP8"), Factory->Create(EO3DVideoCodec::VP8, EO3DVideoDecodeOutput::GpuNv12).IsValid());
	TestFalse(TEXT("Nor for AV1"), Factory->Create(EO3DVideoCodec::AV1, EO3DVideoDecodeOutput::GpuNv12).IsValid());
	return true;
}

#endif // WITH_DEV_AUTOMATION_TESTS
