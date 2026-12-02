// Copyright 2026 Lifelike & Believable. All Rights Reserved.

// Open3DVideo's AMD AMF backend (ADR 0016 item 7, WP-VC3) where no AMD GPU is: it answers no
// without one and never offers a codec but H.264, and the capture component can choose it. An
// AMD GPU encoding is a desk check (docs/roadmap/handoff/HANDOFF.md).

#include "O3DTestHarness.h"

#if WITH_DEV_AUTOMATION_TESTS

#include "DynamicRHI.h"
#include "Misc/AutomationTest.h"
#include "O3DRuntimeContext.h"
#include "O3DSenderVideoCaptureComponent.h"
#include "RHI.h"
#include "Testing/O3DVideoTesting.h"

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FO3DVideoEncoderAMFNoAMDTest, "Open3DBroadcast.Video.EncoderAMF.Support.NoneWithoutAMDGPU", O3DB_TEST_FLAGS)
bool FO3DVideoEncoderAMFNoAMDTest::RunTest(const FString& Parameters)
{
	if (GDynamicRHI && IsRHIDeviceAMD())
	{
		AddInfo(TEXT("The RHI runs on an AMD GPU: AMF's answer is the hardware's, checked at the desk"));
		return true;
	}
	TestFalse(TEXT("No AMD GPU under the RHI (NullRHI on CI, NVIDIA or Intel): AMF cannot encode H.264"),
		FO3DVideoEncoderFactoryTestAccess::DefaultBackendSupports(EO3DVideoEncoderBackend::AMF, EO3DVideoCodec::H264));

	FO3DVideoEncoderConfig Config;
	Config.Codec = EO3DVideoCodec::H264;
	Config.Width = 64;
	Config.Height = 64;
	Config.PreferredBackend = EO3DVideoEncoderBackend::AMF;
	// The module's factory warns once per session, so an earlier run may already have; ignored, not counted.
	AddExpectedMessage(TEXT("The AMF video encoder backend was chosen but cannot encode H.264 on this machine"),
		ELogVerbosity::Warning, EAutomationExpectedMessageFlags::Contains, -1, false);
	const TSharedPtr<IO3DVideoEncoderFactory, ESPMode::ThreadSafe> Factory = FO3DRuntimeContext::Default()->GetVideoEncoderFactory();
	if (TestTrue(TEXT("An encoder factory on the default context"), Factory.IsValid()))
	{
		TestFalse(TEXT("AMF forced without an AMD GPU: no encoder, not NVENC"), Factory->Create(Config).IsValid());
	}
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FO3DVideoEncoderAMFH264OnlyTest, "Open3DBroadcast.Video.EncoderAMF.Support.H264Only", O3DB_TEST_FLAGS)
bool FO3DVideoEncoderAMFH264OnlyTest::RunTest(const FString& Parameters)
{
	// AMFCodecs registers H.264 encoders only (AMFCodecsModule.cpp), on any GPU.
	for (const EO3DVideoCodec Codec : { EO3DVideoCodec::AV1, EO3DVideoCodec::VP8, EO3DVideoCodec::VP9 })
	{
		TestFalse(FString::Printf(TEXT("AMF does not encode codec %d"), static_cast<int32>(Codec)),
			FO3DVideoEncoderFactoryTestAccess::DefaultBackendSupports(EO3DVideoEncoderBackend::AMF, Codec));
	}

	const TSharedPtr<IO3DVideoEncoderFactory, ESPMode::ThreadSafe> Factory = FO3DRuntimeContext::Default()->GetVideoEncoderFactory();
	if (TestTrue(TEXT("An encoder factory on the default context"), Factory.IsValid()))
	{
		for (const FO3DVideoEncoderCapability& Capability : Factory->GetCapabilities())
		{
			TestTrue(TEXT("AMF is listed under H.264 only"), Capability.Codec == EO3DVideoCodec::H264
				|| !Capability.Backends.Contains(EO3DVideoEncoderBackend::AMF));
		}
	}
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FO3DVideoCaptureAMFBackendTest, "Open3DBroadcast.Video.CaptureComponent.PassesAMFBackend", O3DB_TEST_FLAGS)
bool FO3DVideoCaptureAMFBackendTest::RunTest(const FString& Parameters)
{
	UO3DSenderVideoCaptureComponent* Component = NewObject<UO3DSenderVideoCaptureComponent>();
	Component->EncoderBackend = EO3DVideoCaptureEncoderBackend::AMF;
	const TOptional<EO3DVideoEncoderBackend> Preferred = FO3DVideoCaptureTestAccess::MakeEncodingSettings(*Component).PreferredBackend;
	TestTrue(TEXT("AMF is passed to the encoder settings"), Preferred.IsSet() && *Preferred == EO3DVideoEncoderBackend::AMF);
	return true;
}

#endif // WITH_DEV_AUTOMATION_TESTS
