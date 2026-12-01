// Copyright 2026 Lifelike & Believable. All Rights Reserved.

// The MoQ relay connection token (relay_token, a declared secret). Cloudflare's draft-18 relay
// takes it as the URL path (https://draft-18.cloudflare.mediaoverquic.com/<token>), so the
// transport appends it to the configured Relay URL when it connects and never prints it: not in
// logs, not in error messages, not in debug strings. A token the user pasted into Relay URL
// itself must not be printed either. Everything runs on the fake moq-ffi (MoQFakeFfi.h).

#include "O3DTestHarness.h"

#if WITH_DEV_AUTOMATION_TESTS && O3D_WITH_TRANSPORT_MOQ

#include "Misc/AutomationTest.h"
#include "Testing/MoQTesting.h"
#include "Transport/MoQ/MoQFakeFfi.h"
#include "Transport/O3DTransportTypes.h"

namespace MoQRelayTokenTest
{
	/** JWT-shaped (base64url header.payload.signature), like Cloudflare's relay tokens. */
	const FString Token = TEXT("eyJhbGciOiJFUzI1NiJ9.eyJyZWxheSI6Im8zZGItdGVzdCJ9.c2lnbmF0dXJlLW8zZGItdGVzdA");
	const FString RelayUrl = TEXT("https://draft-18.relay.example.invalid");

	FO3DTransportConfig MakeConfig(bool bSender, const FString& Url, const FString& RelayToken)
	{
		FO3DTransportConfig Config;
		Config.Transport = TEXT("MoQ");
		Config.Role = bSender ? EO3DTransportRole::Sender : EO3DTransportRole::Receiver;
		Config.StreamId = TEXT("relay_token/actor");
		Config.AdvancedParams.Add(TEXT("relay_url"), Url);
		if (!RelayToken.IsEmpty())
		{
			Config.Secrets.Add(TEXT("relay_token"), RelayToken);
		}
		return Config;
	}

	/** Starts a sender and a receiver on Fake, pumps their connect attempts, then stops both. */
	void RunSenderAndReceiver(FAutomationTestBase& Test, const TSharedRef<FMoQFakeFfi, ESPMode::ThreadSafe>& Fake, const FString& Url, const FString& RelayToken)
	{
		const TSharedRef<IOpen3DSender> Sender = MoQTesting::CreateSenderForTest(Fake->MakeApi(), nullptr, 1);
		const TSharedRef<IOpen3DReceiver> Receiver = MoQTesting::CreateReceiverForTest(Fake->MakeApi(), nullptr, 2);
		const FO3DTransportConfig SenderConfig = MakeConfig(true, Url, RelayToken);
		const FO3DTransportConfig ReceiverConfig = MakeConfig(false, Url, RelayToken);
		Test.TestFalse(TEXT("The sender config's debug string does not show the token"), SenderConfig.ToDebugString().Contains(Token));

		Test.TestTrue(TEXT("Sender initializes"), Sender->Initialize(SenderConfig).IsOk());
		Test.TestTrue(TEXT("Sender starts"), Sender->Start().IsOk());
		Test.TestTrue(TEXT("Receiver initializes"), Receiver->Initialize(ReceiverConfig).IsOk());
		Receiver->SetConsumer(MakeShared<FO3DRecordingFrameConsumer>());
		Test.TestTrue(TEXT("Receiver starts"), Receiver->Start().IsOk());
		MoQTesting::PumpDispatcher();

		Receiver->Stop();
		Sender->Stop();
		MoQTesting::PumpDispatcher();
	}
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FMoQRelayTokenAppendedTest, "Open3DBroadcast.Transport.MoQ.RelayToken.AppendedAsUrlPath", O3DB_TEST_FLAGS)
bool FMoQRelayTokenAppendedTest::RunTest(const FString& Parameters)
{
	using namespace MoQRelayTokenTest;
	MoQTesting::InitializeDispatcher();

	struct FCase
	{
		FString Configured;
		FString Expected;
	};
	const FCase Cases[] =
	{
		{ RelayUrl, RelayUrl + TEXT("/") + Token },
		{ RelayUrl + TEXT("/"), RelayUrl + TEXT("/") + Token },
		{ TEXT("https://relay.example.invalid:4443"), FString(TEXT("https://relay.example.invalid:4443/")) + Token },
	};
	for (const FCase& Case : Cases)
	{
		const TSharedRef<FMoQFakeFfi, ESPMode::ThreadSafe> Fake = FMoQFakeFfi::Create();
		FMoQTestSession Session(Fake->MakeApi());
		TestTrue(*FString::Printf(TEXT("%s: initializes with a token"), *Case.Configured), Session.Initialize(Case.Configured, Token).IsOk());
		TestTrue(*FString::Printf(TEXT("%s: connect starts"), *Case.Configured), Session.Connect().IsOk());
		MoQTesting::PumpDispatcher();
		const TArray<FString> Urls = Fake->GetConnectUrls();
		TestTrue(*FString::Printf(TEXT("%s: moq_connect got the token as the path"), *Case.Configured), Urls.Num() == 1 && Urls[0].Equals(Case.Expected, ESearchCase::CaseSensitive));
		Session.Disconnect();
		MoQTesting::PumpDispatcher();
	}

	{
		// No token: the URL goes to moq-ffi as configured, path included.
		const FString WithPath = TEXT("https://relay.example.invalid/some/path");
		const TSharedRef<FMoQFakeFfi, ESPMode::ThreadSafe> Fake = FMoQFakeFfi::Create();
		FMoQTestSession Session(Fake->MakeApi());
		TestTrue(TEXT("No token: initializes"), Session.Initialize(WithPath).IsOk());
		TestTrue(TEXT("No token: connect starts"), Session.Connect().IsOk());
		MoQTesting::PumpDispatcher();
		const TArray<FString> Urls = Fake->GetConnectUrls();
		TestTrue(TEXT("No token: moq_connect got the URL unchanged"), Urls.Num() == 1 && Urls[0].Equals(WithPath, ESearchCase::CaseSensitive));
		Session.Disconnect();
		MoQTesting::PumpDispatcher();
	}

	{
		// The sender and the receiver read the token from Config.Secrets.
		const TSharedRef<FMoQFakeFfi, ESPMode::ThreadSafe> Fake = FMoQFakeFfi::Create();
		RunSenderAndReceiver(*this, Fake, RelayUrl, Token);
		const TArray<FString> Urls = Fake->GetConnectUrls();
		TestEqual(TEXT("Sender and receiver each connected once"), Urls.Num(), 2);
		for (const FString& Url : Urls)
		{
			TestEqual(TEXT("Sender and receiver connect with the token as the path"), Url, RelayUrl + TEXT("/") + Token);
		}
	}
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FMoQRelayTokenRefusedWithPathTest, "Open3DBroadcast.Transport.MoQ.RelayToken.RefusedWithPathInUrl", O3DB_TEST_FLAGS)
bool FMoQRelayTokenRefusedWithPathTest::RunTest(const FString& Parameters)
{
	using namespace MoQRelayTokenTest;
	AddExpectedError(TEXT("MoQ sender configuration invalid"), EAutomationExpectedMessageFlags::Contains, 1);
	AddExpectedError(TEXT("MoQ receiver configuration invalid"), EAutomationExpectedMessageFlags::Contains, 1);

	// A URL that already has a path, query or fragment and a token: refused rather than guessed,
	// because either joining (replace the path, or add to it) could reach the wrong relay path.
	const FString Refused[] =
	{
		RelayUrl + TEXT("/moq"),
		RelayUrl + TEXT("?room=stage"),
		RelayUrl + TEXT("#x"),
	};
	for (const FString& Url : Refused)
	{
		const TSharedRef<FMoQFakeFfi, ESPMode::ThreadSafe> Fake = FMoQFakeFfi::Create();
		FMoQTestSession Session(Fake->MakeApi());
		const FMoQTestResult Result = Session.Initialize(Url, Token);
		TestEqual(*FString::Printf(TEXT("%s: refused"), *Url), Result.Code, FString(TEXT("InvalidArgument")));
		TestFalse(*FString::Printf(TEXT("%s: the message does not show the token"), *Url), Result.Message.Contains(Token));
	}

	// A backslash counts: the url crate moq-ffi parses with reads it as '/' in an https URL.
	const TCHAR* const NotOneSegment[] = { TEXT("abc/def"), TEXT("abc\\def"), TEXT("abc?def"), TEXT("abc#def"), TEXT("abc def"), TEXT("abc\tdef"), TEXT("abc\x01xyz"), TEXT("abc\x7Fxyz") };
	for (int32 Index = 0; Index < static_cast<int32>(UE_ARRAY_COUNT(NotOneSegment)); ++Index)
	{
		const TSharedRef<FMoQFakeFfi, ESPMode::ThreadSafe> Fake = FMoQFakeFfi::Create();
		FMoQTestSession Session(Fake->MakeApi());
		const FMoQTestResult Result = Session.Initialize(RelayUrl, NotOneSegment[Index]);
		TestEqual(*FString::Printf(TEXT("Bad token %d (not one path segment) is refused"), Index), Result.Code, FString(TEXT("InvalidArgument")));
		TestFalse(*FString::Printf(TEXT("Bad token %d is not shown"), Index), Result.Message.Contains(NotOneSegment[Index]));
	}

	const TSharedRef<FMoQFakeFfi, ESPMode::ThreadSafe> Fake = FMoQFakeFfi::Create();
	const TSharedRef<IOpen3DSender> Sender = MoQTesting::CreateSenderForTest(Fake->MakeApi(), nullptr, 1);
	const FO3DTransportResult SenderResult = Sender->Initialize(MakeConfig(true, RelayUrl + TEXT("/moq"), Token));
	TestTrue(TEXT("Sender: InvalidConfig"), SenderResult.Code == EO3DTransportError::InvalidConfig);
	TestFalse(TEXT("Sender: the message does not show the token"), SenderResult.Message.Contains(Token));

	const TSharedRef<IOpen3DReceiver> Receiver = MoQTesting::CreateReceiverForTest(Fake->MakeApi(), nullptr, 2);
	const FO3DTransportResult ReceiverResult = Receiver->Initialize(MakeConfig(false, RelayUrl + TEXT("/moq"), Token));
	TestTrue(TEXT("Receiver: InvalidConfig"), ReceiverResult.Code == EO3DTransportError::InvalidConfig);
	TestFalse(TEXT("Receiver: the message does not show the token"), ReceiverResult.Message.Contains(Token));

	TestEqual(TEXT("moq_connect was never called"), Fake->GetConnectUrls().Num(), 0);
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FMoQRelayTokenNotPrintedTest, "Open3DBroadcast.Transport.MoQ.RelayToken.NotInLogsOrErrors", O3DB_TEST_FLAGS)
bool FMoQRelayTokenNotPrintedTest::RunTest(const FString& Parameters)
{
	using namespace MoQRelayTokenTest;
	// Count 0: at least once. The failed connects below are logged as warnings.
	AddExpectedError(TEXT("moq_connect failed"), EAutomationExpectedMessageFlags::Contains, 0);
	AddExpectedError(TEXT("MoQ session state"), EAutomationExpectedMessageFlags::Contains, 0);
	MoQTesting::InitializeDispatcher();

	FO3DLogCapture Capture;

	// A connect error whose moq-ffi detail echoes the URL it was given.
	{
		const TSharedRef<FMoQFakeFfi, ESPMode::ThreadSafe> Fake = FMoQFakeFfi::Create();
		Fake->ConnectBehavior = FMoQFakeFfi::EConnectBehavior::FailEchoingUrl;
		FMoQTestSession Session(Fake->MakeApi());
		TestTrue(TEXT("Initializes"), Session.Initialize(RelayUrl, Token).IsOk());
		TestTrue(TEXT("Connect starts"), Session.Connect().IsOk());
		MoQTesting::PumpDispatcher();
		const FString ConnectError = Session.GetLastConnectError();
		TestTrue(TEXT("The fake echoed the URL, token included (the check below is not vacuous)"), Fake->GetConnectUrls().Num() == 1 && Fake->GetConnectUrls()[0].Contains(Token));
		TestTrue(TEXT("The connect error keeps moq-ffi's detail"), ConnectError.Contains(TEXT("Invalid URL scheme")));
		TestFalse(TEXT("The connect error does not show the token"), ConnectError.Contains(Token));
		TestTrue(TEXT("The connect error still names the relay host"), ConnectError.Contains(TEXT("draft-18.relay.example.invalid")));
		Session.Disconnect();
		MoQTesting::PumpDispatcher();
	}

	// The sender and the receiver through a failed and a successful connect.
	{
		const TSharedRef<FMoQFakeFfi, ESPMode::ThreadSafe> Fake = FMoQFakeFfi::Create();
		Fake->ConnectBehavior = FMoQFakeFfi::EConnectBehavior::FailEchoingUrl;
		RunSenderAndReceiver(*this, Fake, RelayUrl, Token);
		Fake->ConnectBehavior = FMoQFakeFfi::EConnectBehavior::Succeed;
		RunSenderAndReceiver(*this, Fake, RelayUrl, Token);
		TestEqual(TEXT("Four connects reached moq-ffi"), Fake->GetConnectUrls().Num(), 4);
	}

	TestTrue(TEXT("The relay host was logged (the capture works)"), Capture.AnyLineContains(TEXT("draft-18.relay.example.invalid")));
	TestFalse(TEXT("No log line contains the token"), Capture.AnyLineContains(Token));
	return true;
}

// moq_last_error is thread-local and survives later successful calls, so after a connect error
// that quoted the URL, a publisher or subscriber failure on the same thread that sets no error
// of its own reads that text again.
IMPLEMENT_SIMPLE_AUTOMATION_TEST(FMoQRelayTokenStaleLastErrorTest, "Open3DBroadcast.Transport.MoQ.RelayToken.StaleLastErrorNotPrinted", O3DB_TEST_FLAGS)
bool FMoQRelayTokenStaleLastErrorTest::RunTest(const FString& Parameters)
{
	using namespace MoQRelayTokenTest;
	AddExpectedError(TEXT("moq_connect failed"), EAutomationExpectedMessageFlags::Contains, 0);
	AddExpectedError(TEXT("MoQ session state"), EAutomationExpectedMessageFlags::Contains, 0);
	MoQTesting::InitializeDispatcher();

	FO3DLogCapture Capture;
	const TSharedRef<FMoQFakeFfi, ESPMode::ThreadSafe> Fake = FMoQFakeFfi::Create();
	FMoQTestSession Session(Fake->MakeApi());
	TestTrue(TEXT("Initializes"), Session.Initialize(RelayUrl, Token).IsOk());

	// The blocking connect runs inline, so the echoed URL lands in this thread's last error.
	Fake->ConnectBehavior = FMoQFakeFfi::EConnectBehavior::FailEchoingUrl;
	TestTrue(TEXT("First connect starts"), Session.Connect().IsOk());
	MoQTesting::PumpDispatcher();

	Fake->ConnectBehavior = FMoQFakeFfi::EConnectBehavior::Succeed;
	TestTrue(TEXT("Second connect starts"), Session.Connect().IsOk());
	MoQTesting::PumpDispatcher();
	TestTrue(TEXT("Connected"), Session.IsConnected());

	Fake->bHandlesFailWithoutLastError = true;
	bool bCreated = true;
	const FMoQTestResult PublisherResult = Session.CreatePublisher(TEXT("mocap/stale"), TEXT("actor"), MOQ_DELIVERY_STREAM, bCreated);
	TestFalse(TEXT("No publisher"), bCreated);
	TestTrue(TEXT("The publisher error carries the stale last error (the check below is not vacuous)"), PublisherResult.Message.Contains(TEXT("Invalid URL scheme")));
	TestFalse(TEXT("The publisher error does not show the token"), PublisherResult.Message.Contains(Token));

	bool bSubscribed = true;
	const FMoQTestResult SubscribeResult = Session.Subscribe(TEXT("mocap/stale"), TEXT("actor"), [](const TArray64<uint8>&) {}, bSubscribed);
	TestFalse(TEXT("No subscriber"), bSubscribed);
	TestTrue(TEXT("The subscribe error carries the stale last error"), SubscribeResult.Message.Contains(TEXT("Invalid URL scheme")));
	TestFalse(TEXT("The subscribe error does not show the token"), SubscribeResult.Message.Contains(Token));

	Session.Disconnect();
	MoQTesting::PumpDispatcher();
	TestFalse(TEXT("No log line contains the token"), Capture.AnyLineContains(Token));
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FMoQRelayTokenPastedInUrlTest, "Open3DBroadcast.Transport.MoQ.RelayToken.PastedInUrlNotPrinted", O3DB_TEST_FLAGS)
bool FMoQRelayTokenPastedInUrlTest::RunTest(const FString& Parameters)
{
	using namespace MoQRelayTokenTest;
	AddExpectedError(TEXT("moq_connect failed"), EAutomationExpectedMessageFlags::Contains, 0);
	AddExpectedError(TEXT("MoQ session state"), EAutomationExpectedMessageFlags::Contains, 0);
	MoQTesting::InitializeDispatcher();

	// Cloudflare's documented URL shape pasted into Relay URL, with no Relay Token.
	const FString PastedUrl = RelayUrl + TEXT("/") + Token;
	FO3DLogCapture Capture;

	{
		const TSharedRef<FMoQFakeFfi, ESPMode::ThreadSafe> Fake = FMoQFakeFfi::Create();
		Fake->ConnectBehavior = FMoQFakeFfi::EConnectBehavior::FailEchoingUrl;
		FMoQTestSession Session(Fake->MakeApi());
		TestTrue(TEXT("Initializes"), Session.Initialize(PastedUrl).IsOk());
		TestTrue(TEXT("Connect starts"), Session.Connect().IsOk());
		MoQTesting::PumpDispatcher();
		TestTrue(TEXT("moq_connect got the URL as pasted"), Fake->GetConnectUrls().Num() == 1 && Fake->GetConnectUrls()[0].Equals(PastedUrl, ESearchCase::CaseSensitive));
		TestFalse(TEXT("The connect error does not show the token"), Session.GetLastConnectError().Contains(Token));
		Session.Disconnect();
		MoQTesting::PumpDispatcher();
	}

	{
		const TSharedRef<FMoQFakeFfi, ESPMode::ThreadSafe> Fake = FMoQFakeFfi::Create();
		Fake->ConnectBehavior = FMoQFakeFfi::EConnectBehavior::FailEchoingUrl;
		RunSenderAndReceiver(*this, Fake, PastedUrl, FString());
		Fake->ConnectBehavior = FMoQFakeFfi::EConnectBehavior::Succeed;
		RunSenderAndReceiver(*this, Fake, PastedUrl, FString());
	}

	TestTrue(TEXT("The relay host was logged (the capture works)"), Capture.AnyLineContains(TEXT("draft-18.relay.example.invalid")));
	TestFalse(TEXT("No log line contains the token"), Capture.AnyLineContains(Token));
	return true;
}

#endif // WITH_DEV_AUTOMATION_TESTS && O3D_WITH_TRANSPORT_MOQ
