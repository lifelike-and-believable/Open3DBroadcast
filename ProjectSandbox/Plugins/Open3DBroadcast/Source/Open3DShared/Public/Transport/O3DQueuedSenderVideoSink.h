// Copyright 2026 Lifelike & Believable. All Rights Reserved.

#pragma once

#include "CoreMinimal.h"
#include "HAL/CriticalSection.h"
#include "Transport/O3DSenderAudioSinkBase.h"
#include "Transport/O3DSenderInterface.h"

/**
 * The shared sender sink for encoded video (ADR 0016 item 9), the video counterpart of
 * FO3DQueuedSenderAudioSink: a transport that carries the video payload (MoQ) hands it out from
 * CreateEncodedVideoSink.
 *
 * SubmitAccessUnit, on any thread: enter the publish state's gate in the epoch the sink was
 * created in (NotRunning once the sender stopped or restarted), number the access unit within its
 * stream label, serialize it as a video payload (O3DVideo::SerializeVideoPayload) and enqueue it
 * as a video item on the transport's FO3DSendQueue. It never encodes and never holds a lock across
 * a socket or FFI call.
 *
 * Drop to the next keyframe: when the queue refuses an access unit, its stream waits for a
 * keyframe; when the transport's worker could not send one it had taken from the queue
 * (FO3DSendQueue::NoteVideoDiscarded), every stream of the sink does. Until one is accepted, the stream's other access units are refused without being
 * queued (the decoder could not use them), and each refusal returns DroppedBackpressure so the
 * caller asks its encoder for a keyframe. Refused access units still take a frame seq, so a
 * receiver sees the gap. Mocap, audio and control are never refused for video: video has its own
 * budget in the queue.
 *
 * The sink shares the sender's publish state with the audio sinks (the gate, the queue and the
 * last subject sent, used for an access unit without a subject); it never references the sender.
 */
class OPEN3DSHARED_API FO3DQueuedSenderVideoSink : public IO3DSenderEncodedVideoSink
{
public:
	FO3DQueuedSenderVideoSink(FO3DAudioPublishStateRef InState, const FGuid& InSourceGuid);

	FO3DQueuedSenderVideoSink(const FO3DQueuedSenderVideoSink&) = delete;
	FO3DQueuedSenderVideoSink& operator=(const FO3DQueuedSenderVideoSink&) = delete;

	virtual EO3DSendResult SubmitAccessUnit(FO3DVideoAccessUnit&& AccessUnit) override;

	/** Epoch this sink is bound to (0 if the state was closed when it was created: the sink never accepts). */
	uint64 GetBoundEpoch() const { return BoundEpoch; }

private:
	struct FStreamState
	{
		uint32 NextFrameSeq = 0;
		bool bAwaitingKeyframe = false;
		/** FO3DSendQueue::GetVideoDiscards when this stream last submitted. */
		uint32 SeenDiscards = 0;
	};

	const FO3DAudioPublishStateRef State;
	const uint64 BoundEpoch;
	const FGuid SourceGuid;
	/** Per stream label; guards Streams only, never held across the enqueue. */
	FCriticalSection StreamsMutex;
	TMap<FString, FStreamState> Streams;
};
