// Copyright 2026 Lifelike & Believable. All Rights Reserved.

// FO3DQueuedSenderVideoSink (ADR 0016 item 9, WP-V2): the sink numbers access units per stream
// label, enqueues each as a video payload on the transport's send queue, drops to the next
// keyframe after a refusal, and never accepts outside the session it was created in. Mirrors
// O3DAudioSinkBaseTests.cpp.

#include "O3DTestHarness.h"

#if WITH_DEV_AUTOMATION_TESTS

#include "Misc/AutomationTest.h"
#include "O3DVideoSerialization.h"
#include "Transport/O3DQueuedSenderVideoSink.h"
#include "Transport/O3DSenderAudioSinkBase.h"
#include "Transport/O3DSendQueue.h"

namespace O3DQueuedVideoSinkTests
{
	FO3DVideoAccessUnit MakeVideoAccessUnit(const TCHAR* Label, bool bKeyframe, uint8 Seed = 0)
	{
		FO3DVideoAccessUnit AccessUnit;
		AccessUnit.Codec = EO3DVideoCodec::H264;
		AccessUnit.bKeyframe = bKeyframe;
		AccessUnit.Width = 640;
		AccessUnit.Height = 360;
		AccessUnit.CaptureTimeSec = 3.0;
		AccessUnit.StreamLabel = Label;
		AccessUnit.Data.Init(Seed, 64);
		return AccessUnit;
	}

	/** Dequeues one item and parses its video payload. */
	bool DequeueVideo(FO3DSendQueue& Queue, FO3DSendItem& OutItem, FO3DVideoAccessUnit& OutAccessUnit)
	{
		return Queue.Dequeue(OutItem) && OutItem.Kind == EO3DSendItemKind::Video
			&& O3DVideo::DeserializeVideoPayload(OutItem.Bytes.GetData(), OutItem.Bytes.Num(), OutAccessUnit);
	}
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FO3DQueuedVideoSinkEnqueueTest, "Open3DBroadcast.Shared.QueuedVideoSink.EnqueuesVideoPayloads", O3DB_TEST_FLAGS)
bool FO3DQueuedVideoSinkEnqueueTest::RunTest(const FString& Parameters)
{
	using namespace O3DQueuedVideoSinkTests;
	const TSharedRef<FO3DSendQueue, ESPMode::ThreadSafe> Queue = MakeShared<FO3DSendQueue, ESPMode::ThreadSafe>();
	const FO3DAudioPublishStateRef State = MakeShared<FO3DAudioPublishState, ESPMode::ThreadSafe>(Queue);
	State->Open();
	State->GetSubjectSlot().Set(TEXT("Hero"));
	const FGuid Source = FGuid::NewGuid();
	const TSharedRef<FO3DQueuedSenderVideoSink, ESPMode::ThreadSafe> Sink = MakeShared<FO3DQueuedSenderVideoSink, ESPMode::ThreadSafe>(State, Source);
	TestTrue(TEXT("Sink bound to the open epoch"), Sink->GetBoundEpoch() == State->GetEpoch());

	FO3DVideoAccessUnit WithSubject = MakeVideoAccessUnit(TEXT("a"), false, 3);
	WithSubject.SubjectName = TEXT("Villain");
	TestTrue(TEXT("a #0 queued"), Sink->SubmitAccessUnit(MakeVideoAccessUnit(TEXT("a"), true, 1)) == EO3DSendResult::Queued);
	TestTrue(TEXT("b #0 queued"), Sink->SubmitAccessUnit(MakeVideoAccessUnit(TEXT("b"), true, 2)) == EO3DSendResult::Queued);
	TestTrue(TEXT("a #1 queued"), Sink->SubmitAccessUnit(MoveTemp(WithSubject)) == EO3DSendResult::Queued);
	FO3DVideoAccessUnit NoSize = MakeVideoAccessUnit(TEXT("a"), true);
	NoSize.Width = 0;
	TestTrue(TEXT("An access unit a reader would reject is Invalid"), Sink->SubmitAccessUnit(MoveTemp(NoSize)) == EO3DSendResult::Invalid);
	TestEqual(TEXT("Only video items"), Queue->GetPendingItems(EO3DSendItemKind::Video), 3);
	TestEqual(TEXT("No mocap, audio or control"), Queue->GetPendingItems(EO3DSendItemKind::Mocap) + Queue->GetPendingItems(EO3DSendItemKind::Audio)
		+ Queue->GetPendingItems(EO3DSendItemKind::Control), 0);

	FO3DSendItem Item;
	FO3DVideoAccessUnit Parsed;
	if (TestTrue(TEXT("a #0 parses"), DequeueVideo(*Queue, Item, Parsed)))
	{
		TestTrue(TEXT("The item says keyframe"), Item.bKeyframe);
		TestEqual(TEXT("The item carries the subject from the slot"), Item.Subject, FString(TEXT("Hero")));
		TestEqual(TEXT("Frame seq 0"), Parsed.FrameSeq, static_cast<uint32>(0));
		TestEqual(TEXT("The sink's source GUID"), Parsed.SourceGuid, Source);
		TestEqual(TEXT("Subject from the slot"), Parsed.SubjectName, FString(TEXT("Hero")));
		TestTrue(TEXT("Data byte-exact"), Parsed.Data == MakeVideoAccessUnit(TEXT("a"), true, 1).Data);
	}
	if (TestTrue(TEXT("b #0 parses"), DequeueVideo(*Queue, Item, Parsed)))
	{
		TestEqual(TEXT("Each label numbers its own stream"), Parsed.FrameSeq, static_cast<uint32>(0));
		TestEqual(TEXT("Label b"), Parsed.StreamLabel, FString(TEXT("b")));
	}
	if (TestTrue(TEXT("a #1 parses"), DequeueVideo(*Queue, Item, Parsed)))
	{
		TestEqual(TEXT("Frame seq 1"), Parsed.FrameSeq, static_cast<uint32>(1));
		TestFalse(TEXT("A delta frame"), Item.bKeyframe);
		TestEqual(TEXT("A subject of its own is kept"), Parsed.SubjectName, FString(TEXT("Villain")));
	}
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FO3DQueuedVideoSinkDropToKeyframeTest, "Open3DBroadcast.Shared.QueuedVideoSink.DropsToNextKeyframe", O3DB_TEST_FLAGS)
bool FO3DQueuedVideoSinkDropToKeyframeTest::RunTest(const FString& Parameters)
{
	using namespace O3DQueuedVideoSinkTests;
	FO3DSendQueueLimits Limits;
	Limits.Video.MaxBytes = 200; // one payload of a 64-byte access unit, not two
	const TSharedRef<FO3DSendQueue, ESPMode::ThreadSafe> Queue = MakeShared<FO3DSendQueue, ESPMode::ThreadSafe>(Limits);
	const FO3DAudioPublishStateRef State = MakeShared<FO3DAudioPublishState, ESPMode::ThreadSafe>(Queue);
	State->Open();
	const TSharedRef<FO3DQueuedSenderVideoSink, ESPMode::ThreadSafe> Sink = MakeShared<FO3DQueuedSenderVideoSink, ESPMode::ThreadSafe>(State, FGuid::NewGuid());

	TestTrue(TEXT("#0 keyframe queued"), Sink->SubmitAccessUnit(MakeVideoAccessUnit(TEXT("cam"), true)) == EO3DSendResult::Queued);
	TestTrue(TEXT("#1 refused: the video budget is full"), Sink->SubmitAccessUnit(MakeVideoAccessUnit(TEXT("cam"), false)) == EO3DSendResult::DroppedBackpressure);
	Queue->Empty(); // the worker caught up
	const int64 RefusedByQueue = Queue->GetStats().Video.Refused;

	TestTrue(TEXT("#2 delta dropped by the sink, room or not"), Sink->SubmitAccessUnit(MakeVideoAccessUnit(TEXT("cam"), false)) == EO3DSendResult::DroppedBackpressure);
	TestEqual(TEXT("...without reaching the queue"), Queue->GetStats().Video.Refused, RefusedByQueue);
	TestEqual(TEXT("Nothing queued"), Queue->GetPendingItems(EO3DSendItemKind::Video), 0);
	TestTrue(TEXT("Another label is not affected"), Sink->SubmitAccessUnit(MakeVideoAccessUnit(TEXT("other"), false)) == EO3DSendResult::Queued);
	Queue->Empty();

	TestTrue(TEXT("#3 keyframe ends the wait"), Sink->SubmitAccessUnit(MakeVideoAccessUnit(TEXT("cam"), true)) == EO3DSendResult::Queued);
	FO3DSendItem Item;
	FO3DVideoAccessUnit Parsed;
	TestTrue(TEXT("#3 parses"), DequeueVideo(*Queue, Item, Parsed));
	TestEqual(TEXT("Refused access units still took a seq: the receiver sees the gap"), Parsed.FrameSeq, static_cast<uint32>(3));
	TestTrue(TEXT("#4 delta queued again"), Sink->SubmitAccessUnit(MakeVideoAccessUnit(TEXT("cam"), false)) == EO3DSendResult::Queued);
	return true;
}

// The transport's worker took an access unit from the queue and could not send it: the sink learns
// of it with the next submit, and every stream waits, because the queue does not know whose it was.
IMPLEMENT_SIMPLE_AUTOMATION_TEST(FO3DQueuedVideoSinkDiscardedByWorkerTest, "Open3DBroadcast.Shared.QueuedVideoSink.WorkerDiscardWaitsForKeyframe", O3DB_TEST_FLAGS)
bool FO3DQueuedVideoSinkDiscardedByWorkerTest::RunTest(const FString& Parameters)
{
	using namespace O3DQueuedVideoSinkTests;
	const TSharedRef<FO3DSendQueue, ESPMode::ThreadSafe> Queue = MakeShared<FO3DSendQueue, ESPMode::ThreadSafe>();
	const FO3DAudioPublishStateRef State = MakeShared<FO3DAudioPublishState, ESPMode::ThreadSafe>(Queue);
	State->Open();
	const TSharedRef<FO3DQueuedSenderVideoSink, ESPMode::ThreadSafe> Sink = MakeShared<FO3DQueuedSenderVideoSink, ESPMode::ThreadSafe>(State, FGuid::NewGuid());

	for (const TCHAR* Label : { TEXT("a"), TEXT("b") })
	{
		TestTrue(TEXT("Keyframe queued"), Sink->SubmitAccessUnit(MakeVideoAccessUnit(Label, true)) == EO3DSendResult::Queued);
	}
	Queue->NoteVideoDiscarded();
	for (const TCHAR* Label : { TEXT("a"), TEXT("b") })
	{
		TestTrue(TEXT("A delta after the discard is refused"), Sink->SubmitAccessUnit(MakeVideoAccessUnit(Label, false)) == EO3DSendResult::DroppedBackpressure);
		TestTrue(TEXT("...until a keyframe"), Sink->SubmitAccessUnit(MakeVideoAccessUnit(Label, true)) == EO3DSendResult::Queued);
		TestTrue(TEXT("...and one discard is waited for once"), Sink->SubmitAccessUnit(MakeVideoAccessUnit(Label, false)) == EO3DSendResult::Queued);
	}
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FO3DQueuedVideoSinkGateTest, "Open3DBroadcast.Shared.QueuedVideoSink.LifetimeGate", O3DB_TEST_FLAGS)
bool FO3DQueuedVideoSinkGateTest::RunTest(const FString& Parameters)
{
	using namespace O3DQueuedVideoSinkTests;
	const TSharedRef<FO3DSendQueue, ESPMode::ThreadSafe> Queue = MakeShared<FO3DSendQueue, ESPMode::ThreadSafe>();
	const FO3DAudioPublishStateRef State = MakeShared<FO3DAudioPublishState, ESPMode::ThreadSafe>(Queue);

	const TSharedRef<FO3DQueuedSenderVideoSink, ESPMode::ThreadSafe> Closed = MakeShared<FO3DQueuedSenderVideoSink, ESPMode::ThreadSafe>(State, FGuid::NewGuid());
	TestTrue(TEXT("A sink made while closed is bound to no epoch"), Closed->GetBoundEpoch() == 0);
	State->Open();
	TestTrue(TEXT("It never accepts, even after Open"), Closed->SubmitAccessUnit(MakeVideoAccessUnit(TEXT("cam"), true)) == EO3DSendResult::NotRunning);

	const TSharedRef<FO3DQueuedSenderVideoSink, ESPMode::ThreadSafe> First = MakeShared<FO3DQueuedSenderVideoSink, ESPMode::ThreadSafe>(State, FGuid::NewGuid());
	TestTrue(TEXT("Accepts while open"), First->SubmitAccessUnit(MakeVideoAccessUnit(TEXT("cam"), true)) == EO3DSendResult::Queued);
	State->Close();
	TestTrue(TEXT("NotRunning after Close (Stop)"), First->SubmitAccessUnit(MakeVideoAccessUnit(TEXT("cam"), true)) == EO3DSendResult::NotRunning);
	State->Open();
	TestTrue(TEXT("A sink of an earlier session stays dead after a restart"), First->SubmitAccessUnit(MakeVideoAccessUnit(TEXT("cam"), true)) == EO3DSendResult::NotRunning);
	return true;
}

#endif // WITH_DEV_AUTOMATION_TESTS
