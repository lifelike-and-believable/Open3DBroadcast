// Copyright 2026 Lifelike & Believable. All Rights Reserved.

// Open3DVideo's encode path without a GPU (ADR 0016 items 8 and 9, WP-V3): the queue between the
// capture and the encoder, the encoding sink driven through FO3DVideoEncodingSinkTestAccess with a
// fake encoder and a fake transport sink, its codec fallback (WP-VC2), and the factory the module
// registers. Frames are CPU frames and the fence is a stand-in predicate, since the tests run
// under NullRHI.

#include "O3DTestHarness.h"

#if WITH_DEV_AUTOMATION_TESTS

#include "Misc/AutomationTest.h"
#include "Modules/ModuleManager.h"
#include "O3DRuntimeContext.h"
#include "O3DVideoEncodingSink.h"
#include "Testing/O3DVideoTesting.h"

namespace O3DVideoEncodingSinkTests
{
	FO3DVideoFrame MakeCpuFrame(int32 Width, int32 Height, uint8 Fill)
	{
		FO3DVideoFrame Frame;
		Frame.Storage = EO3DVideoFrameStorage::CpuBgra;
		Frame.Width = Width;
		Frame.Height = Height;
		Frame.StrideBytes = Width * 4;
		Frame.Bgra.Init(Fill, Frame.StrideBytes * Height);
		return Frame;
	}

	FO3DVideoQueuedFrame MakeQueued(uint8 Fill)
	{
		FO3DVideoQueuedFrame Item;
		Item.StreamLabel = TEXT("cam");
		Item.Frame = MakeCpuFrame(4, 2, Fill);
		Item.CaptureTimeSec = Fill;
		return Item;
	}

	/** What the fake encoders did; shared so a test sees encoders the sink created and owns. */
	struct FFakeEncoderLog
	{
		int32 Creates = 0;
		int32 Initializes = 0;
		int32 Encodes = 0;
		int32 KeyframeRequests = 0;
		FIntPoint LastSize = FIntPoint::ZeroValue;
		EO3DVideoCodec LastCodec = EO3DVideoCodec::H264;
		TOptional<EO3DVideoEncoderBackend> LastPreferredBackend;
		TArray<uint8> FirstBytes;
		/** What the factory's GetCapabilities answers. */
		TArray<FO3DVideoEncoderCapability> Capabilities;
		bool bFailCreate = false;
		bool bFailEncode = false;
	};

	/**
	 * Models AVCodecs' NVENC encoder as FO3DVideoEncoderNVENC drives it: one packet per frame, a
	 * keyframe on the first frame and after RequestKeyframe (SendFrame's bForceKeyframe,
	 * VideoEncoderNVENC.cpp FEncoderNVENC::SendFrame).
	 */
	class FFakeEncoder final : public IO3DVideoEncoder
	{
	public:
		explicit FFakeEncoder(TSharedRef<FFakeEncoderLog> InLog) : Log(MoveTemp(InLog)) {}

		virtual EO3DVideoEncoderBackend GetBackend() const override { return EO3DVideoEncoderBackend::NVENC; }
		virtual bool Initialize(const FO3DVideoEncoderConfig& Config) override
		{
			++Log->Initializes;
			Log->LastSize = FIntPoint(Config.Width, Config.Height);
			Log->LastCodec = Config.Codec;
			return true;
		}
		virtual bool Encode(const FO3DVideoFrame& Frame, double CaptureTimeSec, TArray<FO3DVideoAccessUnit>& OutAccessUnits) override
		{
			if (Log->bFailEncode)
			{
				return false;
			}
			++Log->Encodes;
			Log->FirstBytes.Add(Frame.Bgra.Num() > 0 ? Frame.Bgra[0] : 0);
			FO3DVideoAccessUnit& AccessUnit = OutAccessUnits.AddDefaulted_GetRef();
			AccessUnit.Codec = EO3DVideoCodec::H264;
			AccessUnit.bKeyframe = bNextKeyframe;
			AccessUnit.bConfigIncluded = bNextKeyframe;
			AccessUnit.Width = Frame.Width;
			AccessUnit.Height = Frame.Height;
			AccessUnit.CaptureTimeSec = CaptureTimeSec;
			AccessUnit.Data.Init(0xAB, 16);
			bNextKeyframe = false;
			return true;
		}
		virtual void SetRates(int64 BitrateBps, double FrameRate) override {}
		virtual void RequestKeyframe() override
		{
			++Log->KeyframeRequests;
			bNextKeyframe = true;
		}

	private:
		TSharedRef<FFakeEncoderLog> Log;
		bool bNextKeyframe = true;
	};

	class FFakeEncoderFactory final : public IO3DVideoEncoderFactory
	{
	public:
		explicit FFakeEncoderFactory(TSharedRef<FFakeEncoderLog> InLog) : Log(MoveTemp(InLog)) {}

		virtual TArray<FO3DVideoEncoderCapability> GetCapabilities() const override { return Log->Capabilities; }
		virtual TUniquePtr<IO3DVideoEncoder> Create(const FO3DVideoEncoderConfig& Config) const override
		{
			++Log->Creates;
			Log->LastPreferredBackend = Config.PreferredBackend;
			if (Log->bFailCreate)
			{
				return nullptr;
			}
			return MakeUnique<FFakeEncoder>(Log);
		}

	private:
		TSharedRef<FFakeEncoderLog> Log;
	};

	/**
	 * Models the MoQ transport's FO3DQueuedSenderVideoSink: Queued while it accepts,
	 * DroppedBackpressure when its video budget is full, NotRunning once the session ended
	 * (O3DSenderInterface.h, IO3DSenderEncodedVideoSink::SubmitAccessUnit).
	 */
	class FFakeEncodedSink final : public IO3DSenderEncodedVideoSink
	{
	public:
		virtual EO3DSendResult SubmitAccessUnit(FO3DVideoAccessUnit&& AccessUnit) override
		{
			Received.Add(MoveTemp(AccessUnit));
			return Script.Num() > 0 ? Script.Pop(EAllowShrinking::No) : EO3DSendResult::Queued;
		}

		TArray<FO3DVideoAccessUnit> Received;
		/** Results to answer with, last first; empty: Queued. */
		TArray<EO3DSendResult> Script;
	};

	struct FFixture
	{
		TSharedRef<FFakeEncoderLog> Log;
		TSharedRef<FFakeEncodedSink, ESPMode::ThreadSafe> Target = MakeShared<FFakeEncodedSink, ESPMode::ThreadSafe>();
		TSharedRef<FO3DVideoEncodingSink, ESPMode::ThreadSafe> Sink;

		/** The sink reads the factory's capabilities when it is created, so they are given here. */
		explicit FFixture(TArray<FO3DVideoEncoderCapability> Capabilities = {}, EO3DVideoCodec Codec = EO3DVideoCodec::H264)
			: Log(MakeLog(MoveTemp(Capabilities)))
			, Sink(MakeShared<FO3DVideoEncodingSink, ESPMode::ThreadSafe>(Target,
				MakeShared<FFakeEncoderFactory, ESPMode::ThreadSafe>(Log), MakeSettings(Codec)))
		{
		}

		static TSharedRef<FFakeEncoderLog> MakeLog(TArray<FO3DVideoEncoderCapability>&& Capabilities)
		{
			TSharedRef<FFakeEncoderLog> NewLog = MakeShared<FFakeEncoderLog>();
			NewLog->Capabilities = MoveTemp(Capabilities);
			return NewLog;
		}

		static FO3DVideoEncodingSettings MakeSettings(EO3DVideoCodec Codec = EO3DVideoCodec::H264)
		{
			FO3DVideoEncodingSettings Settings;
			Settings.Codec = Codec;
			Settings.SubjectName = TEXT("Hero");
			return Settings;
		}

		bool Submit(uint8 Fill, int32 Width = 4, int32 Height = 2)
		{
			TOptional<FQualifiedFrameTime> Timecode;
			Timecode.Emplace(FFrameTime(FFrameNumber(static_cast<int32>(Fill))), FFrameRate(30, 1));
			return Sink->SubmitFrame(TEXT("cam"), MakeCpuFrame(Width, Height, Fill), Fill, Timecode);
		}

		void Process()
		{
			FO3DVideoEncodingSinkTestAccess::ProcessPending(*Sink, [](const FO3DVideoFrame&) { return true; });
		}
	};

	FO3DVideoEncoderCapability MakeCapability(EO3DVideoCodec Codec, std::initializer_list<EO3DVideoEncoderBackend> Backends)
	{
		FO3DVideoEncoderCapability Capability;
		Capability.Codec = Codec;
		Capability.Backends = Backends;
		return Capability;
	}
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FO3DVideoEncodeQueueDropNewestTest, "Open3DBroadcast.Video.EncodeQueue.DropsNewestWhenFull", O3DB_TEST_FLAGS)
bool FO3DVideoEncodeQueueDropNewestTest::RunTest(const FString& Parameters)
{
	using namespace O3DVideoEncodingSinkTests;
	FO3DVideoEncodeQueue Queue(2);
	TestTrue(TEXT("First queued"), Queue.Push(MakeQueued(1)));
	TestTrue(TEXT("Second queued"), Queue.Push(MakeQueued(2)));
	TestFalse(TEXT("Third refused: the queue is full"), Queue.Push(MakeQueued(3)));
	TestEqual(TEXT("Two queued"), Queue.Num(), 2);

	FO3DVideoQueuedFrame Out;
	const auto Always = [](const FO3DVideoFrame&) { return true; };
	TestTrue(TEXT("Pop the oldest"), Queue.PopReadable(Always, Out));
	TestEqual(TEXT("The first frame, not the refused third"), static_cast<int32>(Out.Frame.Bgra[0]), 1);
	TestTrue(TEXT("Pop the next"), Queue.PopReadable(Always, Out));
	TestEqual(TEXT("Then the second"), static_cast<int32>(Out.Frame.Bgra[0]), 2);
	TestFalse(TEXT("Empty"), Queue.PopReadable(Always, Out));

	Queue.Push(MakeQueued(4));
	Queue.Empty();
	TestEqual(TEXT("Empty drops what is queued"), Queue.Num(), 0);
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FO3DVideoEncodeQueueFenceOrderTest, "Open3DBroadcast.Video.EncodeQueue.WaitsForOldestFence", O3DB_TEST_FLAGS)
bool FO3DVideoEncodeQueueFenceOrderTest::RunTest(const FString& Parameters)
{
	using namespace O3DVideoEncodingSinkTests;
	FO3DVideoEncodeQueue Queue(2);
	Queue.Push(MakeQueued(1));
	Queue.Push(MakeQueued(2));

	// The second frame's copy finished first; the first's fence has not signalled.
	TSet<uint8> Signalled = { 2 };
	const auto Fence = [&Signalled](const FO3DVideoFrame& Frame) { return Signalled.Contains(Frame.Bgra[0]); };
	FO3DVideoQueuedFrame Out;
	TestFalse(TEXT("Nothing leaves while the oldest frame's fence is pending"), Queue.PopReadable(Fence, Out));
	TestEqual(TEXT("Both still queued"), Queue.Num(), 2);

	Signalled.Add(1);
	TestTrue(TEXT("The oldest leaves once its fence signals"), Queue.PopReadable(Fence, Out));
	TestEqual(TEXT("In capture order"), static_cast<int32>(Out.Frame.Bgra[0]), 1);
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FO3DVideoEncodingSinkEncodeTest, "Open3DBroadcast.Video.EncodingSink.EncodesAndLabelsAccessUnits", O3DB_TEST_FLAGS)
bool FO3DVideoEncodingSinkEncodeTest::RunTest(const FString& Parameters)
{
	using namespace O3DVideoEncodingSinkTests;
	FFixture Fixture;
	TestEqual(TEXT("The sink takes GPU frames"), static_cast<int32>(Fixture.Sink->GetFrameStorage()), static_cast<int32>(EO3DVideoFrameStorage::GpuTexture));

	TestTrue(TEXT("Frame 1 queued"), Fixture.Submit(1));
	TestTrue(TEXT("Frame 2 queued"), Fixture.Submit(2));
	TestFalse(TEXT("Frame 3 dropped: two wait already"), Fixture.Submit(3));
	Fixture.Process();

	TestEqual(TEXT("One encoder created for the size"), Fixture.Log->Creates, 1);
	TestTrue(TEXT("Initialized with the frame size"), Fixture.Log->LastSize == FIntPoint(4, 2));
	TestEqual(TEXT("Two frames encoded"), Fixture.Log->Encodes, 2);
	TestTrue(TEXT("In capture order"), Fixture.Log->FirstBytes == TArray<uint8>({ 1, 2 }));
	if (TestEqual(TEXT("Two access units sent"), Fixture.Target->Received.Num(), 2))
	{
		const FO3DVideoAccessUnit& First = Fixture.Target->Received[0];
		TestEqual(TEXT("Stream label from SubmitFrame"), First.StreamLabel, FString(TEXT("cam")));
		TestEqual(TEXT("Subject from the settings"), First.SubjectName, FString(TEXT("Hero")));
		TestTrue(TEXT("Timecode from SubmitFrame"), First.Timecode.IsSet() && First.Timecode->Time.GetFrame().Value == 1);
		TestEqual(TEXT("Capture time from SubmitFrame"), First.CaptureTimeSec, 1.0);
		TestTrue(TEXT("The first is a keyframe with its config"), First.bKeyframe && First.bConfigIncluded);
		TestFalse(TEXT("The second is not"), Fixture.Target->Received[1].bKeyframe);
	}

	const FO3DVideoEncodingStats Stats = Fixture.Sink->GetStats();
	TestEqual(TEXT("Encoded"), Stats.FramesEncoded, static_cast<int64>(2));
	TestEqual(TEXT("Sent"), Stats.AccessUnitsSent, static_cast<int64>(2));
	TestEqual(TEXT("Dropped at the queue"), Stats.FramesDropped, static_cast<int64>(1));

	// A new size opens a new encoder.
	Fixture.Submit(4, 8, 4);
	Fixture.Process();
	TestEqual(TEXT("A second encoder for the new size"), Fixture.Log->Creates, 2);
	TestTrue(TEXT("Initialized with the new size"), Fixture.Log->LastSize == FIntPoint(8, 4));

	Fixture.Sink->OnCaptureStopped();
	TestFalse(TEXT("No frames once the capture stopped"), Fixture.Submit(5));
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FO3DVideoEncodingSinkBackpressureTest, "Open3DBroadcast.Video.EncodingSink.RequestsKeyframeOnBackpressure", O3DB_TEST_FLAGS)
bool FO3DVideoEncodingSinkBackpressureTest::RunTest(const FString& Parameters)
{
	using namespace O3DVideoEncodingSinkTests;
	FFixture Fixture;
	Fixture.Submit(1);
	Fixture.Process();
	TestEqual(TEXT("No keyframe asked while the transport accepts"), Fixture.Log->KeyframeRequests, 0);

	Fixture.Target->Script.Add(EO3DSendResult::DroppedBackpressure);
	Fixture.Submit(2);
	Fixture.Process();
	TestEqual(TEXT("A drop asks the encoder for a keyframe"), Fixture.Log->KeyframeRequests, 1);

	Fixture.Submit(3);
	Fixture.Process();
	if (TestEqual(TEXT("Three access units reached the transport"), Fixture.Target->Received.Num(), 3))
	{
		TestTrue(TEXT("The frame after the drop is a keyframe"), Fixture.Target->Received[2].bKeyframe);
	}
	const FO3DVideoEncodingStats Stats = Fixture.Sink->GetStats();
	TestEqual(TEXT("Refused"), Stats.AccessUnitsRefused, static_cast<int64>(1));
	TestEqual(TEXT("Keyframes requested"), Stats.KeyframesRequested, static_cast<int64>(1));
	TestFalse(TEXT("Backpressure does not stop the sink"), Fixture.Sink->HasTargetStopped());
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FO3DVideoEncodingSinkStopTest, "Open3DBroadcast.Video.EncodingSink.StopsWhenTransportStops", O3DB_TEST_FLAGS)
bool FO3DVideoEncodingSinkStopTest::RunTest(const FString& Parameters)
{
	using namespace O3DVideoEncodingSinkTests;
	FFixture Fixture;
	Fixture.Target->Script.Add(EO3DSendResult::NotRunning);
	Fixture.Submit(1);
	Fixture.Process();
	TestTrue(TEXT("NotRunning marks the target stopped"), Fixture.Sink->HasTargetStopped());
	TestFalse(TEXT("The sink takes no more frames"), Fixture.Submit(2));
	TestEqual(TEXT("Nothing more queued"), FO3DVideoEncodingSinkTestAccess::NumQueued(*Fixture.Sink), 0);
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FO3DVideoEncodingSinkNoEncoderTest, "Open3DBroadcast.Video.EncodingSink.NoEncoderDropsFrames", O3DB_TEST_FLAGS)
bool FO3DVideoEncodingSinkNoEncoderTest::RunTest(const FString& Parameters)
{
	using namespace O3DVideoEncodingSinkTests;
	FFixture Fixture;
	Fixture.Log->bFailCreate = true;
	AddExpectedMessage(TEXT("No video encoder for H.264 at 4x2"), EAutomationExpectedMessageFlags::Contains, 1);
	Fixture.Submit(1);
	Fixture.Process();
	Fixture.Submit(2);
	Fixture.Process();
	TestEqual(TEXT("One attempt per size, not per frame"), Fixture.Log->Creates, 1);
	TestEqual(TEXT("Both frames dropped"), Fixture.Sink->GetStats().FramesDropped, static_cast<int64>(2));
	TestEqual(TEXT("Nothing sent"), Fixture.Target->Received.Num(), 0);

	Fixture.Log->bFailCreate = false;
	Fixture.Log->bFailEncode = true;
	AddExpectedMessage(TEXT("Video encoder failed to encode"), EAutomationExpectedMessageFlags::Contains, 1);
	Fixture.Submit(3, 8, 8);
	Fixture.Process();
	Fixture.Submit(4, 8, 8);
	Fixture.Process();
	TestEqual(TEXT("Encode errors are counted"), Fixture.Sink->GetStats().EncodeErrors, static_cast<int64>(2));
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FO3DVideoEncodingSinkFallbackTest, "Open3DBroadcast.Video.EncodingSink.FallsBackToVP8", O3DB_TEST_FLAGS)
bool FO3DVideoEncodingSinkFallbackTest::RunTest(const FString& Parameters)
{
	using namespace O3DVideoEncodingSinkTests;
	// What FO3DVideoEncoderFactory reports without an NVIDIA GPU, and with one.
	const TArray<FO3DVideoEncoderCapability> SoftwareOnly = {
		MakeCapability(EO3DVideoCodec::VP8, { EO3DVideoEncoderBackend::LibVpx }),
		MakeCapability(EO3DVideoCodec::VP9, { EO3DVideoEncoderBackend::LibVpx }) };
	const TArray<FO3DVideoEncoderCapability> WithNvenc = {
		MakeCapability(EO3DVideoCodec::H264, { EO3DVideoEncoderBackend::NVENC }),
		MakeCapability(EO3DVideoCodec::VP8, { EO3DVideoEncoderBackend::LibVpx }) };

	TestTrue(TEXT("H.264 without a hardware encoder falls back to VP8"), FO3DVideoEncodingSink::ChooseCodec(SoftwareOnly, EO3DVideoCodec::H264) == EO3DVideoCodec::VP8);
	TestTrue(TEXT("So does AV1"), FO3DVideoEncodingSink::ChooseCodec(WithNvenc, EO3DVideoCodec::AV1) == EO3DVideoCodec::VP8);
	TestTrue(TEXT("A listed codec is kept"), FO3DVideoEncodingSink::ChooseCodec(WithNvenc, EO3DVideoCodec::H264) == EO3DVideoCodec::H264);
	TestTrue(TEXT("VP9 is kept where LibVpx has it"), FO3DVideoEncodingSink::ChooseCodec(SoftwareOnly, EO3DVideoCodec::VP9) == EO3DVideoCodec::VP9);
	TestTrue(TEXT("Without VP8 either, the codec asked for stays"), FO3DVideoEncodingSink::ChooseCodec({}, EO3DVideoCodec::AV1) == EO3DVideoCodec::AV1);

	TestTrue(TEXT("LibVpx takes CPU frames"), FO3DVideoEncodingSink::FrameStorageFor(WithNvenc, EO3DVideoCodec::VP8) == EO3DVideoFrameStorage::CpuBgra);
	TestTrue(TEXT("NVENC takes GPU frames"), FO3DVideoEncodingSink::FrameStorageFor(WithNvenc, EO3DVideoCodec::H264) == EO3DVideoFrameStorage::GpuTexture);
	TestTrue(TEXT("An unlisted codec: GPU frames"), FO3DVideoEncodingSink::FrameStorageFor(WithNvenc, EO3DVideoCodec::AV1) == EO3DVideoFrameStorage::GpuTexture);

	// A forced backend never falls back, and its own input decides the frames (ADR 0016 item 7).
	TestTrue(TEXT("Forced NVENC keeps H.264 where NVENC lacks it"), FO3DVideoEncodingSink::ChooseCodec(SoftwareOnly, EO3DVideoCodec::H264, EO3DVideoEncoderBackend::NVENC) == EO3DVideoCodec::H264);
	TestTrue(TEXT("Forced LibVpx keeps H.264 too (the factory then refuses it)"), FO3DVideoEncodingSink::ChooseCodec(SoftwareOnly, EO3DVideoCodec::H264, EO3DVideoEncoderBackend::LibVpx) == EO3DVideoCodec::H264);
	TestTrue(TEXT("Forced LibVpx takes CPU frames"), FO3DVideoEncodingSink::FrameStorageFor(WithNvenc, EO3DVideoCodec::VP8, EO3DVideoEncoderBackend::LibVpx) == EO3DVideoFrameStorage::CpuBgra);
	TestTrue(TEXT("Forced NVENC takes GPU frames"), FO3DVideoEncodingSink::FrameStorageFor(SoftwareOnly, EO3DVideoCodec::VP8, EO3DVideoEncoderBackend::NVENC) == EO3DVideoFrameStorage::GpuTexture);

	// A sink set to H.264 on a machine with only LibVpx encodes VP8 from CPU frames.
	FFixture Fixture(SoftwareOnly, EO3DVideoCodec::H264);
	TestTrue(TEXT("The sink reports VP8"), Fixture.Sink->GetCodec() == EO3DVideoCodec::VP8);
	TestTrue(TEXT("The sink asks the capture for CPU frames"), Fixture.Sink->GetFrameStorage() == EO3DVideoFrameStorage::CpuBgra);
	Fixture.Submit(1);
	Fixture.Process();
	TestTrue(TEXT("The encoder was created for VP8"), Fixture.Log->Initializes == 1 && Fixture.Log->LastCodec == EO3DVideoCodec::VP8);

	FFixture Hardware(WithNvenc, EO3DVideoCodec::H264);
	TestTrue(TEXT("With NVENC the sink keeps H.264"), Hardware.Sink->GetCodec() == EO3DVideoCodec::H264);
	TestTrue(TEXT("And takes GPU frames"), Hardware.Sink->GetFrameStorage() == EO3DVideoFrameStorage::GpuTexture);
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FO3DVideoEncodingSinkDefaultCodecTest, "Open3DBroadcast.Video.EncodingSink.DefaultsToVP8", O3DB_TEST_FLAGS)
bool FO3DVideoEncodingSinkDefaultCodecTest::RunTest(const FString& Parameters)
{
	using namespace O3DVideoEncodingSinkTests;
	// The maintainer, 2026-12-02 (ADR 0016 amendment): VP8 by default, H.264 only when chosen.
	TestTrue(TEXT("An encoder config is VP8 by default"), FO3DVideoEncoderConfig().Codec == EO3DVideoCodec::VP8);
	TestTrue(TEXT("Encoding settings are VP8 by default"), FO3DVideoEncodingSettings().Codec == EO3DVideoCodec::VP8);

	// With a hardware H.264 encoder present, default settings still encode VP8, from CPU frames.
	TSharedRef<FFakeEncoderLog> Log = FFixture::MakeLog({
		MakeCapability(EO3DVideoCodec::H264, { EO3DVideoEncoderBackend::NVENC }),
		MakeCapability(EO3DVideoCodec::VP8, { EO3DVideoEncoderBackend::LibVpx }) });
	const TSharedRef<FO3DVideoEncodingSink, ESPMode::ThreadSafe> Sink = MakeShared<FO3DVideoEncodingSink, ESPMode::ThreadSafe>(
		MakeShared<FFakeEncodedSink, ESPMode::ThreadSafe>(), MakeShared<FFakeEncoderFactory, ESPMode::ThreadSafe>(Log), FO3DVideoEncodingSettings());
	TestTrue(TEXT("The sink encodes VP8"), Sink->GetCodec() == EO3DVideoCodec::VP8);
	TestTrue(TEXT("And asks the capture for CPU frames (LibVpx)"), Sink->GetFrameStorage() == EO3DVideoFrameStorage::CpuBgra);
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FO3DVideoEncodingSinkBackendTest, "Open3DBroadcast.Video.EncodingSink.PassesAndReportsBackend", O3DB_TEST_FLAGS)
bool FO3DVideoEncodingSinkBackendTest::RunTest(const FString& Parameters)
{
	using namespace O3DVideoEncodingSinkTests;
	{
		FFixture Fixture;
		TestFalse(TEXT("No backend before the first encoder"), Fixture.Sink->GetStats().Backend.IsSet());
		Fixture.Submit(1);
		Fixture.Process();
		TestFalse(TEXT("Auto: the config leaves the backend to the factory"), Fixture.Log->LastPreferredBackend.IsSet());
		const TOptional<EO3DVideoEncoderBackend> Backend = Fixture.Sink->GetStats().Backend;
		TestTrue(TEXT("The stats name the running encoder's backend"), Backend.IsSet() && *Backend == EO3DVideoEncoderBackend::NVENC);
	}

	TSharedRef<FFakeEncoderLog> Log = MakeShared<FFakeEncoderLog>();
	FO3DVideoEncodingSettings Settings = FFixture::MakeSettings();
	Settings.PreferredBackend = EO3DVideoEncoderBackend::NVENC;
	TSharedRef<FO3DVideoEncodingSink, ESPMode::ThreadSafe> Sink = MakeShared<FO3DVideoEncodingSink, ESPMode::ThreadSafe>(
		MakeShared<FFakeEncodedSink, ESPMode::ThreadSafe>(), MakeShared<FFakeEncoderFactory, ESPMode::ThreadSafe>(Log), Settings);
	Sink->SubmitFrame(TEXT("cam"), MakeCpuFrame(4, 2, 1), 1.0, TOptional<FQualifiedFrameTime>());
	FO3DVideoEncodingSinkTestAccess::ProcessPending(*Sink, [](const FO3DVideoFrame&) { return true; });
	TestTrue(TEXT("A preferred backend reaches the encoder config"), Log->LastPreferredBackend.IsSet() && *Log->LastPreferredBackend == EO3DVideoEncoderBackend::NVENC);

	Log->bFailCreate = true;
	AddExpectedMessage(TEXT("No video encoder for H.264 at 8x8"), EAutomationExpectedMessageFlags::Contains, 1);
	Sink->SubmitFrame(TEXT("cam"), MakeCpuFrame(8, 8, 2), 2.0, TOptional<FQualifiedFrameTime>());
	FO3DVideoEncodingSinkTestAccess::ProcessPending(*Sink, [](const FO3DVideoFrame&) { return true; });
	TestFalse(TEXT("No backend once no encoder could be created"), Sink->GetStats().Backend.IsSet());
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FO3DVideoEncoderFactoryRegisteredTest, "Open3DBroadcast.Video.Module.RegistersEncoderFactory", O3DB_TEST_FLAGS)
bool FO3DVideoEncoderFactoryRegisteredTest::RunTest(const FString& Parameters)
{
	TestTrue(TEXT("Open3DVideo is loaded"), FModuleManager::Get().IsModuleLoaded(TEXT("Open3DVideo")));
	const TSharedPtr<IO3DVideoEncoderFactory, ESPMode::ThreadSafe> Factory = FO3DRuntimeContext::Default()->GetVideoEncoderFactory();
	if (!TestTrue(TEXT("An encoder factory on the default context"), Factory.IsValid()))
	{
		return false;
	}

	// H.264 and AV1 from NVENC on an NVIDIA machine, H.264 from AMF on an AMD one (none under
	// NullRHI); VP8 and VP9 from LibVpx everywhere, since the .uplugin enables LibVpxCodecs.
	bool bVP8 = false;
	bool bVP9 = false;
	for (const FO3DVideoEncoderCapability& Capability : Factory->GetCapabilities())
	{
		if (Capability.Codec == EO3DVideoCodec::H264 || Capability.Codec == EO3DVideoCodec::AV1)
		{
			TestTrue(TEXT("H.264 and AV1 backed by NVENC or AMF"), Capability.Backends.Num() > 0 && !Capability.Backends.ContainsByPredicate(
				[](EO3DVideoEncoderBackend Backend) { return Backend != EO3DVideoEncoderBackend::NVENC && Backend != EO3DVideoEncoderBackend::AMF; }));
			continue;
		}
		TestTrue(TEXT("Otherwise VP8 or VP9"), Capability.Codec == EO3DVideoCodec::VP8 || Capability.Codec == EO3DVideoCodec::VP9);
		TestTrue(TEXT("Backed by LibVpx"), Capability.Backends.Num() == 1 && Capability.Backends[0] == EO3DVideoEncoderBackend::LibVpx);
		bVP8 |= Capability.Codec == EO3DVideoCodec::VP8;
		bVP9 |= Capability.Codec == EO3DVideoCodec::VP9;
	}
	TestTrue(TEXT("VP8 listed"), bVP8);
	TestTrue(TEXT("VP9 listed"), bVP9);

	FO3DVideoEncoderConfig TooLarge;
	TooLarge.Width = 8193;
	TooLarge.Height = 16;
	TestFalse(TEXT("No encoder beyond 8192 pixels (ADR 0016 item 3)"), Factory->Create(TooLarge).IsValid());
	FO3DVideoEncoderConfig Empty;
	TestFalse(TEXT("No encoder for a 0x0 picture"), Factory->Create(Empty).IsValid());
	FO3DVideoEncoderConfig VP8;
	VP8.Codec = EO3DVideoCodec::VP8;
	VP8.Width = 64;
	VP8.Height = 64;
	const TUniquePtr<IO3DVideoEncoder> Encoder = Factory->Create(VP8);
	TestTrue(TEXT("A VP8 encoder from LibVpx"), Encoder.IsValid() && Encoder->GetBackend() == EO3DVideoEncoderBackend::LibVpx);
	return true;
}

#endif // WITH_DEV_AUTOMATION_TESTS
