// Copyright 2026 Lifelike & Believable. All Rights Reserved.

#include "Transport/O3DQueuedSenderVideoSink.h"

#include "Misc/ScopeLock.h"
#include "O3DVideoSerialization.h"

FO3DQueuedSenderVideoSink::FO3DQueuedSenderVideoSink(FO3DAudioPublishStateRef InState, const FGuid& InSourceGuid)
	: State(MoveTemp(InState))
	, BoundEpoch(State->GetEpoch())
	, SourceGuid(InSourceGuid)
{
}

EO3DSendResult FO3DQueuedSenderVideoSink::SubmitAccessUnit(FO3DVideoAccessUnit&& AccessUnit)
{
	// WP-S5: held for one serialization and the hand-off only.
	FO3DLifetimeGate::FReadScope Scope(State->GetGate(), BoundEpoch);
	if (!Scope)
	{
		return EO3DSendResult::NotRunning;
	}

	{
		FScopeLock Lock(&StreamsMutex);
		FStreamState& Stream = Streams.FindOrAdd(AccessUnit.StreamLabel);
		AccessUnit.FrameSeq = Stream.NextFrameSeq++;
		const uint32 Discards = State->GetQueue().GetVideoDiscards();
		if (Stream.SeenDiscards != Discards)
		{
			Stream.SeenDiscards = Discards;
			Stream.bAwaitingKeyframe = true;
		}
		if (Stream.bAwaitingKeyframe && !AccessUnit.bKeyframe)
		{
			return EO3DSendResult::DroppedBackpressure;
		}
	}

	AccessUnit.SourceGuid = SourceGuid;
	if (AccessUnit.SubjectName.IsEmpty())
	{
		AccessUnit.SubjectName = State->GetSubjectSlot().Get();
	}

	TArray<uint8> Bytes;
	if (!O3DVideo::SerializeVideoPayload(AccessUnit, Bytes))
	{
		return EO3DSendResult::Invalid;
	}

	const EO3DSendResult Result = State->GetQueue().Enqueue(FO3DSendItem::MakeVideo(MoveTemp(Bytes), AccessUnit.SubjectName, AccessUnit.CaptureTimeSec, AccessUnit.bKeyframe));

	FScopeLock Lock(&StreamsMutex);
	FStreamState& Stream = Streams.FindOrAdd(AccessUnit.StreamLabel);
	if (Result == EO3DSendResult::Queued)
	{
		if (AccessUnit.bKeyframe)
		{
			Stream.bAwaitingKeyframe = false;
		}
	}
	else
	{
		// The decoder cannot use what follows the refused access unit until the next keyframe.
		Stream.bAwaitingKeyframe = true;
	}
	return Result;
}
