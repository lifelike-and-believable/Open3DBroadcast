// Copyright 2026 Lifelike & Believable. All Rights Reserved.

// The video capture's pacing and its bound on frames in flight (ADR 0016 item 9, WP-V3), as pure
// logic: the GPU copy itself needs a D3D RHI, and the tests run under NullRHI.

#include "O3DTestHarness.h"

#if WITH_DEV_AUTOMATION_TESTS

#include "Engine/TextureRenderTarget2D.h"
#include "Misc/AutomationTest.h"
#include "O3DSenderVideoCaptureComponent.h"
#include "O3DVideoCapturePacing.h"

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FO3DVideoCapturePacerRateTest, "Open3DBroadcast.Video.CapturePacer.PacesToTargetRate", O3DB_TEST_FLAGS)
bool FO3DVideoCapturePacerRateTest::RunTest(const FString& Parameters)
{
	FO3DVideoCapturePacer Pacer;
	Pacer.SetTargetFps(30.0);
	int32 Captures = 0;
	// One second of engine frames at 60 Hz.
	for (int32 Tick = 0; Tick < 60; ++Tick)
	{
		Captures += Pacer.TryCapture(Tick / 60.0) ? 1 : 0;
	}
	TestEqual(TEXT("30 captures in a second of 60 Hz ticks"), Captures, 30);

	Pacer.Reset();
	TestTrue(TEXT("The first call after Reset captures"), Pacer.TryCapture(5.0));
	TestFalse(TEXT("Not again before the interval"), Pacer.TryCapture(5.01));
	TestTrue(TEXT("A tick a hair early still captures"), Pacer.TryCapture(5.0 + 1.0 / 30.0 - 0.0002));

	// A slower engine than the target: every tick captures, none are lost to rounding.
	FO3DVideoCapturePacer Slow;
	Slow.SetTargetFps(60.0);
	int32 SlowCaptures = 0;
	for (int32 Tick = 0; Tick < 30; ++Tick)
	{
		SlowCaptures += Slow.TryCapture(Tick / 30.0) ? 1 : 0;
	}
	TestEqual(TEXT("A 30 Hz engine at a 60 fps target captures every tick"), SlowCaptures, 30);

	Pacer.SetTargetFps(1000.0);
	TestEqual(TEXT("The rate is clamped to 240"), Pacer.GetTargetFps(), 240.0);
	Pacer.SetTargetFps(0.0);
	TestEqual(TEXT("The rate is clamped to 1"), Pacer.GetTargetFps(), 1.0);
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FO3DVideoCapturePacerStallTest, "Open3DBroadcast.Video.CapturePacer.NoBurstAfterStall", O3DB_TEST_FLAGS)
bool FO3DVideoCapturePacerStallTest::RunTest(const FString& Parameters)
{
	FO3DVideoCapturePacer Pacer;
	Pacer.SetTargetFps(30.0);
	TestTrue(TEXT("First capture"), Pacer.TryCapture(0.0));
	// A one-second hitch: one capture at its end, then the schedule restarts from there.
	TestTrue(TEXT("The tick after the stall captures"), Pacer.TryCapture(1.0));
	TestFalse(TEXT("No catch-up capture on the next tick"), Pacer.TryCapture(1.005));
	TestFalse(TEXT("Still none before one interval"), Pacer.TryCapture(1.02));
	TestTrue(TEXT("One interval after the stall"), Pacer.TryCapture(1.0 + 1.0 / 30.0));
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FO3DVideoCaptureSlotTest, "Open3DBroadcast.Video.CaptureSlots.DropsNewestAtLimit", O3DB_TEST_FLAGS)
bool FO3DVideoCaptureSlotTest::RunTest(const FString& Parameters)
{
	constexpr int32 Max = UO3DSenderVideoCaptureComponent::MaxFramesInFlight;
	TestEqual(TEXT("Three frames in flight at most (ADR 0016 item 9)"), Max, 3);

	TestEqual(TEXT("No slots yet: a new one"), O3DVideo::PickCaptureSlot({}, Max), 0);
	TestEqual(TEXT("One busy: a second slot"), O3DVideo::PickCaptureSlot({ true }, Max), 1);
	TestEqual(TEXT("A free slot is reused before a new one"), O3DVideo::PickCaptureSlot({ true, false }, Max), 1);
	TestEqual(TEXT("The first free slot"), O3DVideo::PickCaptureSlot({ false, true, false }, Max), 0);
	TestEqual(TEXT("All busy below the limit: a new slot"), O3DVideo::PickCaptureSlot({ true, true }, Max), 2);
	TestEqual(TEXT("All busy at the limit: the new frame is dropped"), O3DVideo::PickCaptureSlot({ true, true, true }, Max), static_cast<int32>(INDEX_NONE));
	TestEqual(TEXT("A slot freed at the limit is taken"), O3DVideo::PickCaptureSlot({ true, true, false }, Max), 2);
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FO3DVideoCaptureSrgbEncodeTest, "Open3DBroadcast.Video.CaptureColor.EncodesLinearSources", O3DB_TEST_FLAGS)
bool FO3DVideoCaptureSrgbEncodeTest::RunTest(const FString& Parameters)
{
	// Arguments: BGRA format, sRGB texture, render target with a display gamma other than 1.
	TestTrue(TEXT("An RTF_RGBA8 render target is linear by default"), O3DVideo::NeedsSrgbEncode(true, false, false));
	TestTrue(TEXT("An RTF_RGBA16f render target, the editor's default, is linear"), O3DVideo::NeedsSrgbEncode(false, false, false));
	TestFalse(TEXT("An RTF_RGBA8 render target with Target Gamma 2.2 is encoded already"), O3DVideo::NeedsSrgbEncode(true, false, true));
	TestFalse(TEXT("So is one of another format"), O3DVideo::NeedsSrgbEncode(false, false, true));
	TestFalse(TEXT("A BGRA Media Texture is sRGB and its bytes are copied"), O3DVideo::NeedsSrgbEncode(true, true, false));
	TestFalse(TEXT("So is an RTF_RGBA8_SRGB render target"), O3DVideo::NeedsSrgbEncode(true, true, true));
	TestTrue(TEXT("An sRGB texture of another format is sampled, which linearizes it"), O3DVideo::NeedsSrgbEncode(false, true, false));

	// The default the first case relies on.
	UTextureRenderTarget2D* RenderTarget = NewObject<UTextureRenderTarget2D>();
	RenderTarget->RenderTargetFormat = RTF_RGBA8;
	TestEqual(TEXT("Display gamma of a new RTF_RGBA8 render target"), RenderTarget->GetDisplayGamma(), 1.0f);
	RenderTarget->TargetGamma = 2.2f;
	TestEqual(TEXT("Target Gamma sets the display gamma"), RenderTarget->GetDisplayGamma(), 2.2f);
	return true;
}

#endif // WITH_DEV_AUTOMATION_TESTS
