// Copyright 2026 Lifelike & Believable. All Rights Reserved.

// WP-F9 (ADR 0002 §4, FAB-12): MoQ carries its own Experimental label on top of the plugin's
// Beta flag. The transport pickers show "MoQ (Experimental)" while assets keep storing "MoQ", and
// the first MoQ sender or receiver a process creates logs one Warning naming the draft. No network.

#include "O3DTestHarness.h"

#if WITH_DEV_AUTOMATION_TESTS && O3D_WITH_TRANSPORT_MOQ

#include "Misc/AutomationTest.h"
#include "Testing/MoQTesting.h"
#include "Transport/O3DTransportRegistry.h"

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FMoQLabelDisplayNameTest, "Open3DBroadcast.Transport.MoQ.Label.PickerShowsExperimental", O3DB_TEST_FLAGS)
bool FMoQLabelDisplayNameTest::RunTest(const FString& Parameters)
{
	const FName MoQName(TEXT("MoQ"));
	FO3DTransportRegistry& Registry = FO3DTransportRegistry::Get();
	const FO3DTransportDescriptorPtr Descriptor = Registry.Find(MoQName);
	if (!TestTrue(TEXT("MoQ is registered"), Descriptor.IsValid()))
	{
		return false;
	}

	TestEqual(TEXT("The pickers show MoQ (Experimental)"), Registry.GetDisplayName(MoQName).ToString(), FString(TEXT("MoQ (Experimental)")));
	// Saved levels, Blueprints and presets store the name, so it must not change.
	TestEqual(TEXT("The registered name stays MoQ"), Descriptor->Name, MoQName);
	TestTrue(TEXT("Senders can still pick MoQ"), Registry.GetNames(EO3DTransportRole::Sender).Contains(MoQName));
	TestTrue(TEXT("Receivers can still pick MoQ"), Registry.GetNames(EO3DTransportRole::Receiver).Contains(MoQName));
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FMoQLabelWarnsOnceTest, "Open3DBroadcast.Transport.MoQ.Label.WarnsOnceOnFirstUse", O3DB_TEST_FLAGS)
bool FMoQLabelWarnsOnceTest::RunTest(const FString& Parameters)
{
	const FName MoQName(TEXT("MoQ"));
	FO3DTransportRegistry& Registry = FO3DTransportRegistry::Get();
	if (!TestTrue(TEXT("MoQ is registered"), Registry.Find(MoQName).IsValid()))
	{
		return false;
	}

	// An earlier test may have used MoQ already; start as a fresh process would.
	MoQTesting::ResetExperimentalWarning();
	// Exactly once across every instance below, whichever role comes first.
	AddExpectedError(TEXT("MoQ transport is Experimental: draft-ietf-moq-transport-18; relays must speak draft-18"), EAutomationExpectedMessageFlags::Contains, 1);

	const TSharedPtr<IOpen3DSender, ESPMode::ThreadSafe> FirstSender = Registry.CreateSender(MoQName);
	const TSharedPtr<IOpen3DReceiver, ESPMode::ThreadSafe> Receiver = Registry.CreateReceiver(MoQName);
	const TSharedPtr<IOpen3DSender, ESPMode::ThreadSafe> SecondSender = Registry.CreateSender(MoQName);
	TestTrue(TEXT("Senders are created"), FirstSender.IsValid() && SecondSender.IsValid());
	TestTrue(TEXT("A receiver is created"), Receiver.IsValid());

	for (const TSharedPtr<IOpen3DSender, ESPMode::ThreadSafe>& Sender : { FirstSender, SecondSender })
	{
		if (Sender.IsValid())
		{
			Sender->Stop();
		}
	}
	if (Receiver.IsValid())
	{
		Receiver->Stop();
	}
	return true;
}

#endif // WITH_DEV_AUTOMATION_TESTS && O3D_WITH_TRANSPORT_MOQ
