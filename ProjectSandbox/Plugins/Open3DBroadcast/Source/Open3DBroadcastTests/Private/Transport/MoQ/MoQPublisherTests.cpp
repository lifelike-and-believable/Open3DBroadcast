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

	/** Sends one frame of NumBytes and waits until the worker has published it or failed to. */
	bool SendAndWait(IOpen3DSender& Sender, int32 NumBytes)
	{
		TArray<uint8> Bytes;
		Bytes.Init(0x5A, NumBytes);
		const FO3DTransportStats Before = Sender.GetStats();
		if (Sender.SendSerialized(FO3DSendPayload::MakeCopy(Bytes.GetData(), Bytes.Num(), TEXT("actor"), 0.0)) != EO3DSendResult::Queued)
		{
			return false;
		}
		return O3DTests::PollUntil(5.0, [&Sender, &Before]()
		{
			const FO3DTransportStats Now = Sender.GetStats();
			return Now.FramesSent + Now.SendErrors + Now.DroppedFrames > Before.FramesSent + Before.SendErrors + Before.DroppedFrames;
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
		TestEqual(TEXT("Mocap and control publishers created; the refusal is not known yet"), Fake->GetPublishersCreated(), 2);

		TestTrue(TEXT("A frame was handled"), SendAndWait(*Sender, 64));
		TestEqual(TEXT("The relay refused it: a send error"), Sender->GetStats().SendErrors, static_cast<int64>(1));

		// Clock steps are exact binary fractions so the comparisons are exact.
		Sender->Tick(0.0f); // drops the publisher; 1 failure: announce again in [0.75, 1.0] s
		// The worker may still hold its snapshot of the publisher for a moment.
		TestTrue(TEXT("The refused publisher was dropped"), O3DTests::PollUntil(5.0, [&Fake]() { return Fake->GetPublishersDestroyed() == 1; }));
		for (int32 Index = 0; Index < 5; ++Index)
		{
			Sender->Tick(0.0f);
		}
		TestEqual(TEXT("No retry before the backoff, however often Tick runs"), Fake->GetPublishersCreated(), 2);
		TestEqual(TEXT("Not announced again yet"), CountAnnounces(Fake, 1, MocapNamespace), 1);
		Clock.Advance(0.5);
		Sender->Tick(0.0f);
		TestEqual(TEXT("Still inside the first backoff"), Fake->GetPublishersCreated(), 2);

		Clock.Advance(0.5);
		Sender->Tick(0.0f);
		TestEqual(TEXT("Announced again after the backoff"), CountAnnounces(Fake, 1, MocapNamespace), 2);
		TestEqual(TEXT("A new publisher"), Fake->GetPublishersCreated(), 3);

		// Still refused: the next wait is longer.
		TestTrue(TEXT("A second frame was handled"), SendAndWait(*Sender, 64));
		Sender->Tick(0.0f); // 2 failures: announce again in [1.5, 2.0] s
		TestTrue(TEXT("Dropped again"), O3DTests::PollUntil(5.0, [&Fake]() { return Fake->GetPublishersDestroyed() == 2; }));
		Clock.Advance(1.25);
		Sender->Tick(0.0f);
		TestEqual(TEXT("No retry inside the second, longer backoff"), Fake->GetPublishersCreated(), 3);

		// The relay accepts the namespace from now on (the token was replaced, say).
		Fake->AcceptNamespace(MocapNamespace);
		Clock.Advance(0.75);
		Sender->Tick(0.0f);
		TestEqual(TEXT("Announced a third time"), CountAnnounces(Fake, 1, MocapNamespace), 3);
		TestEqual(TEXT("A third publisher"), Fake->GetPublishersCreated(), 4);
		TestTrue(TEXT("A third frame was handled"), SendAndWait(*Sender, 64));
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
		TestEqual(TEXT("Only the control publisher exists"), Fake->GetPublishersCreated(), 1);
		TestTrue(TEXT("The sender is Connected all the same"), Sender->GetConnectionState() == EO3DConnectionState::Connected);

		for (int32 Index = 0; Index < 5; ++Index)
		{
			Sender->Tick(0.0f);
		}
		TestEqual(TEXT("No retry before the backoff, however often Tick runs"), CountAnnounces(Fake, 1, MocapNamespace), 1);

		Clock.Advance(1.0);
		Sender->Tick(0.0f); // announced again, refused again: 2 failures, retry in [1.5, 2.0] s
		TestEqual(TEXT("Announced again after the backoff"), CountAnnounces(Fake, 1, MocapNamespace), 2);
		TestEqual(TEXT("Still no mocap publisher"), Fake->GetPublishersCreated(), 1);

		Fake->AcceptNamespace(MocapNamespace);
		Clock.Advance(1.25);
		Sender->Tick(0.0f);
		TestEqual(TEXT("No retry inside the second, longer backoff"), CountAnnounces(Fake, 1, MocapNamespace), 2);
		Clock.Advance(0.75);
		Sender->Tick(0.0f);
		TestEqual(TEXT("Announced a third time"), CountAnnounces(Fake, 1, MocapNamespace), 3);
		TestEqual(TEXT("The mocap publisher exists now"), Fake->GetPublishersCreated(), 2);
		TestEqual(TEXT("One session throughout"), Fake->GetClientsCreated(), 1);

		Sender->Stop();
	}
	MoQFakeTest::Pump();
	return true;
}

#endif // WITH_DEV_AUTOMATION_TESTS && O3D_WITH_TRANSPORT_MOQ
