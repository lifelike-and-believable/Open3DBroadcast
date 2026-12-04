// Copyright 2026 Lifelike & Believable. All Rights Reserved.

#if O3D_WITH_TRANSPORT_WEBRTC // Whole file: without the transport the module is a stub (O3DBuildFlags).

// WP-F12 (ADR 0018): the WebRTC transport is a module of Open3DBroadcast. It finds livekit_ffi in
// Open3DBroadcast's own folder and registers under "WebRTC" when the library loads.

#if WITH_DEV_AUTOMATION_TESTS

#include "../Shared/WebRTCFfiLibrary.h"

#include "Interfaces/IPluginManager.h"
#include "Misc/AutomationTest.h"
#include "Misc/Paths.h"

#include "Transport/O3DTransportRegistry.h"

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FWebRTCModuleLibraryLocationTest, "Open3DBroadcast.Transport.WebRTC.Module.LiveKitLibraryIsInPlugin",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)
bool FWebRTCModuleLibraryLocationTest::RunTest(const FString& Parameters)
{
	const FO3DFfiLibraryDesc Desc = O3DWebRTCFfi::MakeLiveKitLibraryDesc();
	TestEqual(TEXT("livekit_ffi is looked up in Open3DBroadcast"), Desc.OwningPluginName, FString(TEXT("Open3DBroadcast")));
	// WP-A1 PR 2: Unload() asks the transport registry about live "WebRTC" instances.
	TestTrue(TEXT("livekit_ffi stays loaded while a WebRTC instance is live"), Desc.TransportNames.Contains(FName(TEXT("WebRTC"))));

	const TSharedPtr<IPlugin> Plugin = IPluginManager::Get().FindPlugin(Desc.OwningPluginName);
	if (!TestTrue(TEXT("Open3DBroadcast is known to the plugin manager"), Plugin.IsValid()))
	{
		return false;
	}
	const FString DllPath = FPaths::Combine(FPaths::ConvertRelativePathToFull(Plugin->GetBaseDir()), Desc.RelativePath);
	TestTrue(*FString::Printf(TEXT("livekit_ffi.dll exists at %s"), *DllPath), FPaths::FileExists(DllPath));
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FWebRTCModuleRegisteredTest, "Open3DBroadcast.Transport.WebRTC.Module.RegistersTransport",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)
bool FWebRTCModuleRegisteredTest::RunTest(const FString& Parameters)
{
	// With livekit_ffi present, StartupModule registered one descriptor with both factories, so
	// the sender and receiver pickers list WebRTC.
	const FName TransportName(TEXT("WebRTC"));
	TestTrue(TEXT("WebRTC sender is registered"), FO3DTransportRegistry::Get().GetNames(EO3DTransportRole::Sender).Contains(TransportName));
	TestTrue(TEXT("WebRTC receiver is registered"), FO3DTransportRegistry::Get().GetNames(EO3DTransportRole::Receiver).Contains(TransportName));
	return true;
}

#endif // WITH_DEV_AUTOMATION_TESTS

#endif // O3D_WITH_TRANSPORT_WEBRTC
