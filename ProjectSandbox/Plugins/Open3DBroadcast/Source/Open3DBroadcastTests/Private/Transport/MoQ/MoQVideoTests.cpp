// Copyright 2026 Lifelike & Believable. All Rights Reserved.

// ADR 0016 item 5 (WP-V2): video on MoQ. The sender announces a video track on every connect and
// publishes one video payload per access unit on it with stream delivery; the receiver subscribes
// to it only while an encoded video sink is set and hands each parsed access unit to that sink.
// Video is never a frame on either side. Everything runs on the fake moq-ffi table
// (MoQFakeFfi.h), reached only through Testing/MoQTesting.h, as MoQControlTests.cpp.

#include "O3DTestHarness.h"

#if WITH_DEV_AUTOMATION_TESTS

#include "Misc/AutomationTest.h"

#if O3D_WITH_TRANSPORT_MOQ

#include "Misc/ScopeLock.h"
#include "O3DVideoSerialization.h"
#include "Testing/MoQTesting.h"
#include "Transport/MoQ/MoQFakeFfi.h"
#include "Transport/O3DReceiverInterface.h"
#include "Transport/O3DSenderInterface.h"
#include "Transport/O3DSerializedFrameConsumer.h"
#include "Transport/O3DTransportTypes.h"
#include "Transport/O3DVideoTypes.h"

namespace MoQVideoTests
{
	FO3DTransportConfig MakeVideoTestConfig()
	{
		FO3DTransportConfig Config;
		Config.Transport = TEXT("MoQ");
		Config.Uri = TEXT("https://fake.relay.invalid:443"); // only the fake FFI ever sees it
		Config.StreamId = TEXT("vid2/actor");                // mocap/vid2, video/vid2, track "actor"
		return Config;
	}

	const FString MoQVideoTrackNamespace = TEXT("video/vid2");
	const FString MoQVideoTrackSubscription = TEXT("video/vid2|actor");

	FO3DVideoAccessUnit MakeAccessUnit(int32 Index, bool bKeyframe)
	{
		FO3DVideoAccessUnit AccessUnit;
		AccessUnit.Codec = EO3DVideoCodec::H264;
		AccessUnit.bKeyframe = bKeyframe;
		AccessUnit.bConfigIncluded = bKeyframe;
		AccessUnit.Width = 1280;
		AccessUnit.Height = 720;
		AccessUnit.CaptureTimeSec = 10.0 + Index / 30.0;
		AccessUnit.StreamLabel = TEXT("camera");
		AccessUnit.SubjectName = TEXT("actor");
		AccessUnit.Data.SetNumUninitialized(64 + Index * 37);
		for (int32 Byte = 0; Byte < AccessUnit.Data.Num(); ++Byte)
		{
			AccessUnit.Data[Byte] = static_cast<uint8>((Index * 13 + Byte * 7 + 3) & 0xFF);
		}
		return AccessUnit;
	}

	/** Records access units; the MoQ receiver calls it from Poll. */
	class FMoQVideoRecordingSink final : public IO3DReceiverEncodedVideoSink
	{
	public:
		virtual void SubmitAccessUnit(FO3DVideoAccessUnit&& AccessUnit) override
		{
			FScopeLock Lock(&Mutex);
			AccessUnits.Add(MoveTemp(AccessUnit));
		}

		TArray<FO3DVideoAccessUnit> Get() const { FScopeLock Lock(&Mutex); return AccessUnits; }
		int32 Num() const { FScopeLock Lock(&Mutex); return AccessUnits.Num(); }

	private:
		mutable FCriticalSection Mutex;
		TArray<FO3DVideoAccessUnit> AccessUnits;
	};

	/** Counts frames; video must never reach it. */
	class FMoQVideoFrameCounter final : public ISerializedFrameConsumer
	{
	public:
		virtual void SubmitFrame(const FString& /*Subject*/, TConstArrayView<uint8> /*Buffer*/, double /*TimestampSeconds*/) override
		{
			FScopeLock Lock(&Mutex);
			++Frames;
		}

		int32 Num() const { FScopeLock Lock(&Mutex); return Frames; }

	private:
		mutable FCriticalSection Mutex;
		int32 Frames = 0;
	};

	const FMoQFakeFfi::FPublisher* FindVideoPublisher(const TArray<FMoQFakeFfi::FPublisher>& Publishers)
	{
		return Publishers.FindByPredicate([](const FMoQFakeFfi::FPublisher& P) { return P.Namespace == MoQVideoTrackNamespace && !P.bDestroyed; });
	}
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FMoQVideoTrackAnnouncedTest, "Open3DBroadcast.Transport.MoQ.Video.TrackAnnouncedOnConnect", O3DB_TEST_FLAGS)
bool FMoQVideoTrackAnnouncedTest::RunTest(const FString& Parameters)
{
	using namespace MoQVideoTests;
	MoQTesting::InitializeDispatcher();

	for (const bool bDatagram : { false, true })
	{
		const TSharedRef<FMoQFakeFfi, ESPMode::ThreadSafe> Fake = FMoQFakeFfi::Create();
		FO3DTransportConfig Config = MakeVideoTestConfig();
		if (bDatagram)
		{
			Config.AdvancedParams.Add(TEXT("delivery_mode"), TEXT("datagram"));
		}
		{
			const TSharedRef<IOpen3DSender> Sender = MoQTesting::CreateSenderForTest(Fake->MakeApi(), nullptr, 11);
			TestTrue(TEXT("Sender sends video"), Sender->GetCapabilities().bVideoSend);
			TestTrue(TEXT("Initialize"), Sender->Initialize(Config).IsOk());
			TestTrue(TEXT("Start"), Sender->Start().IsOk());
			MoQFakeTest::Pump(); // CONNECTED -> mocap, control and video publishers, no access unit needed

			TestTrue(TEXT("Video namespace announced on connect"), Fake->GetAnnounced(1).Contains(MoQVideoTrackNamespace));
			// GetPublishers returns a copy; keep it alive while Video points into it.
			const TArray<FMoQFakeFfi::FPublisher> Publishers = Fake->GetPublishers();
			const FMoQFakeFfi::FPublisher* Video = FindVideoPublisher(Publishers);
			if (TestNotNull(TEXT("Video publisher"), Video))
			{
				TestEqual(TEXT("Video uses the stream's track name"), Video->Track, FString(TEXT("actor")));
				TestTrue(TEXT("Video always uses stream delivery, whatever delivery_mode says"), Video->DeliveryMode == MOQ_DELIVERY_STREAM);
			}

			const TSharedPtr<IO3DSenderEncodedVideoSink, ESPMode::ThreadSafe> Sink = Sender->CreateEncodedVideoSink();
			if (TestTrue(TEXT("The sender hands out an encoded video sink"), Sink.IsValid()))
			{
				TestTrue(TEXT("A keyframe is queued"), Sink->SubmitAccessUnit(MakeAccessUnit(0, true)) == EO3DSendResult::Queued);
				Sender->Stop();
				TestTrue(TEXT("SubmitAccessUnit after Stop returns NotRunning"), Sink->SubmitAccessUnit(MakeAccessUnit(1, false)) == EO3DSendResult::NotRunning);
			}
			Sender->Stop();
		}
		MoQFakeTest::Pump();
		TestEqual(TEXT("Every publisher destroyed"), Fake->GetPublishersDestroyed(), Fake->GetPublishersCreated());
	}
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FMoQVideoSubscribeOnlyWithSinkTest, "Open3DBroadcast.Transport.MoQ.Video.SubscribesOnlyWithSink", O3DB_TEST_FLAGS)
bool FMoQVideoSubscribeOnlyWithSinkTest::RunTest(const FString& Parameters)
{
	using namespace MoQVideoTests;
	MoQTesting::InitializeDispatcher();

	const TSharedRef<FMoQFakeFfi, ESPMode::ThreadSafe> Fake = FMoQFakeFfi::Create();
	const TSharedRef<FMoQVideoRecordingSink, ESPMode::ThreadSafe> Sink = MakeShared<FMoQVideoRecordingSink, ESPMode::ThreadSafe>();
	{
		const TSharedRef<IOpen3DReceiver> Receiver = MoQTesting::CreateReceiverForTest(Fake->MakeApi(), nullptr, 12);
		TestTrue(TEXT("Receiver receives video"), Receiver->GetCapabilities().bVideoReceive);
		TestTrue(TEXT("Initialize"), Receiver->Initialize(MakeVideoTestConfig()).IsOk());
		const TSharedRef<FMoQVideoFrameCounter> FrameConsumer = MakeShared<FMoQVideoFrameCounter>();
		Receiver->SetConsumer(FrameConsumer);
		TestTrue(TEXT("Start"), Receiver->Start().IsOk());
		MoQFakeTest::Pump(); // CONNECTED -> mocap subscription only
		TestFalse(TEXT("No video subscription without a sink"), Fake->GetLiveSubscriptions().Contains(MoQVideoTrackSubscription));

		Receiver->SetEncodedVideoSink(Sink);
		TestTrue(TEXT("A sink set while connected subscribes"), Fake->GetLiveSubscriptions().Contains(MoQVideoTrackSubscription));

		Receiver->SetEncodedVideoSink(nullptr);
		TestFalse(TEXT("Clearing the sink releases the subscription"), Fake->GetLiveSubscriptions().Contains(MoQVideoTrackSubscription));
		Receiver->Stop();
	}
	MoQFakeTest::Pump();

	{
		const TSharedRef<IOpen3DReceiver> Receiver = MoQTesting::CreateReceiverForTest(Fake->MakeApi(), nullptr, 13);
		TestTrue(TEXT("Initialize"), Receiver->Initialize(MakeVideoTestConfig()).IsOk());
		Receiver->SetEncodedVideoSink(Sink); // before Start
		const TSharedRef<FMoQVideoFrameCounter> FrameConsumer = MakeShared<FMoQVideoFrameCounter>();
		Receiver->SetConsumer(FrameConsumer);
		TestTrue(TEXT("Start"), Receiver->Start().IsOk());
		MoQFakeTest::Pump();
		TestTrue(TEXT("A sink set before Start subscribes on connect"), Fake->GetLiveSubscriptions().Contains(MoQVideoTrackSubscription));
		Receiver->Stop();
		TestFalse(TEXT("Stop releases the video subscription"), Fake->GetLiveSubscriptions().Contains(MoQVideoTrackSubscription));
	}
	MoQFakeTest::Pump();
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FMoQVideoRoundTripTest, "Open3DBroadcast.Transport.MoQ.Video.RoundTripIsNotAFrame", O3DB_TEST_FLAGS)
bool FMoQVideoRoundTripTest::RunTest(const FString& Parameters)
{
	using namespace MoQVideoTests;
	MoQTesting::InitializeDispatcher();

	const TSharedRef<FMoQFakeFfi, ESPMode::ThreadSafe> Fake = FMoQFakeFfi::Create();
	const TSharedRef<FMoQVideoRecordingSink, ESPMode::ThreadSafe> Sink = MakeShared<FMoQVideoRecordingSink, ESPMode::ThreadSafe>();
	const TSharedRef<FMoQVideoFrameCounter> Consumer = MakeShared<FMoQVideoFrameCounter>();
	constexpr int32 NumAccessUnits = 5;
	{
		const TSharedRef<IOpen3DSender> Sender = MoQTesting::CreateSenderForTest(Fake->MakeApi(), nullptr, 14);
		const TSharedRef<IOpen3DReceiver> Receiver = MoQTesting::CreateReceiverForTest(Fake->MakeApi(), nullptr, 15);
		TestTrue(TEXT("Sender initializes"), Sender->Initialize(MakeVideoTestConfig()).IsOk());
		TestTrue(TEXT("Receiver initializes"), Receiver->Initialize(MakeVideoTestConfig()).IsOk());
		Receiver->SetConsumer(Consumer);
		Receiver->SetEncodedVideoSink(Sink);
		TestTrue(TEXT("Sender starts"), Sender->Start().IsOk());
		MoQFakeTest::Pump(); // the sender announces first
		TestTrue(TEXT("Receiver starts"), Receiver->Start().IsOk());
		MoQFakeTest::Pump();

		const TSharedPtr<IO3DSenderEncodedVideoSink, ESPMode::ThreadSafe> SenderSink = Sender->CreateEncodedVideoSink();
		if (!TestTrue(TEXT("Encoded video sink"), SenderSink.IsValid()))
		{
			return false;
		}
		for (int32 Index = 0; Index < NumAccessUnits; ++Index)
		{
			TestTrue(*FString::Printf(TEXT("Access unit %d accepted"), Index), SenderSink->SubmitAccessUnit(MakeAccessUnit(Index, Index == 0)) == EO3DSendResult::Queued);
		}

		const bool bArrived = O3DTests::PollUntil(5.0,
			[&Sink]() { return Sink->Num() >= NumAccessUnits; },
			[&Receiver, &Sender]() { MoQFakeTest::Pump(); Receiver->Poll(); Sender->Tick(0.0f); });
		TestTrue(TEXT("Every access unit arrived"), bArrived);

		const TArray<FO3DVideoAccessUnit> Received = Sink->Get();
		TestEqual(TEXT("Each exactly once"), Received.Num(), NumAccessUnits);
		FGuid FirstSource;
		for (int32 Index = 0; Index < Received.Num() && Index < NumAccessUnits; ++Index)
		{
			const FO3DVideoAccessUnit Expected = MakeAccessUnit(Index, Index == 0);
			const FO3DVideoAccessUnit& Got = Received[Index];
			TestTrue(*FString::Printf(TEXT("Access unit %d byte-exact and in order"), Index), Got.Data == Expected.Data);
			TestEqual(*FString::Printf(TEXT("Access unit %d frame seq numbered by the sender's sink"), Index), Got.FrameSeq, static_cast<uint32>(Index));
			TestEqual(*FString::Printf(TEXT("Access unit %d keyframe flag"), Index), Got.bKeyframe, Index == 0);
			TestEqual(*FString::Printf(TEXT("Access unit %d stream label"), Index), Got.StreamLabel, Expected.StreamLabel);
			TestEqual(*FString::Printf(TEXT("Access unit %d subject"), Index), Got.SubjectName, Expected.SubjectName);
			TestEqual(*FString::Printf(TEXT("Access unit %d width"), Index), Got.Width, Expected.Width);
			TestTrue(*FString::Printf(TEXT("Access unit %d carries a source GUID"), Index), Got.SourceGuid.IsValid());
			if (Index == 0)
			{
				FirstSource = Got.SourceGuid;
			}
			TestEqual(*FString::Printf(TEXT("Access unit %d from the same source"), Index), Got.SourceGuid, FirstSource);
		}
		TestEqual(TEXT("No video reached the frame consumer"), Consumer->Num(), 0);

		const FO3DTransportStats SenderStats = Sender->GetStats();
		const FO3DTransportStats ReceiverStats = Receiver->GetStats();
		TestEqual(TEXT("Video is not a sent frame"), SenderStats.FramesSent, static_cast<int64>(0));
		TestTrue(TEXT("Video counts as sent bytes, as audio does"), SenderStats.BytesSent > 0);
		TestEqual(TEXT("Video is not a received frame"), ReceiverStats.FramesReceived, static_cast<int64>(0));
		TestEqual(TEXT("No receive errors"), ReceiverStats.ReceiveErrors, static_cast<int64>(0));
		TestEqual(TEXT("Nothing counted as dropped"), SenderStats.DroppedFrames + ReceiverStats.DroppedFrames, static_cast<int64>(0));

		Receiver->Stop();
		Sender->Stop();
	}
	MoQFakeTest::Pump();
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FMoQVideoMalformedTest, "Open3DBroadcast.Transport.MoQ.Video.MalformedPayloadIsAReceiveError", O3DB_TEST_FLAGS)
bool FMoQVideoMalformedTest::RunTest(const FString& Parameters)
{
	using namespace MoQVideoTests;
	MoQTesting::InitializeDispatcher();

	const TSharedRef<FMoQFakeFfi, ESPMode::ThreadSafe> Fake = FMoQFakeFfi::Create();
	const TSharedRef<FMoQVideoRecordingSink, ESPMode::ThreadSafe> Sink = MakeShared<FMoQVideoRecordingSink, ESPMode::ThreadSafe>();
	const TSharedRef<FMoQVideoFrameCounter> Consumer = MakeShared<FMoQVideoFrameCounter>();
	{
		const TSharedRef<IOpen3DReceiver> Receiver = MoQTesting::CreateReceiverForTest(Fake->MakeApi(), nullptr, 16);
		TestTrue(TEXT("Initialize"), Receiver->Initialize(MakeVideoTestConfig()).IsOk());
		Receiver->SetConsumer(Consumer);
		Receiver->SetEncodedVideoSink(Sink);
		TestTrue(TEXT("Start"), Receiver->Start().IsOk());
		MoQFakeTest::Pump();

		TArray<uint8> Valid;
		TestTrue(TEXT("Serialize"), O3DVideo::SerializeVideoPayload(MakeAccessUnit(0, true), Valid));
		TArray<uint8> BadVersion = Valid;
		BadVersion[0] = 2;
		const TArray<uint8> Truncated(Valid.GetData(), O3DVideo::PayloadHeaderBytes - 1);

		TestTrue(TEXT("Bad version delivered"), Fake->DeliverData(MoQVideoTrackNamespace, BadVersion));
		TestTrue(TEXT("Truncated payload delivered"), Fake->DeliverData(MoQVideoTrackNamespace, Truncated));
		TestTrue(TEXT("Valid payload delivered"), Fake->DeliverData(MoQVideoTrackNamespace, Valid));
		MoQFakeTest::Pump();
		Receiver->Poll();

		TestEqual(TEXT("Only the valid access unit reached the sink"), Sink->Num(), 1);
		TestEqual(TEXT("Each malformed payload is a receive error"), Receiver->GetStats().ReceiveErrors, static_cast<int64>(2));
		TestEqual(TEXT("Counted as BadVersion"), MoQTesting::ReceiverGetVideoRejectCount(*Receiver, O3DVideo::EVideoParseError::BadVersion), static_cast<int64>(1));
		TestEqual(TEXT("Counted as Truncated"), MoQTesting::ReceiverGetVideoRejectCount(*Receiver, O3DVideo::EVideoParseError::Truncated), static_cast<int64>(1));
		TestEqual(TEXT("No video reached the frame consumer"), Consumer->Num(), 0);
		Receiver->Stop();
	}
	MoQFakeTest::Pump();
	return true;
}

// The uplink cannot keep up (moq-ffi refuses the access unit): the sender's sink then refuses
// deltas, so the encoder is asked for a keyframe, and nothing undecodable goes out in between.
IMPLEMENT_SIMPLE_AUTOMATION_TEST(FMoQVideoBacklogTest, "Open3DBroadcast.Transport.MoQ.Video.BacklogDropsToNextKeyframe", O3DB_TEST_FLAGS)
bool FMoQVideoBacklogTest::RunTest(const FString& Parameters)
{
	using namespace MoQVideoTests;
	AddExpectedError(TEXT("too slow for what is sent; dropping video"), EAutomationExpectedMessageFlags::Contains, 0);
	MoQTesting::InitializeDispatcher();

	const TSharedRef<FMoQFakeFfi, ESPMode::ThreadSafe> Fake = FMoQFakeFfi::Create();
	const TSharedRef<FMoQVideoRecordingSink, ESPMode::ThreadSafe> Sink = MakeShared<FMoQVideoRecordingSink, ESPMode::ThreadSafe>();
	{
		const TSharedRef<IOpen3DSender> Sender = MoQTesting::CreateSenderForTest(Fake->MakeApi(), nullptr, 17);
		const TSharedRef<IOpen3DReceiver> Receiver = MoQTesting::CreateReceiverForTest(Fake->MakeApi(), nullptr, 18);
		TestTrue(TEXT("Sender initializes"), Sender->Initialize(MakeVideoTestConfig()).IsOk());
		TestTrue(TEXT("Receiver initializes"), Receiver->Initialize(MakeVideoTestConfig()).IsOk());
		const TSharedRef<FMoQVideoFrameCounter> Consumer = MakeShared<FMoQVideoFrameCounter>();
		Receiver->SetConsumer(Consumer);
		Receiver->SetEncodedVideoSink(Sink);
		TestTrue(TEXT("Sender starts"), Sender->Start().IsOk());
		MoQFakeTest::Pump();
		TestTrue(TEXT("Receiver starts"), Receiver->Start().IsOk());
		MoQFakeTest::Pump();
		const TSharedPtr<IO3DSenderEncodedVideoSink, ESPMode::ThreadSafe> SenderSink = Sender->CreateEncodedVideoSink();
		if (!TestTrue(TEXT("Encoded video sink"), SenderSink.IsValid()))
		{
			return false;
		}
		auto PumpBoth = [&Receiver, &Sender]() { MoQFakeTest::Pump(); Receiver->Poll(); Sender->Tick(0.0f); };

		TestTrue(TEXT("Keyframe queued"), SenderSink->SubmitAccessUnit(MakeAccessUnit(0, true)) == EO3DSendResult::Queued);
		TestTrue(TEXT("Keyframe arrived"), O3DTests::PollUntil(5.0, [&Sink]() { return Sink->Num() == 1; }, PumpBoth));

		Fake->SetBacklogged(MoQVideoTrackNamespace, true);
		// The worker refuses the first of these a moment after it was queued; the sink then knows.
		TestTrue(TEXT("Deltas are refused once one was not sent"), O3DTests::PollUntil(5.0,
			[&SenderSink]() { return SenderSink->SubmitAccessUnit(MakeAccessUnit(1, false)) == EO3DSendResult::DroppedBackpressure; }, PumpBoth));
		TestTrue(TEXT("moq-ffi refused it"), Fake->GetBacklogRefusals() >= 1);

		Fake->SetBacklogged(MoQVideoTrackNamespace, false);
		TestTrue(TEXT("Still waiting for a keyframe"), SenderSink->SubmitAccessUnit(MakeAccessUnit(1, false)) == EO3DSendResult::DroppedBackpressure);
		TestTrue(TEXT("A keyframe is queued"), SenderSink->SubmitAccessUnit(MakeAccessUnit(2, true)) == EO3DSendResult::Queued);
		TestTrue(TEXT("...and a delta after it"), SenderSink->SubmitAccessUnit(MakeAccessUnit(3, false)) == EO3DSendResult::Queued);
		TestTrue(TEXT("Both arrived"), O3DTests::PollUntil(5.0, [&Sink]() { return Sink->Num() >= 3; }, PumpBoth));

		const TArray<FO3DVideoAccessUnit> Received = Sink->Get();
		if (TestEqual(TEXT("Nothing between the two keyframes was sent"), Received.Num(), 3))
		{
			TestTrue(TEXT("The second one is the new keyframe"), Received[1].bKeyframe && Received[1].Data == MakeAccessUnit(2, true).Data);
			TestEqual(TEXT("The delta follows it"), Received[2].FrameSeq, Received[1].FrameSeq + 1);
		}
		TestEqual(TEXT("The video publisher was kept"), Fake->GetPublishersDestroyed(), 0);

		Receiver->Stop();
		Sender->Stop();
	}
	MoQFakeTest::Pump();
	return true;
}

#endif // O3D_WITH_TRANSPORT_MOQ

#endif // WITH_DEV_AUTOMATION_TESTS
