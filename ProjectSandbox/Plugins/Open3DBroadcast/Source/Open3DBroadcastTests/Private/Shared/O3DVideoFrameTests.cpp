// Copyright 2026 Lifelike & Believable. All Rights Reserved.

// FO3DVideoFrame::IsReadable (ADR 0016 item 8), the test every video sink makes before it reads a
// frame's pixels. Tests run under NullRHI, which has no real fences, so only the cases that need
// no signalled fence are checked here; the sinks' tests stand a predicate in for the fence.

#include "O3DTestHarness.h"

#if WITH_DEV_AUTOMATION_TESTS

#include "Misc/AutomationTest.h"
#include "Transport/O3DVideoTypes.h"

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FO3DVideoFrameReadableTest, "Open3DBroadcast.Shared.VideoFrame.ReadableOnlyAfterFence", O3DB_TEST_FLAGS)
bool FO3DVideoFrameReadableTest::RunTest(const FString& Parameters)
{
	FO3DVideoFrame Cpu;
	Cpu.Storage = EO3DVideoFrameStorage::CpuBgra;
	Cpu.Width = 4;
	Cpu.Height = 2;
	Cpu.StrideBytes = 16;
	Cpu.Bgra.SetNumZeroed(32);
	TestTrue(TEXT("A CPU frame is readable"), Cpu.IsReadable());

	FO3DVideoFrame GpuWithoutFence;
	GpuWithoutFence.Storage = EO3DVideoFrameStorage::GpuTexture;
	GpuWithoutFence.Width = 4;
	GpuWithoutFence.Height = 2;
	TestFalse(TEXT("A GPU frame without a fence is not"), GpuWithoutFence.IsReadable());
	return true;
}

#endif // WITH_DEV_AUTOMATION_TESTS
