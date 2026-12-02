// Copyright 2026 Lifelike & Believable. All Rights Reserved.

// A MoQ session that ends on its own after it connected. The Draft 18 moq-ffi reports it from a
// library thread as FAILED (session error) or DISCONNECTED (clean close), with the reason as that
// thread's last error (moq_ffi.h, moq_connect); a relay that refuses the relay token does exactly
// this a moment after CONNECTED. The transport must notice, say why, reconnect with backoff and
// build its publishers and subscribers again. Everything runs on the fake moq-ffi (MoQFakeFfi.h),
// whose EndSession models that report.

#include "O3DTestHarness.h"

#if WITH_DEV_AUTOMATION_TESTS && O3D_WITH_TRANSPORT_MOQ

#include "Misc/AutomationTest.h"
#include "Testing/MoQTesting.h"
#include "Transport/MoQ/MoQFakeFfi.h"
#include "Transport/O3DTransportTypes.h"

namespace MoQSessionEndTest
{
	const FString MocapNamespace = TEXT("mocap/session_end");
	const FString ControlNamespace = TEXT("control/session_end");
	/** Longer than the time a session must stay up before its end stops counting as a failed connect. */
	constexpr double LongSessionSeconds = 16.0;

	FO3DTransportConfig MakeConfig(bool bSender)
	{
		FO3DTransportConfig Config;
		Config.Transport = TEXT("MoQ");
		Config.Role = bSender ? EO3DTransportRole::Sender : EO3DTransportRole::Receiver;
		Config.Uri = TEXT("https://fake.relay.invalid:443");
		Config.StreamId = TEXT("session_end/actor");
		return Config;
	}

	/** Records the reasons of the Reconnecting changes a transport reports. Game thread only here. */
	struct FLossRecorder
	{
		TSharedRef<TArray<FString>> Reasons = MakeShared<TArray<FString>>();

		FO3DConnectionStateCallback MakeCallback() const
		{
			TSharedRef<TArray<FString>> Shared = Reasons;
			return [Shared](EO3DConnectionState NewState, const FO3DTransportResult& Reason)
			{
				if (NewState == EO3DConnectionState::Reconnecting)
				{
					Shared->Add(Reason.Message);
				}
			};
		}
	};
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FMoQSessionEndSenderReconnectsTest, "Open3DBroadcast.Transport.MoQ.SessionEnd.SenderReconnectsAfterFailed", O3DB_TEST_FLAGS)
bool FMoQSessionEndSenderReconnectsTest::RunTest(const FString& Parameters)
{
	using namespace MoQSessionEndTest;
	AddExpectedError(TEXT("MoQ session state"), EAutomationExpectedMessageFlags::Contains, 1);
	MoQTesting::InitializeDispatcher();

	const TSharedRef<FMoQFakeFfi, ESPMode::ThreadSafe> Fake = FMoQFakeFfi::Create();
	MoQFakeTest::FManualClock Clock;
	FLossRecorder Losses;
	{
		const TSharedRef<IOpen3DSender> Sender = MoQTesting::CreateSenderForTest(Fake->MakeApi(), Clock.AsFunction(), /*JitterSeed=*/11);
		Sender->SetStateChangedCallback(Losses.MakeCallback());
		TestTrue(TEXT("Initialize"), Sender->Initialize(MakeConfig(true)).IsOk());
		TestTrue(TEXT("Start"), Sender->Start().IsOk());
		MoQFakeTest::Pump();
		TestTrue(TEXT("Connected"), Sender->GetConnectionState() == EO3DConnectionState::Connected);
		TestEqual(TEXT("Mocap, control and video publishers on the first session"), Fake->GetPublishersCreated(), 3);

		Clock.Advance(LongSessionSeconds);
		TestTrue(TEXT("The session ended on a library thread"), MoQFakeTest::EndSessionOnAnotherThread(Fake, 1, MOQ_STATE_FAILED, TEXT("webtransport error: connection lost")));
		MoQFakeTest::Pump();
		TestTrue(TEXT("The sender noticed: Reconnecting"), Sender->GetConnectionState() == EO3DConnectionState::Reconnecting);
		TestEqual(TEXT("The dead session's publishers were released"), Fake->GetPublishersDestroyed(), 3);
		if (TestEqual(TEXT("One loss reported"), Losses.Reasons->Num(), 1))
		{
			TestTrue(TEXT("The loss says why"), (*Losses.Reasons)[0].Contains(TEXT("Session ended: webtransport error: connection lost")));
		}

		Sender->Tick(0.0f);
		TestEqual(TEXT("No reconnect before the backoff"), Fake->GetBlockingLaunches(), 1);
		Clock.Advance(1.0); // one failure: backoff at most 1.0 s
		Sender->Tick(0.0f);
		TestEqual(TEXT("Reconnect after the backoff"), Fake->GetBlockingLaunches(), 2);
		MoQFakeTest::Pump();

		TestEqual(TEXT("The reconnect used a new client"), Fake->GetClientsCreated(), 2);
		TestTrue(TEXT("Mocap announced again on the new session"), Fake->GetAnnounced(2).Contains(MocapNamespace));
		TestTrue(TEXT("Control announced again on the new session"), Fake->GetAnnounced(2).Contains(ControlNamespace));
		TestEqual(TEXT("Publishers created again"), Fake->GetPublishersCreated(), 6);
		TestTrue(TEXT("Connected again"), Sender->GetConnectionState() == EO3DConnectionState::Connected);

		Sender->Stop();
	}
	MoQFakeTest::Pump();
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FMoQSessionEndReceiverReconnectsTest, "Open3DBroadcast.Transport.MoQ.SessionEnd.ReceiverReconnectsAfterFailed", O3DB_TEST_FLAGS)
bool FMoQSessionEndReceiverReconnectsTest::RunTest(const FString& Parameters)
{
	using namespace MoQSessionEndTest;
	AddExpectedError(TEXT("MoQ session state"), EAutomationExpectedMessageFlags::Contains, 1);
	MoQTesting::InitializeDispatcher();

	const TSharedRef<FMoQFakeFfi, ESPMode::ThreadSafe> Fake = FMoQFakeFfi::Create();
	MoQFakeTest::FManualClock Clock;
	FLossRecorder Losses;
	{
		const TSharedRef<IOpen3DReceiver> Receiver = MoQTesting::CreateReceiverForTest(Fake->MakeApi(), Clock.AsFunction(), /*JitterSeed=*/12);
		Receiver->SetStateChangedCallback(Losses.MakeCallback());
		TestTrue(TEXT("Initialize"), Receiver->Initialize(MakeConfig(false)).IsOk());
		Receiver->SetConsumer(MakeShared<FO3DRecordingFrameConsumer>());
		TestTrue(TEXT("Start"), Receiver->Start().IsOk());
		MoQFakeTest::Pump();
		TestEqual(TEXT("Subscribed to mocap on the first session"), Fake->GetLiveSubscriptions().Num(), 1);

		Clock.Advance(LongSessionSeconds);
		TestTrue(TEXT("The session ended on a library thread"), MoQFakeTest::EndSessionOnAnotherThread(Fake, 1, MOQ_STATE_FAILED, TEXT("webtransport error: connection lost")));
		MoQFakeTest::Pump();
		TestTrue(TEXT("The receiver noticed: Reconnecting"), Receiver->GetConnectionState() == EO3DConnectionState::Reconnecting);
		TestEqual(TEXT("The dead session's subscriber was released"), Fake->GetLiveSubscriptions().Num(), 0);
		if (TestEqual(TEXT("One loss reported"), Losses.Reasons->Num(), 1))
		{
			TestTrue(TEXT("The loss says why"), (*Losses.Reasons)[0].Contains(TEXT("Session ended: webtransport error: connection lost")));
		}

		Receiver->Poll();
		TestEqual(TEXT("No reconnect before the backoff"), Fake->GetBlockingLaunches(), 1);
		Clock.Advance(1.0); // one failure: backoff at most 1.0 s
		Receiver->Poll();
		TestEqual(TEXT("Reconnect after the backoff"), Fake->GetBlockingLaunches(), 2);
		MoQFakeTest::Pump();

		TestEqual(TEXT("The reconnect used a new client"), Fake->GetClientsCreated(), 2);
		TestEqual(TEXT("Subscribed again on the new session"), Fake->GetLiveSubscriptions().Num(), 1);
		TestTrue(TEXT("Connected again"), Receiver->GetConnectionState() == EO3DConnectionState::Connected);

		Receiver->Stop();
	}
	MoQFakeTest::Pump();
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FMoQSessionEndOnePerAttemptTest, "Open3DBroadcast.Transport.MoQ.SessionEnd.OneEndPerAttempt", O3DB_TEST_FLAGS)
bool FMoQSessionEndOnePerAttemptTest::RunTest(const FString& Parameters)
{
	using namespace MoQSessionEndTest;
	AddExpectedError(TEXT("MoQ session state"), EAutomationExpectedMessageFlags::Contains, 1);
	MoQTesting::InitializeDispatcher();

	// Declared before the session so they outlive its handler.
	int32 Connected = 0;
	int32 Failed = 0;
	int32 Disconnected = 0;

	const TSharedRef<FMoQFakeFfi, ESPMode::ThreadSafe> Fake = FMoQFakeFfi::Create();
	FMoQTestSession Session(Fake->MakeApi());
	TestTrue(TEXT("Initialize"), Session.Initialize(TEXT("https://fake.relay.invalid:443")).IsOk());
	Session.AddConnectionStateHandler([&Connected, &Failed, &Disconnected](MoqConnectionState State)
	{
		Connected += (State == MOQ_STATE_CONNECTED) ? 1 : 0;
		Failed += (State == MOQ_STATE_FAILED) ? 1 : 0;
		Disconnected += (State == MOQ_STATE_DISCONNECTED) ? 1 : 0;
	});

	TestTrue(TEXT("Connect starts"), Session.Connect().IsOk());
	MoQFakeTest::Pump();
	TestEqual(TEXT("CONNECTED reported"), Connected, 1);

	// FAILED after CONNECTED is the end of the attempt and is reported.
	TestTrue(TEXT("Session ended"), MoQFakeTest::EndSessionOnAnotherThread(Fake, 1, MOQ_STATE_FAILED, TEXT("closed by peer")));
	MoQFakeTest::Pump();
	TestEqual(TEXT("FAILED after CONNECTED reported"), Failed, 1);
	TestFalse(TEXT("The session reads as not connected"), Session.IsConnected());

	// Nothing more for that attempt, whatever arrives.
	Fake->FireConnectionState(1, MOQ_STATE_DISCONNECTED);
	Fake->FireConnectionState(1, MOQ_STATE_FAILED);
	Fake->FireConnectionState(1, MOQ_STATE_CONNECTED);
	MoQFakeTest::Pump();
	TestEqual(TEXT("No second FAILED"), Failed, 1);
	TestEqual(TEXT("No DISCONNECTED after the end"), Disconnected, 0);
	TestEqual(TEXT("No CONNECTED after the end"), Connected, 1);
	TestFalse(TEXT("Still not connected"), Session.IsConnected());

	// A new attempt; the old client's late reports are stale and change nothing.
	TestTrue(TEXT("Second connect starts"), Session.Connect().IsOk());
	MoQFakeTest::Pump();
	TestEqual(TEXT("CONNECTED on the second attempt"), Connected, 2);
	Fake->FireConnectionState(1, MOQ_STATE_FAILED);
	Fake->FireConnectionState(1, MOQ_STATE_DISCONNECTED);
	MoQFakeTest::Pump();
	TestEqual(TEXT("A stale attempt's FAILED is ignored"), Failed, 1);
	TestEqual(TEXT("A stale attempt's DISCONNECTED is ignored"), Disconnected, 0);
	TestTrue(TEXT("The current session stays connected"), Session.IsConnected());

	Session.Disconnect();
	MoQFakeTest::Pump();
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FMoQSessionEndReasonTest, "Open3DBroadcast.Transport.MoQ.SessionEnd.ReasonCapturedAndRedacted", O3DB_TEST_FLAGS)
bool FMoQSessionEndReasonTest::RunTest(const FString& Parameters)
{
	using namespace MoQSessionEndTest;
	AddExpectedError(TEXT("MoQ session state"), EAutomationExpectedMessageFlags::Contains, 1);
	MoQTesting::InitializeDispatcher();

	const FString RelayUrl = TEXT("https://draft-18.relay.example.invalid");
	// JWT-shaped, like Cloudflare's relay tokens.
	const FString Token = TEXT("eyJhbGciOiJFUzI1NiJ9.eyJyZWxheSI6Im8zZGItZW5kIn0.c2lnbmF0dXJlLW8zZGItZW5k");
	const uint32 GameThread = FPlatformTLS::GetCurrentThreadId();

	FO3DLogCapture Capture;
	const TSharedRef<FMoQFakeFfi, ESPMode::ThreadSafe> Fake = FMoQFakeFfi::Create();
	FMoQTestSession Session(Fake->MakeApi());
	TestTrue(TEXT("Initialize"), Session.Initialize(RelayUrl, Token).IsOk());
	TestTrue(TEXT("Connect starts"), Session.Connect().IsOk());
	MoQFakeTest::Pump();
	TestTrue(TEXT("Connected"), Session.IsConnected());
	TestEqual(TEXT("A successful connect reads no last error"), Fake->GetLastErrorCalls(), 0);
	if (!TestEqual(TEXT("One connect"), Fake->GetConnectUrls().Num(), 1))
	{
		return false;
	}

	// moq-ffi strips the URL path from this text itself; a text that quotes the whole connect
	// URL is the worst case for the plugin's own redaction.
	const FString Reason = FString::Printf(TEXT("closed by peer: 3 (bad path %s)"), *Fake->GetConnectUrls()[0]);
	TestTrue(TEXT("Session ended"), MoQFakeTest::EndSessionOnAnotherThread(Fake, 1, MOQ_STATE_FAILED, Reason));
	MoQFakeTest::Pump();

	const FString Kept = Session.GetLastConnectError();
	TestTrue(TEXT("The reason is kept"), Kept.Contains(TEXT("Session ended: closed by peer: 3")));
	TestTrue(TEXT("The reason still names the relay host"), Kept.Contains(TEXT("draft-18.relay.example.invalid")));
	TestFalse(TEXT("The reason does not show the token"), Kept.Contains(Token));
	TestEqual(TEXT("The reason was read once"), Fake->GetLastErrorCalls(), 1);
	TestTrue(TEXT("...on the thread that ran the callback, not the game thread"),
		Fake->GetLastErrorCallerThreads().Num() == 1 && Fake->GetLastErrorCallerThreads()[0] != GameThread);

	TestTrue(TEXT("The reason was logged"), Capture.AnyLineContains(TEXT("Session ended: closed by peer: 3")));
	TestFalse(TEXT("No log line contains the token"), Capture.AnyLineContains(Token));

	Session.Disconnect();
	MoQFakeTest::Pump();
	return true;
}

// A relay that refuses the relay token accepts the connection and ends the session a moment
// later. Such a session must not reset the reconnect backoff, or the transport would reconnect
// about twice a second for as long as the token stays wrong.
IMPLEMENT_SIMPLE_AUTOMATION_TEST(FMoQSessionEndEarlyBackoffTest, "Open3DBroadcast.Transport.MoQ.SessionEnd.EarlyEndKeepsBackingOff", O3DB_TEST_FLAGS)
bool FMoQSessionEndEarlyBackoffTest::RunTest(const FString& Parameters)
{
	using namespace MoQSessionEndTest;
	AddExpectedError(TEXT("MoQ session state"), EAutomationExpectedMessageFlags::Contains, 3);
	AddExpectedError(TEXT("after it connected"), EAutomationExpectedMessageFlags::Contains, 2);
	MoQTesting::InitializeDispatcher();

	const TSharedRef<FMoQFakeFfi, ESPMode::ThreadSafe> Fake = FMoQFakeFfi::Create();
	MoQFakeTest::FManualClock Clock;
	FLossRecorder Losses;
	{
		const TSharedRef<IOpen3DSender> Sender = MoQTesting::CreateSenderForTest(Fake->MakeApi(), Clock.AsFunction(), /*JitterSeed=*/13);
		Sender->SetStateChangedCallback(Losses.MakeCallback());
		TestTrue(TEXT("Initialize"), Sender->Initialize(MakeConfig(true)).IsOk());
		TestTrue(TEXT("Start"), Sender->Start().IsOk());
		MoQFakeTest::Pump();

		// Clock steps are exact binary fractions so the comparisons are exact.
		Clock.Advance(0.25);
		TestTrue(TEXT("Session 1 ended at once"), MoQFakeTest::EndSessionOnAnotherThread(Fake, 1, MOQ_STATE_FAILED, TEXT("closed by peer: 3 (token refused)")));
		MoQFakeTest::Pump(); // 1 failure: next attempt in [0.75, 1.0] s
		if (TestEqual(TEXT("The loss was reported"), Losses.Reasons->Num(), 1))
		{
			TestTrue(TEXT("It says the relay ended the session right after connecting"), (*Losses.Reasons)[0].Contains(TEXT("after it connected")));
			TestTrue(TEXT("It names the usual cause"), (*Losses.Reasons)[0].Contains(TEXT("Relay Token")));
			TestTrue(TEXT("It carries the relay's reason"), (*Losses.Reasons)[0].Contains(TEXT("token refused")));
		}

		Clock.Advance(0.5);
		Sender->Tick(0.0f);
		TestEqual(TEXT("No retry inside the first backoff"), Fake->GetBlockingLaunches(), 1);
		Clock.Advance(0.5);
		Sender->Tick(0.0f);
		TestEqual(TEXT("Retry after the first backoff"), Fake->GetBlockingLaunches(), 2);
		MoQFakeTest::Pump(); // CONNECTED again; the failure count stays

		Clock.Advance(0.25);
		TestTrue(TEXT("Session 2 ended at once"), MoQFakeTest::EndSessionOnAnotherThread(Fake, 2, MOQ_STATE_DISCONNECTED, TEXT("closed")));
		MoQFakeTest::Pump(); // 2 failures, a clean close counts too: next attempt in [1.5, 2.0] s

		Clock.Advance(1.25);
		Sender->Tick(0.0f);
		TestEqual(TEXT("No retry inside the second, longer backoff"), Fake->GetBlockingLaunches(), 2);
		Clock.Advance(0.75);
		Sender->Tick(0.0f);
		TestEqual(TEXT("Retry after the second backoff"), Fake->GetBlockingLaunches(), 3);
		MoQFakeTest::Pump();

		// A session that stays up clears the count: its loss waits like a first failure.
		Clock.Advance(LongSessionSeconds);
		TestTrue(TEXT("Session 3 ended after a long time"), MoQFakeTest::EndSessionOnAnotherThread(Fake, 3, MOQ_STATE_FAILED, TEXT("connection lost")));
		MoQFakeTest::Pump(); // 1 failure: next attempt in [0.75, 1.0] s
		if (TestEqual(TEXT("Three losses reported"), Losses.Reasons->Num(), 3))
		{
			TestFalse(TEXT("A long session's loss does not point at the token"), (*Losses.Reasons)[2].Contains(TEXT("Relay Token")));
		}
		Clock.Advance(0.5);
		Sender->Tick(0.0f);
		TestEqual(TEXT("No retry inside the backoff"), Fake->GetBlockingLaunches(), 3);
		Clock.Advance(0.5);
		Sender->Tick(0.0f);
		TestEqual(TEXT("Retry after a first-failure backoff"), Fake->GetBlockingLaunches(), 4);
		MoQFakeTest::Pump();

		Sender->Stop();
	}
	MoQFakeTest::Pump();
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FMoQSessionEndReceiverEarlyBackoffTest, "Open3DBroadcast.Transport.MoQ.SessionEnd.ReceiverEarlyEndKeepsBackingOff", O3DB_TEST_FLAGS)
bool FMoQSessionEndReceiverEarlyBackoffTest::RunTest(const FString& Parameters)
{
	using namespace MoQSessionEndTest;
	AddExpectedError(TEXT("MoQ session state"), EAutomationExpectedMessageFlags::Contains, 2);
	AddExpectedError(TEXT("after it connected"), EAutomationExpectedMessageFlags::Contains, 2);
	MoQTesting::InitializeDispatcher();

	const TSharedRef<FMoQFakeFfi, ESPMode::ThreadSafe> Fake = FMoQFakeFfi::Create();
	MoQFakeTest::FManualClock Clock;
	{
		const TSharedRef<IOpen3DReceiver> Receiver = MoQTesting::CreateReceiverForTest(Fake->MakeApi(), Clock.AsFunction(), /*JitterSeed=*/14);
		TestTrue(TEXT("Initialize"), Receiver->Initialize(MakeConfig(false)).IsOk());
		Receiver->SetConsumer(MakeShared<FO3DRecordingFrameConsumer>());
		TestTrue(TEXT("Start"), Receiver->Start().IsOk());
		MoQFakeTest::Pump();

		Clock.Advance(0.25);
		TestTrue(TEXT("Session 1 ended at once"), MoQFakeTest::EndSessionOnAnotherThread(Fake, 1, MOQ_STATE_FAILED, TEXT("closed by peer: 3 (token refused)")));
		MoQFakeTest::Pump(); // 1 failure: next attempt in [0.75, 1.0] s
		Clock.Advance(1.0);
		Receiver->Poll();
		TestEqual(TEXT("Retry after the first backoff"), Fake->GetBlockingLaunches(), 2);
		MoQFakeTest::Pump();

		Clock.Advance(0.25);
		TestTrue(TEXT("Session 2 ended at once"), MoQFakeTest::EndSessionOnAnotherThread(Fake, 2, MOQ_STATE_FAILED, TEXT("closed by peer: 3 (token refused)")));
		MoQFakeTest::Pump(); // 2 failures: next attempt in [1.5, 2.0] s
		Clock.Advance(1.25);
		Receiver->Poll();
		TestEqual(TEXT("No retry inside the second, longer backoff"), Fake->GetBlockingLaunches(), 2);
		Clock.Advance(0.75);
		Receiver->Poll();
		TestEqual(TEXT("Retry after the second backoff"), Fake->GetBlockingLaunches(), 3);
		MoQFakeTest::Pump();

		Receiver->Stop();
	}
	MoQFakeTest::Pump();
	return true;
}

#endif // WITH_DEV_AUTOMATION_TESTS && O3D_WITH_TRANSPORT_MOQ
