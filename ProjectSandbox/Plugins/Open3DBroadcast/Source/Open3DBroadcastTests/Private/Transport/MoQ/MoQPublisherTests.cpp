// Copyright 2026 Lifelike & Believable. All Rights Reserved.

// What the sender does when the relay will not take what it publishes. The Draft 18 moq-ffi
// announces a namespace without waiting for the relay, so a refusal (a subscribe-only relay token)
// shows at moq_create_publisher_ex or at moq_publish_data, and a refused namespace may be
// announced again (moq_ffi.h, moq_announce_namespace). In datagram mode a payload over 1127 bytes
// is refused (moq_ffi.h, moq_publish_data). Everything runs on the fake moq-ffi (MoQFakeFfi.h).

#include "O3DTestHarness.h"

#if WITH_DEV_AUTOMATION_TESTS && O3D_WITH_TRANSPORT_MOQ

#include "Misc/AutomationTest.h"
#include "Testing/MoQTesting.h"
#include "Transport/MoQ/MoQFakeFfi.h"
#include "Transport/O3DTransportTypes.h"

namespace MoQPublisherTest
{
	const FString MocapNamespace = TEXT("mocap/publisher");

	FO3DTransportConfig MakeConfig()
	{
		FO3DTransportConfig Config;
		Config.Transport = TEXT("MoQ");
		Config.Role = EO3DTransportRole::Sender;
		Config.Uri = TEXT("https://fake.relay.invalid:443");
		Config.StreamId = TEXT("publisher/actor");
		return Config;
	}

	int32 CountAnnounces(const TSharedRef<FMoQFakeFfi, ESPMode::ThreadSafe>& Fake, int32 ClientId, const FString& Namespace)
	{
		int32 Count = 0;
		for (const FString& Announced : Fake->GetAnnounced(ClientId))
		{
			Count += Announced == Namespace ? 1 : 0;
		}
		return Count;
	}

	/** What the worker is expected to do with a frame. */
	enum class EOutcome : uint8
	{
		Sent,
		Refused
	};

	/**
	 * Sends one frame of NumBytes and waits until the worker has finished counting it. A refused
	 * mocap frame is counted as a send error and then as a dropped frame; waiting for either one
	 * alone lets the other land during the next call and be taken for the next frame.
	 */
	bool SendAndWait(IOpen3DSender& Sender, int32 NumBytes, EOutcome Expected)
	{
		TArray<uint8> Bytes;
		Bytes.Init(0x5A, NumBytes);
		const FO3DTransportStats Before = Sender.GetStats();
		if (Sender.SendSerialized(FO3DSendPayload::MakeCopy(Bytes.GetData(), Bytes.Num(), TEXT("actor"), 0.0)) != EO3DSendResult::Queued)
		{
			return false;
		}
		return O3DTests::PollUntil(5.0, [&Sender, &Before, Expected]()
		{
			const FO3DTransportStats Now = Sender.GetStats();
			return Expected == EOutcome::Sent
				? Now.FramesSent > Before.FramesSent
				: Now.SendErrors > Before.SendErrors && Now.DroppedFrames > Before.DroppedFrames;
		});
	}
}

// The refusal is not known when the publisher is created: every publish fails until the sender
// drops the publisher and has the namespace announced again.
IMPLEMENT_SIMPLE_AUTOMATION_TEST(FMoQPublisherRefusedRecoversTest, "Open3DBroadcast.Transport.MoQ.Publisher.RefusedNamespaceRecovers", O3DB_TEST_FLAGS)
bool FMoQPublisherRefusedRecoversTest::RunTest(const FString& Parameters)
{
	using namespace MoQPublisherTest;
	// Count 0: at least once. Both are rate-limited, so their number depends on timing.
	AddExpectedError(TEXT("moq_publish_data failed"), EAutomationExpectedMessageFlags::Contains, 0);
	AddExpectedError(TEXT("refused publishing to mocap/publisher"), EAutomationExpectedMessageFlags::Contains, 0);
	MoQTesting::InitializeDispatcher();

	const TSharedRef<FMoQFakeFfi, ESPMode::ThreadSafe> Fake = FMoQFakeFfi::Create();
	Fake->RefuseNamespace(MocapNamespace);
	MoQFakeTest::FManualClock Clock;
	{
		const TSharedRef<IOpen3DSender> Sender = MoQTesting::CreateSenderForTest(Fake->MakeApi(), Clock.AsFunction(), /*JitterSeed=*/21);
		TestTrue(TEXT("Initialize"), Sender->Initialize(MakeConfig()).IsOk());
		TestTrue(TEXT("Start"), Sender->Start().IsOk());
		MoQFakeTest::Pump();
		TestEqual(TEXT("Mocap, control and video publishers created; the refusal is not known yet"), Fake->GetPublishersCreated(), 3);

		TestTrue(TEXT("A frame was handled"), SendAndWait(*Sender, 64, EOutcome::Refused));
		TestEqual(TEXT("The relay refused it: a send error"), Sender->GetStats().SendErrors, static_cast<int64>(1));

		// Clock steps are exact binary fractions so the comparisons are exact.
		Sender->Tick(0.0f); // drops the publisher; 1 failure: announce again in [0.75, 1.0] s
		// The worker may still hold its snapshot of the publisher for a moment.
		TestTrue(TEXT("The refused publisher was dropped"), O3DTests::PollUntil(5.0, [&Fake]() { return Fake->GetPublishersDestroyed() == 1; }));
		for (int32 Index = 0; Index < 5; ++Index)
		{
			Sender->Tick(0.0f);
		}
		TestEqual(TEXT("No retry before the backoff, however often Tick runs"), Fake->GetPublishersCreated(), 3);
		TestEqual(TEXT("Not announced again yet"), CountAnnounces(Fake, 1, MocapNamespace), 1);
		Clock.Advance(0.5);
		Sender->Tick(0.0f);
		TestEqual(TEXT("Still inside the first backoff"), Fake->GetPublishersCreated(), 3);

		Clock.Advance(0.5);
		Sender->Tick(0.0f);
		TestEqual(TEXT("Announced again after the backoff"), CountAnnounces(Fake, 1, MocapNamespace), 2);
		TestEqual(TEXT("A new publisher"), Fake->GetPublishersCreated(), 4);

		// Still refused: the next wait is longer.
		TestTrue(TEXT("A second frame was handled"), SendAndWait(*Sender, 64, EOutcome::Refused));
		Sender->Tick(0.0f); // 2 failures: announce again in [1.5, 2.0] s
		TestTrue(TEXT("Dropped again"), O3DTests::PollUntil(5.0, [&Fake]() { return Fake->GetPublishersDestroyed() == 2; }));
		Clock.Advance(1.25);
		Sender->Tick(0.0f);
		TestEqual(TEXT("No retry inside the second, longer backoff"), Fake->GetPublishersCreated(), 4);

		// The relay accepts the namespace from now on (the token was replaced, say).
		Fake->AcceptNamespace(MocapNamespace);
		Clock.Advance(0.75);
		Sender->Tick(0.0f);
		TestEqual(TEXT("Announced a third time"), CountAnnounces(Fake, 1, MocapNamespace), 3);
		TestEqual(TEXT("A third publisher"), Fake->GetPublishersCreated(), 5);
		TestTrue(TEXT("A third frame was handled"), SendAndWait(*Sender, 64, EOutcome::Sent));
		TestEqual(TEXT("It was published"), Sender->GetStats().FramesSent, static_cast<int64>(1));

		TestEqual(TEXT("The session was never torn down"), Fake->GetClientsCreated(), 1);
		TestEqual(TEXT("...or reconnected"), Fake->GetBlockingLaunches(), 1);
		TestTrue(TEXT("The sender stayed Connected"), Sender->GetConnectionState() == EO3DConnectionState::Connected);

		Sender->Stop();
		Clock.Advance(60.0);
		Sender->Tick(0.0f);
		TestEqual(TEXT("Nothing is announced after Stop"), CountAnnounces(Fake, 1, MocapNamespace), 3);
	}
	MoQFakeTest::Pump();
	return true;
}

// The refusal is already known when the publisher is created: no publisher, and the announce is
// retried with backoff instead of never (or on every Tick).
IMPLEMENT_SIMPLE_AUTOMATION_TEST(FMoQPublisherRefusedAtCreateTest, "Open3DBroadcast.Transport.MoQ.Publisher.RefusalAtCreateRetriesWithBackoff", O3DB_TEST_FLAGS)
bool FMoQPublisherRefusedAtCreateTest::RunTest(const FString& Parameters)
{
	using namespace MoQPublisherTest;
	AddExpectedError(TEXT("Failed to create MoQ mocap publisher"), EAutomationExpectedMessageFlags::Contains, 0);
	MoQTesting::InitializeDispatcher();

	const TSharedRef<FMoQFakeFfi, ESPMode::ThreadSafe> Fake = FMoQFakeFfi::Create();
	Fake->RefuseNamespace(MocapNamespace);
	Fake->bRefusalKnownAtCreate = true;
	MoQFakeTest::FManualClock Clock;
	{
		const TSharedRef<IOpen3DSender> Sender = MoQTesting::CreateSenderForTest(Fake->MakeApi(), Clock.AsFunction(), /*JitterSeed=*/22);
		TestTrue(TEXT("Initialize"), Sender->Initialize(MakeConfig()).IsOk());
		TestTrue(TEXT("Start"), Sender->Start().IsOk());
		MoQFakeTest::Pump(); // connected; mocap refused at create: 1 failure, retry in [0.75, 1.0] s
		TestEqual(TEXT("Only the control and video publishers exist"), Fake->GetPublishersCreated(), 2);
		TestTrue(TEXT("The sender is Connected all the same"), Sender->GetConnectionState() == EO3DConnectionState::Connected);

		for (int32 Index = 0; Index < 5; ++Index)
		{
			Sender->Tick(0.0f);
		}
		TestEqual(TEXT("No retry before the backoff, however often Tick runs"), CountAnnounces(Fake, 1, MocapNamespace), 1);

		Clock.Advance(1.0);
		Sender->Tick(0.0f); // announced again, refused again: 2 failures, retry in [1.5, 2.0] s
		TestEqual(TEXT("Announced again after the backoff"), CountAnnounces(Fake, 1, MocapNamespace), 2);
		TestEqual(TEXT("Still no mocap publisher"), Fake->GetPublishersCreated(), 2);

		Fake->AcceptNamespace(MocapNamespace);
		Clock.Advance(1.25);
		Sender->Tick(0.0f);
		TestEqual(TEXT("No retry inside the second, longer backoff"), CountAnnounces(Fake, 1, MocapNamespace), 2);
		Clock.Advance(0.75);
		Sender->Tick(0.0f);
		TestEqual(TEXT("Announced a third time"), CountAnnounces(Fake, 1, MocapNamespace), 3);
		TestEqual(TEXT("The mocap publisher exists now"), Fake->GetPublishersCreated(), 3);
		TestEqual(TEXT("One session throughout"), Fake->GetClientsCreated(), 1);

		Sender->Stop();
	}
	MoQFakeTest::Pump();
	return true;
}

// The uplink cannot keep up: the frame is dropped, and the track is neither dropped nor announced
// again (moq-ffi answers with a code of its own, not with the relay's refusal).
IMPLEMENT_SIMPLE_AUTOMATION_TEST(FMoQPublisherBacklogTest, "Open3DBroadcast.Transport.MoQ.Publisher.BacklogIsNotARefusal", O3DB_TEST_FLAGS)
bool FMoQPublisherBacklogTest::RunTest(const FString& Parameters)
{
	using namespace MoQPublisherTest;
	// Count 0: at least once; the warning is rate-limited.
	AddExpectedError(TEXT("too slow for what is sent; dropping mocap"), EAutomationExpectedMessageFlags::Contains, 0);
	MoQTesting::InitializeDispatcher();

	const TSharedRef<FMoQFakeFfi, ESPMode::ThreadSafe> Fake = FMoQFakeFfi::Create();
	MoQFakeTest::FManualClock Clock;
	{
		const TSharedRef<IOpen3DSender> Sender = MoQTesting::CreateSenderForTest(Fake->MakeApi(), Clock.AsFunction(), /*JitterSeed=*/24);
		TestTrue(TEXT("Initialize"), Sender->Initialize(MakeConfig()).IsOk());
		TestTrue(TEXT("Start"), Sender->Start().IsOk());
		MoQFakeTest::Pump();
		TestTrue(TEXT("A frame goes out"), SendAndWait(*Sender, 64, EOutcome::Sent));

		Fake->SetBacklogged(MocapNamespace, true);
		TArray<uint8> Bytes;
		Bytes.Init(0x5A, 64);
		TestTrue(TEXT("A frame is queued"), Sender->SendSerialized(FO3DSendPayload::MakeCopy(Bytes.GetData(), Bytes.Num(), TEXT("actor"), 0.0)) == EO3DSendResult::Queued);
		TestTrue(TEXT("It counts as dropped"), O3DTests::PollUntil(5.0, [&Sender]() { return Sender->GetStats().DroppedFrames == 1; }));
		TestEqual(TEXT("...not as a send error"), Sender->GetStats().SendErrors, static_cast<int64>(0));
		for (int32 Index = 0; Index < 3; ++Index)
		{
			Clock.Advance(1.0);
			Sender->Tick(0.0f);
		}
		TestEqual(TEXT("The publisher was kept"), Fake->GetPublishersDestroyed(), 0);
		TestEqual(TEXT("The namespace was not announced again"), CountAnnounces(Fake, 1, MocapNamespace), 1);

		Fake->SetBacklogged(MocapNamespace, false);
		TestTrue(TEXT("The next frame goes out on the same publisher"), SendAndWait(*Sender, 64, EOutcome::Sent));
		TestEqual(TEXT("One session throughout"), Fake->GetClientsCreated(), 1);
		Sender->Stop();
	}
	MoQFakeTest::Pump();
	return true;
}

// Datagram mode: a frame that does not fit one datagram is refused by moq-ffi. The sender says so
// once, keeps counting, and keeps the track for frames that fit.
IMPLEMENT_SIMPLE_AUTOMATION_TEST(FMoQPublisherDatagramSizeTest, "Open3DBroadcast.Transport.MoQ.Publisher.DatagramSizeRefusalLoggedOnce", O3DB_TEST_FLAGS)
bool FMoQPublisherDatagramSizeTest::RunTest(const FString& Parameters)
{
	using namespace MoQPublisherTest;
	AddExpectedError(TEXT("MoQ datagram delivery refused"), EAutomationExpectedMessageFlags::Contains, 1);
	MoQTesting::InitializeDispatcher();

	FO3DLogCapture Capture;
	const TSharedRef<FMoQFakeFfi, ESPMode::ThreadSafe> Fake = FMoQFakeFfi::Create();
	FO3DTransportConfig Config = MakeConfig();
	Config.AdvancedParams.Add(TEXT("delivery_mode"), TEXT("datagram"));
	{
		const TSharedRef<IOpen3DSender> Sender = MoQTesting::CreateSenderForTest(Fake->MakeApi(), nullptr, /*JitterSeed=*/23);
		TestTrue(TEXT("Initialize: datagram mode is allowed"), Sender->Initialize(Config).IsOk());
		TestTrue(TEXT("Start"), Sender->Start().IsOk());
		MoQFakeTest::Pump();

		for (int32 Index = 0; Index < 3; ++Index)
		{
			TestTrue(TEXT("An oversized frame was handled"), SendAndWait(*Sender, 2000, EOutcome::Refused));
			Sender->Tick(0.0f);
		}
		TestEqual(TEXT("Each refused frame is a send error"), Sender->GetStats().SendErrors, static_cast<int64>(3));
		TestEqual(TEXT("None was sent"), Sender->GetStats().FramesSent, static_cast<int64>(0));
		TestTrue(TEXT("The error names the frame size"), Capture.AnyLineContains(TEXT("2000-byte frame")));
		TestTrue(TEXT("...the limit, from moq-ffi's message"), Capture.AnyLineContains(TEXT("1127 bytes")));
		TestTrue(TEXT("...and the way out"), Capture.AnyLineContains(TEXT("delivery_mode=stream")));

		TestTrue(TEXT("A frame that fits was handled"), SendAndWait(*Sender, 512, EOutcome::Sent));
		TestEqual(TEXT("...and sent: the track still works"), Sender->GetStats().FramesSent, static_cast<int64>(1));
		TestEqual(TEXT("The publisher was kept"), Fake->GetPublishersDestroyed(), 0);

		Sender->Stop();
	}
	MoQFakeTest::Pump();
	return true;
}

// A publish on a session that has just ended fails with MOQ_ERROR_NOT_CONNECTED (moq_ffi.h,
// moq_publish_data) before the end reaches the game thread. That is the session's end, which the
// reconnect handles, not a namespace the relay refused: the sender must not drop the publisher,
// announce again or blame the relay token for it.
IMPLEMENT_SIMPLE_AUTOMATION_TEST(FMoQPublisherSessionEndNotRefusalTest, "Open3DBroadcast.Transport.MoQ.Publisher.SessionEndIsNotARefusal", O3DB_TEST_FLAGS)
bool FMoQPublisherSessionEndNotRefusalTest::RunTest(const FString& Parameters)
{
	using namespace MoQPublisherTest;
	AddExpectedError(TEXT("moq_publish_data failed"), EAutomationExpectedMessageFlags::Contains, 0);
	AddExpectedError(TEXT("MoQ session state"), EAutomationExpectedMessageFlags::Contains, 1);
	MoQTesting::InitializeDispatcher();

	FO3DLogCapture Capture;
	const TSharedRef<FMoQFakeFfi, ESPMode::ThreadSafe> Fake = FMoQFakeFfi::Create();
	MoQFakeTest::FManualClock Clock;
	{
		const TSharedRef<IOpen3DSender> Sender = MoQTesting::CreateSenderForTest(Fake->MakeApi(), Clock.AsFunction(), /*JitterSeed=*/24);
		TestTrue(TEXT("Initialize"), Sender->Initialize(MakeConfig()).IsOk());
		TestTrue(TEXT("Start"), Sender->Start().IsOk());
		MoQFakeTest::Pump();
		TestEqual(TEXT("Mocap, control and video publishers"), Fake->GetPublishersCreated(), 3);

		// A session that had been up for a while ends; the game thread has not heard yet.
		Clock.Advance(16.0);
		TestTrue(TEXT("The session ended on a library thread"), MoQFakeTest::EndSessionOnAnotherThread(Fake, 1, MOQ_STATE_FAILED, TEXT("connection lost")));
		TestTrue(TEXT("A frame published on the dead session failed"), SendAndWait(*Sender, 64, EOutcome::Refused));
		Sender->Tick(0.0f);
		Clock.Advance(1.0);
		Sender->Tick(0.0f);

		TestEqual(TEXT("No publisher was dropped as refused"), Fake->GetPublishersDestroyed(), 0);
		TestEqual(TEXT("Nothing was announced again"), CountAnnounces(Fake, 1, MocapNamespace), 1);
		TestFalse(TEXT("The relay token is not blamed"), Capture.AnyLineContains(TEXT("refused publishing")));

		MoQFakeTest::Pump(); // the session's end reaches the game thread
		TestTrue(TEXT("The sender reconnects instead"), Sender->GetConnectionState() == EO3DConnectionState::Reconnecting);
		TestEqual(TEXT("The dead session's publishers were released with it"), Fake->GetPublishersDestroyed(), 3);

		Sender->Stop();
	}
	MoQFakeTest::Pump();
	return true;
}

#endif // WITH_DEV_AUTOMATION_TESTS && O3D_WITH_TRANSPORT_MOQ
