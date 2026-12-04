// Copyright 2026 Lifelike & Believable. All Rights Reserved.

// The receive side's order and keyframe gate (ADR 0016 item 10, WP-V4): nothing before the first
// keyframe, access units put back in frame seq order, a hole given up on after the window fills
// or MaxDelaySec passes (then nothing until the next keyframe), and frame seq wrapping and
// restarting with a new sender session.

#include "O3DTestHarness.h"

#if WITH_DEV_AUTOMATION_TESTS

#include "Misc/AutomationTest.h"
#include "O3DVideoReceiveGate.h"

namespace O3DVideoReceiveGateTests
{
	FO3DVideoAccessUnit MakeAccessUnit(uint32 Seq, bool bKeyframe)
	{
		FO3DVideoAccessUnit AccessUnit;
		AccessUnit.FrameSeq = Seq;
		AccessUnit.bKeyframe = bKeyframe;
		AccessUnit.bConfigIncluded = bKeyframe;
		AccessUnit.Width = 4;
		AccessUnit.Height = 2;
		AccessUnit.StreamLabel = TEXT("cam");
		AccessUnit.Data.Init(static_cast<uint8>(Seq), 4);
		return AccessUnit;
	}

	TArray<uint32> Seqs(const TArray<FO3DVideoAccessUnit>& AccessUnits)
	{
		TArray<uint32> Out;
		for (const FO3DVideoAccessUnit& AccessUnit : AccessUnits)
		{
			Out.Add(AccessUnit.FrameSeq);
		}
		return Out;
	}

	void Push(FO3DVideoReceiveGate& Gate, uint32 Seq, bool bKeyframe, double NowSec, TArray<FO3DVideoAccessUnit>& OutReady)
	{
		Gate.Push(MakeAccessUnit(Seq, bKeyframe), NowSec, OutReady);
	}
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FO3DVideoReceiveGateKeyframeTest, "Open3DBroadcast.Video.ReceiveGate.StartsAtKeyframe", O3DB_TEST_FLAGS)
bool FO3DVideoReceiveGateKeyframeTest::RunTest(const FString& Parameters)
{
	using namespace O3DVideoReceiveGateTests;
	FO3DVideoReceiveGate Gate;
	TArray<FO3DVideoAccessUnit> Ready;
	Push(Gate, 5, false, 0.0, Ready);
	TestEqual(TEXT("Nothing before the first keyframe"), Ready.Num(), 0);
	TestTrue(TEXT("Waiting for a keyframe"), Gate.IsWaitingForKeyframe());
	Push(Gate, 6, true, 0.0, Ready);
	Push(Gate, 7, false, 0.0, Ready);
	TestTrue(TEXT("The keyframe and what follows it"), Seqs(Ready) == TArray<uint32>({ 6, 7 }));
	TestFalse(TEXT("No longer waiting"), Gate.IsWaitingForKeyframe());

	// After a decoder error the rest of the group of pictures is useless.
	Gate.RequireKeyframe();
	Push(Gate, 8, false, 0.0, Ready);
	Push(Gate, 9, true, 0.0, Ready);
	TestTrue(TEXT("RequireKeyframe drops up to the next keyframe"), Seqs(Ready) == TArray<uint32>({ 6, 7, 9 }));

	const FO3DVideoReceiveGateStats& Stats = Gate.GetStats();
	TestEqual(TEXT("Received"), Stats.Received, static_cast<int64>(5));
	TestEqual(TEXT("Released"), Stats.Released, static_cast<int64>(3));
	TestEqual(TEXT("Dropped to a keyframe"), Stats.DroppedToKeyframe, static_cast<int64>(2));
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FO3DVideoReceiveGateReorderTest, "Open3DBroadcast.Video.ReceiveGate.ReordersAndDropsStale", O3DB_TEST_FLAGS)
bool FO3DVideoReceiveGateReorderTest::RunTest(const FString& Parameters)
{
	using namespace O3DVideoReceiveGateTests;
	FO3DVideoReceiveGate Gate;
	TArray<FO3DVideoAccessUnit> Ready;
	Push(Gate, 10, true, 0.0, Ready);
	// MoQ delivered seq 12 (a new group) before seq 11 (ADR 0005).
	Push(Gate, 12, false, 0.001, Ready);
	TestTrue(TEXT("12 is held while 11 is missing"), Seqs(Ready) == TArray<uint32>({ 10 }) && Gate.HasPending());
	Push(Gate, 11, false, 0.002, Ready);
	TestTrue(TEXT("11 then 12, in order"), Seqs(Ready) == TArray<uint32>({ 10, 11, 12 }));
	TestFalse(TEXT("Nothing held"), Gate.HasPending());

	Push(Gate, 12, false, 0.003, Ready);
	Push(Gate, 11, false, 0.003, Ready);
	Push(Gate, 14, false, 0.003, Ready);
	Push(Gate, 14, false, 0.003, Ready);
	TestEqual(TEXT("A repeat, an old one and a duplicate of a held one are not handed on"), Ready.Num(), 3);

	const FO3DVideoReceiveGateStats& Stats = Gate.GetStats();
	TestEqual(TEXT("Out of order"), Stats.OutOfOrder, static_cast<int64>(2));
	TestEqual(TEXT("Stale"), Stats.Stale, static_cast<int64>(3));
	TestEqual(TEXT("No gaps"), Stats.Gaps, static_cast<int64>(0));
	TestFalse(TEXT("No keyframe needed"), Gate.IsWaitingForKeyframe());
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FO3DVideoReceiveGateTimeoutTest, "Open3DBroadcast.Video.ReceiveGate.GivesUpAfterMaxDelay", O3DB_TEST_FLAGS)
bool FO3DVideoReceiveGateTimeoutTest::RunTest(const FString& Parameters)
{
	using namespace O3DVideoReceiveGateTests;
	FO3DVideoReceiveGate Gate;
	TArray<FO3DVideoAccessUnit> Ready;
	Push(Gate, 0, true, 0.0, Ready);
	Push(Gate, 2, false, 1.0, Ready);
	Gate.Flush(1.0 + FO3DVideoReceiveGate::MaxDelaySec * 0.9, Ready);
	TestTrue(TEXT("Still held before MaxDelaySec"), Gate.HasPending() && Ready.Num() == 1);

	Gate.Flush(1.0 + FO3DVideoReceiveGate::MaxDelaySec, Ready);
	TestFalse(TEXT("Given up on at MaxDelaySec"), Gate.HasPending());
	TestTrue(TEXT("Seq 2 refers to the lost seq 1, so it is dropped"), Seqs(Ready) == TArray<uint32>({ 0 }));
	TestTrue(TEXT("Waiting for a keyframe"), Gate.IsWaitingForKeyframe());
	Push(Gate, 3, false, 1.1, Ready);
	Push(Gate, 4, true, 1.1, Ready);
	Push(Gate, 5, false, 1.1, Ready);
	TestTrue(TEXT("Going on from the next keyframe"), Seqs(Ready) == TArray<uint32>({ 0, 4, 5 }));

	const FO3DVideoReceiveGateStats& Stats = Gate.GetStats();
	TestEqual(TEXT("One gap"), Stats.Gaps, static_cast<int64>(1));
	TestEqual(TEXT("One access unit lost"), Stats.Lost, static_cast<int64>(1));
	TestEqual(TEXT("Two dropped to the keyframe"), Stats.DroppedToKeyframe, static_cast<int64>(2));
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FO3DVideoReceiveGateWindowTest, "Open3DBroadcast.Video.ReceiveGate.GivesUpWhenWindowFull", O3DB_TEST_FLAGS)
bool FO3DVideoReceiveGateWindowTest::RunTest(const FString& Parameters)
{
	using namespace O3DVideoReceiveGateTests;
	FO3DVideoReceiveGate Gate;
	TArray<FO3DVideoAccessUnit> Ready;
	Push(Gate, 0, true, 0.0, Ready);
	// Seq 1 never comes; seqs 2 to 16 fill all but one place of the window.
	for (uint32 Seq = 2; Seq < static_cast<uint32>(1 + FO3DVideoReceiveGate::MaxWindow); ++Seq)
	{
		Push(Gate, Seq, false, 0.0, Ready);
	}
	TestTrue(TEXT("Held while the window has room"), Gate.HasPending() && Ready.Num() == 1);
	Push(Gate, 1 + FO3DVideoReceiveGate::MaxWindow, false, 0.0, Ready);
	TestFalse(TEXT("A full window gives up on the hole"), Gate.HasPending());
	TestEqual(TEXT("Nothing after the hole is decodable"), Ready.Num(), 1);
	Push(Gate, 2 + FO3DVideoReceiveGate::MaxWindow, true, 0.0, Ready);
	TestEqual(TEXT("The next keyframe is"), Ready.Num(), 2);

	const FO3DVideoReceiveGateStats& Stats = Gate.GetStats();
	TestEqual(TEXT("One gap"), Stats.Gaps, static_cast<int64>(1));
	TestEqual(TEXT("Seq 1 lost"), Stats.Lost, static_cast<int64>(1));
	TestEqual(TEXT("The window's access units dropped"), Stats.DroppedToKeyframe, static_cast<int64>(FO3DVideoReceiveGate::MaxWindow));
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FO3DVideoReceiveGateWrapTest, "Open3DBroadcast.Video.ReceiveGate.WrapsAndFollowsRestart", O3DB_TEST_FLAGS)
bool FO3DVideoReceiveGateWrapTest::RunTest(const FString& Parameters)
{
	using namespace O3DVideoReceiveGateTests;
	FO3DVideoReceiveGate Gate;
	TArray<FO3DVideoAccessUnit> Ready;
	Push(Gate, MAX_uint32 - 1, true, 0.0, Ready);
	Push(Gate, 0, false, 0.0, Ready);
	Push(Gate, MAX_uint32, false, 0.0, Ready);
	TestTrue(TEXT("Frame seq wraps (ADR 0016 item 3)"), Seqs(Ready) == TArray<uint32>({ MAX_uint32 - 1, MAX_uint32, 0 }));

	// A sender that started over numbers from 0 again; its keyframe restarts the stream.
	Push(Gate, 100000, false, 0.0, Ready);
	TestEqual(TEXT("A non-keyframe far ahead is stale"), Ready.Num(), 3);
	Push(Gate, 100000, true, 0.0, Ready);
	Push(Gate, 100001, false, 0.0, Ready);
	TestTrue(TEXT("A keyframe far ahead restarts the stream"), Ready.Num() == 5 && Ready[3].FrameSeq == 100000);
	Push(Gate, 0, true, 0.0, Ready);
	TestTrue(TEXT("So does a keyframe far behind"), Ready.Num() == 6 && Ready[5].FrameSeq == 0);
	Push(Gate, 1, false, 0.0, Ready);
	TestEqual(TEXT("And the stream goes on from it"), Ready.Num(), 7);

	// Reset forgets the stream, so it starts at a keyframe again.
	Gate.Reset();
	Push(Gate, 2, false, 0.0, Ready);
	TestEqual(TEXT("Nothing after Reset before a keyframe"), Ready.Num(), 7);
	TestEqual(TEXT("Counters survive Reset"), Gate.GetStats().Stale, static_cast<int64>(1));
	return true;
}

#endif // WITH_DEV_AUTOMATION_TESTS
