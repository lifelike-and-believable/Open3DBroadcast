// Copyright 2026 Lifelike & Believable. All Rights Reserved.

// Options the Draft 18 moq-ffi always rejects must not reach it: the transport would retry them
// for ever. moq_ffi.h: a namespace with an empty field or more than 32 fields is refused
// (moq_announce_namespace); a connect URL path with an empty segment, a '%' or more than 1024
// bytes is refused (moq_connect). Namespaces are normalised, the same way for the sender and the
// receiver; the rest is InvalidConfig with a message that names the option and never the token.

#include "O3DTestHarness.h"

#if WITH_DEV_AUTOMATION_TESTS && O3D_WITH_TRANSPORT_MOQ

#include "Misc/AutomationTest.h"
#include "Testing/MoQTesting.h"
#include "Transport/MoQ/MoQFakeFfi.h"
#include "Transport/O3DTransportTypes.h"

namespace MoQOptionValidationTest
{
	FO3DTransportConfig MakeConfig(bool bSender, const FString& Namespace)
	{
		FO3DTransportConfig Config;
		Config.Transport = TEXT("MoQ");
		Config.Role = bSender ? EO3DTransportRole::Sender : EO3DTransportRole::Receiver;
		Config.AdvancedParams.Add(TEXT("relay_url"), TEXT("https://fake.relay.invalid:443"));
		Config.AdvancedParams.Add(TEXT("track_namespace"), Namespace);
		Config.AdvancedParams.Add(TEXT("track_name"), TEXT("actor"));
		return Config;
	}

	/** "<First>/f/f/..." with NumFields fields in all. */
	FString MakeNamespace(const TCHAR* First, int32 NumFields)
	{
		FString Namespace = First;
		for (int32 Index = 1; Index < NumFields; ++Index)
		{
			Namespace += TEXT("/f");
		}
		return Namespace;
	}

	FString Repeat(const TCHAR* Text, int32 Count)
	{
		FString Out;
		for (int32 Index = 0; Index < Count; ++Index)
		{
			Out += Text;
		}
		return Out;
	}
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FMoQOptionsNamespaceEmptyFieldsTest, "Open3DBroadcast.Transport.MoQ.Options.NamespaceEmptyFieldsRemoved", O3DB_TEST_FLAGS)
bool FMoQOptionsNamespaceEmptyFieldsTest::RunTest(const FString& Parameters)
{
	using namespace MoQOptionValidationTest;
	MoQTesting::InitializeDispatcher();

	// A leading '/', a doubled '/' and trailing '/' each make an empty field.
	const FString Typed = TEXT("/mocap/stage//one//");
	const TSharedRef<FMoQFakeFfi, ESPMode::ThreadSafe> Fake = FMoQFakeFfi::Create();
	{
		const TSharedRef<IOpen3DSender> Sender = MoQTesting::CreateSenderForTest(Fake->MakeApi(), nullptr, 1);
		TestTrue(TEXT("Sender initializes"), Sender->Initialize(MakeConfig(true, Typed)).IsOk());
		TestTrue(TEXT("Sender starts"), Sender->Start().IsOk());
		const TSharedRef<IOpen3DReceiver> Receiver = MoQTesting::CreateReceiverForTest(Fake->MakeApi(), nullptr, 2);
		TestTrue(TEXT("Receiver initializes"), Receiver->Initialize(MakeConfig(false, Typed)).IsOk());
		Receiver->SetConsumer(MakeShared<FO3DRecordingFrameConsumer>());
		TestTrue(TEXT("Receiver starts"), Receiver->Start().IsOk());
		MoQTesting::PumpDispatcher();

		const TArray<FString> Announced = Fake->GetAnnounced(1);
		TestTrue(TEXT("The sender announces mocap without empty fields"), Announced.Contains(TEXT("mocap/stage/one")));
		TestTrue(TEXT("The leading '/' does not hide the mocap/ prefix: control swaps it"), Announced.Contains(TEXT("control/stage/one")));
		for (const FString& Namespace : Announced)
		{
			TestFalse(*FString::Printf(TEXT("'%s' has no empty field"), *Namespace),
				Namespace.StartsWith(TEXT("/")) || Namespace.EndsWith(TEXT("/")) || Namespace.Contains(TEXT("//")));
		}
		const TArray<FString> Subscriptions = Fake->GetLiveSubscriptions();
		TestTrue(TEXT("The receiver subscribes to the same mocap track"), Subscriptions.Contains(TEXT("mocap/stage/one|actor")));

		Receiver->Stop();
		Sender->Stop();
	}
	MoQTesting::PumpDispatcher();
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FMoQOptionsNamespaceFieldLimitTest, "Open3DBroadcast.Transport.MoQ.Options.NamespaceFieldLimit", O3DB_TEST_FLAGS)
bool FMoQOptionsNamespaceFieldLimitTest::RunTest(const FString& Parameters)
{
	using namespace MoQOptionValidationTest;
	AddExpectedError(TEXT("MoQ sender configuration invalid"), EAutomationExpectedMessageFlags::Contains, 2);
	AddExpectedError(TEXT("MoQ receiver configuration invalid"), EAutomationExpectedMessageFlags::Contains, 2);

	const TSharedRef<FMoQFakeFfi, ESPMode::ThreadSafe> Fake = FMoQFakeFfi::Create();
	const TSharedRef<IOpen3DSender> Sender = MoQTesting::CreateSenderForTest(Fake->MakeApi(), nullptr, 1);
	const TSharedRef<IOpen3DReceiver> Receiver = MoQTesting::CreateReceiverForTest(Fake->MakeApi(), nullptr, 2);

	// 32 fields is the most moq-ffi takes. With the mocap/ prefix the audio and control
	// namespaces have 32 as well.
	const FString AtLimit = MakeNamespace(TEXT("mocap"), 32);
	TestTrue(TEXT("Sender: 32 fields are accepted"), Sender->Initialize(MakeConfig(true, AtLimit)).IsOk());
	Sender->Stop();
	TestTrue(TEXT("Receiver: 32 fields are accepted"), Receiver->Initialize(MakeConfig(false, AtLimit)).IsOk());
	Receiver->Stop();

	const FString OverLimit = MakeNamespace(TEXT("mocap"), 33);
	const FO3DTransportResult SenderResult = Sender->Initialize(MakeConfig(true, OverLimit));
	TestTrue(TEXT("Sender: 33 fields are InvalidConfig"), SenderResult.Code == EO3DTransportError::InvalidConfig);
	TestTrue(TEXT("Sender: the message names the option"), SenderResult.Message.Contains(TEXT("track_namespace")));
	const FO3DTransportResult ReceiverResult = Receiver->Initialize(MakeConfig(false, OverLimit));
	TestTrue(TEXT("Receiver: 33 fields are InvalidConfig"), ReceiverResult.Code == EO3DTransportError::InvalidConfig);
	TestTrue(TEXT("Receiver: the message names the option"), ReceiverResult.Message.Contains(TEXT("track_namespace")));

	// A namespace without the mocap/ prefix gets audio/ and control/ put in front for those
	// tracks: 32 fields of the user's make 33 there.
	const FString Unprefixed = MakeNamespace(TEXT("stage"), 32);
	const FO3DTransportResult UnprefixedSender = Sender->Initialize(MakeConfig(true, Unprefixed));
	TestTrue(TEXT("Sender: the audio namespace's 33 fields are InvalidConfig"), UnprefixedSender.Code == EO3DTransportError::InvalidConfig);
	TestTrue(TEXT("Sender: the message says which track"), UnprefixedSender.Message.Contains(TEXT("audio")));
	TestTrue(TEXT("Receiver: the same namespace is refused the same way"),
		Receiver->Initialize(MakeConfig(false, Unprefixed)).Code == EO3DTransportError::InvalidConfig);
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FMoQOptionsRelayTokenPathRulesTest, "Open3DBroadcast.Transport.MoQ.Options.RelayTokenPathRules", O3DB_TEST_FLAGS)
bool FMoQOptionsRelayTokenPathRulesTest::RunTest(const FString& Parameters)
{
	using namespace MoQOptionValidationTest;
	AddExpectedError(TEXT("MoQ sender configuration invalid"), EAutomationExpectedMessageFlags::Contains, 1);
	const FString RelayUrl = TEXT("https://fake.relay.invalid");

	// '%': moq_connect refuses a path with a percent-encoded character. The others would be
	// percent-encoded by the URL parser on the way there.
	const TCHAR* const Refused[] = { TEXT("abc%2Fdef"), TEXT("abc%"), TEXT("abc\"def"), TEXT("abc<def"), TEXT("abc{def}"), TEXT("abc^def"), TEXT("t\x00F6ken"), TEXT("."), TEXT("..") };
	for (int32 Index = 0; Index < static_cast<int32>(UE_ARRAY_COUNT(Refused)); ++Index)
	{
		const TSharedRef<FMoQFakeFfi, ESPMode::ThreadSafe> Fake = FMoQFakeFfi::Create();
		FMoQTestSession Session(Fake->MakeApi());
		const FMoQTestResult Result = Session.Initialize(RelayUrl, Refused[Index]);
		TestEqual(*FString::Printf(TEXT("Token %d is refused"), Index), Result.Code, FString(TEXT("InvalidArgument")));
		TestTrue(*FString::Printf(TEXT("Token %d: the message names the option"), Index), Result.Message.Contains(TEXT("relay_token")));
	}

	// The path is "/" plus the token and may be 1024 bytes at most.
	const FString Longest = Repeat(TEXT("a"), 1023);
	const FString TooLong = Repeat(TEXT("a"), 1024);
	{
		const TSharedRef<FMoQFakeFfi, ESPMode::ThreadSafe> Fake = FMoQFakeFfi::Create();
		FMoQTestSession Session(Fake->MakeApi());
		TestTrue(TEXT("A token that makes a 1024-byte path is accepted"), Session.Initialize(RelayUrl, Longest).IsOk());
		const FMoQTestResult Result = Session.Initialize(RelayUrl, TooLong);
		TestEqual(TEXT("A token that makes a 1025-byte path is refused"), Result.Code, FString(TEXT("InvalidArgument")));
		TestTrue(TEXT("...naming the option"), Result.Message.Contains(TEXT("relay_token")));
		TestFalse(TEXT("...and not the token"), Result.Message.Contains(TooLong));
	}

	FO3DTransportConfig Config = MakeConfig(true, TEXT("mocap/token"));
	Config.Secrets.Add(TEXT("relay_token"), TEXT("abc%2Fdef"));
	const TSharedRef<FMoQFakeFfi, ESPMode::ThreadSafe> Fake = FMoQFakeFfi::Create();
	const TSharedRef<IOpen3DSender> Sender = MoQTesting::CreateSenderForTest(Fake->MakeApi(), nullptr, 1);
	const FO3DTransportResult SenderResult = Sender->Initialize(Config);
	TestTrue(TEXT("Sender: InvalidConfig"), SenderResult.Code == EO3DTransportError::InvalidConfig);
	TestFalse(TEXT("Sender: the message does not show the token"), SenderResult.Message.Contains(TEXT("abc%2Fdef")));
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FMoQOptionsRelayUrlPathRulesTest, "Open3DBroadcast.Transport.MoQ.Options.RelayUrlPathRules", O3DB_TEST_FLAGS)
bool FMoQOptionsRelayUrlPathRulesTest::RunTest(const FString& Parameters)
{
	using namespace MoQOptionValidationTest;
	AddExpectedError(TEXT("MoQ receiver configuration invalid"), EAutomationExpectedMessageFlags::Contains, 1);
	const FString Host = TEXT("https://fake.relay.invalid");

	// No relay token: the URL's own path is what moq_connect gets.
	const FString Accepted[] =
	{
		Host,
		Host + TEXT("/"),
		Host + TEXT("/moq"),
		Host + TEXT("/a/b/"),
		Host + TEXT("/") + Repeat(TEXT("a"), 1023),
		Host + TEXT("/moq?room=stage"),
	};
	for (const FString& Url : Accepted)
	{
		const TSharedRef<FMoQFakeFfi, ESPMode::ThreadSafe> Fake = FMoQFakeFfi::Create();
		FMoQTestSession Session(Fake->MakeApi());
		TestTrue(*FString::Printf(TEXT("Accepted URL %d"), static_cast<int32>(&Url - Accepted)), Session.Initialize(Url).IsOk());
	}

	const FString SecretPath = TEXT("SECRET-PATH-TOKEN");
	const FString Refused[] =
	{
		Host + TEXT("//") + SecretPath,
		Host + TEXT("/") + SecretPath + TEXT("//b"),
		Host + TEXT("/") + SecretPath + TEXT("%20b"),
		Host + TEXT("/") + SecretPath + TEXT(" b"),
		Host + TEXT("/") + SecretPath + Repeat(TEXT("a"), 1024),
	};
	for (const FString& Url : Refused)
	{
		const int32 Index = static_cast<int32>(&Url - Refused);
		const TSharedRef<FMoQFakeFfi, ESPMode::ThreadSafe> Fake = FMoQFakeFfi::Create();
		FMoQTestSession Session(Fake->MakeApi());
		const FMoQTestResult Result = Session.Initialize(Url);
		TestEqual(*FString::Printf(TEXT("Refused URL %d"), Index), Result.Code, FString(TEXT("InvalidArgument")));
		TestTrue(*FString::Printf(TEXT("Refused URL %d: the message names the option"), Index), Result.Message.Contains(TEXT("relay_url")));
		TestFalse(*FString::Printf(TEXT("Refused URL %d: the message does not show the path"), Index), Result.Message.Contains(SecretPath));
	}

	FO3DTransportConfig Config = MakeConfig(false, TEXT("mocap/url"));
	Config.AdvancedParams.Add(TEXT("relay_url"), Host + TEXT("/a//b"));
	const TSharedRef<FMoQFakeFfi, ESPMode::ThreadSafe> Fake = FMoQFakeFfi::Create();
	const TSharedRef<IOpen3DReceiver> Receiver = MoQTesting::CreateReceiverForTest(Fake->MakeApi(), nullptr, 2);
	TestTrue(TEXT("Receiver: InvalidConfig"), Receiver->Initialize(Config).Code == EO3DTransportError::InvalidConfig);
	return true;
}

#endif // WITH_DEV_AUTOMATION_TESTS && O3D_WITH_TRANSPORT_MOQ
